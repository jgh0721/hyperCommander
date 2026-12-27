#pragma once
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include "commonLibs/document/documentTypes.hpp"
#include "documentTextCodec.hpp"
#include "commonLibs/document/documentRecovery.hpp"
#include <QByteArray>
#include <QString>
#include <QImage>
#include <QJsonObject>

class QTemporaryFile;
namespace hc::text { class TextDocumentLoader; class LineParts; }

namespace hc::document
{
    // Captured on the GUI owner; called only by a worker, without live widgets.
    using DocumentEncoder = std::function<storage::Result<QByteArray>(storage::OperationContext)>;
    struct ImageBook;
    // Geometry of the current remote page. No original bytes enter the viewer process.
    struct PeerSheet
    {
        QSize original_;
        int pages_ = 0, page_ = 0;
        QString text_;
        QVector<QRectF> boxes_;
        bool pdf_ = false;
    };
    struct TextInput
    {
        QString path_, text_;
        QJsonObject video_;
        QByteArray hash_, bytes_, utf8_;
        std::optional<TextSnapshot> textSnapshot_;
        qsizetype utf16Count_ = -1;
        // A large text arrives in an editor document that the reading thread filled.
        std::shared_ptr<hc::text::TextDocumentLoader> loaded_;
        // Set when loaded_ shows long lines in parts (read-only); longestLine_ is then the real length.
        std::shared_ptr<hc::text::LineParts> parts_;
        qint64 longestLine_ = 0;
        // Only the beginning was read; the size of the whole file.
        qint64 prefixTotal_ = -1;
        QImage image_;
        std::shared_ptr<PeerSheet> sheet_;
        bool partialImage_ = false;
        std::shared_ptr<QTemporaryFile> pdfBacking_;
        QSize deferredOriginalSize_;
        std::shared_ptr<ImageBook> book_;
        QString viewId_ = "text", encoding_ = "UTF-8";
        bool bom_ = false;
        // How encoding_ was chosen (text only): detected, or named by "다른 인코딩으로 다시 읽기".
        TextDetection detection_ = TextDetection::Explicit;
        QString eol_ = "CRLF";
        storage::EntrySnapshot source_;
        std::optional<SourceIdentity> recoveryOrigin_;
        std::optional<RecoverySnapshot> recoveryRecord_;
        // The text of a record with native_; the rest of this input then describes the original.
        std::shared_ptr<hc::text::TextDocumentLoader> recovered_;
        qsizetype recoveredUtf16Count_ = -1;
        bool recoveryOriginalMatched_ = false;
    };
    struct LocalSaveResult
    {
        storage::WriteReceipt receipt_;
        storage::EntrySnapshot source_;
        QByteArray hash_;
    };
    struct LargeTextOptions
    {
        LargeTextOptions(bool Confirm = false) : confirm_(Confirm) {}
        // Fail with document-large-text-confirmation instead of reading a large text the user did not confirm.
        bool confirm_;
        // Read only the beginning of a large text.
        bool prefix_ = false;
        // Keep lines above the display limit in one piece, up to the longest line that stays editable.
        bool longLines_ = false;
    };
    storage::Result<TextInput> ReadDocumentFile(const QString& Path, storage::OperationContext Context = {}, bool Unlimited = false, std::function<void(QImage)> Preview = {}, QSize PreviewBounds = {1024,1024}, std::function<void(QString)> TextPreview = {}, QJsonObject ReadPrefix = {}, bool DeferOriginal = false, const QString& Encoding = {}, LargeTextOptions Large = {});
    storage::Result<TextInput> ReadTextFile(const QString& Path, storage::OperationContext Context = {});
    // Decodes Input.bytes_ (detected when Encoding is empty) into text_, encoding_, bom_ and eol_.
    storage::Result<TextInput> DecodeTextInput(TextInput Input, const QString& Encoding = {});
    storage::Result<LocalSaveResult> SaveTextFile(const QString& Path, const QByteArray& Bytes,
        storage::DestinationExpectation Expected, const QByteArray& ExpectedHash,
        storage::OperationContext Context = {}, bool Image = false, bool Unlimited = false, bool InspectOverwrite = false);
    storage::Result<LocalSaveResult> SaveTextFile(const QString& Path, const TextSnapshot& Snapshot,
        storage::DestinationExpectation Expected, const QByteArray& ExpectedHash,
        storage::OperationContext Context = {}, bool InspectOverwrite = false);
    QByteArray EncodeText(const QString& Text, bool Bom, const QString& Eol);
}
