#pragma once
#include <QJsonArray>
namespace hc::video
{
    // Only the host owns the store. Use a stable file key captured at Open.
    class ResumeStore
    {
      public:
        explicit ResumeStore(const QString &Config);
        static QString FileKey(const QString &Path);
        qint64 Lookup(const QString &Key) const;
        void Save(const QString &Key, qint64 PositionMs, qint64 DurationMs);

      private:
        QString file_;
        QJsonArray entries_;
    };
} // namespace hc::video
