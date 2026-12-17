#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QMap>
#include <memory>
#include <optional>

namespace hc::tag
{
    enum class TagEngine { Heif, Chromaprint };

    struct EngineApproval {
        QString path_, owner_;
        QByteArray sha256_;
        using Dependencies=QMap<QString,QByteArray>;
        Dependencies dependencies_;
        static std::optional<EngineApproval> Review(const QString& Path);
        static bool Eligible(const QString& Owner, const QString& User, bool Service);
        static bool Save(const QString& Path, const QByteArray& ReviewedHash,const Dependencies& Dependencies={});
        static bool SaveChanges(const std::optional<EngineApproval>& Heif, const std::optional<EngineApproval>& Chromaprint);
        static EngineApproval Current(TagEngine Engine=TagEngine::Heif);
        QJsonObject Encode() const;
        static EngineApproval Decode(const QJsonObject& Value);
    };

    using HeifApproval = EngineApproval;

    // Hold path and file leases until after FreeLibrary, including the approved dependencies.
    class EngineLibrary final {
    public:
        EngineLibrary();
        ~EngineLibrary();
        bool Load(const QString& Path, const QByteArray& Hash, const EngineApproval* Replacement=nullptr);
        uintptr_t NativeModule() const;
    private:
        struct State;
        std::unique_ptr<State> state_;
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
        bool load(const QString& Path, const QByteArray& Hash,const EngineApproval* Approved=nullptr);
        std::unique_ptr<Library> library_;
        bool replacement_;
    };
}
