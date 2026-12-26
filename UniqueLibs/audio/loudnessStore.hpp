#pragma once
#include <QString>
#include <optional>

namespace hc::audio
{
    struct StoredLoudness
    {
        double lufs_ = 0;
        bool   estimated_ = false;
    };

    class LoudnessStore
    {
    public:
        static QString DefaultPath();
        explicit LoudnessStore( const QString& DatabasePath = DefaultPath() ) : path_( DatabasePath ) {}

        std::optional<StoredLoudness> Find( const QString& Path, qint64 BeginMs, qint64 EndMs, qint64 Size, qint64 ModifiedMs ) const;
        bool Put( const QString& Path, qint64 BeginMs, qint64 EndMs, qint64 Size, qint64 ModifiedMs, StoredLoudness Value ) const;
        int Count() const;
        bool Clear() const;

    private:
        QString path_;
    };
}
