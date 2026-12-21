#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLocalServer>
#include <functional>
#include <optional>

class QWinEventNotifier;

namespace hc::search
{
    struct Launch {
        enum class Action { Show, Background, Quit };
        Action action_ = Action::Show;
        std::optional<QString> query_, scope_;
        static std::optional<Launch> Parse(const QStringList& Arguments);
        bool operator==(const Launch&) const = default;
    };

    struct InstanceScope {
        QString root_, config_, user_;
        quint32 session_ = 0;
        static std::optional<InstanceScope> Current(const QString& Root, const QString& Config);
        QString Name() const;
        QString ShutdownEvent() const;
        bool RequestRootShutdown() const;
        QString UpdatePipe(quint32 Pid) const;
    };

    class SearchInstance final : public QObject
    {
    public:
        enum class Result { Primary, Forwarded, Absent, Failed };
        using Handler = std::function<void(const Launch&)>;
        ~SearchInstance() override;
        Result Start(const InstanceScope& Scope, const Launch& Request, Handler Receive);
        bool PublishForUpdate(const InstanceScope& Scope);
        void Stop();

    private:
        void accept();
        QLocalServer server_, update_;
        Handler receive_;
        void* owner_ = nullptr;
        void* shutdown_ = nullptr;
        QWinEventNotifier* notifier_ = nullptr;
    };
}
