#include "documentTabs.hpp"
#include "document/bookSession.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "storageProviders.hpp"
#include "errorPresentation.hpp"
#include "commonLibs/Qt/sha256.hpp"

#include <fmwidgets/StatusBand.h>
#include <fmwidgets/Button.h>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QRegularExpression>
#include <QThread>
#include <QScopedValueRollback>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <qt_windows.h>
#include <algorithm>

namespace hc::document
{
    using namespace storage;
    using Input = plugins::HostedViewerSession::DocumentInput;

    namespace
    {
        bool Native(const Locator& At)
        {
            return (At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb) && At.nesting_.empty();
        }

        QString PathOf(const Locator& At)
        {
            return QDir::fromNativeSeparators(QString::fromStdString(At.root_));
        }

        bool Same(const Locator& A, const Locator& B)
        {
            if (!Native(A) || !Native(B)) return A == B;
            return QDir::cleanPath(PathOf(A)).compare(QDir::cleanPath(PathOf(B)), Qt::CaseInsensitive) == 0;
        }

        Result<Input> ResolveNative(const Locator& At, OperationContext Context)
        {
            if (!Native(At)) return Error{ErrorCategory::Unsupported, "document-provider-required"};
            auto Provider = MakeNativeReadProvider(At.kind_);
            auto Entry = Provider->Resolve(At, Context).get();
            if (!Entry.HasValue()) return Entry.Failure();
            return Input{std::make_shared<ProviderContentSource>(Provider, Entry.Value())};
        }
    }

    DocumentTabs::DocumentTabs(QtPluginViewerController* Controller, plugins::PluginViewerOptions Viewer,
        QObject* Parent, int Limit)
        : QObject(Parent), controller_(Controller), viewer_(std::move(Viewer)), limit_(qMax(1, Limit))
    {
        // 숨겨진 화면도 저장 응답과 보관 결과를 받는다. 네트워크와 파일 작업은 뷰어 작업자가 한다.
        timer_.setInterval(120);
        connect(&timer_, &QTimer::timeout, this, &DocumentTabs::pump);
    }

    DocumentTab* DocumentTabs::Find(const Locator& At, const QString& SessionId) const
    {
        for (const auto& Tab : tabs_)
            if (Tab && !Tab->retired_ && Tab->state_ != DocumentTab::State::Closed && Same(Tab->at_, At)
                && (SessionId.isEmpty() || Tab->session_ == SessionId)) return Tab;
        return nullptr;
    }

    DocumentTab* DocumentTabs::Open(Locator At, QString SessionId, QWidget* Parent, TabResolver Resolve)
    {
        if (auto* Existing = Find(At, SessionId)) return Existing;
        if (parking_ || !controller_ || At.root_.empty() || viewer_.approval_.reviewed_.id_ != "builtin.hyperviewer") return nullptr;
        auto* Tab = new DocumentTab(this, std::move(At), std::move(SessionId), Parent, std::move(Resolve));
        tabs_.append(Tab);
        return Tab;
    }

    void DocumentTabs::remove(DocumentTab* Tab)
    {
        tabs_.removeAll(Tab);
        schedule();
    }

    QList<DocumentTab*> DocumentTabs::Unparkable() const
    {
        QList<DocumentTab*> List;
        // 보관된 탭을 한 번도 보지 않았거나 복구 사본을 확인한 경우에는 새로 보관할 일이 없다.
        for (const auto& Tab : tabs_) if (Tab && !Tab->retired_ && !Tab->recovered_
            && Tab->state_ != DocumentTab::State::Dormant && Tab->state_ != DocumentTab::State::Parked
            && Tab->state_ != DocumentTab::State::Closed && (Tab->blocked_ || (Tab->dirty_ && !Tab->parkable_))) List.append(Tab);
        return List;
    }

    void DocumentTabs::CheckpointNow()
    {
        // 일반 보관 요청은 비동기다. Windows 종료 통지만 기한을 두고 응답을 확인한다.
        for (const auto& Tab : tabs_) {
            if (!Tab || !Tab->active() || !Tab->parkable_ || Tab->operation_ || Tab->closing_) continue;
            Tab->surface_->SendDocument({{"action", "checkpoint"}});
        }
    }

    bool DocumentTabs::CheckpointForShutdown()
    {
        // WM_QUERYENDSESSION의 전체 예산에서 1초만 쓴다. Qt 이벤트를 돌리면 닫기가 재진입한다.
        QElapsedTimer Clock;
        Clock.start();
        struct Pending { DocumentTab* tab_; quint64 sequence_; bool parking_; };
        QList<Pending> Work;
        for (const auto& Tab : tabs_)
            if (Tab && Tab->active() && Tab->parkable_ && !Tab->closing_ && !Tab->discard_)
                Work.append(Pending{Tab.data(), Tab->operation_, Tab->operation_ != 0});
        bool Ok = true;
        while (!Work.isEmpty() && Clock.elapsed() < 930) {
            for (int I = Work.size() - 1; I >= 0 && Clock.elapsed() < 930; --I) {
                auto& Item = Work[I];
                auto* Tab = Item.tab_;
                const auto Info = Tab->Details();
                if (Info.idle_) { Ok = false; Work.removeAt(I); continue; }
                if (!Info.HasDocumentState(Tab->lastCommand_) || !Info.HasDocumentState(Item.sequence_)) continue;
                if (Item.parking_) {
                    // 보관한 뷰어는 이미 문서를 닫았다. 다음 pump 전에 세션을 저장하므로 여기서 고침 표시만 반영한다.
                    const auto Result = Info.documentState_["sessionResult"].toObject();
                    if (Result["pending"].toBool()) continue;
                    const bool Late = Info.commandSequence_ != Item.sequence_
                        || (Info.commandError_ && Info.commandError_->code_ == "document-session-timeout");
                    const auto Reply = Late ? Result : Info.documentReply_;
                    if ((!Late && Info.commandError_) || !Reply["parked"].toBool() || Reply["sessionId"] != Tab->session_
                        || !Reply["dirty"].isBool() || !Result["parked"].toBool() || Result["sessionId"] != Tab->session_
                        || Result["dirty"] != Reply["dirty"]) Ok = false;
                    else Tab->applySession(Reply);
                    Work.removeAt(I);
                    continue;
                }
                const auto Record = Info.documentState_["documents"].toArray().at(0).toObject();
                if (Record["documentId"] != Tab->document_) { Ok = false; Work.removeAt(I); continue; }
                // 닫기 알림 중에는 큐에 쌓인 refresh가 오지 않는다. 마지막으로 받은 값은 시간 초과 때도 남긴다.
                Tab->applySession(Record);
                if (Record["checkpointing"].toBool() || Record["saving"].toBool()) continue;
                if (!Item.sequence_) {
                    // 이전 사본을 쓰는 동안 다시 편집했을 수 있으므로 끝난 뒤에도 한 번 요청한다.
                    auto Sent = Tab->surface_->SendDocument({{"action", "checkpoint"}, {"documentId", Tab->document_}});
                    if (Sent.HasValue()) Item.sequence_ = Sent.Value();
                    continue;
                }
                if (Info.commandSequence_ == Item.sequence_ && Info.commandError_) Ok = false;
                else if (Record["dirty"].toBool() && !Record["view"].toObject()["checkpointCurrent"].toBool()) continue;
                Work.removeAt(I);
            }
            if (!Work.isEmpty()) QThread::msleep(5);
        }
        return Ok && Work.isEmpty();
    }

    void DocumentTabs::ReleaseWindow(QWidget* Window, QWidget* Next)
    {
        if (controller_) controller_->ReleaseWindow(Window, Next);
    }

    bool DocumentTabs::ClosingDocuments() const
    {
        return std::any_of(tabs_.begin(), tabs_.end(), [](const auto& Tab) {
            return Tab && Tab->retired_ && Tab->state_ != DocumentTab::State::Closed;
        });
    }

    bool DocumentTabs::ParkAll()
    {
        if (parking_) return false;
        parking_ = true;
        finished_ = false;
        for (const auto& Tab : tabs_) if (Tab) {
            Tab->blocked_ = Tab->waiting_ = false;
            Tab->elapsed_.start();
        }
        schedule();
        return true;
    }

    void DocumentTabs::ContinueParking(bool Hurry)
    {
        if (!parking_ || finished_) return;
        // 질문에 나온 문서의 기다림만 끝낸다. 다른 실패와 지연은 각각 판단한다.
        for (const auto& Tab : tabs_) if (Tab && Tab->waiting_) {
            if (Hurry) Tab->blocked_ = true;
            Tab->elapsed_.restart();
            Tab->waiting_ = false;
        }
        schedule();
    }

    void DocumentTabs::Resume()
    {
        parking_ = finished_ = false;
        for (const auto& Tab : tabs_) if (Tab) Tab->blocked_ = false;
        schedule();
    }

    void DocumentTabs::schedule()
    {
        if (scheduled_) return;
        scheduled_ = true;
        QTimer::singleShot(0, this, [this] { scheduled_ = false; pump(); });
    }

    void DocumentTabs::pump()
    {
        if (asking_) return;
        using State = DocumentTab::State;
        const auto Tabs = tabs_;
        for (const auto& Tab : Tabs) if (Tab && Tab->running_) Tab->refresh();
        if (parking_) {
            if (finished_) {
                // 보관 실패 뒤 사용자에게 저장 여부를 묻는 동안에도 응답을 계속 처리한다.
                if (std::none_of(Tabs.begin(), Tabs.end(), [](const auto& Tab) { return Tab && Tab->running_; }))
                    timer_.stop();
                else if (!timer_.isActive()) timer_.start();
                return;
            }
            // 모든 뷰어가 같은 복구 색인 잠금을 사용한다. 한 번에 하나씩 기록한다.
            bool Writing = std::any_of(Tabs.begin(), Tabs.end(), [](const auto& Tab) { return Tab && !Tab->blocked_ && Tab->operation_; });
            bool Pending = false;
            for (const auto& Tab : Tabs) {
                if (!Tab || Tab->blocked_ || Tab->retired_) continue;
                if (!Tab->running_) {
                    if (Tab->state_ == State::Disconnected || Tab->state_ == State::Failed) Tab->blocked_ = true;
                    continue;
                }
                if (!Tab->Busy()) {
                    if (Writing) { Pending = true; Tab->elapsed_.restart(); continue; }
                    if (!Tab->park(false)) { Tab->blocked_ = true; continue; }
                    Writing = true;
                }
                Pending = true;
                if (!Tab->waiting_ && Tab->elapsed_.hasExpired(5000)) {
                    const QScopedValueRollback Guard(asking_, true);
                    Tab->waiting_ = true;
                    emit waitRequired(Tab);
                    return;
                }
            }
            if (!Pending) {
                finished_ = true;
                schedule();
                emit parkFinished(Unparkable());
                return;
            }
            if (!timer_.isActive()) timer_.start();
            return;
        }

        int Live = 0;
        DocumentTab* Victim = nullptr;
        DocumentTab* Next = nullptr;
        bool Evicting = false;
        for (const auto& Tab : Tabs) if (Tab) {
            if (Tab->running_) {
                ++Live;
                Evicting |= Tab->evicting_;
                if (!Tab->retired_ && !Tab->isVisible() && !Tab->dirty_ && !Tab->Busy() && !Tab->blocked_ && (Tab->parkable_ || Tab->session_.isEmpty())
                    && (!Victim || Tab->hidden_ < Victim->hidden_)) Victim = Tab;
            } else if (!Next && Tab->isVisible() && (Tab->state_ == State::Dormant || Tab->state_ == State::Parked)) Next = Tab;
        }
        // 모두 보이거나 편집 중이면 잠시 한도를 넘긴다. 숨은 탭이 저장되는 대로 다시 줄인다.
        if (!Evicting && Victim && (Live > limit_ || (Live == limit_ && Next))) {
            if (!Victim->park(true)) Victim->blocked_ = true;
        } else if (Next && (!Evicting || Live < limit_)) {
            Next->start();
            ++Live;
            schedule();
        }
        if (Live && !timer_.isActive()) timer_.start();
        if (!Live) timer_.stop();
    }

    DocumentTab::DocumentTab(DocumentTabs* Owner, Locator At, QString SessionId, QWidget* Parent, TabResolver Resolve)
        : QWidget(Parent), owner_(Owner), at_(std::move(At)), resolve_(std::move(Resolve)), session_(std::move(SessionId))
    {
        setObjectName("hc.documentTab");
        auto* Rows = new QVBoxLayout(this);
        Rows->setContentsMargins(0, 0, 0, 0);
        Rows->setSpacing(0);
        notice_ = new fm::ui::StatusBand(this);
        notice_->addAction("details", tr("자세히(&D)"))->hide();
        notice_->addAction("retry", tr("다시 열기(&R)"));
        notice_->hide();
        Rows->addWidget(notice_);
        surface_ = new QtPluginViewerSurface(Owner->controller_, this);
        Rows->addWidget(surface_, 1);
        setFocusProxy(surface_);
        connect(notice_, &fm::ui::StatusBand::actionTriggered, this, [this](const QString& Id) {
            if (Id == "retry") Retry();
            else if (Id == "details") {
                const auto Text = notice_->detail();
                const auto Line = Text.indexOf('\n');
                notice_->setText(notice_->title(), Line < 0 ? Text + "\n" + reason_ : Text.left(Line));
                notice_->action("details")->setText(Line < 0 ? tr("접기(&D)") : tr("자세히(&D)"));
            }
        });
        connect(surface_, &QtPluginViewerSurface::Ready, this, [this] {
            refresh();
            if (focus_ && !bookConfig_.isEmpty() && (!window()->isActiveWindow() ||
                (!surface_->hasFocus() && !surface_->isAncestorOf(QApplication::focusWidget())))) focus_ = false;
            if (focus_ && isVisible()) Focus();
        }, Qt::QueuedConnection);
        connect(surface_, &QtPluginViewerSurface::Failed, this, &DocumentTab::failure, Qt::QueuedConnection);
        connect(surface_, &QtPluginViewerSurface::DocumentViewChanged, this, &DocumentTab::refresh, Qt::QueuedConnection);
        connect(surface_, &QtPluginViewerSurface::ReturnFocusRequested, this, &DocumentTab::returnFocusRequested);
        connect(surface_, &QtPluginViewerSurface::DocumentActivated, this, &DocumentTab::activated);
        connect(surface_, &QtPluginViewerSurface::CloseRequested, this, [this] {
            if (running_ && !operation_) release(State::Closed);
        }, Qt::QueuedConnection);
        checkpoint_.setSingleShot(true);
        connect(&checkpoint_, &QTimer::timeout, this, &DocumentTab::checkpoint);
    }

    DocumentTab::~DocumentTab()
    {
        stop_.request_stop();
        if (owner_) owner_->remove(this);
    }

    QString DocumentTab::Title() const
    {
        if (!name_.isEmpty()) return name_;
        return QFileInfo(at_.nesting_.empty() ? PathOf(at_) : QString::fromStdString(at_.nesting_.back().entry_)).fileName();
    }

    QString DocumentTab::Header() const { return dirty_ ? Title() + QStringLiteral(" •") : Title(); }
    QString DocumentTab::StatusLeft() const
    {
        switch (state_) {
        case State::Dormant: case State::Opening: return tr("여는 중…");
        case State::ReadOnly: if (bookState_.isEmpty()) return tr("읽기 전용"); break;
        case State::ExternalChange: return tr("원본 파일이 바뀌었습니다.");
        case State::SaveFailed: return tr("저장 실패");
        case State::Disconnected: return tr("뷰어 연결이 끊겼습니다.");
        case State::Failed: return tr("문서를 열 수 없습니다.");
        case State::Parked: return tr("보관됨");
        case State::Closed: return {};
        default: break;
        }
        if (!bookState_.isEmpty()) {
            const auto Position = bookState_[book::Position].toObject();
            if (Position.isEmpty()) return bookConfig_[book::Title].toString();
            const auto Page = Position[book::Page].toInt() + 1;
            const auto Last = Position[book::LastPage].toInt(Page - 1) + 1;
            const auto Count = Position[book::PageCount].toInt();
            const auto Kind = bookConfig_[book::Kind].toString();
            if (Kind == "epub") {
                const auto Chapter = Position[book::PageName].toString();
                return tr("%1 · 책 약 %2 %").arg(Chapter.isEmpty() ? tr("%1장").arg(Page) : Chapter)
                    .arg(qRound(Position[book::Progress].toDouble() * 100));
            }
            if (Kind == "webtoon") return book::WebtoonStatus(bookConfig_, Page, Count);
            const auto Range = Last > Page ? tr("%1–%2").arg(Page).arg(Last) : QString::number(Page);
            const auto Text = tr("쪽 %1 / %2").arg(Range).arg(Count);
            return Kind == "comic" && Count ? Text + tr(" · %1 %").arg(qRound(100. * Page / Count)) : Text;
        }
        const auto View = record_["view"].toObject();
        if (View["viewId"] == "text") {
            const auto Language = View["language"].toString();
            const auto Format = Language.isEmpty() || Language == "None" ? tr("일반 텍스트") : Language;
            return tr("줄 %1 / %2 · 열 %3 · %4 · %5 · %6").arg(View["line"].toInt(1)).arg(View["lineCount"].toInt())
                .arg(View["column"].toInt(1)).arg(Format, View["encoding"].toString(), View["eol"].toString());
        }
        return Title();
    }

    QString DocumentTab::StatusRight() const
    {
        if (operation_) return tr("보관 중…");
        if (record_["saving"].toBool()) return tr("저장 중…");
        if (dirty_ && !parkable_) return tr("세션으로 보관할 수 없습니다. 닫기 전에 저장해 주세요.");
        if (!dirty_ && !bookState_.isEmpty()) {
            const auto View = record_["view"].toObject();
            QStringList Parts;
            const auto Extension = QFileInfo(name_).suffix().toUpper();
            if (!Extension.isEmpty()) Parts << Extension;
            const auto Size = View["bookBytes"].toInteger();
            const auto Formatted = property("hc.book.size").toString();
            if (!Formatted.isEmpty()) Parts << Formatted;
            else if (Size > 0) Parts << QLocale().formattedDataSize(Size, 0, QLocale::DataSizeTraditionalFormat);
            const auto Kind = bookConfig_[book::Kind].toString();
            if (Kind == "epub") Parts << (View["epub"].toObject()["readingProfile"].toObject()["layout"] == "paginated"
                ? tr("가로 페이지") : tr("세로 스크롤"));
            else if (Kind == "pdf") Parts << View["bookLayout"].toString();
            else if (Kind == "webtoon") Parts << tr("세로 이어 보기");
            else {
                const auto Reading = View["reading"].toObject();
                const auto Filter = Reading["filter"].toString();
                Parts << tr("보기 품질 %1").arg(Filter == "auto" ? tr("자동") : Filter)
                      << (View["bookUpscale"].toBool() ? tr("AI 업스케일 켬") : tr("AI 업스케일 끔"));
            }
            return Parts.join(tr(" · "));
        }
        return dirty_ ? tr("저장 Ctrl+S") : QString{};
    }

    bool DocumentTab::active() const
    {
        return running_ && state_ != State::Opening && !document_.isEmpty();
    }

    bool DocumentTab::HasChanges() const
    {
        if (dirty_) return true;
        if (!running_) return false;
        const auto Records = Details().documentState_["documents"].toArray();
        return std::any_of(Records.begin(), Records.end(), [](const QJsonValue& Item) {
            const auto Record = Item.toObject();
            return Record["dirty"].toBool() || Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool();
        });
    }

    ui::UnsavedItem DocumentTab::Content() const
    {
        using Kind = ui::UnsavedItem::Kind;
        const auto Record = running_ ? Details().documentState_["documents"].toArray().at(0).toObject() : QJsonObject{};
        if (!Record.isEmpty()) return {Kind::Document, Record["documentId"].toString(), Record["revision"].toString()};
        // 보관본을 잃은 문서에는 세션이 없다. 다른 탭의 것과 섞이지 않게 이 화면의 것으로 적는다.
        return {Kind::Session, session_.isEmpty() ? QStringLiteral("tab:%1").arg(quintptr(this), 0, 16) : session_};
    }

    ui::UnsavedItem DocumentTab::Seen() const
    {
        return record_.isEmpty() ? Content() : ui::UnsavedItem{ui::UnsavedItem::Kind::Document, record_["documentId"].toString(), record_["revision"].toString()};
    }

    bool DocumentTab::Busy() const
    {
        return running_ && (!active() || closing_ || operation_ || lastCommand_ || record_["saving"].toBool()
            || record_["checkpointing"].toBool() || record_["loading"].toBool() || record_["archiveUpdating"].toBool());
    }

    void DocumentTab::showEvent(QShowEvent* Event)
    {
        QWidget::showEvent(Event);
        if (owner_) owner_->schedule();
    }

    void DocumentTab::hideEvent(QHideEvent* Event)
    {
        QWidget::hideEvent(Event);
        focus_ = false;
        if (owner_) { hidden_ = ++owner_->hidden_; owner_->schedule(); }
    }

    void DocumentTab::notify()
    {
        setWindowTitle(Header());
        QMetaObject::invokeMethod(this, [this] { emit changed(); }, Qt::QueuedConnection);
    }

    void DocumentTab::start()
    {
        state_ = State::Opening;
        running_ = true;
        blocked_ = waiting_ = external_ = recovered_ = false;
        inspecting_ = reopenOriginal_ = retryAfterCheck_ = false;
        recoveryRoot_.clear();
        notice_->action("details")->hide();
        document_.clear();
        error_.clear();
        notice_->hide();
        surface_->show();
        stop_ = std::stop_source{};
        const auto Request = ++request_;
        auto* Task = new QFutureWatcher<Result<Input>>(this);
        connect(Task, &QFutureWatcherBase::finished, this, [this, Task, Request] {
            Task->deleteLater();
            if (Request != request_ || !running_) return;
            const auto Result = Task->result();
            if (!Result.HasValue()) {
                if (Native(at_) && !session_.isEmpty())
                    attach({plugins::PluginViewerService::NetworkSessionSource(PathOf(at_))});
                else failure(QString::fromStdString(Result.Failure().code_));
                return;
            }
            attach(Result.Value());
        });
        Task->setFuture(QtConcurrent::run([At = at_, Resolve = resolve_, Token = stop_.get_token()] {
            OperationContext Context;
            Context.stopToken_ = Token;
            return Resolve ? Resolve(At, Context) : ResolveNative(At, Context);
        }));
        // 연결 드라이브의 이름 조회도 Windows가 오래 붙들 수 있다.
        if (!session_.isEmpty() && Native(at_)) QTimer::singleShot(2000, this, [this, Request] {
            if (Request != request_ || !running_) return;
            stop_.request_stop();
            attach({plugins::PluginViewerService::NetworkSessionSource(PathOf(at_))});
        });
        notify();
    }

    void DocumentTab::attach(Input Value)
    {
        ++request_;
        if (!owner_ || !owner_->controller_ || !Value.source_) { failure("document-source-unavailable"); return; }
        auto Options = owner_->viewer_;
        Options.sessionId_ = session_;
        Options.writer_ = Value.writer_;
        Options.video_ = Value.video_;
        name_ = QString::fromStdString(Value.source_->Describe().name_);
        const auto Entry = Value.source_->Describe();
        readonly_ = (Entry.attributes_ & FILE_ATTRIBUTE_READONLY) != 0;
        checkedSize_ = qint64(Entry.size_);
        checkedStamp_ = Entry.modifiedUtcMs_;
        surface_->OpenDocument(std::move(Options), std::move(Value.source_));
    }

    plugins::PluginViewerDetails DocumentTab::Details() const { return surface_->Details(); }

    void DocumentTab::failure(const QString& Code)
    {
        if (!running_) return;
        error_ = Code;
        if (retiring_) refused_ = true;
        const bool Lost = active() || dirty_;
        // 뷰어가 어디까지 고치고 끝났는지 모른다.
        record_.remove("revision");
        release(Lost ? State::Disconnected : State::Failed);
        reason_ = Code == "host-user-force-stop" ? tr("뷰어 프로세스가 강제로 종료되었습니다.")
            : Code == "host-exited" ? tr("뷰어 프로세스가 예기치 않게 종료되었습니다.")
            : Lost ? tr("뷰어 프로세스와의 연결이 끊겼습니다. %1").arg(hc::ui::ErrorText(Code)) : hc::ui::ErrorText(Code);
        notice_->action("retry")->show();
        notice_->action("details")->setText(tr("자세히(&D)"));
        notice_->action("details")->setVisible(Lost);
        notice_->setText(StatusLeft(), Lost ? tr("복구 사본을 확인하고 있습니다.") : reason_);
        notice_->show();
        if (!Lost) return;
        inspecting_ = true;
        notice_->action("retry")->setEnabled(false);
        enum class Recovery { Missing, Stored, Clean, Unknown };
        auto* Task = new QFutureWatcher<Recovery>(this);
        connect(Task, &QFutureWatcherBase::finished, this, [this, Task, Request = request_] {
            Task->deleteLater();
            if (Request != request_) return;
            const auto Result = Task->result();
            inspecting_ = false;
            reopenOriginal_ = Result == Recovery::Missing;
            recovered_ = Result == Recovery::Stored;
            if (recovered_ && !dirty_) { dirty_ = true; notify(); }
            const auto Detail = Result == Recovery::Stored
                ? tr("저장하지 않은 내용을 보관해 두었습니다. 다시 열면 마지막 복구 사본부터 이어서 고칠 수 있습니다.")
                : Result == Recovery::Unknown ? tr("복구 사본을 확인하지 못했습니다. 다시 열면 복구를 다시 시도합니다.")
                : tr("복구 사본이 없습니다. 다시 열면 마지막으로 저장한 내용부터 시작합니다.");
            notice_->setText(StatusLeft(), Detail);
            notice_->action("details")->setText(tr("자세히(&D)"));
            notice_->action("retry")->setEnabled(true);
            if (retryAfterCheck_) Retry();
        });
        // 안내 문구만 결정한다. 사본의 소유권·해시 검증과 실제 읽기는 복원할 때 뷰어가 맡는다.
        Task->setFuture(QtConcurrent::run([Id = session_, Root = recoveryRoot_] {
            if (Id.isEmpty()) return Recovery::Missing;
            static const QRegularExpression SessionId(QStringLiteral("^[0-9a-f]{32}$"));
            if (Root.isEmpty() || Id.size() != 32 || !SessionId.match(Id).hasMatch()) return Recovery::Unknown;
            QFile File(Root + "/sessions/" + Id + ".json");
            if (!File.exists()) return Recovery::Missing;
            if (!File.open(QIODevice::ReadOnly) || File.size() > 1024 * 1024) return Recovery::Unknown;
            const auto Json = QJsonDocument::fromJson(File.read(1024 * 1024)).object();
            const auto Items = Json["documents"].toArray();
            if (Json["schemaVersion"] != 1 || Json["windowId"] != Id || Items.size() != 1) return Recovery::Unknown;
            const auto Snapshot = Items.first().toObject()["snapshot"].toString();
            if (Snapshot.isEmpty()) return Recovery::Clean;
            if (QFileInfo(Snapshot).fileName() != Snapshot || !QFileInfo(Root + "/" + Snapshot).isFile()) return Recovery::Unknown;
            return Recovery::Stored;
        }));
    }

    void DocumentTab::release(State Next)
    {
        ++request_;
        stop_.request_stop();
        checkpoint_.stop();
        running_ = parkable_ = closing_ = evicting_ = discard_ = onlyClean_ = false;
        operation_ = lastCommand_ = 0;
        state_ = Next;
        if (!bookConfig_.isEmpty()) emit bookReleased(Next == State::Closed);
        if (Next == State::Closed) { dirty_ = false; session_.clear(); bookConfig_ = {}; }
        bookState_ = {};
        bookAck_ = 0;
        configurePending_ = !bookConfig_.isEmpty();
        retiring_ = false;
        surface_->Close();
        surface_->hide();
        if (owner_) owner_->schedule();
        notify();
        if (Next == State::Closed) QMetaObject::invokeMethod(this, [this] { emit closeRequested(); }, Qt::QueuedConnection);
    }

    void DocumentTab::Retry()
    {
        if (running_ || !owner_ || owner_->Parking() || state_ == State::Closed) return;
        if (inspecting_) { retryAfterCheck_ = true; return; }
        if (reopenOriginal_) session_.clear();
        state_ = State::Dormant;
        focus_ = true;
        owner_->schedule();
    }

    void DocumentTab::Focus()
    {
        focus_ = true;
        // 준비 중에는 Qt 화면에 먼저 초점을 둔다. 사용자가 옮겼으면 Ready에서 가져오지 않는다.
        if (!bookConfig_.isEmpty() && !surface_->IsReady() && isVisible()) {
            if (state_ == State::Dormant) surface_->show();
            surface_->setFocus(Qt::OtherFocusReason);
        }
        if (!isVisible() || !surface_->IsReady()) return;
        focus_ = false;
        surface_->setFocus(Qt::OtherFocusReason);
        surface_->EnterPreview();
    }

    bool DocumentTab::HasInputFocus() const
    {
        if (!isVisible()) return false;
        if (surface_->hasFocus()) return true;
        const auto Window = reinterpret_cast<HWND>(quintptr(Details().window_.toULongLong(nullptr, 16)));
        if (!Window) return false;
        GUITHREADINFO Info{sizeof(GUITHREADINFO)};
        return GetGUIThreadInfo(GetWindowThreadProcessId(Window, nullptr), &Info)
            && (Window == Info.hwndFocus || IsChild(Window, Info.hwndFocus));
    }

    quint64 DocumentTab::Send(QJsonObject Request)
    {
        if (!active() || operation_ || closing_) return 0;
        Request["documentId"] = document_;
        auto Result = surface_->SendDocument(std::move(Request));
        if (!Result.HasValue()) { error_ = QString::fromStdString(Result.Failure().code_); notify(); return 0; }
        lastCommand_ = Result.Value();
        return lastCommand_;
    }

    void DocumentTab::ConfigureBook(QJsonObject Config)
    {
        using namespace book;
        if (state_ == State::Closed || retired_ || !Valid(Config)
            || retiredBindings_.contains(Config.value(Binding).toString())) return;
        // 자료 경로나 암호 등 호출자가 함께 보낸 부가 자료는 호스트에 넘기지 않는다.
        const auto Pick = [](const QJsonObject& Source, std::initializer_list<QLatin1StringView> Keys) {
            QJsonObject Result;
            for (auto Key : Keys) if (!Source[Key].isObject() && !Source[Key].isArray()) Result.insert(Key, Source[Key]);
            return Result;
        };
        auto Wire = Pick(Config, {Version, Binding, VolumeId, Kind, Episodic, book::Title, Rtl, Rating, FinishOnLastPage,
            AskNext, PrivateReading, book::Preview, ReadablePages, Cover});
        Wire.insert(HostShortcuts, Config.value(HostShortcuts).toObject());
        Wire.insert(Position, Pick(Config.value(Position).toObject(), {Page, PageCount, PageId, PageName, Part, Relative, Progress, book::Locator}));
        for (auto Key : {Previous, Next}) {
            auto Item = Pick(Config.value(Key).toObject(), {VolumeId, book::Title, Cover});
            if (!Item[VolumeId].toString().isEmpty()) Wire.insert(Key, Item);
        }
        constexpr auto Limit = HostPayloadLimit / 2 - 1024;
        if (QJsonDocument(Wire).toJson(QJsonDocument::Compact).size() > Limit) {
            Wire.remove(Cover);
            for (auto Key : {Previous, Next}) if (Wire.contains(Key)) {
                auto Item = Wire.value(Key).toObject();
                Item.remove(Cover);
                Wire.insert(Key, Item);
            }
            if (QJsonDocument(Wire).toJson(QJsonDocument::Compact).size() > Limit) return;
        }
        if (bookConfig_.value(Binding) == Wire.value(Binding)) {
            if (!Matches(bookConfig_, Wire) || bookConfig_.value(Kind) != Wire.value(Kind)) return;
            auto Updated = bookConfig_;
            for (auto Key : {book::Title, Previous, Next, Rating, Cover, HostShortcuts}) Updated.insert(Key, Wire.value(Key));
            Wire = std::move(Updated);
        } else {
            if (!bookConfig_.isEmpty()) retiredBindings_.insert(bookConfig_.value(Binding).toString());
            bookState_ = {};
            bookAck_ = 0;
        }
        // EPUB의 임시 주석 모드는 해당 렌더러가 끝날 때까지 유지된다.
        // 확정할 때 같은 탭에서 렌더러만 다시 열어 책갈피와 위치를 저장할 수 있게 한다.
        if (bookConfig_[book::Preview].toBool() && !Wire[book::Preview].toBool() &&
            Wire[Kind] == "epub" && running_ && !HasChanges()) {
            const QSignalBlocker Block(this);
            session_.clear();
            release(State::Dormant);
        }
        bookConfig_ = std::move(Wire);
        configurePending_ = true;
        syncBook();
    }

    void DocumentTab::AcknowledgeBook(QString Binding, int Seq)
    {
        if (Seq <= 0 || bookState_.value(book::Binding) != Binding
            || bookState_.value(book::Event).toObject().value(book::Seq).toInt() != Seq) return;
        bookAck_ = Seq;
        syncBook();
    }

    void DocumentTab::syncBook()
    {
        if (bookConfig_.isEmpty() || !active() || closing_ || retired_ || operation_) return;
        if (configurePending_) {
            if (!Send({{"action", book::ConfigureAction}, {book::Book, bookConfig_}, {"generation", record_["generation"]}})) return;
            configurePending_ = false;
        }
        const auto State = record_["view"].toObject().value(book::Book).toObject();
        if (!book::Matches(bookConfig_, State) || State[book::Version].toInt() != book::ProtocolVersion) return;
        if (bookAck_ && State[book::Event].toObject()[book::Seq].toInt() == bookAck_) {
            const QJsonObject Ack{{book::Binding, State[book::Binding]}, {book::VolumeId, State[book::VolumeId]}, {book::Ack, bookAck_}};
            if (Send({{"action", book::AckAction}, {book::Book, Ack}, {"generation", record_["generation"]}})) bookAck_ = 0;
        }
        if (State[book::Seq].toInt() <= bookState_.value(book::Seq).toInt()) return;
        bookState_ = State;
        if (!State[book::PrivateReading].toBool() && State[book::Ready].toBool()) {
            bookConfig_.insert(book::Position, State[book::Position]);
            bookConfig_.insert(book::Rtl, State[book::Rtl]);
        }
        emit bookChanged(State);
    }

    bool DocumentTab::Save()
    {
        if (!active() || record_["saving"].toBool()) return false;
        if (readonly_ || !record_["canSave"].toBool()) {
            error_ = "document-read-only";
            state_ = State::SaveFailed;
            notify();
            return false;
        }
        return Send({{"action", "save"}});
    }
    bool DocumentTab::SaveAs(const QString& Path)
    {
        if (Path.isEmpty()) return Send({{"action", "chooseSaveAs"}});
        return Send({{"action", "saveAs"}, {"path", Path}});
    }
    bool DocumentTab::Undo() { return Send({{"action", "undo"}}); }
    bool DocumentTab::Redo() { return Send({{"action", "redo"}}); }
    bool DocumentTab::Find()
    {
        Focus();
        return Send({{"action", "hostKey"}, {"id", record_["view"].toObject()["viewId"] == "pdf" ? "pdf.find" : "text.find"}});
    }

    bool DocumentTab::CanFind() const
    {
        const auto View = record_["view"].toObject();
        return active() && ((View["viewId"] == "text" && View.contains("lineCount")) || View["viewId"] == "pdf");
    }

    bool DocumentTab::SearchFor(const QString& Text)
    {
        if (!CanFind() || Text.isEmpty()) return false;
        const bool Pdf = record_["view"].toObject()["viewId"] == "pdf";
        return Send({{"action", Pdf ? "pdf.search" : "text.find"}, {"text", Text}, {"panelSearch", true}});
    }

    bool DocumentTab::RequestClose()
    {
        if (state_ == State::Closed || operation_) return false;
        if (!running_ && session_.isEmpty() && !dirty_) { release(State::Closed); return true; }
        if (!active()) return false;
        return Send({{"action", "requestViewerClose"}});
    }

    bool DocumentTab::DiscardBookPreview()
    {
        // 읽기 전용 임시 탭은 원본을 여는 중에도 중단할 수 있다.
        if (!bookConfig_[book::Preview].toBool() || HasChanges() || operation_) return false;
        release(State::Closed);
        return true;
    }

    bool DocumentTab::CloseIfClean()
    {
        if (Busy() || state_ == State::Closed) return false;
        refused_ = false;
        if (!running_) {
            // 뷰어가 끊긴 문서는 복구 사본이 있는지 확인하고 있다. 있으면 고친 것이다.
            if (inspecting_) return false;
            if (dirty_ || !Known()) {
                refused_ = true;
                return false;
            }
            if (session_.isEmpty()) return RequestClose();
            // 원본이 사라졌거나 연결이 끊겨도 저장소가 사본을 직접 확인할 수 있다.
            return closeSession(true);
        }
        const auto Sequence = Send({{"action", "close"}});
        if (!Sequence) return false;
        operation_ = Sequence;
        closing_ = retiring_ = true;
        return true;
    }

    bool DocumentTab::Discard(const std::optional<ui::UnsavedItem>& Approved)
    {
        if (const auto Now = Content(); !Approved || Approved->kind_ != Now.kind_ || Approved->id_ != Now.id_) {
            refused_ = true;
            error_ = "document-stale-revision";
            return false;
        }
        if (!running_) {
            if (!session_.isEmpty()) return DiscardParked();
            release(State::Closed);
            return true;
        }
        if (!active() || operation_ || Busy()) return false;
        // 여기서 읽은 편집 번호는 이미 지난 값일 수 있다. 답한 것을 그대로 보내 뷰어가 견주게 한다.
        const auto Sequence = Send({{"action", "close"}, {"discard", true}, {"revision", Approved->version_}});
        if (!Sequence) return false;
        operation_ = Sequence;
        closing_ = retiring_ = true;
        return true;
    }

    bool DocumentTab::DiscardParked()
    {
        return closeSession(false);
    }

    bool DocumentTab::closeSession(bool OnlyClean)
    {
        if (!owner_ || !owner_->controller_ || running_ || session_.isEmpty() || state_ == State::Closed) return false;
        onlyClean_ = OnlyClean;
        running_ = discard_ = true;
        document_.clear();
        surface_->Prepare(owner_->viewer_);
        owner_->schedule();
        return true;
    }

    void DocumentTab::checkpoint()
    {
        if (!active() || !parkable_ || operation_ || (owner_ && owner_->Parking())) return;
        if (Busy()) { checkpoint_.start(350); return; }
        Send({{"action", "checkpoint"}});
    }

    bool DocumentTab::park(bool Evict)
    {
        if (!active() || Busy() || (Evict && dirty_)) return false;
        if (!parkable_) {
            // 보관할 수 없는 깨끗한 문서는 닫는 쪽이 마지막으로 미저장 여부를 확인한다.
            if (dirty_ || !session_.isEmpty()) return false;
            auto Closed = surface_->SendDocument({{"action", "close"}, {"documentId", document_}});
            if (!Closed.HasValue()) return false;
            operation_ = Closed.Value();
            closing_ = true;
            evicting_ = Evict;
            return true;
        }
        QJsonObject Request{{"action", "park"}, {"sessionId", session_}, {"documentId", document_},
            {"generation", record_["generation"]}, {"ifClean", Evict}};
        auto Result = surface_->SendDocument(Request);
        if (!Result.HasValue()) { error_ = QString::fromStdString(Result.Failure().code_); notify(); return false; }
        operation_ = Result.Value();
        evicting_ = Evict;
        if (Evict) elapsed_.start();
        notify();
        return true;
    }

    void DocumentTab::applySession(const QJsonObject& Record)
    {
        const auto Id = Record["sessionId"].toString();
        if (!Id.isEmpty()) session_ = Id;
        // 이전 뷰어는 보관 응답에 dirty를 보내지 않았다.
        if (!Record["dirty"].isBool()) return;
        known_ = true;
        dirty_ = Record["dirty"].toBool() || Record["archivePending"].toBool();
    }

    void DocumentTab::settle(const plugins::PluginViewerDetails& Details)
    {
        // 닫기·보관 명령 처리 중에는 syncBook이 멈춘다. 빈 문서 응답이 오기 전에 마지막 통지를 받는다.
        if (!bookConfig_.isEmpty()) {
            const auto Records = Details.documentState_["documents"].toArray();
            if (Records.size() == 1) {
                const auto State = Records.first()["view"].toObject()[book::Book].toObject();
                if (book::Matches(bookConfig_,State) && State[book::Version].toInt() == book::ProtocolVersion &&
                    State[book::Seq].toInt() > bookState_.value(book::Seq).toInt()) {
                    bookState_ = State;
                    emit bookChanged(State);
                }
            }
        }
        if (Details.idle_) { failure("host-exited"); return; }
        if (!Details.HasDocumentState(operation_)) return;
        if (closing_ && !Details.commandError_ && Details.documentState_["documents"].toArray().isEmpty()) {
            release(retiring_ ? State::Closed : State::Parked);
            return;
        }
        if (closing_ && !Details.commandError_ && Details.documentReply_["accepted"].toBool()) return;
        auto Reply = Details.documentReply_;
        if (Details.commandSequence_ != operation_ || (Details.commandError_ && Details.commandError_->code_ == "document-session-timeout"))
            Reply = Details.documentState_["sessionResult"].toObject();
        if (Reply["pending"].toBool()) return;
        if (discard_) {
            if (Reply["discarded"].toBool() && Reply["sessionId"] == session_) {
                dirty_ = false;
                session_.clear();
                release(State::Closed);
                return;
            }
            const auto Code = Reply["error"].toString(Details.commandError_ ? QString::fromStdString(Details.commandError_->code_) : "document-session-incomplete");
            // document-session-missing 은 뷰어가 답을 잃은 것이라 여기에 들지 않는다.
            const bool Missing = Code == "document-session-not-found";
            // 보관 기간이 지났거나 정리한 세션이다. 고친 것이 없었으면 잃을 것도 없으므로 닫힌 것이다.
            if (Missing && !dirty_ && Known()) release(State::Closed);
            else if (onlyClean_) {
                // 화면의 고침 표시보다 새 사본이 있거나 확인에 실패했다. 다시 표시해 복원한다.
                refused_ = true;
                dirty_ = true;
                error_ = Code;
                release(State::Parked);
            } else {
                failure(Code);
                // 없는 세션을 다시 버리려고 하지 않게 한다. 다음에 닫을 때는 되살릴 수 없다고 묻는다.
                if (Missing) session_.clear();
            }
            return;
        }
        if (Reply["parked"].toBool() && Reply["sessionId"] == session_) {
            applySession(Reply);
            // 보관을 청한 뒤에 들어온 편집까지 담긴 번호다. 알리지 않았으면 전에 본 번호도 믿지 않는다.
            record_.insert("revision", Reply["revision"]);
            release(State::Parked);
            return;
        }
        error_ = Details.commandError_ ? QString::fromStdString(Details.commandError_->code_)
            : Reply["error"].toString("document-session-incomplete");
        // 상태를 읽은 직후 복구 사본 쓰기가 시작됐으면 다음 갱신에서 다시 시도한다.
        blocked_ = error_ != "document-session-checkpoint" && error_ != "document-session-busy"
            && error_ != "document-recovery-locked";
        if (retiring_) refused_ = true;
        retiring_ = evicting_ = closing_ = false;
        operation_ = 0;
        notify();
    }

    void DocumentTab::refresh()
    {
        if (!running_) return;
        const auto Info = Details();
        if (operation_) {
            settle(Info);
            if (!running_ || operation_) return;
        }
        if (Info.idle_) {
            failure(Info.viewer_.error_ ? QString::fromStdString(Info.viewer_.error_->code_) : "host-exited");
            return;
        }
        if (!Info.documentChannel_) return;
        if (!bookConfig_.isEmpty()) {
            const auto Request = Info.documentState_["hostRequest"].toObject();
            if (Request != property("hc.book.hostRequest").toJsonObject()) {
                setProperty("hc.book.hostRequest",Request);
                notify();
            }
        }
        if (!Info.documentState_["recoveryRoot"].toString().isEmpty()) recoveryRoot_ = Info.documentState_["recoveryRoot"].toString();
        if (discard_) {
            if (!surface_->IsReady()) return;
            auto Sent = surface_->SendDocument({{"action", onlyClean_ ? "closeCleanSession" : "discardSession"}, {"sessionId", session_}});
            if (Sent.HasValue()) operation_ = Sent.Value();
            else failure(QString::fromStdString(Sent.Failure().code_));
            return;
        }
        const auto Records = Info.documentState_["documents"].toArray();
        if (Records.isEmpty()) return;
        auto Record = Records.first().toObject();
        if (Record["sessionId"].isString() && !Record["sessionId"].toString().isEmpty()
            && session_ != Record["sessionId"].toString()) {
            session_ = Record["sessionId"].toString();
            notify();
        }
        if (Record["loading"].toBool() || Record["lifecycle"] != "ready" || !surface_->IsReady()) return;
        const bool First = state_ == State::Opening;
        const auto Previous = state_;
        const auto Old = record_;
        const auto LastError = error_;
        if (lastCommand_ && Info.HasDocumentState(lastCommand_)) {
            if (Info.commandSequence_ == lastCommand_ && Info.commandError_)
                error_ = QString::fromStdString(Info.commandError_->code_);
            lastCommand_ = 0;
        }
        record_ = Record;
        document_ = Record["documentId"].toString();
        applySession(Record);
        parkable_ = Info.viewerSessions_ && !session_.isEmpty() && Record["parkable"].toBool();
        const auto Code = Record["error"].toString();
        if (First || Old["inputSha256"] != Record["inputSha256"] || Old["savedRevision"] != Record["savedRevision"]) {
            external_ = false;
            if (!First) checkedStamp_ = checkedSize_ = -1;
            error_.clear();
        }
        if (!Code.isEmpty()) error_ = Code;
        if (Record["saveState"] == "conflict" || Record["originalComparison"] == "changed" || Code.startsWith("document-external-") || external_)
            state_ = State::ExternalChange;
        else if (Record["saveState"] == "failed" || error_ == "document-read-only") state_ = State::SaveFailed;
        else if (readonly_ || (!Record["canSave"].toBool() && !Record["saving"].toBool())) state_ = State::ReadOnly;
        else state_ = State::Open;

        // 다른 이름으로 저장한 사본에만 새 위치를 적용한다. 복구 임시 파일은 위치로 쓰지 않는다.
        const auto Path = Record["path"].toString();
        if (!First && !Path.isEmpty() && Path != Old["path"].toString() && Record["sourceToken"].toString().isEmpty()
            && Record["canSave"].toBool() && Record["recoveryNotice"].toString().isEmpty()) {
            at_ = {QDir::fromNativeSeparators(Path).startsWith("//") ? LocatorKind::Smb : LocatorKind::Local,
                QDir::toNativeSeparators(Path).toStdString()};
            resolve_ = {};
            readonly_ = false;
            name_ = QFileInfo(Path).fileName();
        }
        if (First || Old["revision"] != Record["revision"] || Old["savedRevision"] != Record["savedRevision"]) {
            if (!owner_ || !owner_->Parking()) blocked_ = false;
            if (parkable_) checkpoint_.start(350);
        }
        if (First && !Native(at_) && bookConfig_.isEmpty()) {
            notice_->action("retry")->hide();
            notice_->setText(tr("세션 보관 불가"), tr("압축 파일 안이나 원격 서버의 문서는 닫기 전에 저장해야 합니다."));
            notice_->show();
        }
        syncBook();
        if (First || Old != Record || LastError != error_ || Previous != state_) notify();
        const auto Gesture = Record["view"].toObject()["panelKey"].toObject();
        if (!Gesture.isEmpty() && Gesture != Old["view"].toObject()["panelKey"].toObject() && isVisible()) {
            const int Step = Gesture["step"].toInt();
            if (Step == 0) emit returnFocusRequested();
            else emit tabKeyRequested(Step);
        }
        checkOriginal();
    }

    void DocumentTab::checkOriginal()
    {
        if (checking_ || !Native(at_) || Busy() || !record_["originalComparison"].toString().isEmpty()
            || (checked_.isValid() && checked_.elapsed() < 1500)) return;
        const auto Expected = QByteArray::fromHex(record_["inputSha256"].toString().toLatin1());
        if (Expected.size() != 32 || !record_["canSave"].toBool()) return;
        const auto Path = PathOf(at_);
        struct Stamp { qint64 size_, time_; bool changed_; };
        auto* Watcher = new QFutureWatcher<Stamp>(this);
        checking_ = true;
        checked_.start();
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Expected, Path, Request = request_] {
            const auto Check = Watcher->result();
            Watcher->deleteLater();
            checking_ = false;
            if (!active() || Request != request_ || Busy() || Path != PathOf(at_)
                || record_["inputSha256"].toString().toLatin1() != Expected.toHex()) return;
            checkedSize_ = Check.size_;
            checkedStamp_ = Check.time_;
            external_ = Check.changed_;
        });
        // 파일 감시를 지원하지 않는 공유도 있다. 크기나 수정 시각이 바뀌면 읽었을 때의 해시와 비교한다.
        Watcher->setFuture(QtConcurrent::run([Path, Expected, Before = Stamp{checkedSize_, checkedStamp_, external_}] {
            QFileInfo File(Path);
            if (!File.isFile()) return Stamp{-1, -1, true};
            Stamp Next{File.size(), File.lastModified().toMSecsSinceEpoch(), false};
            if (Next.size_ == Before.size_ && Next.time_ == Before.time_) return Before;
            QFile Bytes(Path);
            hc::crypto::Sha256 Hash;
            Next.changed_ = !Bytes.open(QIODevice::ReadOnly) || !Hash.AddData(&Bytes) || Hash.Result() != Expected;
            return Next;
        }));
    }
}
