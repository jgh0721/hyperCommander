#pragma once
#include <QCoreApplication>

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "ruleScheduler.hpp"
#include "planExecutor.hpp"
#include <QAbstractNativeEventFilter>
#include <QFutureWatcher>
#include <QTimer>
#include <QPointer>
#include <QSystemTrayIcon>
class QAction;
class QMenu;
namespace hc::settings { class Repository; }
namespace hc::remote::peer { class Model; }
namespace hc::rules
{
    class RuleWatch;
    class BackgroundController final : public QObject, public QAbstractNativeEventFilter
    {
        Q_DECLARE_TR_FUNCTIONS(hc::rules::BackgroundController)
    public:
        BackgroundController(settings::Repository& Settings,std::shared_ptr<operations::FileJobService> Jobs,QObject* Parent,
            remote::peer::Model* Receiver = nullptr);
        ~BackgroundController() override;
        static BackgroundController* Instance();
        static bool Logon(bool Enabled,const QString& Name,const QString& Directory);
        std::function<QDateTime()> clock_=[] { return QDateTime::currentDateTime(); };
        std::function<void()> open_;
        std::function<void()> hide_;
        std::function<bool()> close_;
        bool KeepAlive();
        bool StartAtLogin(bool Automation) const;
        bool HasAssignedJobs() const;
        bool ConfirmExit(QWidget* Parent) const;
        // 창을 닫으면 끝내지 않고 트레이에 숨기는가.
        bool CanHideToTray() const;
        bool HideToTray();
        void Refresh();
        void Wake();
        void Stop();
        void PrepareUpdate();
        void Restore();
        void Window(bool Open);
        bool Running() const { return running_; }
        bool Owner() const { return scheduler_.Owner(); }
        bool Headless() const { return state_!=WindowState::Open; }
        bool nativeEventFilter(const QByteArray&,void* Message,qintptr*) override;
    private:
        struct Task {
            Document data_;
            Approval ticket_;
            QString id_,name_;
            qint64 event_=0;
            int repeats_=0;
            qint64 started_=0;
        };
        void tick();
        void completed();
        void changed(int Index,const QStringList& Paths);
        void submit(Task& Job);
        bool serving() const;
        void tray();
        void updateTray();
        void clear();
        settings::Repository& settings_;
        QString config_;
        std::shared_ptr<operations::FileJobService> jobs_;
        Scheduler scheduler_;
        QTimer timer_;
        QSystemTrayIcon* tray_=nullptr;
        enum class WindowState { Open, Tray, Closed };
        WindowState state_=WindowState::Open;
        QAction* pauseAction_=nullptr;
        QMenu* menu_=nullptr;
        QMenu* peers_=nullptr;
        QPointer<remote::peer::Model> receiver_;
        bool logon_=false;
        QList<Task> tasks_;
        QList<RuleWatch*> watches_;
        QSet<QString> finished_;
        QHash<QString,qint64> own_;
        QJsonObject last_,disk_;
        QDateTime modified_;
        qint64 size_=-1;
        int maximum_=5000,retention_=30;
        QFutureWatcher<Report> watcher_;
        std::stop_source stop_;
        bool paused_=false, stopped_=false, running_=false, background_=false, registered_=false;
        QHash<int,QSet<QString>> notifications_;
    };
}
