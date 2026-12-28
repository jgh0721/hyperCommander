#pragma once
#include "pluginProcess.hpp"
#include "UniqueLibs/document/documentHostBroker.hpp"
#include <QSet>
#include <map>
#include <functional>
namespace hc::plugins
{
    class ImageArchiveBroker;
    // One worker owns the negotiated workspace and all of its source leases.
    class DocumentViewerClient final
    {
    public:
        using Channel = std::function<storage::Result<QJsonObject>(QJsonObject, storage::OperationContext)>;
        explicit DocumentViewerClient(Channel Transport) : channel_(std::move(Transport)) {}
        explicit DocumentViewerClient(PluginProcess& Host, bool Panel = false) : channel_([&Host](QJsonObject Request, storage::OperationContext Context) {
            return Host.ViewerCall(WireKind::DocumentCommand, std::move(Request), std::move(Context));
        }), panel_(Panel) {}
        storage::Result<storage::Unit> Hello(storage::OperationContext Context);
        storage::Result<QJsonObject> Call(QString Type, QJsonObject Payload = {}, QString Document = {}, QString Generation = {}, storage::OperationContext Context = {});
        storage::Result<QJsonObject> Execute(QJsonObject Request, storage::OperationContext Context = {});
        storage::Result<QJsonObject> Poll(storage::OperationContext Context, storage::IMaterializer* Materializer, ImageArchiveBroker* Archives);
        QString Bind(const std::shared_ptr<storage::IContentSource>& Source, std::shared_ptr<storage::IWritableStorage> Writer,
            storage::ProviderContentSource::ArchiveWriteback Writeback, std::shared_ptr<storage::IMaterializedFileLease> Lease, QByteArray Hash, bool EnableArchiveNavigation);
        bool HasArchiveFolder(const QString& Token) const { return archiveImages_.contains(Token); }
        void Close() { broker_.Close(); }
        bool ViewerSessions() const { return viewerSessions_; }
        bool NetworkSessions() const { return viewerSessions_ && networkSessions_; }
    private:
        struct ArchiveFolder {
            std::shared_ptr<storage::IStorageProvider> provider_;
            storage::Locator location_;
            bool books_ = false;
            std::optional<std::vector<storage::EntrySnapshot>> images_;
        };
        struct ArchiveImage {
            std::shared_ptr<ArchiveFolder> folder_;
            storage::ResourceId id_;
        };
        storage::Result<QJsonObject> prepareArchiveImage(const QString& Token, int Direction, storage::IMaterializer& Materializer,
            storage::OperationContext Context);

        Channel channel_;
        bool panel_ = false;
        QSet<QString> imageExtensions_;
        std::map<QString, ArchiveImage> archiveImages_;
        document::DocumentHostBroker broker_;
        QString workspace_;
        quint64 sequence_ = 0;
        bool viewerSessions_ = false, networkSessions_ = false;
        QJsonObject state_;
    };
}
