#include "stdafx.h"
#include "backgroundController.hpp"

/// 모듈
#include "ruleWatch.hpp"
#include "UniqueLibs/remote/peer/ui/tray.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "ruleScope.hpp"
#include "planPreview.hpp"
#include "UniqueLibs/qtAutomation.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "commonLibs/system/protectedData.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcbackgroundController,"hc.rule")

namespace hc::rules
{
    namespace {
        QPointer<BackgroundController> controller;
        constexpr auto RunKey="HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";
        QString clean(QString Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded(); }
    }

    BackgroundController* BackgroundController::Instance() { return controller; }

    BackgroundController::BackgroundController(settings::Repository& Settings,std::shared_ptr<operations::FileJobService> Jobs,QObject* Parent,remote::peer::Model* Receiver)
        : QObject(Parent),settings_(Settings),config_(QFileInfo(Settings.FileName()).absolutePath()),jobs_(std::move(Jobs)),scheduler_(config_),receiver_(Receiver)
    {
        controller=this;
        if (Receiver && Receiver->Owner()) {
            Receiver->notify_ = [Self = QPointer<BackgroundController>(this)](QString Title, QString Message) {
                if (!Self || Self->stopped_) return;
                Self->tray();
                Self->updateTray();
                Self->tray_->showMessage(Title, Message);
            };
            connect(Receiver, &remote::peer::Model::Changed, this, [this] {
                if (!stopped_) { Refresh(); updateTray(); }
            });
        }
        qApp->installNativeEventFilter(this);
        connect(&timer_,&QTimer::timeout,this,&BackgroundController::tick);
        connect(&watcher_,&QFutureWatcherBase::finished,this,&BackgroundController::completed);
        connect(qApp,&QCoreApplication::aboutToQuit,this,&BackgroundController::Stop);
        timer_.start(1000);
        Refresh();
    }

    BackgroundController::~BackgroundController()
    {
        Stop();
        if (qApp) qApp->removeNativeEventFilter(this);
        delete menu_;
    }

    bool BackgroundController::Logon(bool Enabled,const QString& Name,const QString& Directory)
    {
        QSettings Key(RunKey,QSettings::NativeFormat);
        const QString Value="\""+QDir::toNativeSeparators(QCoreApplication::applicationFilePath())+"\" --background --config-dir \""+
            QDir::toNativeSeparators(Directory)+"\"";
        if (Enabled) Key.setValue(Name,Value);
        else Key.remove(Name);
        Key.sync();
        return Key.status()==QSettings::NoError && (Enabled ? Key.value(Name).toString()==Value : !Key.contains(Name));
    }

    void BackgroundController::tray()
    {
        if (tray_) return;
        auto Icon=QApplication::windowIcon();
        if (Icon.isNull()) Icon=QFileIconProvider().icon(QFileInfo(QCoreApplication::applicationFilePath()));
        tray_=new QSystemTrayIcon(Icon,this);
        menu_=new QMenu;
        menu_->setObjectName("hc.rule.tray");
        menu_->addAction(tr("열기"),this,[this]{if (open_) open_();});
        auto* Hide=menu_->addAction(tr("모든 창 숨기기"),this,[this]{if (hide_) hide_();});
        connect(menu_,&QMenu::aboutToShow,this,[this,Hide] {
            Hide->setVisible(hide_ && state_==WindowState::Open && CanHideToTray());
        });
        pauseAction_=menu_->addAction(tr("자동화 일시 중지"));
        pauseAction_->setCheckable(true);
        connect(pauseAction_,&QAction::toggled,this,[this](bool On){paused_=On;});
        peers_ = remote::peer::ui::AddTrayMenu(menu_, receiver_);
        menu_->addAction(tr("완전히 끝내기"),this,[this] {
            if (state_==WindowState::Closed && !ConfirmExit(nullptr)) return;
            if (state_!=WindowState::Closed && close_ && !close_()) return;
            Stop();
            qApp->quit();
        });
        tray_->setContextMenu(menu_);
        connect(tray_,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason Why) {
            if (Why==QSystemTrayIcon::DoubleClick && open_) open_();
        });
    }

    void BackgroundController::clear()
    {
        qDeleteAll(watches_);
        watches_.clear();
        tasks_.clear();
        notifications_.clear();
        last_={};
    }

    void BackgroundController::Refresh()
    {
        if (stopped_) return;
        // A different session may have revoked approval. Read a separate
        // snapshot, leaving the local settings dialog and its draft alone.
        const QFileInfo File(settings_.FileName());
        if (modified_!=File.lastModified() || size_!=File.size()) {
            const settings::Repository Snapshot(config_);
            if (!Snapshot.Writable()) {
                if (running_) stop_.request_stop();
                else clear();
                size_=-1;
                return;
            }
            modified_=File.lastModified();
            size_=File.size();
            disk_=Snapshot.CommittedObject();
        }
        const auto Config=disk_;
        const auto Tags=Config["general"].toObject()["tags"].toObject();
        const auto Auto=Tags["auto"].toObject();
        background_=Auto["background"].toBool();
        const bool LogonEnabled = StartAtLogin(Auto["runAtLogon"].toBool());
        if (serving()) tray();
        if (!QStandardPaths::isTestModeEnabled() && (!receiver_ || receiver_->Owner()) && (!registered_ || logon_ != LogonEnabled)) {
            logon_ = LogonEnabled;
            QSettings Key(RunKey,QSettings::NativeFormat);
            const auto Existing=Key.value("HyperCommander").toString();
            if (LogonEnabled || (Existing.contains("--background") && Existing.contains(QDir::toNativeSeparators(config_),Qt::CaseInsensitive)))
                registered_=Logon(LogonEnabled,"HyperCommander",config_);
            else registered_=true;
        }
        maximum_=qBound(100,Auto["maximum"].toInt(5000),5000);
        retention_=Auto["retention"].toInt(30);
        const auto Companions=Config["options"].toObject()["companions"].toObject();
        QJsonObject Revision{{"companions",Companions},{"logon",Auto["runAtLogon"].toBool()},{"enabled",meta::TagsEnabled(Tags)},{"automation",Config["automation"]}};
        if (Revision==last_) return;
        if (running_) { stop_.request_stop(); return; }
        clear();
        last_=Revision;
        if (!Revision["enabled"].toBool()) return;
        auto Library=automation::DecodeLibrary(QJsonDocument(Config["automation"].toObject()).toJson(QJsonDocument::Compact));
        if (!Library.HasValue()) return;
        for (const auto& S : Library.Value()) {
            if (S.approval_.isEmpty()) continue;
            const auto D=Document::Read(QJsonDocument(S.document_).toJson());
            if (!D) continue;
            const auto Hash=hc::system::RevealUserData(S.approval_);
            if (Hash.size()!=32) continue;
            auto Spec=D->Spec();
            if (Spec.actions_.isEmpty() || (D->scope_["companions"].isObject() && Spec.companions_!=Companions)) continue;
            auto A=Approve(Spec,253402300799LL);
            if (!A.HasValue() || A.Value().hash_!=Hash) continue;
            tasks_.append({*D,A.Value(),QString::fromLatin1(Hash.toHex()),S.title_});
        }
        if (tasks_.isEmpty()) return;
        if (!scheduler_.Acquire()) { last_={}; tasks_.clear(); return; }
        if (!scheduler_.Pending().isEmpty()) {
            Report Held{QUuid::createUuid().toString(QUuid::WithoutBraces),"rule-interrupted"};
            QString Name;
            for (const auto& T : tasks_) if (T.id_==scheduler_.Pending()) Name=T.name_;
            if (!RecordRun(config_,Name,tr("백그라운드"),Held) || !scheduler_.Finish()) return;
        }
        History(config_,retention_);
        for (int I=0;I<tasks_.size();++I) {
            const auto& T=tasks_[I];
            if (T.data_.schedule_["watch"].toBool())
                for (const auto& Root : T.data_.Spec().Roots()) watches_<<new RuleWatch(Root,this,[this,I](QStringList Paths){changed(I,Paths);});
        }
        for (const auto& J : jobs_->Scheduler().Snapshots())
            if (J.state_==operations::JobState::Completed) finished_.insert(QString::fromStdString(J.id_));
        tray();
    }

    bool BackgroundController::serving() const
    {
        return receiver_ && receiver_->Owner()
            && (receiver_->state_.settings_.enabled_ || !receiver_->state_.tasks_.isEmpty());
    }

    bool BackgroundController::StartAtLogin(bool Automation) const
    {
        return Automation || (receiver_ && receiver_->Owner() && receiver_->state_.settings_.enabled_
            && receiver_->state_.settings_.login_);
    }

    bool BackgroundController::HasAssignedJobs() const
    {
        return receiver_ && !receiver_->state_.tasks_.isEmpty();
    }

    bool BackgroundController::ConfirmExit(QWidget* Parent) const
    {
        if (!HasAssignedJobs()) return true;
        return hc::ui::MessageDialog::question(Parent, tr("완전히 끝내기"),
            tr("다른 PC에서 맡긴 작업이 진행 중입니다. 작업을 중지하고 완전히 끝낼까요?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    }

    bool BackgroundController::KeepAlive()
    {
        Refresh();
        return !stopped_ && (serving() || (background_ && scheduler_.Owner() && !tasks_.isEmpty()));
    }

    bool BackgroundController::CanHideToTray() const
    {
        if (stopped_ || !QSystemTrayIcon::isSystemTrayAvailable()) return false;
        const auto General=settings_.CommittedObject()["general"].toObject();
        return General["closeToTray"].toBool(hc::defaults::DefaultValue("general/closeToTray").toBool());
    }

    bool BackgroundController::HideToTray()
    {
        if (!CanHideToTray()) return false;
        tray();
        if (tray_->icon().isNull()) return false;
        state_=WindowState::Tray;
        qApp->setProperty("hc.background",true);
        updateTray();
        return true;
    }

    void BackgroundController::updateTray()
    {
        if (!tray_) return;
        const bool Automation=!tasks_.isEmpty();
        pauseAction_->setVisible(Automation);
        if (peers_) peers_->menuAction()->setVisible(serving());
        const auto Title=Automation ? tr("HyperCommander · 자동 정리") : QStringLiteral("HyperCommander");
        if (tray_->toolTip()!=Title) tray_->setToolTip(Title);
        tray_->setVisible(!stopped_ && (state_==WindowState::Tray || Automation || serving()));
    }

    void BackgroundController::Window(bool Open)
    {
        state_=Open ? WindowState::Open : WindowState::Closed;
        qApp->setProperty("hc.background",!Open);
        updateTray();
    }

    void BackgroundController::changed(int Index,const QStringList& Paths)
    {
        auto& T=tasks_[Index];
        if (running_ && !Paths.isEmpty()) {
            auto& Pending=notifications_[Index];
            for (const auto& Path : Paths) {
                if (Pending.size()>=5000) { changed(Index,{}); break; }
                Pending.insert(Path);
            }
            return;
        }
        auto Now=clock_().toSecsSinceEpoch();
        if (!Paths.isEmpty() && std::all_of(Paths.begin(),Paths.end(),[&](const QString& P){return own_.value(clean(P))>=Now;})) return;
        if (!T.event_) T.event_=Now+60*qBound(1,T.data_.schedule_["delay"].toInt(5),1440);
    }

    void BackgroundController::tick()
    {
        if (stopped_) return;
        Refresh();
        if (state_==WindowState::Closed && !serving() && (!background_ || tasks_.isEmpty() || !scheduler_.Owner())) { qApp->quit(); return; }
        updateTray();
        if ((state_==WindowState::Tray && !background_) || paused_ || running_ || tasks_.isEmpty()) return;
        const auto Now=clock_();
        const auto Sec=Now.toSecsSinceEpoch();
        own_.removeIf([Sec](auto It){return It.value()<Sec;});
        QSet<QString> Seen;
        bool Event=false;
        for (const auto& Job : jobs_->Scheduler().Snapshots()) {
            if (Job.state_!=operations::JobState::Completed) continue;
            const auto Id=QString::fromStdString(Job.id_);
            Seen.insert(Id);
            if (!finished_.contains(Id) && !Job.correlationId_.starts_with("hc.rule.")) Event=true;
        }
        finished_=Seen;
        if (Event) for (auto& T : tasks_) if (T.data_.schedule_["jobs"].toBool()) T.event_=Sec;
        for (auto& T : tasks_) {
            const bool Due=T.event_ && T.event_<=Sec;
            if (!scheduler_.Claim(T.id_,T.data_.schedule_,Now,Due)) continue;
            T.event_=0;
            if (Sec-T.started_>300) { T.started_=Sec; T.repeats_=0; }
            if (Due && ++T.repeats_>3) {
                RecordRun(config_,T.name_,tr("백그라운드"),Report{QUuid::createUuid().toString(QUuid::WithoutBraces),"rule-loop"});
                scheduler_.Finish();
                continue;
            }
            submit(T);
            break;
        }
    }

    void BackgroundController::submit(Task& Job)
    {
        stop_={};
        running_=true;
        watcher_.setFuture(QtConcurrent::run([T=Job,Jobs=jobs_,Config=config_,Max=maximum_,Stop=stop_.get_token()] {
            const auto Spec=T.data_.Spec();
            const auto P=Simulate(Spec,T.ticket_,Options{Config,!T.data_.scope_["cache"].toBool(),false,Stop});
            Report R;
            if (!P.HasValue()) R={QUuid::createUuid().toString(QUuid::WithoutBraces),"rule-simulation"};
            else R=Execute(*Jobs,P.Value(),P.Value().Hash(),{Config,Stop,{},true,Max});
            R.cancelled_|=Stop.stop_requested();
            if (!RecordRun(Config,T.name_,QObject::tr("백그라운드 · ")+T.data_.Subtitle(),R)) R.error_="rule-history";
            return R;
        }));
    }

    void BackgroundController::completed()
    {
        if (!running_) return;
        running_=false;
        const auto R=watcher_.result();
        if (R.error_!="rule-history") scheduler_.Finish();
        const auto Records=meta::JournalStore(config_+"/meta/journal.db").Records(R.run_);
        if (Records) for (const auto& E : *Records) {
            if (!E.reason_.isEmpty()) continue;
            const auto Until=clock_().toSecsSinceEpoch()+5;
            own_[clean(E.source_.path_)]=Until;
            own_[clean(E.target_)]=Until;
            own_[clean(QFileInfo(E.target_).absolutePath())]=Until;
        }
        for (auto I=notifications_.cbegin();I!=notifications_.cend();++I) changed(I.key(),I.value().values());
        notifications_.clear();
        const bool Held=R.cancelled_ || !R.error_.isEmpty() || std::any_of(R.rows_.begin(),R.rows_.end(),
            [](const auto& O){return !O.completed_ && O.reason_!="rule-skip";});
        if (!stopped_ && tray_) tray_->showMessage(tr("자동 정리"),Held ? tr("확인이 필요한 작업이 있습니다.") : tr("작업을 마쳤습니다."));
    }

    void BackgroundController::Stop()
    {
        if (stopped_) return;
        stopped_=true;
        timer_.stop();
        stop_.request_stop();
        if (running_) { watcher_.waitForFinished(); completed(); }
        clear();
        if (tray_) tray_->hide();
    }

    void BackgroundController::PrepareUpdate()
    {
        Stop();
        meta::Service::ReleaseIdle();
    }

    void BackgroundController::Restore()
    {
        stopped_=false;
        Refresh();
        timer_.start();
    }

    void BackgroundController::Wake() { tick(); }

    bool BackgroundController::nativeEventFilter(const QByteArray&,void* Message,qintptr*)
    {
        const auto* M=static_cast<MSG*>(Message);
        if (M->message==WM_POWERBROADCAST && M->wParam==PBT_APMRESUMEAUTOMATIC) QTimer::singleShot(0,this,&BackgroundController::Wake);
        if (M->message==WM_QUERYENDSESSION) Stop();
        if (M->message==WM_ENDSESSION) {
            if (M->wParam) { Stop(); qApp->quit(); }
            else Restore();
        }
        return false;
    }
}
