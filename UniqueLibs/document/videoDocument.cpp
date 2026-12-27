#include "stdafx.h"
#include "videoDocument.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/ui/childProcess.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "UniqueLibs/video/service/videoClient.hpp"
#include "UniqueLibs/video/ui/videoPlayerWidget.hpp"
#include "UniqueLibs/video/ui/videoControls.hpp"
#include "UniqueLibs/video/ui/subtitleDialog.hpp"
#include "UniqueLibs/video/ui/videoChapters.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCollator>
#include <QDesktopServices>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QMenu>
#include <QProcess>
#include <QSvgRenderer>
#include <QPainter>
#include <QTimer>
#include <QToolButton>
#include <QStylePainter>
#include <QStyleOptionToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <shellapi.h>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::document
{
    using namespace hc::video;
    namespace
    {
        // 도구 줄의 16px 그림과 글자 사이를 8px 띄운다. 단추 상태는 제품 스타일로 그린다.
        class VideoTextButton final : public QToolButton
        {
        public:
            VideoTextButton(QWidget* Parent, bool Trailing) : QToolButton(Parent)
            {
                setAutoRaise(true);
                setIconSize({16, 16});
                setFixedHeight(32);
                setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                setContentsMargins(Trailing ? 22 : 13, 0, Trailing ? 24 : 22, 0);
            }
            QSize sizeHint() const override
            {
                return {fontMetrics().horizontalAdvance(text()) + 24 + contentsMargins().left() + contentsMargins().right(), 32};
            }
        protected:
            void paintEvent(QPaintEvent*) override
            {
                QStyleOptionToolButton Option;
                initStyleOption(&Option);
                Option.text.clear();
                Option.icon = {};
                QStylePainter Draw(this);
                Draw.drawComplexControl(QStyle::CC_ToolButton, Option);
                const auto Body = contentsRect();
                icon().paint(&Draw, QRect(Body.left(), (height() - 16) / 2, 16, 16),
                    Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
                Draw.setPen(palette().color(QPalette::ButtonText));
                Draw.drawText(Body.adjusted(24, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
            }
        };

        QIcon VideoToolIcon(QWidget* Owner, const QString& Id)
        {
            static const QHash<QString, QByteArray> Shapes{
                {"fit", R"(<rect x="1.5" y="3.5" width="13" height="9" rx="1"/><path d="M4 8V6h2M12 8v2h-2"/>)"},
                {"original", R"(<text x="8" y="12" text-anchor="middle" font-size="11" font-weight="bold" stroke="none" fill="currentColor" font-family="Segoe UI">1:1</text>)"},
                {"rotate", R"(<path d="M10.5 4.5h3v-3M13.2 4.5A5.5 5.5 0 1 0 13.5 9"/>)"},
                {"save", R"(<path d="M1.5 5.5h3l1-2h5l1 2h3v7h-13z"/><circle cx="8" cy="8.8" r="2.2"/>)"},
                {"loop", R"(<path d="M2.5 6V4.5a1 1 0 0 1 1-1h9M10.5 1.5l2 2-2 2M13.5 10v1.5a1 1 0 0 1-1 1h-9M5.5 14.5l-2-2 2-2"/>)"},
                {"info", R"(<circle cx="8" cy="8" r="5.5"/><path d="M8 7.3v3.7M8 4.8V6"/>)"}
            };
            const auto Color = fm::style::themeColorsFor(Owner)[fm::style::Token::Fg].name().toLatin1();
            auto Svg = QByteArray(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" fill="none" stroke="currentColor">)") + Shapes.value(Id) + "</svg>";
            QSvgRenderer Renderer(Svg.replace("currentColor", Color));
            QIcon Icon;
            for (int Size : {16, 24, 32}) {
                QPixmap Image(Size, Size);
                Image.fill(Qt::transparent);
                QPainter Painter(&Image);
                Renderer.render(&Painter);
                Painter.end();
                Icon.addPixmap(Image);
            }
            return Icon;
        }

        EndAction EndMode(const QJsonObject& Settings)
        {
            const auto Mode = Settings["atEnd"].toString();
            return Mode == "next" ? EndAction::Next : Mode == "repeat" ? EndAction::Repeat : EndAction::Stop;
        }

        QStringList VideoFiles(const QString& Path, QStringList Order, const QStringList& Extensions)
        {
            const QFileInfo Current(Path);
            const auto Folder = Current.absoluteDir();
            if (!Order.contains(Current.fileName(), Qt::CaseInsensitive)) {
                Order = Folder.entryList(QDir::Files | QDir::NoSymLinks, QDir::NoSort);
                QCollator Sort(QLocale::system());
                Sort.setNumericMode(true);
                Sort.setCaseSensitivity(Qt::CaseInsensitive);
                std::stable_sort(Order.begin(), Order.end(), [&Sort](const QString& A, const QString& B) {
                    return Sort.compare(A, B) < 0;
                });
            }
            QStringList Result;
            for (const auto& Name : Order) {
                if (Name.contains('/') || Name.contains('\\') || Name.contains(':') || Name.contains(QChar::Null)) continue;
                const auto Suffix = QFileInfo(Name).suffix().toLower();
                if (!Extensions.contains(Suffix)) continue;
                const auto FilePath = Folder.filePath(Name);
                QByteArray Prefix;
                if (Suffix == "ts" || Suffix == "vob") {
                    QFile File(FilePath);
                    if (!File.open(QIODevice::ReadOnly)) continue;
                    Prefix = File.read(512);
                }
                if (IsVideoDocument(Suffix, Prefix, Extensions)) Result.append(Name.compare(Current.fileName(), Qt::CaseInsensitive) == 0 ? Path : FilePath);
            }
            return Result;
        }
    }

    VideoDocument::VideoDocument(const QString& Path, const QJsonObject& Options, QWidget* Parent)
        : QWidget(Parent), path_(Path), title_(Options["name"].toString()), settingsPath_(Options["config"].toString()),
          preview_(Options["preview"].toBool()), temporary_(Options["temporary"].toBool())
    {
        setObjectName("videoDocument");
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0, 0, 0, 0);
        Layout->setSpacing(0);
        // PIP의 복귀 대상은 탭이다. 다른 영상 탭이 살아 있어도 이 탭을 닫으면 소유권을 돌려준다.
        commander_ = {QCoreApplication::applicationDirPath(), QFileInfo(settingsPath_).absolutePath(),
            settings::OpenSender::FirstWindow, ui::StartChildProcess};
        client_ = std::make_unique<VideoClient>(commander_.config_);
        client_->SetRole(Options["child"].toBool() ? ClientRole::Child : ClientRole::Standalone);
        if (!preview_) {
            outlineToggle_ = new QAction(tr("챕터"), this);
            outlineToggle_->setCheckable(true);
            outline_ = new QWidget(this);
            auto* Outline = new QVBoxLayout(outline_);
            Outline->setContentsMargins(0, 0, 0, 0);
            Outline->setSpacing(0);
            buildChrome();
        }
        Configure(Options["settings"].toObject(), Options["shortcuts"].toObject());
        connect(client_.get(), &VideoClient::StepRequested, this, [this](IVideoSession* Session, int Direction) {
            if (Session == session_ && !away_) step(Direction, false);
        });
        connect(client_.get(), &VideoClient::PipReturnRequested, this, [this](const OpenRequest& Request) {
            if (away_ && pipPath_ == Request.path_) takePip(false);
        });
        connect(client_.get(), &VideoClient::PipStepRequested, this, [this](int Direction, const OpenRequest& Request) {
            if (away_ && pipPath_ == Request.path_) step(Direction, true);
        });
        // Process a file operation before any queued ownership changes can
        // restore the old path. The original proxy will receive FileReleased.
        connect(client_.get(), &VideoClient::PipChanged, this, [this](const QString&, bool Released) {
            if (!Released) return;
            pendingTake_.reset();
            pipId_.clear();
            if (!away_) return;
            if (!pipPath_.isEmpty() && path_ != pipPath_) {
                path_ = pipPath_;
                title_ = QFileInfo(path_).fileName();
                player_->SetMedia(title_, QDir::fromNativeSeparators(path_).startsWith("//"));
                emit Navigated(path_);
            }
            pipPath_.clear();
            pendingStep_ = 0;
            resumeNotice_ = false;
            transfer_.reset();
            pendingSubtitles_.clear();
            away_ = false;
            player_->SetAway(false);
        });
        connect(client_.get(), &VideoClient::PipChanged, this, [this](const QString& Id, bool Released) {
            if (Released || !away_ || Id != client_->PipId()) return;
            const auto Pending = std::exchange(pendingTake_, {});
            if (client_->OwnsPip() && pipId_.isEmpty() && client_->PipRequest()->path_ == pipPath_) {
                pipId_ = Id;
                if (Pending) takePip(*Pending);
                return;
            }
            if (client_->OwnsPip() && Id == pipId_) return;
            away_ = false;
            player_->SetAway(false);
            auto Request = request();
            Request.start_ = Start::Still;
            Request.startMs_ = session_->Snapshot().positionMs_;
            session_->Open(Request);
        }, Qt::QueuedConnection);

        const auto Handoff = Options["handoff"].toObject();
        if (Handoff.contains("takePip")) {
            receivePip(Handoff["pipKey"].toString(), Handoff["takePip"].toInteger(), false);
        } else {
            attach(client_->CreateSession());
            updateSettings(true);
            play(Handoff);
            scan(Handoff["order"].toVariant().toStringList());
        }
    }

    VideoDocument::~VideoDocument()
    {
        delete outline_;
        delete player_;
        delete session_;
    }

    void VideoDocument::attach(IVideoSession* Session)
    {
        pendingTake_.reset();
        delete player_;
        delete session_;
        session_ = Session;
        released_ = false;
        transfer_.reset();
        pendingSubtitles_.clear();
        using Player = VideoPlayerWidget;
        player_ = new Player(Session, preview_ ? Player::Mode::Panel : Player::Mode::Viewer, this);
        layout()->addWidget(player_);
        setFocusProxy(player_);
        const bool Network = QDir::fromNativeSeparators(path_).startsWith("//");
        player_->SetMedia(title_.isEmpty() ? QFileInfo(path_).fileName() : title_, Network);
        player_->SetSettings(settings_);
        player_->SetKeys(keys_);
        if (outline_) {
            delete outline_->findChild<VideoChapters*>();
            auto* List = new VideoChapters(Session, outline_);
            List->SetNetwork(Network);
            outline_->layout()->addWidget(List);
        }
        connect(Session, &IVideoSession::InfoChanged, this, [this] {
            if (!transfer_ && !pendingSubtitles_.isEmpty()) restoreSubtitles(false);
            refresh();
        });
        connect(Session, &IVideoSession::FileReleased, this, [this] { released_ = true; });
        connect(Session, &IVideoSession::SnapshotChanged, this, &VideoDocument::refresh);
        connect(Session, &IVideoSession::Ended, this, [this] {
            if (!away_ && session_->Snapshot().endAction_ == EndAction::Next) step(1, false);
        });
        connect(player_, &Player::PipRequested, this, [this] { client_->SendToPip(session_); });
        connect(player_, &Player::ReturnRequested, this, [this] { takePip(false); }, Qt::QueuedConnection);
        connect(player_, &Player::ClosePipRequested, this, [this] { takePip(true); }, Qt::QueuedConnection);
        connect(player_, &Player::FileStepRequested, this, [this](int Direction) { step(Direction, false); });
        player_->SetConversionAvailable(!temporary_ && QFileInfo(QDir(commander_.root_).filePath("HyperCommander.exe")).isFile());
        connect(player_, &Player::ConvertRequested, this, &VideoDocument::requestConversion);
        connect(player_, &Player::ViewerRequested, this, [this] {
            if (temporary_) return;
            session_->Pause();
            QProcess::startDetached(QCoreApplication::applicationDirPath() + "/HyperEditor.exe",
                {"--config-dir", QFileInfo(settingsPath_).absolutePath(), "--", path_});
        });
        connect(player_, &Player::OpenCancelled, this, &VideoDocument::Cancelled);
        connect(player_, &Player::ExternalOpenRequested, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(path_)); });
        connect(player_, &Player::FileInfoRequested, this, [this] {
            const auto Name = QDir::toNativeSeparators(path_).toStdWString();
            SHELLEXECUTEINFOW Info{sizeof(Info)};
            Info.fMask = SEE_MASK_INVOKEIDLIST;
            Info.lpVerb = L"properties";
            Info.lpFile = Name.c_str();
            Info.nShow = SW_SHOW;
            ShellExecuteExW(&Info);
        });
        connect(player_, &Player::SubtitleChanged, this, [this](const QJsonObject& Style) { save("subtitle", Style); });
        connect(player_, &Player::EndActionChanged, this, [this](EndAction Action) {
            save("atEnd", QStringList{"stop", "repeat", "next"}.at(int(Action)));
        });
        refresh();
    }

    void VideoDocument::requestConversion()
    {
        if (temporary_) return;
        using Sender = settings::OpenSender;
        settings::OpenRequest Request;
        Request.mediaFile_ = path_;
        // HC가 꺼져 있으면 시작과 응답까지 기다린다. 탭을 닫아도 UI 스레드는 기다리지 않는다.
        auto* Watcher = new QFutureWatcher<Sender::Result>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
            Watcher->deleteLater();
            const auto Result = Watcher->result();
            if (Result != Sender::Result::Accepted && Result != Sender::Result::AlreadyAccepted)
                player_->ShowOsd(tr("미디어 변환 창을 열지 못했습니다."), 3500);
        });
        Watcher->setFuture(QtConcurrent::run([To = commander_, Request] {
            return Sender::Deliver(To, Request);
        }));
    }

    void VideoDocument::takePip(bool Close)
    {
        if (!away_) return;
        // The player receives away before the host has announced the new key.
        // Keep only the last click, scoped to this placement.
        if (pipId_.isEmpty()) {
            pendingTake_ = Close;
            return;
        }
        if (!client_->OwnsPip() || client_->PipId() != pipId_) return;
        away_ = false;
        if (path_ != pipPath_) {
            path_ = pipPath_;
            title_.clear();
            emit Navigated(path_);
        }
        receivePip(pipId_, session_->Snapshot().positionMs_, Close);
        if (!Close) emit Returned();
        player_->show();
        player_->setFocus();
    }

    void VideoDocument::receivePip(const QString& Key, qint64 Position, bool Close)
    {
        // 새 창이 뜨는 동안 다른 영상으로 교체됐으면 요청한 파일만 직접 연다.
        auto Fallback = request();
        Fallback.startMs_ = Position;
        if (Close) Fallback.start_ = Start::Still;
        const bool NewViewer = !player_;
        if (Key.isEmpty()) {
            attach(client_->CreateSession());
            if (NewViewer) scan({});
            updateSettings(true);
            session_->Open(Fallback);
            return;
        }
        // 호스트가 원본 여부를 알리기 전에는 감시·최근 파일·같은 폴더 탐색을 보류한다.
        if (NewViewer) temporary_ = true;
        auto* Taken = client_->TakePip(preview_ ? Place::Panel : Place::Viewer, Key);
        attach(Taken);
        const auto Resolve = [this, NewViewer](const OpenRequest& Actual) {
            const bool ChangedPath = !Actual.path_.isEmpty() && Actual.path_ != path_;
            if (ChangedPath) path_ = Actual.path_;
            temporary_ = Actual.temporary_;
            title_ = Actual.displayName_;
            player_->SetMedia(title_.isEmpty() ? QFileInfo(path_).fileName() : title_, QDir::fromNativeSeparators(path_).startsWith("//"));
            player_->SetConversionAvailable(!temporary_ && QFileInfo(QDir(commander_.root_).filePath("HyperCommander.exe")).isFile());
            if (NewViewer || ChangedPath) {
                scan({});
                emit Navigated(path_);
            }
        };
        const auto Failed = connect(Taken, &IVideoSession::PipUnavailable, this, [this, Taken, Fallback, Resolve, NewViewer, Key] {
            // A release can win a race with returning to the original tab.
            if (!NewViewer && pipId_ != Key) return;
            Resolve(Fallback);
            updateSettings(true);
            Taken->Open(Fallback);
        }, Qt::SingleShotConnection);
        connect(Taken, &IVideoSession::PipTaken, this, [Taken, Close, Failed, Resolve](const OpenRequest& Actual) {
            disconnect(Failed);
            if (Close) Taken->Pause();
            Resolve(Actual);
        }, Qt::SingleShotConnection);
    }

    OpenRequest VideoDocument::request() const
    {
        OpenRequest Request;
        Request.path_ = path_;
        Request.itemKey_ = path_;
        Request.displayName_ = title_.isEmpty() ? QFileInfo(path_).fileName() : title_;
        Request.temporary_ = temporary_;
        Request.purpose_ = preview_ ? Purpose::QuickPreview : Purpose::Viewer;
        Request.start_ = preview_ || settings_["viewerStart"] == "still" ? Start::Still : Start::Play;
        Request.posterPercent_ = settings_["posterPercent"].toInt(10);
        Request.hardware_ = settings_["hardwareDecoding"] != "off";
        Request.resume_ = !temporary_ && settings_["resume"].toBool(true);
        Request.subtitleLanguages_ = settings_["subtitleLanguages"].toString("ko,en");
        Request.audioLanguage_ = settings_["audioLanguage"].toString();
        Request.autoSubtitle_ = settings_["autoSubtitle"].toBool(true);
        return Request;
    }

    void VideoDocument::play(const QJsonObject& Handoff)
    {
        auto Request = request();
        PlaybackSnapshot Snapshot;
        const bool Transfer = FromJson(Handoff["snapshot"].toObject(), Snapshot);
        if (Transfer) {
            Request.startMs_ = Snapshot.positionMs_;
            Request.start_ = Snapshot.state_ == video::State::Playing || Snapshot.state_ == video::State::Buffering
                ? Start::Play : Start::Still;
            session_->SetVolume(Snapshot.volume_);
            session_->SetMuted(Snapshot.muted_);
            session_->SetRate(Snapshot.rate_);
            transfer_ = Snapshot;
            for (const auto& Slot : {QStringLiteral("subtitle"), QStringLiteral("secondary")}) {
                const auto Track = Handoff.value(Slot).toObject();
                const auto Path = Track.value("path").toString();
                const int Kind = Track.value("source").toInt(-1);
                if ((Kind == int(Source::Manual) || Kind == int(Source::Sidecar)) && QDir::isAbsolutePath(Path))
                    pendingSubtitles_.append({QDir::cleanPath(Path), Source(Kind), Slot == "secondary"});
            }
        }
        resumeNotice_ = !Transfer && Request.start_ == Start::Play && Request.resume_;
        session_->Open(Request);
    }

    void VideoDocument::scan(const QStringList& Order)
    {
        if (temporary_ || preview_) {
            files_ = {path_};
            scanned_ = true;
            return;
        }
        auto* Scan = new QFutureWatcher<QStringList>(this);
        connect(Scan, &QFutureWatcherBase::finished, this, [this, Scan] {
            files_ = Scan->result();
            Scan->deleteLater();
            scanned_ = true;
            if (pendingStep_) step(std::exchange(pendingStep_, 0), away_);
            emit Changed();
        });
        Scan->setFuture(QtConcurrent::run(VideoFiles, path_, Order, VideoExtensions(settings_)));
    }

    void VideoDocument::step(int Direction, bool InPip)
    {
        if (!scanned_) { pendingStep_ = Direction; return; }
        const auto At = files_.indexOf(InPip ? pipPath_ : path_);
        if (At < 0 || At + Direction < 0 || At + Direction >= files_.size()) return;
        open(files_.at(At + Direction), InPip);
    }

    void VideoDocument::open(const QString& Path, bool InPip)
    {
        auto Request = request();
        Request.path_ = Request.itemKey_ = Path;
        Request.displayName_ = QFileInfo(Path).fileName();
        Request.start_ = Start::Play;
        pendingTake_.reset();
        if (InPip) {
            pipPath_ = Path;
            const auto Expected = std::exchange(pipId_, QString{}); // 같은 창에서 파일을 교체해도 인수 키가 새로 발급된다.
            client_->OpenInPip(Request, Expected);
        } else {
            path_ = Path;
            title_.clear();
            player_->SetMedia(Request.displayName_, Path.startsWith("//"));
            transfer_.reset();
            pendingSubtitles_.clear();
            resumeNotice_ = Request.resume_;
            session_->Open(Request);
            emit Navigated(Path);
        }
    }

    void VideoDocument::restoreSubtitles(bool Register)
    {
        // 외부 트랙 번호는 매번 달라진다. 목록에 일치하는 경로가 생길 때까지
        // 선택 명령을 보내지 않아야 파일이 사라진 경우에도 자동 선택이 유지된다.
        const auto Tracks = session_->Info().subtitles_;
        QStringList Added;
        for (int Index = pendingSubtitles_.size() - 1; Index >= 0; --Index) {
            const auto Pending = pendingSubtitles_.at(Index);
            const auto Found = std::find_if(Tracks.cbegin(), Tracks.cend(), [&](const SubtitleTrack& Track) {
                return Track.source_ == Pending.source_
                    && QDir::cleanPath(Track.path_).compare(Pending.path_, Qt::CaseInsensitive) == 0;
            });
            if (Found != Tracks.cend()) {
                pendingSubtitles_.removeAt(Index);
                if (Pending.secondary_) session_->SelectSecondarySubtitle(Found->id_);
                else session_->SelectSubtitle(Found->id_);
            } else if (Register && Pending.source_ == Source::Manual && !Added.contains(Pending.path_, Qt::CaseInsensitive)) {
                // 수동 추가 파일은 자동 검색 대상이 아니다. 등록만 하고 InfoChanged에서 고른다.
                Command Add{Action::AddSubtitleFile};
                Add.text_ = Pending.path_;
                Add.value_ = 1;
                Added.append(Pending.path_);
                session_->Submit(Add);
            }
        }
    }

    void VideoDocument::refresh()
    {
        const auto& S = session_->Snapshot();
        const auto& Info = session_->Info();
        if (S.place_ == Place::Pip && !away_) {
            away_ = true;
            pendingTake_.reset();
            pipId_.clear();
            pipPath_ = path_;
            player_->SetAway(true);
        }
        const bool Ready = S.state_ == video::State::Ready || S.state_ == video::State::Playing || S.state_ == video::State::Paused;
        if (Ready && !away_ && std::exchange(released_, false)) emit SourceReopened();
        if (Ready && !away_ && !Info.size_.isEmpty() && transfer_) {
            const auto Saved = *transfer_;
            transfer_.reset();
            session_->SelectAudio(Saved.audio_);
            const auto Pending = [&](bool Secondary) {
                return std::any_of(pendingSubtitles_.cbegin(), pendingSubtitles_.cend(),
                    [Secondary](const PendingSubtitle& Track) { return Track.secondary_ == Secondary; });
            };
            if (!Pending(false)) session_->SelectSubtitle(Saved.subtitle_);
            if (!Pending(true)) session_->SelectSecondarySubtitle(Saved.secondary_);
            restoreSubtitles(true);
            session_->SetAudioDelay(Saved.audioDelayMs_);
            session_->SetSubtitleDelay(Saved.subtitleDelayMs_);
        }
        if (Ready && resumeNotice_) {
            resumeNotice_ = false;
            if (S.positionMs_ >= 1000)
                player_->ShowOsd(tr("%1부터 이어 봅니다 · 처음부터 %2").arg(VideoTime(S.positionMs_),
                    keys_.value("hc.video.start").toString(QKeySequence::NativeText)), 3500);
        }
        if (hiddenTab_ && S.state_ == video::State::Playing) SetHiddenTab(true);
        if (toolbar_) {
            toolbar_->setEnabled(!away_);
            window_->setChecked(S.fit_ == Fit::Window);
            original_->setChecked(S.fit_ == Fit::Original);
            loop_->setChecked(S.loopA_ >= 0);
            playMenu_->setEnabled(!away_);
            tracksMenu_->setEnabled(!away_);
        }
        if (outline_) {
            if (hasChapters_ != !Info.chapters_.isEmpty()) {
                hasChapters_ = !Info.chapters_.isEmpty();
                outlineToggle_->setChecked(hasChapters_);
            }
            outline_->setEnabled(!away_);
        }
        emit Changed();
    }

    void VideoDocument::Configure(const QJsonObject& Settings, const QJsonObject& Keys)
    {
        previous_ = settings_;
        settings_ = Settings;
        keys_ = hc::ui::VideoPlayerKeys(Keys);
        QJsonObject Portable;
        for (auto It = keys_.cbegin(); It != keys_.cend(); ++It) Portable[It.key()] = It.value().toString(QKeySequence::PortableText);
        auto Pip = Settings;
        Pip["keys"] = Portable;
        client_->SetPipSettings(Pip);
        if (!player_) return;
        player_->SetKeys(keys_);
        player_->SetSettings(settings_);
        updateSettings(false);
        refresh();
    }

    void VideoDocument::updateSettings(bool Initial)
    {
        const auto Changed = [this, Initial](const char* Id) { return Initial || previous_[Id] != settings_[Id]; };
        if (Changed("atEnd")) session_->SetEndAction(EndMode(settings_));
        if (Changed("volume")) session_->SetVolume(settings_["volume"].toInt(70));
        if (Changed("muted")) session_->SetMuted(settings_["muted"].toBool());
        if (Changed("audioDevice") && !settings_.contains("audioDevice")) session_->SetAudioDevice({});
        if (Changed("subtitle")) session_->SetSubtitleStyle(VideoSubtitleStyle(settings_["subtitle"].toObject()));
    }

    void VideoDocument::save(const QString& Key, const QJsonValue& Value)
    {
        settings::Repository Profile(QFileInfo(settingsPath_).absolutePath());
        // 다른 창에서 먼저 저장한 자막 색·글꼴 등을 현재 창의 옛 값으로 덮지 않는다.
        QJsonValue Next = Value;
        const auto Store = [&] {
            auto General = Profile.Read(settings::Section::General).toObject();
            if (Key == "subtitle") {
                const auto Latest = General.value("videoPlayer").toObject().value(Key).toObject();
                Next = SubtitleDialog::Merged(Latest, Value.toObject());
            }
            settings::UnifiedConfig::Set(General, {"videoPlayer", Key}, Next);
            return Profile.Put(settings::Section::General, General);
        };
        if (!Store() && !(Profile.Error() == "changed-on-disk" && Profile.Reload() && Store())) {
            emit SettingsError(Profile.Error());
            return;
        }
        if (Key == "subtitle") {
            settings_[Key] = Next;
            player_->SetSettings(settings_);
            session_->SetSubtitleStyle(VideoSubtitleStyle(Next.toObject()));
        }
    }

    void VideoDocument::buildChrome()
    {
        toolbar_ = new QToolBar(this);
        toolbar_->setObjectName("viewToolbar");
        BindVideoFont(toolbar_, 15);
        toolbar_->setIconSize({16, 16});
        toolbar_->setAutoFillBackground(true);
        toolbar_->setBackgroundRole(QPalette::Window);
        toolbar_->setFixedHeight(40);
        // QToolBarLayout은 수평 항목을 x=0부터 놓으므로 앞 여백과 단추 간격을 합쳐 8px로 둔다.
        auto* Leading = new QWidget(toolbar_);
        Leading->setFixedWidth(4);
        toolbar_->addWidget(Leading);
        toolbar_->setProperty("fmToolBarItemSpacing", 4);
        toolbar_->layout()->setSpacing(4);
        layout()->addWidget(toolbar_);
        const auto Tool = [this](const QString& Icon, const QString& Tip, auto Run, QString Text = {}) {
            auto* Action = new QAction(VideoToolIcon(toolbar_, Icon), Text.isEmpty() ? Tip : Text, toolbar_);
            Action->setToolTip(Tip);
            connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Action,
                [this, Action, Icon] { Action->setIcon(VideoToolIcon(toolbar_, Icon)); });
            if (Text.isEmpty()) toolbar_->addAction(Action);
            else {
                auto* Button = new VideoTextButton(toolbar_, Icon == "info");
                Button->setDefaultAction(Action);
                toolbar_->addWidget(Button);
            }
            connect(Action, &QAction::triggered, this, Run);
            return Action;
        };
        window_ = Tool("fit", tr("창에 맞춤"), [this] { session_->SetFit(Fit::Window); });
        original_ = Tool("original", tr("원래 크기"), [this] { session_->SetFit(Fit::Original); });
        window_->setCheckable(true);
        original_->setCheckable(true);
        Tool("rotate", tr("시계 방향 90°"), [this] { session_->SetRotation((session_->Snapshot().rotation_ + 90) % 360); });
        toolbar_->addSeparator();
        auto* Save = Tool("save", tr("현재 장면 저장"), [this] { Execute("hc.video.save"); }, tr("장면 저장"));
        loop_ = Tool("loop", tr("A–B 구간 반복"), [this] { Execute("hc.video.loop"); }, tr("구간 반복"));
        loop_->setCheckable(true);
        auto* Gap = new QWidget(toolbar_);
        Gap->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolbar_->addWidget(Gap);
        auto* Info = Tool("info", tr("재생 정보"), [this] { Execute("hc.video.info"); }, tr("재생 정보"));

        Save->setObjectName("hc.video.save");
        loop_->setObjectName("hc.video.loop");
        Info->setObjectName("hc.video.info");
        using Menu = VideoPlayerWidget::Menu;
        playMenu_ = new QMenu(tr("재생(&P)"), this);
        tracksMenu_ = new QMenu(tr("자막 · 오디오(&S)"), this);
        playMenu_->addAction(playMenu_->title());
        tracksMenu_->addAction(tracksMenu_->title());
        const auto Populate = [this](QMenu* Root, bool Playback) {
            // 메뉴를 열 때의 트랙과 체크 상태를 쓴다. 지난 세션의 메뉴는 남기지 않는다.
            Root->clear();
            qDeleteAll(Root->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly));
            const auto Add = [this, Root](Menu Kind, const QString& Title) {
                auto* Child = player_->CreateMenu(Kind, Root);
                Child->setTitle(Title);
                Root->addMenu(Child);
            };
            if (!Playback) {
                Add(Menu::Subtitle, tr("자막"));
                Add(Menu::Audio, tr("오디오"));
                return;
            }
            for (const auto& Command : VideoCommands()) {
                const auto Id = Command.id_;
                if (Id.startsWith("hc.video.subtitle") || Id == "hc.video.audio" || Id == "hc.video.escape"
                    || Id == "hc.video.fullscreenAlt" || Id == "hc.video.slower" || Id == "hc.video.faster" || Id == "hc.video.normal") continue;
                auto* Action = Root->addAction(Command.title_ + "\t" + keys_.value(Id).toString(QKeySequence::NativeText));
                connect(Action, &QAction::triggered, this, [this, Id] { Execute(Id); });
            }
            Root->addSeparator();
            Add(Menu::Speed, tr("재생 속도"));
            Add(Menu::More, tr("더 보기"));
        };
        connect(playMenu_, &QMenu::aboutToShow, this, [this, Populate] { Populate(playMenu_, true); });
        connect(tracksMenu_, &QMenu::aboutToShow, this, [this, Populate] { Populate(tracksMenu_, false); });
    }

    QWidget* VideoDocument::TakeOutline()
    {
        return std::exchange(outlineTaken_, true) ? nullptr : outline_.data();
    }

    ViewUiContribution VideoDocument::Contribution() const
    {
        ViewUiContribution Result;
        Result.viewId_ = "video";
        Result.menu_ = playMenu_;
        Result.tracksMenu_ = tracksMenu_;
        if (playMenu_) Result.menuTitle_ = playMenu_->title();
        return Result;
    }

    QList<DocumentStatusField> VideoDocument::StatusFields() const
    {
        QList<DocumentStatusField> Result;
        if (session_ && !session_->Info().size_.isEmpty()) {
            const auto Values = VideoStatus(session_->Info(), session_->Snapshot());
            for (int I = 0; I < Values.size(); ++I)
                Result.append(DocumentStatusField{"video." + QString::number(I), Values.at(I), {}, {}, {}, I == 0, I == 4});
        }
        const auto Index = files_.indexOf(path_);
        if (Index >= 0) Result.append(DocumentStatusField{"video.index", tr("%1 / %2").arg(Index + 1).arg(files_.size()), {}, {}, {}, true, true});
        return Result;
    }

    QJsonObject VideoDocument::State() const
    {
        return {{"video", ToJson(session_->Snapshot())}, {"away", away_}, {"fullscreen", Fullscreen()},
            {"index", files_.indexOf(path_)}, {"count", files_.size()}, {"ready", true}, {"readOnly", true}};
    }

    bool VideoDocument::Execute(const QString& Command) { return !away_ && player_->Execute(Command); }
    bool VideoDocument::Fullscreen() const { return player_ && player_->Fullscreen(); }
    void VideoDocument::ExitFullscreen() { if (Fullscreen()) player_->ToggleFullscreen(); }
    void VideoDocument::SourceMissing()
    {
        // The watcher usually follows a completed file job. Closing its idle
        // proxy would discard the saved OpenRequest and playback position.
        if (!session_ || session_->Snapshot().state_ == video::State::Idle) return;
        if (away_ && pipPath_ != path_) return;
        pendingTake_.reset();
        // An external move/delete needs the same release acknowledgement as
        // a file job, including the host's position when playing in PIP.
        client_->ReleaseIfTarget({path_});
    }

    void VideoDocument::Cancel() { pendingTake_.reset(); if (!away_) session_->Close(); }
    void VideoDocument::hideEvent(QHideEvent* Event)
    {
        QWidget::hideEvent(Event);
        if (window()->isMinimized() || Fullscreen() || Event->spontaneous()) return;
        SetHiddenTab(true);
    }
    void VideoDocument::SetHiddenTab(bool Hidden)
    {
        const bool Changed = hiddenTab_ != Hidden;
        hiddenTab_ = Hidden;
        if (!Hidden) return;
        if (Changed) ExitFullscreen();
        if (away_ || !session_ || session_->Snapshot().state_ != video::State::Playing) return;
        // Docking can hide and show the active document in a single layout
        // pass. Only pause if this same session is still in the background.
        QTimer::singleShot(0, this, [this, Session = session_] {
            if (hiddenTab_ && !away_ && Session && session_ == Session && Session->Snapshot().state_ == video::State::Playing)
                Session->Pause();
        });
    }
    void VideoDocument::showEvent(QShowEvent* Event)
    {
        hiddenTab_ = false;
        QWidget::showEvent(Event);
    }
}
