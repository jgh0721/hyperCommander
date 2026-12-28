#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/document/documentRecovery.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QFile>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <vector>

namespace hc::document
{
    storage::Error RecoveryWriteFailure(const QFileDevice& File, const char* Code);
    struct RecoveryTextLimits
    {
        // Smaller texts keep the single JSON record.
        qint64 minimum_ = 8LL * 1024 * 1024;
        // A failed record is tried again after the first interval, which doubles up to the last one.
        int retryFirstMs_ = 500, retryLastMs_ = 60 * 1000;
        // Tests lower the limits; the product never changes them.
        static RecoveryTextLimits& Current()
        {
            static RecoveryTextLimits Instance;
            return Instance;
        }
    };

    /// A text as parts of a base text plus the text inserted since.
    struct RecoveryEdits
    {
        std::vector<TextSnapshot::Section> sections_;
        // Views into the text that was described, in the order of the inserted sections.
        std::vector<std::string_view> inserted_;
        std::uint64_t insertedBytes_ = 0, textBytes_ = 0;
        std::uint64_t FileBytes() const;
    };

    /// The text the records of one document refer to, and the file that keeps it.
    class RecoveryTextBase
    {
    public:
        RecoveryTextBase(const QString& DocumentId, TextSnapshot Text, std::optional<RecoveryOriginal> Original);
        const QString& Name() const { return name_; }
        const TextSnapshot& Text() const { return text_; }
        const std::optional<RecoveryOriginal>& Original() const { return original_; }
        RecoveryEdits Describe(const TextSnapshot& Text) const;
        bool Stored() const { return stored_; }
        /// Writes the file unless it exists, reads it back and keeps it open, so that no process can delete it
        /// while this document may still refer to it. Waits for a write that is already running.
        storage::Result<storage::Unit> Write(const QString& Root, std::stop_token Stop);
        /// Lets go of the file.
        void Release();
    private:
        struct Range { const void* source_; std::size_t offset_, size_, position_; };
        QString name_;
        TextSnapshot text_;
        std::optional<RecoveryOriginal> original_;
        std::vector<Range> ranges_;     // by source and offset
        std::mutex writing_;
        std::atomic<bool> stored_ = false;
        QFile hold_;
    };

    class RecoveryTextState
    {
    public:
        /// The document closes: a base file that is still being written is not needed any more. Does not wait.
        void Cancel() { stop_.request_stop(); }
        /// Cancels, waits for a running write and lets go of the file.
        void Close();
        /// True until the first record of a large text.
        bool Empty() const { return !base(); }
        /// False while records depend on the original file because the base file is not written yet.
        bool Complete() const;
    private:
        friend class DocumentRecoveryStore;
        // Null before the first record.
        std::shared_ptr<RecoveryTextBase> base() const;
        void setBase(std::shared_ptr<RecoveryTextBase> Base);
        mutable std::mutex mutex_;
        std::shared_ptr<RecoveryTextBase> base_;
        std::stop_source stop_;
    };

    // File formats. Each function reports a storage::Error and never leaves a partial file under the final name.
    storage::Result<storage::Unit> WriteRecoveryBase(const QString& Path, const TextSnapshot& Text, std::stop_token Stop);
    /// Passes the base text to Sink in order and checks its size, checksum and end mark.
    storage::Result<storage::Unit> ReadRecoveryBase(const QString& Path, std::uint64_t Bytes,
        const std::function<bool(QByteArrayView)>& Sink, const storage::OperationContext& Context);
    /// Part of the base text, reading only the blocks it needs. Empty when the file is unusable.
    QByteArray ReadRecoveryBaseRange(const QString& Path, std::uint64_t Offset, qsizetype Count);
    /// Returns the SHA-256 of the file.
    storage::Result<QByteArray> WriteRecoveryEdits(const QString& Path, const RecoveryEdits& Edits);
    struct RecoveryEditsFile
    {
        std::vector<TextSnapshot::Section> sections_;
        std::uint64_t insertedBytes_ = 0, textBytes_ = 0;
    };
    /// Checks the whole file against Sha256 and every section against BaseBytes. Inserted receives the inserted text.
    storage::Result<RecoveryEditsFile> ReadRecoveryEdits(const QString& Path, const QByteArray& Sha256, std::uint64_t BaseBytes,
        const std::function<bool(QByteArrayView)>& Inserted, const storage::OperationContext& Context);
    /// The first Limit bytes of a record's text, reading only the beginning of its files.
    QByteArray ReadRecoveryStart(const QString& Root, const RecoveryTextFiles& Files, qsizetype Limit);
    /// The complete text of a record, mapped from a scratch file.
    storage::Result<TextSnapshot> ReadRecoveryText(const QString& Root, const RecoverySnapshot& Record, const storage::OperationContext& Context);
    /// Whether the file still has the recorded size and modification time.
    bool RecoveryOriginalPresent(const RecoveryOriginal& Original);
}
