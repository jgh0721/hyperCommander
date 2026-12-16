#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QMap>
#include <memory>
#include <optional>

namespace hc::tag
{
    struct HeifApproval {
        QString path_, owner_;
        QByteArray sha256_;
        using Dependencies=QMap<QString,QByteArray>;
        Dependencies dependencies_;
        static std::optional<HeifApproval> Review(const QString& Path);
        static bool Eligible(const QString& Owner, const QString& User, bool Service);
        static bool Save(const QString& Path, const QByteArray& ReviewedHash,const Dependencies& Dependencies={});
        static HeifApproval Current();
        QJsonObject Encode() const;
        static HeifApproval Decode(const QJsonObject& Value);
    };

    struct HeifMetadata {
        int width_ = 0, height_ = 0;
    };

    class HeifModule final {
    public:
        ~HeifModule();
        static std::unique_ptr<HeifModule> Open(const QString& PinnedPath, const QByteArray& PinnedHash,
            const HeifApproval& Approved = {});
        bool Replacement() const { return replacement_; }
        uintptr_t NativeModule() const;
        bool HasDecoder() const;
        QString Version() const;
        std::optional<HeifMetadata> Read(QByteArrayView Bytes) const;
    private:
        struct Library;
        explicit HeifModule(bool Replacement);
        bool load(const QString& Path, const QByteArray& Hash,const HeifApproval::Dependencies& Approved={});
        std::unique_ptr<Library> library_;
        bool replacement_;
    };
}
