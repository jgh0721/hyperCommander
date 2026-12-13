#include "stdafx.h"
#include "engineRegistry.hpp"
#include "session.hpp"
#include "largeText.hpp"
#include "nativeArchive.hpp"
#include "extensionEngine.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/document/imageCodecSupport.hpp"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QtEndian>
#include <Windows.h>

namespace hc::compare
{
    namespace
    {
        const QStringList& additionalImageFormats()
        {
            static const auto formats = [] {
                hc::document::PreloadBundledImageCodecs();
                auto result = hc::document::SupportedImageExtensions();
                result.removeAll("png");
                return result;
            }();
            return formats;
        }
        QString isobmffImageFormat(const QByteArray& Prefix)
        {
            const auto size = qFromBigEndian<quint32>(Prefix.constData());
            bool heif = false, heic = false;
            for (qsizetype offset = 8; offset + 4 <= Prefix.size() && quint64(offset + 4) <= size; offset += 4)
            {
                if (offset == 12) continue;
                const auto brand = QByteArrayView(Prefix).sliced(offset, 4);
                if (brand == "avif" || brand == "avis") return "avif";
                heic |= brand == "heic" || brand == "heix" || brand == "hevc" || brand == "hevx" ||
                    brand == "heis" || brand == "heim" || brand == "hevm" || brand == "hevs";
                heif |= brand == "mif1" || brand == "msf1";
            }
            if (heic) return "heic";
            return heif ? QStringLiteral("heif") : QString{};
        }
    }
    QJsonObject EngineDescriptor::Json() const
    {
        return {{"id", id_}, {"version", version_}, {"kind", kind_}, {"formats", QJsonArray::fromStringList(formats_)},
            {"decoder", decoder_}, {"writer", writer_}, {"view", view_}, {"locationSchema", locationSchema_},
            {"compare", QJsonObject{{"two", compareTwo_}, {"three", compareThree_}, {"independentThree", independentThree_}}},
            {"merge", QJsonObject{{"two", mergeTwo_}, {"base", mergeBase_}}}, {"isolated", isolated_}, {"maxInputBytes", double(maxInputBytes_)}, {"limits", limits_}};
    }
    const std::vector<EngineDescriptor>& RegisteredEngines()
    {
        static const std::vector<EngineDescriptor> engines{
            {"binary.streaming", "1", "comparison", {"binary"}, "native-stream", "native-verified-replace-gui", "hex-paged", "binary.offset.v1", true, false, false, false, false, false, 0,
                {{"windowBytes", 1024 * 1024}, {"maxDisplayedRanges", 4096}, {"guiRangeLimit", "disk-budget"}, {"guiEdit", true}, {"overview", true}, {"hexOverride", "-hex"}, {"alignment", QJsonArray{"none", "fast", "complete"}}}},
            {"text.myers", textEngineVersion, "comparison", {"text"}, "bounded-text-codec", "native-verified-replace", "scintilla-text", "text.bytes.v1", true, true, true, true, true, false, 16 * 1024 * 1024},
            {"directory.native", "2", "comparison", {"directory"}, "native-directory-snapshot", "reviewed-directory-plan", "virtual-directory", "directory.entry.v1", true, true, true, true, true, false, 0},
            {"image.png", "1", "comparison", {"png"}, "qt-png-isolated", {}, "image-rgba", "image.rect.v1", true, false, false, false, false, true, 16 * 1024 * 1024,
                {{"maxPixels", 4 * 1024 * 1024}, {"maxDimension", 8192}, {"maxSampleBits", 8}, {"animation", false}}},
            {"image.qt", "1", "comparison", additionalImageFormats(), "qt-viewer-codecs-isolated", {}, "image-rgba", "image.rect.v1", true, false, false, false, false, true, imageInputLimit,
                {{"maxPixels", imagePixelLimit}, {"maxDimension", imageDimensionLimit}, {"maxDisplayPixels", imageRasterLimit}, {"frameScope", "first-or-primary"}}},
            {"container.zip", "miniz-3.1.2/1", "comparison", {"zip"}, "miniz-memory-isolated", {}, "archive-entries", "archive.entry.v1", true, false, false, false, false, true, 16 * 1024 * 1024,
                {{"maxEntries", 10000}, {"maxEntryBytes", 16 * 1024 * 1024}, {"maxExpandedBytes", 64 * 1024 * 1024}, {"encrypted", false}, {"duplicateNames", false}}},
            {"container.7zip", "26.03/1", "comparison", {"zip", "7z", "rar"}, "7zip-ordinal-stream-isolated", "verified-archive-rewrite", "archive-entries", "archive.entry.v1", true, false, true, false, false, true, archiveCompareLimit,
                {{"maxEntries", 10000}, {"maxEntryBytes", archiveCompareLimit}, {"maxExpandedBytes", archiveCompareLimit}, {"maxWritableInputBytes", archiveEditLimit}, {"maxNestingDepth", 4}, {"writeFormats", QJsonArray{"zip", "7z"}}, {"encrypted", true}, {"duplicateNames", "read-only-ordinal"}}},
            {"source.tree-sitter", "0.27.1/c-0.24.2/cpp-0.23.4/python-0.25.0/csharp-0.23.1", "annotation", {"c", "cpp", "python", "csharp"}, "tree-sitter", {}, "function-relations", "text.bytes.v1", true, true, false, false, true, true, 16 * 1024 * 1024}
            ,{"office.docx", "1", "comparison", {"docx"}, "ooxml-main-body-isolated", {}, "office-paragraphs", "office.paragraph.v1", true, false, false, false, false, true, 16 * 1024 * 1024,
                {{"maxParagraphs", 50000}, {"maxTextUnits", 4 * 1024 * 1024}, {"maxXmlDepth", 256}, {"scopeComplete", false}, {"projection", "main-body-text-v1"}}}
        };
        return engines;
    }
    const EngineDescriptor* FindComparisonEngine(const QString& Format)
    {
        for (const auto& engine : RegisteredEngines()) if (engine.kind_ == "comparison" && engine.formats_.contains(Format)) return &engine;
        return nullptr;
    }
    bool IsImageComparisonFormat(const QString& Format)
    {
        return Format == "png" || additionalImageFormats().contains(Format);
    }
    QString DetectResourceFormat(const QString& Path, const QByteArray& Prefix)
    {
        if (Prefix.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) return "png";
        if (Prefix.startsWith(QByteArray::fromHex("377abcaf271c"))) return "7z";
        if (Prefix.startsWith("Rar!")) return "rar";
        if (Prefix.startsWith(QByteArray::fromHex("ffd8ff"))) return "jpeg";
        if (Prefix.startsWith("GIF87a") || Prefix.startsWith("GIF89a")) return "gif";
        if (Prefix.startsWith("RIFF") && Prefix.mid(8, 4) == "WEBP") return "webp";
        if (Prefix.startsWith(QByteArrayView("II\x2a\0", 4)) || Prefix.startsWith(QByteArrayView("MM\0\x2a", 4))) return "tiff";
        if (Prefix.startsWith(QByteArrayView("8BPS\0\x01", 6))) return "psd";
        if (Prefix.startsWith(QByteArrayView("8BPS\0\x02", 6))) return "psb";
        if (Prefix.startsWith(QByteArrayView("DDS \x7c\0\0\0", 8))) return "dds";
        if (Prefix.size() >= 14 && Prefix.startsWith("qoif")) return "qoi";
        if (Prefix.size() >= 8 && Prefix.startsWith("icns") && Prefix[4] == '\0') return "icns";
        if (Prefix.size() >= 22 && (Prefix.startsWith(QByteArrayView("\0\0\x01\0", 4)) ||
            Prefix.startsWith(QByteArrayView("\0\0\x02\0", 4)))) {
            const auto count = qFromLittleEndian<quint16>(Prefix.constData() + 4);
            // An uncompressed TGA can share the CUR prefix. Require the icon directory.
            if (count && qFromLittleEndian<quint32>(Prefix.constData() + 14) &&
                qFromLittleEndian<quint32>(Prefix.constData() + 18) >= 6u + 16u * count)
                return Prefix[2] == '\x01' ? QStringLiteral("ico") : QStringLiteral("cur");
        }
        if (Prefix.startsWith(QByteArrayView("\0\0\0\x0c" "JXL \x0d\x0a\x87\x0a", 12)) || Prefix.startsWith(QByteArrayView("\xff\x0a", 2))) return "jxl";
        if (Prefix.startsWith(QByteArrayView("\0\0\0\x0c" "jP  \x0d\x0a\x87\x0a", 12))) return "jp2";
        if (Prefix.startsWith(QByteArrayView("\xff\x4f\xff\x51", 4))) return "j2k";
        if (Prefix.startsWith("PK\x03\x04") || Prefix.startsWith("PK\x05\x06") || Prefix.startsWith("PK\x07\x08"))
        {
            const auto suffix = QFileInfo(Path).suffix().toLower();
            return QStringList{"docx", "xlsx", "pptx"}.contains(suffix) ? suffix : "zip";
        }
        if (Prefix.startsWith(QByteArray::fromHex("d0cf11e0a1b11ae1"))) return "office-compound";
        if (Prefix.startsWith("%PDF-")) return "pdf";
        if (Prefix.startsWith("\xff\xfe") || Prefix.startsWith("\xfe\xff")) return "text";
        if (Prefix.mid(4, 4) == "ftyp") {
            const auto format = isobmffImageFormat(Prefix);
            if (!format.isEmpty()) return format;
        }
        const auto suffix = QFileInfo(Path).suffix().toLower();
        if (additionalImageFormats().contains(suffix)) return suffix;
        if (Prefix.startsWith(QByteArray::fromHex("1a45dfa3")) || Prefix.mid(4, 4) == "ftyp") return "binary";
        return Prefix.contains('\0') ? "binary" : "text";
    }
    QJsonObject EngineCatalog()
    {
        QJsonArray engines; for (const auto& engine : RegisteredEngines()) engines.append(engine.Json());
        return {{"schemaVersion", 1}, {"engines", engines}, {"registration", "static"},
            {"location", "schema-version-resourceRevision-payload"}, {"nestedResources", "versioned-provider-locator"},
            {"probe", "-mode probe -file1 PATH -file2 PATH [-base PATH|-file3 PATH]"},
            {"unsupportedFormats", QJsonArray{"xlsx", "pptx", "office-compound", "pdf"}}};
    }
    namespace
    {
        template<class T> T require(storage::Result<T> Value)
        { if (!Value.HasValue()) throw Failure(Value.Failure().code_); return std::move(Value.Value()); }
        QJsonObject probeOne(const QString& Path, const QString& Encoding, const Budget& Limits)
        {
            Limits.Check(); const auto path = QDir::cleanPath(QFileInfo(Path).absoluteFilePath());
            const storage::Locator locator{path.startsWith("//") || path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, path.toUtf8().toStdString()};
            const auto provider = storage::MakeNativeReadProvider(locator.kind_);
            storage::OperationContext context; context.deadline_ = Limits.deadline_; context.workerRead_ = true; context.denyConcurrentMutation_ = true;
            const auto entry = require(provider->Resolve(locator, context).get());
            if (entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) throw Failure("ReparseInputUnsupported");
            QString format = "directory", validation = "root-only";
            if (!entry.directory_)
            {
                const auto stream = require(provider->OpenRead(entry.id_, context).get()); const auto chunk = require(stream->Read(4096, context).get());
                const QByteArray prefix(reinterpret_cast<const char*>(chunk.bytes_.data()), qsizetype(chunk.bytes_.size()));
                Limits.Check(); format = DetectResourceFormat(path, prefix); validation = "signature-only";
                if (format == "binary" && !Encoding.isEmpty()) format = "text";
                const auto after = require(provider->Stat(entry.id_, context).get()); if (entry.id_.revision_ != after.id_.revision_) throw Failure("ChangedDuringRead");
            }
            QJsonObject result{{"path", path}, {"format", format}, {"size", QString::number(entry.size_)},
                {"revision", entry.id_.revision_ ? QString::fromStdString(entry.id_.revision_->token_) : QString{}},
                {"provider", locator.kind_ == storage::LocatorKind::Smb ? "smb" : "local"}, {"access", entry.directory_ ? "directory-enumeration" : "streaming-read"},
                {"materialization", "none"}, {"validation", validation}, {"available", false}};
            const auto* engine = FindComparisonEngine(format);
            if (!engine) { result["reason"] = "NoRegisteredEngine"; return result; }
            if (format == "text")
            {
                try
                {
                    if (entry.size_ > 16 * 1024 * 1024) {
                        const auto text = ReadLargeText(path, Encoding, Limits);
                        if (entry.id_.revision_ != text.original_.entry_.id_.revision_) throw Failure("ChangedDuringRead");
                        result["encoding"] = text.original_.encoding_; result["decodedBytes"] = double(text.bytes_); result["validation"] = "full-streamed-text-decode";
                        result["materialization"] = "temporary-utf8-disk-snapshot"; result["pagedText"] = true; result["engine"] = engine->id_; result["available"] = true; return result;
                    }
                    const auto text = ReadTextSnapshot(path, Encoding, Limits);
                    if (entry.id_.revision_ != text.entry_.id_.revision_) throw Failure("ChangedDuringRead");
                    result["encoding"] = text.encoding_; result["decodedBytes"] = double(text.utf8_.size()); result["validation"] = "full-text-decode";
                }
                catch (const Failure& failure)
                {
                    if (failure.code_ == "Canceled" || failure.code_ == "Timeout" || failure.code_ == "ChangedDuringRead") throw;
                    result["reason"] = QString::fromStdString(failure.code_); return result;
                }
            }
            else if (format == "binary")
            {
                result["validation"] = "readable-stream";
            }
            else if (format != "directory")
            {
                try
                {
                    const auto ByteLimit = engine->id_ == "container.7zip" ? archiveEditLimit : engine->maxInputBytes_;
                    const auto snapshot = ReadFileSnapshot(path, ByteLimit, Limits);
                    if (entry.id_.revision_ != snapshot.entry_.id_.revision_) throw Failure("ChangedDuringRead");
                    const auto validation = ProbeExtension(format, snapshot, Limits);
                    result["validation"] = validation["validation"]; result["document"] = validation["document"];
                }
                catch (const Failure& failure)
                {
                    if (failure.code_ == "Canceled" || failure.code_ == "ChangedDuringRead") throw;
                    result["reason"] = QString::fromStdString(failure.code_); return result;
                }
            }
            result["engine"] = engine->id_; result["available"] = true; return result;
        }
    }
    QString InspectResourceFormat(const QString& Path, const Budget& Limits)
    {
        Limits.Check(); const storage::Locator locator{Path.startsWith("//") || Path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Path.toUtf8().toStdString()};
        const auto provider = storage::MakeNativeReadProvider(locator.kind_); storage::OperationContext context;
        context.deadline_ = Limits.deadline_; context.workerRead_ = true; context.denyConcurrentMutation_ = true;
        const auto entry = require(provider->Resolve(locator, context).get());
        if (entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) throw Failure("ReparseInputUnsupported");
        if (entry.directory_) return "directory";
        const auto stream = require(provider->OpenRead(entry.id_, context).get()); const auto chunk = require(stream->Read(4096, context).get());
        const auto after = require(provider->Stat(entry.id_, context).get()); if (entry.id_.revision_ != after.id_.revision_) throw Failure("ChangedDuringRead");
        Limits.Check(); return DetectResourceFormat(Path, QByteArray(reinterpret_cast<const char*>(chunk.bytes_.data()), qsizetype(chunk.bytes_.size())));
    }
    QJsonObject ProbeComparison(const Request& Input, const Budget& Limits)
    {
        const auto firstFormat = InspectResourceFormat(Input.file1_, Limits);
        if (Input.archiveEngine_ != "zip" && QStringList{"zip", "7z", "rar"}.contains(firstFormat)) {
            if (!Input.base_.isEmpty() || !Input.file3_.isEmpty()) return {{"available", false}, {"reason", "ThreeUnsupported"}, {"compareAvailable", false}, {"mergeTwoAvailable", false}, {"mergeBaseAvailable", false}};
            Result comparison; TryArchiveComparison(Input, comparison, Limits, false, firstFormat); auto documents = comparison.extension_["documents"].toArray();
            QJsonArray inputs; for (const auto& value : documents) { auto document = value.toObject(); document["available"] = true; document["validation"] = "all-archive-ordinal-streams-verified"; inputs.append(document); }
            const auto target = documents.size() == 2 ? documents[1].toObject()["format"].toString() : QString{};
            return {{"schemaVersion", 1}, {"available", true}, {"inputs", inputs}, {"compareAvailable", true}, {"mergeTwoAvailable", comparison.extension_["merge"].toBool() && (target == "zip" || target == "7z")}, {"mergeBaseAvailable", false}, {"outputValidated", false}, {"engine", "container.7zip"}};
        }
        QJsonArray inputs; QString format, engineFormat; bool compatible = true, large = false; int index = 0;
        for (const auto& path : {Input.file1_, Input.file2_, Input.base_.isEmpty() ? Input.file3_ : Input.base_})
        {
            if (path.isEmpty()) continue; auto probe = probeOne(path, InputEncoding(Input, index++), Limits);
            const auto candidate = probe["format"].toString();
            if (format.isEmpty()) format = engineFormat = candidate;
            const bool imagePair = IsImageComparisonFormat(format) && IsImageComparisonFormat(candidate);
            if (imagePair && candidate != "png") engineFormat = candidate;
            compatible &= (candidate == format || imagePair) && probe["available"].toBool(); inputs.append(probe);
            large |= probe["pagedText"].toBool();
        }
        const auto* engine = FindComparisonEngine(engineFormat); QString reason;
        if (inputs.size() < 2) throw Failure("BothInputsRequired");
        if (!compatible || !engine) { compatible = false; reason = "InputCapabilityMismatch"; }
        else if (inputs.size() == 3 && !engine->compareThree_) { compatible = false; reason = "ThreeUnsupported"; }
        else if (inputs.size() == 3 && Input.base_.isEmpty() && !engine->independentThree_) { compatible = false; reason = "IndependentThreeUnsupported"; }
        return {{"schemaVersion", 1}, {"available", compatible}, {"reason", reason}, {"inputs", inputs},
            {"engine", engine ? engine->Json() : QJsonObject{}},
            {"compareAvailable", compatible}, {"pagedEditAndMergeTwo", compatible && large}, {"mergeTwoAvailable", compatible && inputs.size() == 2 && engine && engine->mergeTwo_},
            {"mergeBaseAvailable", compatible && !Input.base_.isEmpty() && engine && engine->mergeBase_},
            {"outputValidated", false}, {"warning", "Probe is read-only. Input revisions and output policy are revalidated when executing."}};
    }
}
