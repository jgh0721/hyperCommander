#include "stdafx.h"
#include "videoPlayerWidget.hpp"

/// 모듈
#include "videoControls.hpp"
#include "subtitleDialog.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/document/archiveDraftDirectory.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Menu.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogHeader.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    using fm::ui::Button;
    // Only the IDs and friendly names live past enumeration. Opening the next menu refreshes the list.
    static QList<QPair<QString, QString>> RenderEndpoints()
    {
        using Microsoft::WRL::ComPtr;
        QList<QPair<QString, QString>> Result;
        auto Init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(Init) && Init != RPC_E_CHANGED_MODE)
            return Result;
        auto Cleanup = qScopeGuard([Init] {
            if (SUCCEEDED(Init))
                CoUninitialize();
        });
        ComPtr<IMMDeviceEnumerator> Enumerator;
        ComPtr<IMMDeviceCollection> Devices;
        UINT Count = 0;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&Enumerator))) ||
            FAILED(Enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &Devices)) ||
            FAILED(Devices->GetCount(&Count)))
            return Result;
        for (UINT I = 0; I < Count; ++I)
        {
            ComPtr<IMMDevice> Device;
            ComPtr<IPropertyStore> Properties;
            LPWSTR Raw = nullptr;
            if (FAILED(Devices->Item(I, &Device)) || FAILED(Device->OpenPropertyStore(STGM_READ, &Properties)) ||
                FAILED(Device->GetId(&Raw)))
                continue;
            auto Id = QString::fromWCharArray(Raw);
            CoTaskMemFree(Raw);
            PROPVARIANT Name{};
            if (!Id.isEmpty() && Id.size() <= MaxAudioDeviceId &&
                SUCCEEDED(Properties->GetValue(PKEY_Device_FriendlyName, &Name)) && Name.vt == VT_LPWSTR &&
                Name.pwszVal && *Name.pwszVal)
                Result.append({Id, QString::fromWCharArray(Name.pwszVal)});
            PropVariantClear(&Name);
        }
        return Result;
    }
    static bool SaveAudioDevice(const QString &Id)
    {
        using namespace hc::settings;
        const auto Directory = hc::document::DocumentConfigDirectory();
        if (Directory.isEmpty())
            return false;
        auto Save = [&](JsonStore &Store) {
            auto Next = Store.Object();
            UnifiedConfig::Set(Next, {"general", "videoPlayer", "audioDevice"}, Id);
            return Store.Replace(Next);
        };
        // HC must update its live repository. Hosted viewers can have a separate profile.
        if (Directory == Paths().directory_)
            return Save(AppSettings());
        JsonStore Store(ProfileConfig::FileName(Directory), hc::defaults::StoreDefaults(), nullptr,
                        JsonStore::Scope::Standalone, ProfilePartition(false, Directory, {}));
        return Save(Store);
    }
    // Keep QMenu's native keyboard navigation and hit testing. The measured item rectangles
    // are also used for drawing so the active row and the pointer target cannot drift apart.
    class VideoMenuStyle final : public QProxyStyle
    {
      public:
        VideoMenuStyle() : QProxyStyle("Fusion") {}
        int pixelMetric(PixelMetric Key, const QStyleOption *Option, const QWidget *Widget) const override
        {
            if (Key == PM_MenuPanelWidth)
                return 1;
            if (Key == PM_MenuHMargin)
                return 0;
            if (Key == PM_MenuVMargin)
                return 4;
            return QProxyStyle::pixelMetric(Key, Option, Widget);
        }
        QSize sizeFromContents(ContentsType Type, const QStyleOption *Option, const QSize &Size,
                               const QWidget *Widget) const override
        {
            if (Type == CT_MenuItem)
                if (auto Item = qstyleoption_cast<const QStyleOptionMenuItem *>(Option))
                    return {1, Item->menuItemType == QStyleOptionMenuItem::Separator ? (Item->text.isEmpty() ? 9 : 24)
                                                                                     : 32};
            return QProxyStyle::sizeFromContents(Type, Option, Size, Widget);
        }
    };
    class TrackMenu final : public fm::ui::Menu
    {
      public:
        TrackMenu(QWidget *Parent, int Width, bool Dark) : fm::ui::Menu(Parent)
        {
            if (Dark)
                fm::style::ThemeScope::set(
                    this, fm::style::ThemeColors(fm::style::Variant::Dark, fm::style::Design::PaperFluent));
            auto Style = new VideoMenuStyle;
            Style->setParent(this);
            setStyle(Style);
            setAnimated(false);
            setFixedWidth(Width + shadowMargins().left() + shadowMargins().right());
            BindVideoStyle(this, [this] { setFont(fm::style::pixelFont(QApplication::font("QMenu"), 15)); });
        }
        QSize sizeHint() const override { return {minimumWidth(), fm::ui::Menu::sizeHint().height()}; }

      protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter P(this);
            P.setRenderHint(QPainter::Antialiasing);
            const auto &T = fm::style::themeColorsFor(this);
            using fm::style::Token;
            QRect Panel = panelRect();
            VideoShadow(P, Panel, 8, T.isDark());
            P.setBrush(T[Token::Surface]);
            P.setPen(T[Token::Line]);
            P.drawRoundedRect(QRectF(Panel).adjusted(.5, .5, -.5, -.5), 8, 8);
            P.setClipRect(Panel.adjusted(1, 1, -1, -1));
            auto Small = fm::style::pixelFont(font(), 12);
            for (auto A : actions())
            {
                if (!A->isVisible() || qobject_cast<QWidgetAction *>(A))
                    continue;
                auto R = actionGeometry(A);
                R.setLeft(Panel.left() + 1);
                R.setRight(Panel.right() - 1);
                auto Label = A->text().section('\t', 0, 0).replace("&&", "&");
                if (A->isSeparator())
                {
                    if (Label.isEmpty())
                        P.fillRect(R.left(), R.center().y(), R.width(), 1, T[Token::Grid]);
                    else
                    {
                        P.setPen(T[Token::Fg3]);
                        P.setFont(Small);
                        P.drawText(R.adjusted(40, 4, -16, -4), Qt::AlignVCenter, Label);
                    }
                    continue;
                }
                const int Y = R.top() + R.height() / 2;
                if (activeAction() == A && A->isEnabled())
                    P.fillRect(R, VideoHover(this));
                auto Ink = T[A->isEnabled() ? Token::Fg : Token::BtnLine];
                auto Key = A->property("video.icon").toString();
                if (A->isChecked() || !Key.isEmpty())
                    VideoGlyph(P, A->isChecked() ? QString("check") : Key, QRectF(R.x() + 16, Y - 8, 16, 16),
                               A->isChecked() ? T[Token::Accent] : Ink);
                int Right = R.right() + 1 - 16;
                if (A->menu())
                {
                    VideoGlyph(P, "right", QRectF(Right - 16, Y - 8, 16, 16), T[Token::Fg3]);
                    Right -= 20;
                }
                const int Left = R.left() + 40;
                auto Note = A->text().section('\t', 1).replace("&&", "&");
                if (!Note.isEmpty())
                {
                    P.setPen(T[Token::Fg3]);
                    P.setFont(Small);
                    Note = P.fontMetrics().elidedText(Note, Qt::ElideMiddle, (Right - Left) * 2 / 3);
                    P.drawText(QRect(Left, Y - 8, Right - Left, 16), Qt::AlignRight | Qt::AlignVCenter, Note);
                    Right -= P.fontMetrics().horizontalAdvance(Note) + 16;
                }
                const auto Format = A->property("video.format").toString();
                const auto BadgeFont = fm::style::pixelFont(font(), 11);
                const int Badge = Format.isEmpty() ? 0 : QFontMetrics(BadgeFont).horizontalAdvance(Format) + 10;
                if (!Format.isEmpty())
                    Label = A->property("video.name").toString();
                P.setFont(font());
                P.setPen(Ink);
                Label =
                    P.fontMetrics().elidedText(Label, Qt::ElideRight, qMax(0, Right - Left - (Badge ? Badge + 8 : 0)));
                P.drawText(QRect(Left, Y - 10, Right - Left, 20), Qt::AlignVCenter, Label);
                if (Badge)
                {
                    QRectF Box(Left + P.fontMetrics().horizontalAdvance(Label) + 8, Y - 8, Badge, 16);
                    P.setBrush(T[Token::Alt]);
                    P.setPen(T[Token::Line]);
                    P.drawRoundedRect(Box.adjusted(.5, .5, -.5, -.5), 3, 3);
                    P.setPen(T[Token::Fg2]);
                    P.setFont(BadgeFont);
                    P.drawText(Box, Qt::AlignCenter, Format);
                }
            }
        }
    };
    fm::ui::Menu *CreateVideoMenu(QWidget *Parent, int Width, bool Dark)
    {
        return new TrackMenu(Parent, Width, Dark);
    }
    void SetVideoIcon(QAction *Action, const QString &Key)
    {
        Action->setProperty("video.icon", Key);
        BindVideoStyle(Action, [Action, Key] {
            const auto &T = fm::style::themeColorsFor(qobject_cast<QWidget *>(Action->parent()));
            Action->setIcon(VideoGlyphIcon(Key, T[fm::style::Token::Fg]));
        });
    }
    QPoint VideoMenuOrigin(QMenu *Menu, QWidget *Button, bool Right)
    {
        Menu->ensurePolished();
        const auto Panel = Menu->sizeHint().shrunkBy(Menu->contentsMargins());
        return Button->mapToGlobal(QPoint(Right ? Button->width() - Panel.width() : 0, -8 - Panel.height()));
    }
    static void SyncRow(QMenu *Menu, IVideoSession *Session, bool Audio, bool Full)
    {
        auto Row = new QWidgetAction(Menu);
        auto Box = new QWidget(Menu);
        auto Layout = new QHBoxLayout(Box);
        Layout->setContentsMargins(40, 4, 16, 4);
        Layout->setSpacing(4);
        Box->setFixedSize(318, 40);
        auto Label = new QLabel(QObject::tr("싱크"));
        Layout->addWidget(Label, 1);
        auto Minus = new Button;
        auto Plus = new Button;
        Minus->setObjectName("video.minus");
        Plus->setObjectName("video.plus");
        auto Value = new QLabel;
        Minus->setAccessibleName(Audio ? QObject::tr("소리 0.1초 빠르게") : QObject::tr("자막 0.5초 빠르게"));
        Plus->setAccessibleName(Audio ? QObject::tr("소리 0.1초 느리게") : QObject::tr("자막 0.5초 느리게"));
        for (auto B : {Minus, Plus})
        {
            BindVideoStyle(B, [B, Key = B == Minus ? "minus" : "plus"] {
                B->setIcon(VideoGlyphIcon(Key, fm::style::themeColorsFor(B)[fm::style::Token::Fg]));
            });
            B->setCompact(true);
            B->setIconSize({16, 16});
            B->setFixedSize(Full ? 40 : 24, 24);
        }
        Value->setFixedWidth(64);
        Value->setAlignment(Qt::AlignCenter);
        Layout->addWidget(Minus);
        Layout->addWidget(Value);
        Layout->addWidget(Plus);
        auto Change = [Audio, Value, S = QPointer<IVideoSession>(Session)](int Direction) {
            if (!S)
                return;
            auto &Snapshot = S->Snapshot();
            auto Ms = Audio ? Snapshot.audioDelayMs_ : Snapshot.subtitleDelayMs_;
            Ms = qBound(-MaxTimeMs, Ms + Direction * (Audio ? 100 : 500), MaxTimeMs);
            Value->setText((Ms > 0 ? "+" : QString()) + QObject::tr("%1초").arg(Ms / 1000., 0, 'f', 1));
            if (Direction)
            {
                if (Audio)
                    S->SetAudioDelay(Ms);
                else
                    S->SetSubtitleDelay(Ms);
            }
        };
        Change(0);
        QObject::connect(Minus, &QPushButton::clicked, Box, [Change] { Change(-1); });
        QObject::connect(Plus, &QPushButton::clicked, Box, [Change] { Change(1); });
        Row->setDefaultWidget(Box);
        Menu->addAction(Row);
    }
    QMenu *VideoPlayerWidget::CreateMenu(Menu Kind, QWidget *Parent)
    {
        auto Root = CreateVideoMenu(Parent, Kind == Menu::Speed ? 240 : 320, mode_ == Mode::Full);
        if (!session_)
            return Root;
        auto &S = session_->Snapshot();
        auto &M = session_->Info();
        auto Item = [this](QMenu *Owner, QString Name, std::function<void()> Click, std::optional<bool> On = {},
                           QString Icon = {}) {
            auto A = Owner->addAction(Name);
            if (On.has_value())
            {
                A->setCheckable(true);
                A->setChecked(*On);
            }
            if (!Icon.isEmpty())
                SetVideoIcon(A, Icon);
            connect(A, &QAction::triggered, this, [this, Click] {
                if (session_)
                    Click();
            });
            return A;
        };
        auto Elide = [this](QString Name) {
            return fontMetrics().elidedText(Name.simplified(), Qt::ElideMiddle, 160).replace("&", "&&");
        };
        if (Kind == Menu::Subtitle)
        {
            Root->setAccessibleName(tr("자막 고르기"));
            Item(Root, tr("끔"), [this] { session_->SelectSubtitle(-1); }, S.subtitle_ < 0);
            for (auto SourceKind : {Source::Embedded, Source::Sidecar, Source::Manual})
            {
                bool Header = false;
                for (auto &T : M.subtitles_)
                {
                    if (T.source_ != SourceKind)
                        continue;
                    if (!Header)
                        Root->addSection(SourceKind == Source::Embedded  ? tr("파일 안")
                                         : SourceKind == Source::Sidecar ? tr("같은 폴더")
                                                                         : tr("직접 연 파일"));
                    Header = true;
                    auto Name = TrackName(T);
                    auto Note = T.bitmap_                       ? tr("그림 자막")
                                : T.default_                    ? tr("기본")
                                : T.forced_                     ? tr("강제")
                                : T.source_ == Source::Embedded ? QString()
                                                                : TrackLanguage(T.language_);
                    auto A = Item(
                        Root, Elide(Name) + "  " + T.format_.left(12) + "\t" + Elide(Note),
                        [this, Id = T.id_, Name] {
                            if (session_->Snapshot().secondary_ == Id)
                                session_->SelectSecondarySubtitle(-1);
                            session_->SelectSubtitle(Id);
                            ShowOsd(tr("자막: %1").arg(Name));
                        },
                        S.subtitle_ == T.id_);
                    A->setProperty("video.name", Name.simplified());
                    A->setProperty("video.format", T.format_.simplified().left(12));
                    A->setToolTip(Name);
                }
            }
            Root->addSeparator();
            QString Chosen = tr("없음");
            for (const auto &Track : M.subtitles_)
                if (Track.id_ == S.secondary_)
                    Chosen = TrackName(Track);
            auto Secondary = Root->addMenu(tr("보조 자막") + "\t" + Elide(Chosen));
            Item(Secondary, tr("없음"), [this] { session_->SelectSecondarySubtitle(-1); }, S.secondary_ < 0);
            for (auto &T : M.subtitles_)
                Item(
                    Secondary, Elide(TrackName(T)), [this, Id = T.id_] { session_->SelectSecondarySubtitle(Id); },
                    S.secondary_ == T.id_)
                    ->setEnabled(T.id_ != S.subtitle_);
            SyncRow(Root, session_, false, mode_ == Mode::Full);
            Root->addSeparator();
            Item(
                Root, tr("자막 파일 열기…"),
                [this] {
                    auto Dialog = new QFileDialog(this, tr("자막 파일 열기"), {},
                                                  tr("자막 파일 (*.srt *.smi *.ass *.ssa *.vtt *.idx *.sub)"));
                    Dialog->setFileMode(QFileDialog::ExistingFile);
                    Dialog->setAttribute(Qt::WA_DeleteOnClose);
                    connect(Dialog, &QFileDialog::fileSelected, session_, &IVideoSession::AddSubtitleFile);
                    Dialog->open();
                },
                {}, "folder");
            Item(Root, tr("자막 설정…"), [this] { showSubtitle(); }, {}, "gear");
        }
        else if (Kind == Menu::Audio)
        {
            Root->setAccessibleName(tr("오디오 트랙 고르기"));
            Root->addSection(tr("오디오 트랙"));
            for (auto &T : M.audio_)
            {
                auto Name = TrackName(T);
                auto A = Item(
                    Root,
                    Elide(Name) + "  " + Elide(T.codec_) + "\t" + Elide(T.channels_) +
                        (T.default_ ? tr(" · 기본") : QString()),
                    [this, Name, Id = T.id_] {
                        session_->SelectAudio(Id);
                        ShowOsd(tr("오디오: %1").arg(Name));
                    },
                    T.id_ == S.audio_);
                A->setProperty("video.name", Name.simplified());
                A->setProperty("video.format", T.codec_.simplified().left(12));
                A->setToolTip(Name);
            }
            Root->addSeparator();
            SyncRow(Root, session_, true, mode_ == Mode::Full);
            auto Devices = RenderEndpoints();
            Devices.prepend({QString(), tr("시스템 기본")});
            auto Output = Root->addMenu(tr("출력 장치"));
            Output->setObjectName("video.output");
            QString Selected;
            for (const auto &[Id, Label] : Devices)
            {
                if (Id == S.audioDevice_)
                    Selected = Label;
                auto Device = Item(
                    Output, Label.simplified().replace("&", "&&"),
                    [this, Id] {
                        session_->SetAudioDevice(Id);
                        settings_["audioDevice"] = Id;
                        if (!SaveAudioDevice(Id))
                            ShowOsd(tr("출력 장치 설정을 저장하지 못했습니다."));
                        emit AudioDeviceChanged(Id);
                    },
                    Id == S.audioDevice_);
                Device->setData(Id);
            }
            if (Selected.isEmpty())
                Selected = tr("시스템 기본 · 연결 대기");
            Output->setTitle(tr("출력 장치") + "\t" + Elide(Selected));
        }
        else if (Kind == Menu::Speed)
        {
            Root->setAccessibleName(tr("재생 속도"));
            for (double Rate : {.5, .75, 1., 1.25, 1.5, 2.})
                Item(
                    Root, RateText(Rate) + (Rate == 1 ? tr("  보통") : QString()),
                    [this, Rate] { session_->SetRate(Rate); }, Rate == S.rate_);
            Root->addSeparator();
            auto Pitch = Root->addAction(tr("음높이 유지"));
            Pitch->setCheckable(true);
            Pitch->setChecked(true);
            Pitch->setEnabled(false);
        }
        else
        {
            Root->setAccessibleName(tr("더 보기"));
            auto Command = [&](QString Text, QString Id, QString Icon) {
                Id = "hc.video." + Id;
                Item(
                    Root, Text + "\t" + keys_[Id].toString(QKeySequence::NativeText), [this, Id] { Execute(Id); }, {},
                    Icon);
            };
            Command(tr("현재 장면 저장"), "save", "camera");
            Command(tr("현재 장면 복사"), "copy", "copy");
            Root->addSeparator();
            auto Loop = tr("A–B 구간 반복");
            if (S.loopA_ >= 0)
                Loop += S.loopB_ < 0 ? tr(" · A %1").arg(VideoTime(S.loopA_))
                                     : tr(" · %1–%2").arg(VideoTime(S.loopA_), VideoTime(S.loopB_));
            Command(Loop, "loop", "repeat");
            QStringList Ratios = {tr("자동"), "16:9", "4:3", "21:9", tr("늘이기")};
            auto AspectMenu = Root->addMenu(tr("화면 비율") + "\t" + Ratios.value(int(S.aspect_)));
            SetVideoIcon(AspectMenu->menuAction(), "ratio");
            for (int I = 0; I < Ratios.size(); ++I)
                Item(AspectMenu, Ratios[I], [this, I] { session_->SetAspect(Aspect(I)); }, I == int(S.aspect_));
            auto Rotation = Root->addMenu(tr("회전") + "\t" + QString::number(S.rotation_) + "°");
            SetVideoIcon(Rotation->menuAction(), "rotate");
            for (int R : {0, 90, 180, 270})
                Item(Rotation, QString::number(R) + "°", [this, R] { session_->SetRotation(R); }, R == S.rotation_);
            QStringList Choices = {tr("멈춤"), tr("반복"), tr("다음 영상")};
            auto Ending = Root->addMenu(tr("끝나면") + "\t" + Choices.value(int(S.endAction_)));
            SetVideoIcon(Ending->menuAction(), "end");
            for (int I = 0; I < 3; ++I)
            {
                auto Key = QStringList{"stop", "repeat", "next"}[I];
                Item(
                    Ending, Choices[I],
                    [this, I, Key] {
                        settings_["atEnd"] = Key;
                        session_->SetEndAction(EndAction(I));
                        emit EndActionChanged(EndAction(I));
                    },
                    S.endAction_ == EndAction(I));
            }
            if (narrow_)
                Root->addMenu(CreateMenu(Menu::Speed, Root))->setText(tr("재생 속도"));
            Root->addSeparator();
            Command(tr("재생 정보"), "info", "info");
            if (conversionAvailable_)
                Item(Root, tr("미디어 변환…"), [this] { emit ConvertRequested(); }, {}, "convert");
            if (mode_ == Mode::Panel)
                Item(Root, tr("뷰어에서 크게 보기\tF3"), [this] { emit ViewerRequested(); }, {}, "view");
        }
        return Root;
    }
    void VideoPlayerWidget::popup(Menu Kind, VideoButton *Button)
    {
        if (popup_)
            popup_->close();
        auto M = CreateMenu(Kind, Button);
        popup_ = M;
        M->setAttribute(Qt::WA_DeleteOnClose);
        Button->setChecked(true);
        connect(M, &QMenu::aboutToHide, this, [this, Button] {
            popup_ = nullptr;
            Button->setChecked(false);
            placeOverlay();
        });
        auto Pos = VideoMenuOrigin(M, Button, Kind == Menu::More);
        if (narrow_)
            Pos.setX(mapToGlobal(QPoint(width() - 8 - M->sizeHint().shrunkBy(M->contentsMargins()).width(), 0)).x());
        placeOverlay();
        M->popup(Pos);
    }
    void VideoPlayerWidget::showSubtitle()
    {
        auto D = new SubtitleDialog(settings_["subtitle"].toObject(), session_, this);
        D->setAttribute(Qt::WA_DeleteOnClose);
        connect(D, &QDialog::accepted, this, [this, D] {
            const auto Changes = D->Values();
            if (Changes.isEmpty()) return;
            settings_["subtitle"] = SubtitleDialog::Merged(settings_.value("subtitle").toObject(), Changes);
            emit SubtitleChanged(Changes);
        });
        D->open();
    }
    void VideoPlayerWidget::showInfo()
    {
        auto Dialog = new QDialog(this);
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        Dialog->setWindowTitle(tr("재생 정보"));
        auto Layout = new QVBoxLayout(Dialog);
        auto Header = new fm::ui::DialogHeader;
        Header->setTitle(Dialog->windowTitle());
        Header->setSubtitle(title_);
        Layout->addWidget(Header);
        auto Form = new QFormLayout;
        Layout->addLayout(Form);
        QList<QLabel *> Fields;
        for (auto Title :
             {tr("코덱"), tr("해상도"), tr("프레임 속도"), tr("비트레이트"), tr("디코딩 방식"), tr("놓친 프레임")})
        {
            auto L = new QLabel;
            L->setTextFormat(Qt::PlainText);
            L->setTextInteractionFlags(Qt::TextSelectableByMouse);
            Form->addRow(Title, L);
            Fields << L;
        }
        auto Update = [this, Fields] {
            if (!session_)
                return;
            auto &M = session_->Info();
            auto &S = session_->Snapshot();
            auto Status = VideoStatus(M, S);
            Fields[0]->setText(Status[2]);
            Fields[1]->setText(Status[0]);
            Fields[2]->setText(Status[1]);
            Fields[3]->setText(QString::number(M.bitRate_ / 1000000., 'f', 2) + " Mb/s");
            Fields[4]->setText(Status[3]);
            Fields[4]->setToolTip(S.cpuReason_);
            Fields[5]->setText(QString::number(S.dropped_));
        };
        Update();
        connect(session_, &IVideoSession::SnapshotChanged, Dialog, Update);
        connect(session_, &IVideoSession::InfoChanged, Dialog, Update);
        auto Close = new Button(tr("닫기"));
        Layout->addWidget(Close, 0, Qt::AlignRight);
        connect(Close, &QPushButton::clicked, Dialog, &QDialog::accept);
        Dialog->setMinimumWidth(360);
        Dialog->show();
    }
} // namespace hc::video
