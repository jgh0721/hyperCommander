#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStringList>
#include <functional>

namespace hc::search
{
    // 인계가 확정되기 전까지 기존 HC가 복구 책임을 갖는다.
    class UpdateCoordinator final
    {
    public:
        using Start = std::function<bool(const QString&, const QStringList&, const QString&)>;
        explicit UpdateCoordinator(Start Launch = {});
        ~UpdateCoordinator();
        UpdateCoordinator(const UpdateCoordinator&) = delete;
        UpdateCoordinator& operator=(const UpdateCoordinator&) = delete;

        bool Stop(const QString& Root);
        void WriteRestart(const QString& Transaction, const QString& Config, bool Background);
        void Restore();
        void HandOff();
        void Consume(const QString& Root, const QString& TransactionId, const QString& Config);

    private:
        void release();
        void launch(const QString& Root, const QStringList& Directories) const;
        Start start_;
        QString root_, restart_;
        QStringList stopped_;
        void* gate_ = nullptr;
    };
}
