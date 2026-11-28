#pragma once

#include <QCryptographicHash>
#include <QIODevice>
#include <optional>
#include <stdexcept>
#ifdef Q_OS_WIN
#include "../win/cngSha256.hpp"
#endif

namespace hc::crypto
{
    class Sha256 final
    {
    public:
        static constexpr int Length = 32;

        Sha256() { Reset(); }

        static QByteArray Hash(QByteArrayView Bytes)
        {
#ifdef Q_OS_WIN
            CngSha256::Digest Digest;
            if (CngSha256::Hash(Bytes.data(), size_t(Bytes.size()), Digest)) return bytes(Digest);
#endif
            return QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256);
        }

        void Reset()
        {
            digest_.clear();
#ifdef Q_OS_WIN
            if (native_.Start()) {
                software_.reset();
                return;
            }
#endif
            software_.emplace(QCryptographicHash::Sha256);
        }

        void AddData(QByteArrayView Bytes)
        {
            digest_.clear();
            if (software_) software_->addData(Bytes);
#ifdef Q_OS_WIN
            else if (!native_.Add(Bytes.data(), size_t(Bytes.size())))
                throw std::runtime_error("SHA-256 update failed");
#endif
        }

        bool AddData(QIODevice* Device)
        {
            if (!Device || !Device->isReadable()) return false;
            char Buffer[16 * 1024];
            qint64 Count;
            while ((Count = Device->read(Buffer, sizeof(Buffer))) > 0)
                AddData(QByteArrayView(Buffer, Count));
            return Count == 0 && Device->atEnd();
        }

        QByteArray Result() const
        {
#ifdef Q_OS_WIN
            if (!software_) {
                if (!digest_.isEmpty()) return digest_;
                CngSha256::Digest Digest;
                if (!native_.Snapshot(Digest)) throw std::runtime_error("SHA-256 result failed");
                digest_ = bytes(Digest);
                return digest_;
            }
#endif
            return software_->result();
        }

    private:
#ifdef Q_OS_WIN
        static QByteArray bytes(const CngSha256::Digest& Digest)
        {
            return QByteArray(reinterpret_cast<const char*>(Digest.data()), qsizetype(Digest.size()));
        }
        CngSha256 native_;
#endif
        mutable QByteArray digest_;
        std::optional<QCryptographicHash> software_;
    };
}
