#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QTimer>

namespace hc::search
{
    class HcSettingsReader final : public QObject
    {
        Q_OBJECT
    public:
        explicit HcSettingsReader(QString Directory,QObject* Parent = nullptr);
        const QJsonObject& Product() const { return product_; }

    signals:
        void changed();

    private:
        void reload();
        QString file_;
        QJsonObject product_;
        QFileSystemWatcher watcher_;
        QTimer timer_;
    };
}
