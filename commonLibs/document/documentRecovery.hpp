#pragma once
#include "documentTypes.hpp"

namespace hc::document
{
    inline constexpr std::uint32_t RecoveryEngineSchema = 1;
    // Recovery text is lossless UTF-8, independent of the selected save encoding.
    struct TextRecoveryState
    {
        std::string encoding_ = "UTF-8", lineEnding_ = "LF", baselineSha256_;
        bool bom_ = false, untitled_ = false;
        std::int64_t anchor_ = 0, caret_ = 0, firstLine_ = 0, xOffset_ = 0;
        // Wrapped row of firstLine_ shown at the top (word wrap keeps the exact scroll position).
        std::int64_t firstSubLine_ = 0;
        // Restored copies take this extension so the view (text or Markdown) survives: txt · md · markdown.
        std::string suffix_ = "txt";
        // "새 문서 N" of an untitled document; 0 when none was recorded.
        std::int64_t untitledNumber_ = 0;
    };
    // The file a text was read from. It stands in for the text only while it is still exactly this file.
    struct RecoveryOriginal
    {
        std::string path_, sha256_, encoding_ = "UTF-8";
        bool bom_ = false;
        std::uint64_t size_ = 0;
        std::int64_t modifiedUtcMs_ = 0;
        // As read, before any edit.
        TextSnapshot text_;
    };
    // Files of a large text (schema 5): a compressed base text shared by several records, and per record the parts
    // of the base that remain plus the inserted text. Names are relative to the store.
    struct RecoveryTextFiles
    {
        std::string edits_, base_;
        std::uint64_t editsBytes_ = 0, textBytes_ = 0, baseBytes_ = 0;
        // ContentHash() of the complete text.
        std::uint64_t textHash_ = 0;
        // Where the base text also is while the base file does not exist yet; text_ is empty here.
        std::optional<RecoveryOriginal> original_;
    };
    // What one open document keeps between its records (recoveryTextFiles.hpp).
    class RecoveryTextState;
    struct RecoverySnapshot
    {
        DocumentSnapshot document_;
        std::string viewId_ = "text", bytes_, checksum_, snapshotPath_;
        std::int64_t utcMs_ = 0;
        // ExternalModel requires a native-validated model snapshot, never bytes
        // alone. These pins describe recovery compatibility, not write authority.
        std::string bundleSha256_, format_;
        std::uint32_t engineSchema_ = 0;
        std::optional<TextRecoveryState> text_;
        std::string ownerWindow_;
        // A text document hands over its snapshot instead of bytes_.
        std::optional<TextSnapshot> native_;
        // Encoding of native_. A record without text_ restores the encoded bytes.
        std::string nativeEncoding_ = "UTF-8";
        bool nativeBom_ = false;
        std::optional<RecoveryOriginal> original_;
        std::shared_ptr<RecoveryTextState> textState_;
        // Set when Read() or List() found a large text: bytes_ is empty and only Restore() reads the text.
        std::optional<RecoveryTextFiles> files_;
        // Restore() used the generation before this one because this one is damaged.
        bool olderGeneration_ = false;
    };
    class IRecoveryStore
    {
    public:
        virtual ~IRecoveryStore() = default;
        virtual storage::Result<RecoverySnapshot> Store(RecoverySnapshot Snapshot) = 0;
        virtual storage::Result<std::vector<RecoverySnapshot>> List() = 0;
        virtual storage::Result<RecoverySnapshot> Read(const std::string& Path) = 0;
        virtual storage::Result<storage::Unit> Remove(const DocumentId& Id, std::uint64_t ThroughRevision) = 0;
    };
}
