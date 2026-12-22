#pragma once

/// 모듈
#include "core/searchSettings.hpp"
#include "widgets/searchWindow.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QSystemTrayIcon>
#include <memory>

class QMenu;

namespace hc::search
{
    namespace tray
    {
        inline const QString App = "HyperSearch", Icon = ":/hypersearch/hypersearch.ico";
        inline const QString Open = "검색 창 열기", Settings = "설정…", Exit = "끝내기";
        inline const QString Tooltip = "HyperSearch · %1", Failed = "HyperSearch · 단축키 등록 실패";
        inline const QString Failure = "%1: Windows 등록 실패(%2). 다른 앱의 사용 여부를 확인하세요.";
        inline const QString Title = "전역 단축키를 등록하지 못했습니다";
        inline const QString Advice = " 알림 영역 아이콘을 두 번 눌러 검색 창을 열 수 있습니다.";
        inline const QString Action = "설정 열기";
    }

    struct LoginEntry {
        QString executable_, directory_;
        QString key_ = R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run)";
        QString Command() const;
        bool Sync(bool Enable) const;
        std::function<quint32(bool,std::function<void()>&)> stage_;
    };

    class Hotkeys
    {
    public:
        virtual ~Hotkeys() = default;
        virtual quint32 Bind(const QString& Key) = 0;
        virtual void Release() = 0;
        virtual bool Locked() const { return false; }
        std::function<void()> activated_;
        std::function<void(bool)> locked_;
    };
    std::unique_ptr<Hotkeys> NativeHotkeys();

    struct Notification {
        QString title_, body_, action_;
        QString Xml() const;
    };
    bool ShowNotification(const Notification& Notice, QObject* Context, std::function<void()> Activate);

    class BackgroundController final : public QObject
    {
        Q_OBJECT
    public:
        using Notify = std::function<void(const Notification&)>;
        BackgroundController(SearchSettings& Settings, Hotkeys& Keys, LoginEntry Login, Notify TestNotify = {});
        ~BackgroundController() override;
        void ConfigureWindow(WindowServices Services) { services_ = std::move(Services); }
        void Start(const Launch& Request);
        void Handle(const Launch& Request);
        SettingsResult ApplySettings(Preferences Draft);
        void Refresh();
        void Stop();
        SearchWindow* Window() const { return window_.get(); }
        QMenu* Menu() const;
        QSystemTrayIcon* Tray() { return &tray_; }
        bool Resident() const { return resident_; }

    signals:
        void quitRequested();
        void settingsRequested();

    private:
        void present(const Launch& Request, bool AllVolumes = false);
        void showSettings();
        void updateKey();
        void exitApp();
        SearchSettings& settings_;
        WindowServices services_;
        Hotkeys& keys_;
        LoginEntry login_;
        Notify testNotify_;
        std::unique_ptr<SearchWindow> window_;
        std::unique_ptr<QMenu> menu_;
        QSystemTrayIcon tray_;
        QAction* open_ = nullptr;
        bool resident_ = false, locked_ = false, stopped_ = true;
        QString bound_;
        bool notified_ = false;
    };
}
