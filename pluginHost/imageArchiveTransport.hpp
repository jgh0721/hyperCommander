#pragma once
#include "commonLibs/plugins/archiveBackend.hpp"
#include <QJsonObject>
namespace hc::plugins
{
enum class ImageArchiveKind { None, SevenZip, Iso, AlzEgg };
ImageArchiveKind ImageArchiveKindForPath(const QString &Path);
std::shared_ptr<IArchiveBackend> MakeBuiltinImageArchiveBackend(ImageArchiveKind Kind, storage::PasswordPrompt Prompt);
void ConfigureImagePreviewRead(storage::OperationContext &Context);

struct ImageArchiveReply
{
    QJsonObject json_;
    QByteArray bytes_;
};
storage::Result<ImageArchiveReply> CallImageArchive(const QJsonObject &Endpoint, QJsonObject Request,
                                                    storage::OperationContext Context = {});
std::shared_ptr<IArchiveBackend> MakeImageArchiveClient(QJsonObject Endpoint);
} // namespace hc::plugins
