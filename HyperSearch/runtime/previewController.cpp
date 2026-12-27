#include "stdafx.h"
#include "previewController.hpp"

/// 모듈
#include "widgets/resultModel.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/inputGate.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/packageVerification.hpp"
#include "UniqueLibs/qtViewerChoices.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/viewerVerification.hpp"
#include "UniqueLibs/video/videoFormats.hpp"

/// 공용 라이브러리
#include "commonLibs/storage/materializedContent.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QApplication>
#include <QLayout>
#include <QtConcurrent>

namespace hc::search
{
    namespace
    {
        constexpr int QuietMs = 80;
        // 이 시간 안에 이동 키가 있었으면 선택은 사용자가 옮긴 것이다.
        constexpr int StepMs = 100;
        struct Resolved {
            std::shared_ptr<storage::IContentSource> source_;
            QDateTime created_;
            bool large_ = false;
        };

        Resolved resolveFile(const QString& Path, quint64 Limit)
        {
            using namespace storage;
            const QFileInfo File(Path);
            Resolved Result;
            Result.created_ = File.birthTime();
            if (!File.isFile()) return Result;
            if (quint64(File.size()) > Limit) { Result.large_ = true; return Result; }
            const auto Kind = Path.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local;
            auto Provider = MakeNativeReadProvider(Kind);
            auto Entry = Provider->Resolve({Kind,Path.toStdString()},{}).get();
            if (Entry.HasValue()) {
                if (Entry.Value().size_ > Limit) Result.large_ = true;
                else Result.source_ = std::make_shared<ProviderContentSource>(Provider,Entry.Value());
            }
            return Result;
        }

        // 다른 PC의 파일은 원본을 받지 않은 것을 함께 알린다.
        QString partName(const QtViewerSurface::DocumentInfo& Info)
        {
            if (Info.kind_ == "pdf" && Info.current_ && Info.total_)
                return QObject::tr("%1 / %2쪽 · 보이는 쪽만 받음").arg(Info.current_).arg(Info.total_);
            if (Info.kind_ == "image") return QObject::tr(" · 줄인 그림만 받음");
            if (Info.kind_ == "text") return QObject::tr(" · 보이는 줄만 받음");
            return {};
        }

        QString formatName(const index::SearchRow& Row, const QtViewerSurface::DocumentInfo& Info)
        {
            const auto Ext = QFileInfo(Row.path_).suffix().toLower();
            if (Info.kind_ == "pdf" && Info.current_ && Info.total_)
                return QObject::tr("%1 / %2 쪽 · PDF").arg(Info.current_).arg(Info.total_);
            if (Info.kind_ == "image") {
                QStringList Parts;
                if (!Info.imageSize_.isEmpty())
                    Parts << QString("%1 × %2").arg(Info.imageSize_.width()).arg(Info.imageSize_.height());
                Parts << (Info.imageFormat_.isEmpty() ? Ext.toUpper() : Info.imageFormat_) << ResultSize(Row.size_);
                return Parts.join(" · ");
            }
            if (Info.kind_ == "text" && !Info.encoding_.isEmpty())
                return Ext.isEmpty() ? Info.encoding_ : Ext.toUpper() + " · " + Info.encoding_;
            if (Info.kind_ == Ext && Info.current_ > 0 && Info.current_ <= Info.total_) {
                if (Ext == "xlsx") return QObject::tr("시트 %1 / %2 · Excel").arg(Info.current_).arg(Info.total_);
                if (Ext == "docx") return QObject::tr("%1 / %2 쪽 · Word 문서").arg(Info.current_).arg(Info.total_);
                if (Ext == "pptx") return QObject::tr("%1 / %2 슬라이드 · PowerPoint").arg(Info.current_).arg(Info.total_);
            }
            if (Ext == "xlsx" || Ext == "xls") return "Excel";
            if (Ext == "docx" || Ext == "doc") return QObject::tr("Word 문서");
            if (Ext == "pptx" || Ext == "ppt") return "PowerPoint";
            return Ext.toUpper();
        }
    }

    PreviewController::PreviewController(QWidget* Window, QWidget* View, QString Config, ResolvePath Resolve, int Limit, OpenPeer Peer)
        : QObject(View), window_(Window), view_(View), config_(std::move(Config)), resolve_(std::move(Resolve)),
            peer_(std::move(Peer)), limit_(Limit)
    {
        delay_.setSingleShot(true);
        delay_.setTimerType(Qt::PreciseTimer);
        connect(&delay_,&QTimer::timeout,this,&PreviewController::open);
        focus_.setInterval(30);
        // 클릭으로 문서가 고정되어도 검색 창의 단축키는 계속 받는다.
        connect(&focus_,&QTimer::timeout,this,&PreviewController::restoreFocus);
        ui::InputGate::Busy(QuietMs);
    }

    PreviewController::~PreviewController()
    {
        Stop();
        delete surface_.data();
        delete host_.data();
    }

    void PreviewController::init()
    {
        if (host_) return;
        if (!settings_) settings_ = std::make_unique<settings::Repository>(config_);
        host_ = new QtViewerHost(window_,[] {
            const auto Base = QDir::tempPath()+"/hc-viewer-content";
            QDir().mkpath(Base);
            return storage::MakeNativeMaterializer(Base.toStdString());
        },[this] { return viewer::ViewerChoices(*settings_); },[this] { return viewer::ViewerSelection(*settings_); });
        // HyperCommander 없이 실행하면 뷰어 패키지의 검증 결과를 이 프로세스가 보관한다.
        if (!qEnvironmentVariableIsSet(packages::VerificationEndpoint) && !qEnvironmentVariableIsSet(packages::VerifyEachOpen)
            && QCoreApplication::applicationName() == "HyperSearch" && !QStandardPaths::isTestModeEnabled()) {
            packages::ConfigureViewerVerification(QCoreApplication::instance(),*settings_,
                settings_->CommittedObject()["options"].toObject()["verifyPackagesOnOpen"].toBool());
        }
        // 미리 보기를 숨겨도 창이 보이는 동안 뷰어 프로세스를 유지해 다시 켤 때 바로 연다.
        host_->HoldPreview(window_);
        window_->installEventFilter(this);
        surface_ = host_->CreateSurface(view_);
        surface_->setMinimumSize(0,0);
        Configure(limit_,textFont_);
        surface_->SetBare();
        view_->layout()->addWidget(surface_);
        connect(surface_,&QtViewerSurface::Ready,this,[this] {
            if (opening_ != generation_ || !surface_->isVisible()) return;
            if (phrase_.isEmpty()) {
                format_ = Describe(row_,surface_->CurrentDocument(),!uri_.isEmpty());
                emit opened(format_,surface_->SelectedPluginName());
            }
            else {
                const bool Supported = surface_->FindPhrase(phrase_);
                emit opened(Supported ? tr("‘%1’ 일치 위치 — 뷰어의 찾기로 표시").arg(phrase_) : QString{},tr("내용 미리 보기"));
            }
        });
        connect(surface_,&QtViewerSurface::DocumentInfoChanged,this,[this] {
            if (!Ready() || !phrase_.isEmpty()) return;
            const auto Format = Describe(row_,surface_->CurrentDocument(),!uri_.isEmpty());
            if (Format == format_) return;
            format_ = Format;
            emit formatChanged(Format);
        });
        connect(surface_,&QtViewerSurface::Failed,this,[this] {
            QTimer::singleShot(0,this,[this,G = opening_] {
                if (G == generation_) unavailable(tr("미리 볼 수 없습니다"));
            });
        });
        connect(surface_,&QtViewerSurface::CloseRequested,this,[this] {
            Stop();
            emit message(tr("미리 보기를 닫았습니다"));
            if (closing_) QTimer::singleShot(0,window_,&QWidget::close);
        });
        connect(surface_,&QtViewerSurface::FollowSelectionRequested,this,&PreviewController::followRequested);
        connect(surface_,&QtViewerSurface::ReturnFocusRequested,this,&PreviewController::restoreFocus);
    }

    QString PreviewController::Describe(const index::SearchRow& Row, const QtViewerSurface::DocumentInfo& Info, bool Peer)
    {
        const auto Name = formatName(Row,Info), Part = Peer ? partName(Info) : QString{};
        return Part.startsWith(' ') ? Name + Part : Part.isEmpty() ? Name : Part;
    }

    bool PreviewController::Pinned() const { return surface_ && surface_->IsPinned(); }
    bool PreviewController::Ready() const { return opening_ == generation_ && surface_ && surface_->isVisible() && surface_->IsReady(); }
    bool PreviewController::Idle() const
    {
        // 창이 보이는 동안에는 문서를 닫아도 뷰어 프로세스를 유지한다.
        return !delay_.isActive() && (!surface_ || surface_->Snapshot().status_ == viewer::ViewerStatus::Closed);
    }

    void PreviewController::Resume()
    {
        if (Pinned()) surface_->ResumeFollowing();
        else emit followRequested();
    }

    bool PreviewController::eventFilter(QObject* Object,QEvent* Event)
    {
        if (Object == window_ && Event->type() == QEvent::Close) {
            // 뒤의 호스트 필터가 편집 중인 문서에 닫기 승인을 요청한다.
            // 수동 입력이 없는 미리 보기는 재사용 캐시까지 바로 비운다.
            closing_ = Pinned();
            if (!closing_) { Stop(); if (host_) host_->CloseAll(); }
        }
        return QObject::eventFilter(Object,Event);
    }

    void PreviewController::restoreFocus()
    {
        if (!surface_ || !surface_->isVisible()) return;
        // 네이티브 자식의 스레드가 분리되어 있어 GetFocus만으로는 실제 소유자를 알 수 없다.
        const HWND Root = reinterpret_cast<HWND>(view_->window()->winId());
        const HWND Front = GetForegroundWindow();
        if (!Front || GetAncestor(Front,GA_ROOT) != Root) return;
        GUITHREADINFO Info{sizeof(Info)};
        if (!GetGUIThreadInfo(0,&Info) || !Info.hwndFocus || Info.hwndFocus == Root) return;
        const auto* Anchor = surface_->findChild<QWidget*>("hc.wlx.native-parent");
        if (!Anchor) return;
        const auto Native = reinterpret_cast<HWND>(Anchor->internalWinId());
        if (Native && (Info.hwndFocus == Native || IsChild(Native,Info.hwndFocus))) SetFocus(Root);
    }

    void PreviewController::Stop()
    {
        ++generation_;
        stop_.request_stop();
        delay_.stop();
        focus_.stop();
        row_ = {};
        if (Pinned() && !surface_->RequestClose()) return;
        // 문서만 닫는다. 프로세스는 창을 닫을 때 끝낸다.
        if (surface_) { surface_->Close(); surface_->hide(); }
    }

    void PreviewController::unavailable(const QString& Text)
    {
        focus_.stop();
        if (surface_) { surface_->Close(); surface_->hide(); }
        emit message(Text);
    }

    void PreviewController::Configure(int Limit,const QFont& Font)
    {
        const auto Previous = limit_;
        limit_ = Limit;
        textFont_ = Font;
        if (surface_) {
            if (auto* Text = surface_->findChild<QWidget*>("hc.viewer.text")) Text->setFont(Font);
        }
        if (Previous!=Limit && !row_.path_.isEmpty() && view_->isVisible() && !Pinned()) Select(row_,phrase_,uri_);
    }

    void PreviewController::Select(index::SearchRow Row, QString Phrase, QString Uri)
    {
        ++generation_;
        stop_.request_stop();
        stop_ = {};
        uri_ = std::move(Uri);
        delay_.stop();
        closing_ = false;
        row_ = std::move(Row);
        if (Phrase.startsWith("startwith:",Qt::CaseInsensitive) || Phrase.startsWith("endwith:",Qt::CaseInsensitive))
            Phrase = Phrase.mid(Phrase.indexOf(':')+1).trimmed();
        phrase_ = std::move(Phrase);
        if (row_.path_.isEmpty()) { unavailable(tr("고른 항목이 없습니다")); return; }
        if (config_.isEmpty()) { unavailable(tr("미리 볼 수 없습니다")); return; }
        // 화살표 한 번은 바로 연다. 검색어를 입력하는 동안 바뀌는 결과는 묶어서 마지막 것만 연다.
        const auto Since = ui::InputGate::SinceInput();
        delay_.start(Since >= 0 && Since < StepMs && !ui::InputGate::Settling(QuietMs) ? 1 : 35);
    }

    void PreviewController::open()
    {
        if (ui::InputGate::Settling(QuietMs)) {
            const auto Elapsed = ui::InputGate::SinceInput();
            delay_.start(Elapsed < 0 ? 10 : std::max(10,QuietMs-int(std::min<qint64>(Elapsed,QuietMs))));
            return;
        }
        if (!view_->isVisible() || Pinned()) return;
        const bool Peer = !uri_.isEmpty();
        const auto Path = Peer ? uri_ : QDir::fromNativeSeparators(resolve_ ? resolve_(row_.path_) : row_.path_);
        const auto Limit = quint64(std::max(0,limit_))*1024*1024;
        const bool Folder = row_.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
        // 다른 PC의 파일은 보이는 부분만 받으므로 크기로 막지 않는다. 원본이 필요한 형식은 뷰어가 먼저 묻는다.
        if (!settings_) settings_ = std::make_unique<settings::Repository>(config_);
        const auto Extensions = video::VideoExtensions(settings_->Read(settings::Section::General).toObject()["videoPlayer"].toObject());
        const auto Suffix = QFileInfo(Path).suffix().toLower();
        const bool Candidate = Extensions.contains(Suffix);
        const bool Large = !Peer && !Candidate && row_.size_ > Limit;
        auto* Watch = new QFutureWatcher<Resolved>(this);
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Path,Folder,Large,G = generation_] {
            Watch->deleteLater();
            if (G != generation_ || !view_->isVisible() || Pinned()) return;
            const auto Result = Watch->result();
            emit created(Result.created_);
            if (Folder) { unavailable(tr("폴더 정보")); return; }
            if (Large || Result.large_) { unavailable(tr("%1 MB 초과 · 파일 정보만 표시").arg(limit_)); return; }
            if (!Result.source_) { unavailable(tr("미리 볼 수 없습니다")); return; }
            init();
            const auto Handlers = document::SharedHandlerCatalog(*settings_);
            const auto& Catalog = *Handlers;
            document::HandlerSelection Selection;
            Selection.names_ = {Result.source_->Describe().name_};
            const auto Resolution = document::DocumentHandlerResolver::Resolve(Catalog.registry_,
                document::DocumentIntent::View,Selection,Catalog.defaultView_);
            std::vector<QtViewerSurface::PluginViewerChoice> Choices;
            for (const auto& Id : Resolution.candidates_) {
                const auto& Target = Catalog.targets_.at(Id);
                if (Target.descriptor_.kind_ != document::HandlerKind::Plugin) continue;
                Choices.push_back({QString::fromStdString(Id),QString::fromStdString(Target.descriptor_.name_),Target.plugin_,{}});
            }
            if (Choices.empty()) { unavailable(tr("미리 볼 수 없습니다")); return; }
            format_.clear();
            opening_ = G;
            emit message({});
            surface_->show();
            focus_.start();
            emit openedPath(row_.path_);
            surface_->OpenPreview(Result.source_,std::move(Choices),QtViewerSurface::PreviewMode::Compact);
        });
        Watch->setFuture(QtConcurrent::run([Path,Folder,Large,Limit,Peer,Extensions,Candidate,Suffix,Read = peer_,Stop = stop_.get_token()] {
            if (Peer) return Resolved{Folder || !Read ? nullptr : Read(Path,Stop)};
            if (Folder || Large || Path.isEmpty()) return Resolved{{},QFileInfo(Path).birthTime()};
            if (Candidate) {
                QByteArray Header;
                if (Suffix == "ts" || Suffix == "vob") {
                    QFile File(Path);
                    if (File.open(QIODevice::ReadOnly)) Header = File.read(512);
                }
                if (video::IsVideoDocument(Suffix, Header, Extensions))
                    return resolveFile(Path, (std::numeric_limits<quint64>::max)());
            }
            return resolveFile(Path,Limit);
        }));
    }
}
