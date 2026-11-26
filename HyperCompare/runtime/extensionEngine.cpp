#include "stdafx.h"
#include "extensionEngine.hpp"
#include "binarySession.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "engineRegistry.hpp"
#include "session.hpp"
#include "workerHost.hpp"
#include "nativeArchive.hpp"
#include "controllerMemory.hpp"
#include <Windows.h>
#include <QCryptographicHash>

namespace hc::compare
{
    namespace
    {
        template<class T> T checked(storage::Result<T> Value)
        { if (!Value.HasValue()) throw Failure(Value.Failure().code_); return std::move(Value.Value()); }
        void compareBinary(const Request& Input, Result& Value, const Budget& Limits)
        {
            if (Input.mode_ == "merge" || !Input.output_.isEmpty()) throw Failure("BinaryMergeUnsupported");
            if (!Input.base_.isEmpty() || !Input.file3_.isEmpty()) throw Failure("BinaryThreeUnsupported");
            if (!Input.headless_ || Input.hex_) {
                Value.binary_ = Input.binaryProgress_
                    ? CompareBinaryFiles({Input.file1_, Input.file2_}, Input.hexAlignment_, Limits, *Input.binaryProgress_)
                    : CompareBinary({OpenBinary(Input.file1_, Limits), OpenBinary(Input.file2_, Limits)}, Input.hexAlignment_, Limits);
                Value.extension_ = Value.binary_->Json(); Value.operation_ = "compare-binary";
                Value.exitCode_ = Value.binary_->changeCount_ ? 1 : 0; Value.outcome_ = Value.exitCode_ ? "Different" : "Equal"; return;
            }
            const auto Reservation = ProcessControllerMemory()->ReserveController(8 * 1024 * 1024);
            storage::OperationContext Context; Context.deadline_ = Limits.deadline_; Context.workerRead_ = true; Context.denyConcurrentMutation_ = true;
            std::array<std::shared_ptr<storage::IStorageProvider>, 2> Readers;
            std::array<std::shared_ptr<storage::IReadStream>, 2> Streams;
            std::array<storage::EntrySnapshot, 2> Entries;
            const std::array<QString, 2> Paths{Input.file1_, Input.file2_};
            std::array<QCryptographicHash, 2> Hashes{QCryptographicHash(QCryptographicHash::Sha256), QCryptographicHash(QCryptographicHash::Sha256)};
            std::array<bool, 2> Eof{}; std::array<std::uint64_t, 2> Sizes{};
            for (int Side = 0; Side < 2; ++Side) {
                const storage::Locator At{Paths[Side].startsWith("//") || Paths[Side].startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Paths[Side].toUtf8().toStdString()};
                Readers[Side] = storage::MakeNativeReadProvider(At.kind_);
                Entries[Side] = checked(Readers[Side]->Resolve(At, Context).get());
                if (Entries[Side].directory_ || (Entries[Side].attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) throw Failure("BinaryExpectedRegularFile");
                Streams[Side] = checked(Readers[Side]->OpenRead(Entries[Side].id_, Context).get());
            }
            QJsonArray Ranges; std::uint64_t Offset = 0, Different = 0, RangeCount = 0, RangeStart = 0, RangeLength = 0;
            QByteArray LeftSample, RightSample;
            const auto FinishRange = [&] {
                if (!RangeLength) return;
                ++RangeCount;
                if (Ranges.size() < 4096) Ranges.append(QJsonObject{{"offset", QString::number(RangeStart)}, {"length", QString::number(RangeLength)},
                    {"leftHex", QString::fromLatin1(LeftSample.toHex(' '))}, {"rightHex", QString::fromLatin1(RightSample.toHex(' '))}});
                RangeLength = 0; LeftSample.clear(); RightSample.clear();
            };
            for (;;) {
                Limits.Check(); std::array<QByteArray, 2> Blocks;
                for (int Side = 0; Side < 2; ++Side) {
                    while (!Eof[Side] && Blocks[Side].size() < 1024 * 1024) {
                        Limits.Check(); const auto Count = 1024 * 1024 - Blocks[Side].size();
                        const auto Chunk = checked(Streams[Side]->Read(Count, Context).get());
                        if (Chunk.bytes_.size() > size_t(Count) || (Chunk.bytes_.empty() && !Chunk.eof_)) throw Failure("ReadMadeNoProgress");
                        const QByteArrayView Bytes(reinterpret_cast<const char*>(Chunk.bytes_.data()), qsizetype(Chunk.bytes_.size()));
                        Hashes[Side].addData(Bytes); Blocks[Side].append(Bytes.data(), Bytes.size());
                        Sizes[Side] += Chunk.bytes_.size(); Eof[Side] = Chunk.eof_;
                        if (Sizes[Side] > Entries[Side].size_) throw Failure("ChangedDuringRead");
                    }
                }
                const auto Count = std::max(Blocks[0].size(), Blocks[1].size()); if (!Count) break;
                if (Blocks[0] == Blocks[1]) FinishRange();
                else for (qsizetype Index = 0; Index < Count; ++Index) {
                    if ((Index & 65535) == 0) Limits.Check();
                    if (Index < Blocks[0].size() && Index < Blocks[1].size() && Blocks[0][Index] == Blocks[1][Index]) { FinishRange(); continue; }
                    if (!RangeLength) RangeStart = Offset + Index;
                    if (RangeLength < 32) {
                        if (Index < Blocks[0].size()) LeftSample += Blocks[0][Index];
                        if (Index < Blocks[1].size()) RightSample += Blocks[1][Index];
                    }
                    ++RangeLength; ++Different;
                }
                Offset += Count;
            }
            FinishRange(); QJsonArray Documents;
            for (int Side = 0; Side < 2; ++Side) {
                Limits.Check(); const auto After = checked(Readers[Side]->Stat(Entries[Side].id_, Context).get());
                if (Sizes[Side] != Entries[Side].size_ || After.id_.revision_ != Entries[Side].id_.revision_) throw Failure("ChangedDuringRead");
                Documents.append(QJsonObject{{"path", Paths[Side]}, {"size", QString::number(Sizes[Side])}, {"sha256", QString::fromLatin1(Hashes[Side].result().toHex())}});
            }
            Value.operation_ = "compare-binary"; Value.exitCode_ = Different ? 1 : 0; Value.outcome_ = Different ? "Different" : "Equal";
            Value.extension_ = {{"engine", "binary.streaming"}, {"payloadSchema", "binary.offset.v1"}, {"scopeComplete", true},
                {"documents", Documents}, {"differentBytes", QString::number(Different)}, {"rangeCount", QString::number(RangeCount)},
                {"rangesComplete", RangeCount == std::uint64_t(Ranges.size())}, {"ranges", Ranges}};
        }
        struct Extension { QString format_, engine_, schema_, operation_, validation_; };
        const std::vector<Extension>& extensions()
        { static const std::vector<Extension> entries{{"png", "image.png", "image.rgba.v1", "compare-image", "full-png-decode"},
            {{}, "image.qt", "image.rgba.v1", "compare-image", "first-or-primary-frame-decode"},
            {"zip", "container.zip", "archive.entries.v1", "compare-archive", "all-zip-entries-verified"},
            {"docx", "office.docx", "office.paragraphs.v1", "compare-document", "docx-main-body-and-part-bytes"}}; return entries; }
        const Extension* extension(const QString& Format)
        {
            for (const auto& entry : extensions())
                if (entry.format_ == Format || (entry.engine_ == "image.qt" && IsImageComparisonFormat(Format))) return &entry;
            return nullptr;
        }
        QJsonObject run(const Extension& Engine, const QVector<Snapshot>& Inputs, bool Raster, const Budget& Limits,
            const std::shared_ptr<ComparisonPreviewChannel>& Preview = {}, const QStringList& Formats = {})
        {
            QJsonArray resources; for (const auto& input : Inputs) resources.append(QString::fromLatin1(input.raw_.toBase64()));
            WorkerPolicy policy; policy.timeoutMs_ = 5000; policy.memoryBytes_ = 512 * 1024 * 1024;
            policy.requestBytes_ = policy.responseBytes_ = 48 * 1024 * 1024;
            WorkerProgress progress;
            if (Preview) progress = [Preview](const QJsonObject& Frame) { Preview->ApplyWorkerFrame(Frame); };
            auto result = RunWorker(Engine.engine_, {{"resources", resources}, {"raster", Raster},
                {"formats", QJsonArray::fromStringList(Formats)}}, Limits, policy, progress);
            if (result["status"] != "Complete") throw Failure(result["reason"].toString("ExtensionWorkerFailed").toStdString());
            const auto documents = result["documents"].toArray();
            if (documents.size() != Inputs.size() || result["payloadSchema"] != Engine.schema_) throw Failure("ExtensionProtocol");
            for (int i = 0; i < documents.size(); ++i)
            {
                const auto document = documents[i].toObject();
                if (document["rawSha256"].toString() != QString::fromLatin1(QCryptographicHash::hash(Inputs[i].raw_, QCryptographicHash::Sha256).toHex())) throw Failure("ExtensionProtocol");
                if (Engine.schema_ == "image.rgba.v1")
                {
                    const auto width = document["width"].toInt(), height = document["height"].toInt();
                    const auto displayWidth = document["rasterWidth"].toInt(width), displayHeight = document["rasterHeight"].toInt(height);
                    if (document["format"] != Formats.value(i) || width <= 0 || height <= 0 || width > imageDimensionLimit || height > imageDimensionLimit ||
                        qint64(width) * height > (Formats.value(i) == "png" ? imageRasterLimit : imagePixelLimit)) throw Failure("ExtensionProtocol");
                    if (Raster && (displayWidth <= 0 || displayHeight <= 0 || displayWidth > width || displayHeight > height ||
                        qint64(displayWidth) * displayHeight > imageRasterLimit ||
                        document["rgba"].toString().size() != ((qint64(displayWidth) * displayHeight * 4 + 2) / 3) * 4)) throw Failure("ExtensionProtocol");
                }
                else if (document["entryCount"].toInt(-1) < 0 || document["entryCount"].toInt() > 10000 || result["entries"].toArray().size() > 20000) throw Failure("ExtensionProtocol");
                if (Engine.schema_ == "office.paragraphs.v1")
                {
                    const auto paragraphs = document["paragraphs"].toArray(); if (paragraphs.size() > 50000) throw Failure("ExtensionProtocol");
                    qsizetype units = 0; for (const auto& value : paragraphs) { const auto text = value.toObject()["text"].toString(); units += text.size(); if (text.size() > 256 * 1024 || units > 4 * 1024 * 1024) throw Failure("ExtensionProtocol"); }
                }
            }
            if (Engine.schema_ == "office.paragraphs.v1" && documents.size() == 2)
            {
                const auto left = documents[0].toObject()["paragraphs"].toArray().size(), right = documents[1].toObject()["paragraphs"].toArray().size(); int previousLeft = 0, previousRight = 0;
                for (const auto& value : result["changes"].toArray())
                {
                    const auto edit = value.toObject(); const int begin = edit["begin"].toInt(-1), end = edit["end"].toInt(-1), otherBegin = edit["otherBegin"].toInt(-1), otherEnd = edit["otherEnd"].toInt(-1);
                    if (begin < previousLeft || end < begin || end > left || otherBegin < previousRight || otherEnd < otherBegin || otherEnd > right || begin - previousLeft != otherBegin - previousRight) throw Failure("ExtensionProtocol");
                    previousLeft = end; previousRight = otherEnd;
                }
                if (left - previousLeft != right - previousRight) throw Failure("ExtensionProtocol");
            }
            return result;
        }
    }
    QJsonObject ProbeExtension(const QString& Format, const Snapshot& Input, const Budget& Limits)
    {
        if (Format == "7z" || Format == "rar") { const auto result = RunArchiveWorker({Input}, {}, {}, Limits); return {{"validation", "all-archive-ordinal-streams-verified"}, {"document", result["documents"].toArray()[0]}}; }
        const auto* entry = extension(Format); if (!entry) throw Failure("NoRegisteredEngine");
        const auto result = run(*entry, {Input}, false, Limits, {}, {Format});
        auto document = result["documents"].toArray()[0].toObject();
        if (entry->schema_ == "office.paragraphs.v1") { document["paragraphCount"] = document["paragraphs"].toArray().size(); document.remove("paragraphs"); }
        return {{"validation", entry->validation_}, {"document", document}};
    }
    bool TryExtensionComparison(const Request& Input, Result& Value, const Budget& Limits, bool Save)
    {
        if (Input.hex_) { compareBinary(Input, Value, Limits); return true; }
        const auto format = InspectResourceFormat(Input.file1_, Limits);
        if (InputEncoding(Input, 0).isEmpty() && InputEncoding(Input, 1).isEmpty()
            && (format == "binary" || (format == "text" && InspectResourceFormat(Input.file2_, Limits) == "binary"))) {
            compareBinary(Input, Value, Limits); return true;
        }
        if (QStringList{"zip", "7z", "rar"}.contains(format)) {
            if (Input.archiveEngine_ != "zip") return TryArchiveComparison(Input, Value, Limits, Save, format);
            if (format != "zip" || Input.mode_ == "merge" || !Input.archiveMembers_[0].isEmpty() || !Input.archiveMembers_[1].isEmpty() || !Input.archivePasswordFiles_[0].isEmpty() || !Input.archivePasswordFiles_[1].isEmpty()) throw Failure("ArchiveLegacyOptionsUnsupported");
        }
        const auto* entry = extension(format); if (!entry) return false;
        const auto* descriptor = FindComparisonEngine(format); if (!descriptor) throw Failure("NoRegisteredEngine");
        if (Input.mode_ == "merge" || !Input.output_.isEmpty()) throw Failure("ExtensionMergeUnsupported");
        if (!Input.base_.isEmpty() || !Input.file3_.isEmpty()) throw Failure("ExtensionThreeUnsupported");
        const auto RightFormat = InspectResourceFormat(Input.file2_, Limits);
        if (RightFormat != format) {
            if (!IsImageComparisonFormat(format) || !IsImageComparisonFormat(RightFormat)) throw Failure("MixedInputFormats");
            if (format == "png") entry = extension(RightFormat);
        }
        Value.operation_ = entry->operation_;
        for (const auto& path : {Input.file1_, Input.file2_}) Value.inputs_.append(ReadFileSnapshot(path, descriptor->maxInputBytes_, Limits));
        Value.extension_ = run(*entry, Value.inputs_, !Input.headless_, Limits, Input.preview_, {format, RightFormat});
        const bool equal = Value.inputs_[0].raw_ == Value.inputs_[1].raw_;
        if (entry->schema_ == "image.rgba.v1")
        {
            const auto pairs = Value.extension_["pairs"].toArray(); if (pairs.size() != 1) throw Failure("ExtensionProtocol");
            const auto pair = pairs[0].toObject(); const auto count = pair["differentPixels"].toInteger(-1);
            if (count < 0 || count > 2 * imagePixelLimit || pair["rawEqual"].toBool() != equal || pair["pixelEqual"].toBool() != (count == 0)) throw Failure("ExtensionProtocol");
        }
        else if (Value.extension_["rawEqual"].toBool() != equal) throw Failure("ExtensionProtocol");
        Value.exitCode_ = equal ? 0 : 1; Value.outcome_ = equal ? "Equal" : "Different";
        return true;
    }
}
