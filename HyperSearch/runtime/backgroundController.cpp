#include "stdafx.h"
#include "backgroundController.hpp"

/// 고유 라이브러리
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/productTheme.hpp"

/// 외부 라이브러리
#include <fmwidgets/Menu.h>
#include <fmstyle/FmStyle.h>
#include <fmstyle/MenuIcons.h>
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QPainter>
#include <QStyleOptionMenuItem>
#include <wtsapi32.h>

namespace hc::search
{
    namespace
    {
        class WindowsKeys final : public Hotkeys, public QWidget
        {
        public:
            WindowsKeys()
            {
                // 검색 창이 없는 로그온 시작에도 세션과 단축키 메시지를 받을 전용 HWND.
                setAttribute(Qt::WA_DontShowOnScreen);
                handle_ = reinterpret_cast<HWND>(winId());
                watching_ = WTSRegisterSessionNotification(handle_, NOTIFY_FOR_THIS_SESSION);
            }

            ~WindowsKeys() override
            {
                Release();
                if (watching_) WTSUnRegisterSessionNotification(handle_);
            }

            bool Locked() const override
            {
                // 이미 잠긴 세션에서 시작하면 첫 잠금 메시지를 받지 못한다.
                LPWSTR Buffer = nullptr;
                DWORD Size = 0;
                if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION,
                        WTSSessionInfoEx, &Buffer, &Size)) return false;
                const auto* Info = reinterpret_cast<const WTSINFOEXW*>(Buffer);
                const bool LockedNow = Size >= sizeof(WTSINFOEXW) && Info->Level == 1
                    && Info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
                WTSFreeMemory(Buffer);
                return LockedNow;
            }

            quint32 Bind(const QString& Key) override
            {
                Release();
                if (!watching_) watching_ = WTSRegisterSessionNotification(handle_, NOTIFY_FOR_THIS_SESSION);
                if (!watching_) return ERROR_NOT_READY;
                const auto Sequence = QKeySequence::fromString(Key, QKeySequence::PortableText);
                if (Sequence.count() != 1) return ERROR_INVALID_PARAMETER;
                const auto Native = ui::ToNativeHotKey(Sequence[0]);
                if (!Native.virtualKey_) return ERROR_INVALID_PARAMETER;
                // 키 교체 직전에 큐에 들어온 이전 WM_HOTKEY는 새 키로 취급하지 않는다.
                if (++id_ >= 0xbfff) id_ = 0x4000;
                if (!RegisterHotKey(handle_, id_, Native.modifiers_ | MOD_NOREPEAT, Native.virtualKey_)) return GetLastError();
                bound_ = true;
                return ERROR_SUCCESS;
            }

            void Release() override
            {
                if (std::exchange(bound_, false)) UnregisterHotKey(handle_, id_);
            }

        protected:
            bool nativeEvent(const QByteArray& Type, void* Message, qintptr* Result) override
            {
                const auto* Event = static_cast<MSG*>(Message);
                if (Event->message == WM_HOTKEY && bound_ && Event->wParam == WPARAM(id_)) {
                    if (activated_) activated_();
                    *Result = 0;
                    return true;
                }
                if (Event->message == WM_WTSSESSION_CHANGE && locked_) {
                    if (Event->wParam == WTS_SESSION_LOCK) locked_(true);
                    if (Event->wParam == WTS_SESSION_UNLOCK) locked_(false);
                }
                return QWidget::nativeEvent(Type, Message, Result);
            }

        private:
            HWND handle_ = nullptr;
            bool watching_ = false, bound_ = false;
            int id_ = 0x4000;
        };

        // Tray는 좌우 여백까지 누를 수 있고 기본 동작의 단축키도 굵게 표시한다.
        class TrayStyle final : public fm::style::FmStyle
        {
        public:
            TrayStyle() : FmStyle(theme::ProductDesign) {}

            int pixelMetric(PixelMetric Metric, const QStyleOption* Option, const QWidget* Widget) const override
            {
                return Metric == PM_MenuHMargin ? 0 : FmStyle::pixelMetric(Metric, Option, Widget);
            }

            void drawControl(ControlElement Element, const QStyleOption* Option, QPainter* Painter,
                const QWidget* Widget) const override
            {
                const auto* Item = qstyleoption_cast<const QStyleOptionMenuItem*>(Option);
                if (Element != CE_MenuItem || !Item) return FmStyle::drawControl(Element, Option, Painter, Widget);
                const auto& Colors = fm::style::themeColorsFor(Widget);
                const auto Rect = Item->rect;
                if (Item->menuItemType == QStyleOptionMenuItem::Separator) {
                    Painter->fillRect(Rect.left(), Rect.center().y(), Rect.width(), 1, Colors[fm::style::Token::Grid]);
                    return;
                }
                const auto Tab = Item->text.indexOf('\t');
                if (Tab < 0) return FmStyle::drawControl(Element, Option, Painter, Widget);
                auto Label = *Item;
                Label.text.truncate(Tab);
                FmStyle::drawControl(Element, &Label, Painter, Widget);
                auto Font = Item->font;
                Font.setPixelSize(qRound(12 * fm::style::ThemeManager::instance().uiScale()));
                Font.setWeight(QFont::DemiBold);
                Painter->save();
                Painter->setPen(Colors[fm::style::Token::Fg3]);
                Painter->setFont(Font);
                Painter->drawText(Rect.adjusted(0,0,-16,0), Qt::AlignVCenter | Qt::AlignRight, Item->text.mid(Tab + 1));
                Painter->restore();
            }
        };

        class TrayMenu final : public fm::ui::Menu
        {
        public:
            TrayMenu()
            {
                auto* Style = new TrayStyle;
                Style->setParent(this);
                setStyle(Style);
            }

        protected:
            void paintEvent(QPaintEvent* Event) override
            {
                // 기본 Menu는 반지름 6이 고정이다. Tray의 판만 8로 그리고 항목 처리는 QMenu에 맡긴다.
                using namespace fm::style;
                const auto& Colors = themeColorsFor(this);
                const auto Panel = QRectF(panelRect()).adjusted(0.5,0.5,-0.5,-0.5);
                {
                    QPainter Painter(this);
                    Painter.setRenderHint(QPainter::Antialiasing);
                    Painter.setPen(Qt::NoPen);
                    auto Shadow = Colors[fm::style::Token::Shadow];
                    const auto Opacity = Shadow.alphaF();
                    for (int I = 8; I > 0; --I) {
                        Shadow.setAlphaF(Opacity * (9 - I) / 36);
                        Painter.setBrush(Shadow);
                        Painter.drawRoundedRect(Panel.translated(0,4).adjusted(-I,-I,I,I), 8 + I, 8 + I);
                    }
                    Painter.setPen(Colors[fm::style::Token::Line]);
                    Painter.setBrush(Colors[fm::style::Token::Surface]);
                    Painter.drawRoundedRect(Panel, 8, 8);
                }
                QMenu::paintEvent(Event);
            }
        };

        QIcon exitIcon(const QWidget* Menu)
        {
            QPixmap Pixmap(32, 32);
            Pixmap.setDevicePixelRatio(2);
            Pixmap.fill(Qt::transparent);
            QPainter P(&Pixmap);
            P.setRenderHint(QPainter::Antialiasing);
            P.setPen(QPen(fm::style::themeColorsFor(Menu)[fm::style::Token::Fg2], 1.3,
                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            P.drawPolyline(QPolygonF{{9.5,3.5},{12.5,3.5},{12.5,12.5},{9.5,12.5}});
            P.drawPolyline(QPolygonF{{7,5.5},{4.5,8},{7,10.5}});
            P.drawLine(QLineF(4.5,8,10.5,8));
            P.end();
            return QIcon(Pixmap);
        }
    }

    std::unique_ptr<Hotkeys> NativeHotkeys()
    {
        return std::make_unique<WindowsKeys>();
    }

    QString LoginEntry::Command() const
    {
        const auto App = QFileInfo(executable_).absoluteFilePath();
        const auto Dir = QDir::cleanPath(QDir(directory_).absolutePath());
        QString Command = '"' + QDir::toNativeSeparators(App) + "\" --background";
        if (Dir.compare(QFileInfo(App).absolutePath(), Qt::CaseInsensitive)) {
            auto Native = QDir::toNativeSeparators(Dir);
            // 드라이브 루트의 마지막 역슬래시가 닫는 따옴표를 이스케이프하지 않도록 한다.
            if (Native.endsWith('\\')) Native += '\\';
            Command += " --config-dir \"" + Native + '"';
        }
        return Command;
    }

    bool LoginEntry::Sync(bool Enable) const
    {
        if (executable_.contains('"') || directory_.contains('"') || key_.isEmpty()) return false;
        QSettings Registry(key_, QSettings::NativeFormat);
        Registry.setFallbacksEnabled(false);
        const auto Expected = Command();
        const auto Existing = Registry.value(tray::App).toString();
        if (Enable) {
            if (Existing != Expected) Registry.setValue(tray::App, Expected);
        } else {
            // 다른 설치본 또는 다른 설정 폴더가 마지막으로 등록한 항목은 그대로 둔다.
            if (Existing.compare(Expected, Qt::CaseInsensitive)) return Registry.status() == QSettings::NoError;
            Registry.remove(tray::App);
        }
        Registry.sync();
        return Registry.status() == QSettings::NoError
            && (Enable ? Registry.value(tray::App).toString() == Expected : !Registry.contains(tray::App));
    }

    BackgroundController::BackgroundController(SearchSettings& Settings, Hotkeys& Keys, LoginEntry Login, Notify TestNotify)
        : settings_(Settings), keys_(Keys), login_(std::move(Login)), testNotify_(std::move(TestNotify)),
          menu_(std::make_unique<TrayMenu>())
    {
        auto* Menu = static_cast<fm::ui::Menu*>(menu_.get());
        Menu->setObjectName("searchTrayMenu");
        Menu->setItemHeight(32);
        Menu->setFixedWidth(270 + Menu->shadowMargins().left() + Menu->shadowMargins().right());
        open_ = Menu->addAction(tray::Open, this, [this] { present({}); });
        open_->setProperty(fm::style::kMenuIconProperty, "find");
        auto Font = Menu->font();
        Font.setWeight(QFont::DemiBold);
        open_->setFont(Font);
        Menu->setDefaultAction(open_);
        auto* SettingsItem = Menu->addAction(tray::Settings, this, &BackgroundController::showSettings);
        SettingsItem->setProperty(fm::style::kMenuIconProperty, "gear");
        Menu->addSeparator();
        Menu->addAction(exitIcon(Menu), tray::Exit, this, &BackgroundController::exitApp);
        tray_.setIcon(QApplication::windowIcon());
        tray_.setContextMenu(Menu);
        connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason Reason) {
            if (Reason == QSystemTrayIcon::DoubleClick) present({});
        });
        connect(&tray_, &QSystemTrayIcon::messageClicked, this, &BackgroundController::showSettings);
        keys_.activated_ = [this] { if (!locked_ && !bound_.isEmpty()) present({},true); };
        keys_.locked_ = [this](bool Locked) {
            if (stopped_ || locked_ == Locked) return;
            locked_ = Locked;
            updateKey();
        };
    }

    BackgroundController::~BackgroundController()
    {
        Stop();
        keys_.activated_ = {};
        keys_.locked_ = {};
    }

    QMenu* BackgroundController::Menu() const { return menu_.get(); }

    void BackgroundController::Start(const Launch& Request)
    {
        if (!stopped_ || Request.action_ == Launch::Action::Quit) return;
        stopped_ = false;
        locked_ = keys_.Locked();
        resident_ = settings_.Current().pages_["general"].toObject()["resident"].toBool();
        if (Request.action_ == Launch::Action::Show) present(Request);
        Refresh();
    }

    void BackgroundController::Handle(const Launch& Request)
    {
        if (stopped_) return;
        if (Request.action_ == Launch::Action::Quit) exitApp();
        else if (Request.action_ == Launch::Action::Show) present(Request);
    }

    void BackgroundController::present(const Launch& Request, bool AllVolumes)
    {
        if (stopped_) return;
        auto Initial = Request;
        if (!window_) {
            services_.settings_ = &settings_;
            services_.apply_ = [this](Preferences Draft) { return ApplySettings(std::move(Draft)); };
            window_ = std::make_unique<SearchWindow>(services_);
            window_->SetResident(resident_);
            connect(window_.get(), &SearchWindow::closed, this, &BackgroundController::exitApp);
            connect(window_.get(), &SearchWindow::settingsRequested, this, &BackgroundController::settingsRequested);
            const auto& Pages = settings_.Current().pages_;
            if (Pages["general"].toObject()["open"].toString() == "last") {
                const auto Last = Pages["layout"].toObject();
                if (!Initial.query_) Initial.query_ = Last["lastQuery"].toString();
            }
        }
        window_->Present(Initial,AllVolumes);
    }

    void BackgroundController::showSettings()
    {
        if (stopped_) return;
        present({});
        window_->RequestSettings();
    }

    void BackgroundController::Refresh()
    {
        if (stopped_) return;
        const auto General = settings_.Current().pages_["general"].toObject();
        resident_ = General["resident"].toBool();
        if (window_) window_->SetResident(resident_);
        const bool Enable = resident_ && General["logon"].toBool();
        std::function<void()> Undo;
        settings_.Runtime().logonFailed_ = login_.stage_ ? login_.stage_(Enable,Undo) != 0 : !login_.Sync(Enable);
        if (!testNotify_) tray_.setVisible(resident_);
        updateKey();
        if (!resident_ && (!window_ || !window_->isVisible())) exitApp();
    }

    void BackgroundController::updateKey()
    {
        const auto& Pages = settings_.Current().pages_;
        auto& Status = settings_.Runtime();
        const bool Enabled = resident_ && Pages["general"].toObject()["globalEnabled"].toBool();
        const auto Key = Enabled ? Pages["keys"].toObject()["global"].toString() : QString{};
        open_->setText(Key.isEmpty() ? tray::Open : tray::Open + '\t' + Key);
        if (locked_ || Key != bound_) {
            if (!bound_.isEmpty()) keys_.Release();
            bound_.clear();
            Status.registered_ = false;
        }
        if (locked_) return;
        Status.error_.clear();
        if (Enabled && bound_.isEmpty()) {
            const auto Error = Key.isEmpty() ? ERROR_INVALID_PARAMETER : keys_.Bind(Key);
            if (Error) Status.error_ = tray::Failure.arg(Key).arg(Error);
            else { bound_ = Key; Status.registered_ = true; }
        }
        tray_.setToolTip(!Status.error_.isEmpty() ? tray::Failed : Key.isEmpty() ? tray::App : tray::Tooltip.arg(Key));
        if (!Status.error_.isEmpty() && (!window_ || !window_->isVisible()) && !notified_) {
            notified_ = true;
            const Notification Notice{tray::Title, Status.error_ + tray::Advice, tray::Action};
            if (testNotify_) testNotify_(Notice);
            else if (!ShowNotification(Notice, this, [this] { showSettings(); }))
                tray_.showMessage(Notice.title_, Notice.body_, QSystemTrayIcon::Warning);
        }
    }

    void BackgroundController::Stop()
    {
        if (std::exchange(stopped_, true)) return;
        if (!bound_.isEmpty()) keys_.Release();
        bound_.clear();
        settings_.Runtime().registered_ = false;
        tray_.hide();
        if (window_) window_->hide();
    }

    void BackgroundController::exitApp()
    {
        if (stopped_) return;
        Stop();
        emit quitRequested();
    }
}
