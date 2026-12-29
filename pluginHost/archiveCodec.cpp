#include "archiveCodec.hpp"
#include <QJsonArray>
#include <QtEndian>
#include <cstring>
#include "commonLibs/plugins/pluginWire.hpp"

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        Error Invalid() { return {ErrorCategory::InvalidRequest, "host-archive-payload", {"plugin-host"}}; }
        QString Text(const std::string& Value) { return QString::fromStdString(Value); }
        bool String(const QJsonValue& Value, std::size_t Limit)
        { return Value.isString() && !Value.toString().contains(QChar::Null) && Value.toString().size() <= static_cast<qsizetype>(Limit); }
    }
    Result<std::uint64_t> WireUnsigned(const QJsonValue& Value)
    {
        if (!Value.isString()) return Invalid(); const auto Text = Value.toString();
        if (Text.isEmpty() || Text.size() > 20 || !std::ranges::all_of(Text, [](QChar Ch) { return Ch >= '0' && Ch <= '9'; })) return Invalid();
        bool Ok = false; const auto Number = Text.toULongLong(&Ok); if (!Ok) return Invalid(); return std::uint64_t(Number);
    }
    QJsonObject EncodeArchiveHeader(const ArchiveHeader& Header)
    {
        QJsonObject Out{{"name", Text(Header.name_)}, {"size", QString::number(Header.size_)}, {"packedSize", QString::number(Header.packedSize_)},
            {"attributes", QString::number(Header.attributes_)}, {"crc", QString::number(Header.crc_)}, {"modifiedUtcMs", QString::number(Header.modifiedUtcMs_)}, {"directory", Header.directory_}, {"encrypted", Header.encrypted_}, {"rebuildEncrypted", Header.rebuildEncrypted_}};
        if (Header.attributeMask_) {
            Out["attributeMask"] = int(*Header.attributeMask_);
            Out["hasModified"] = Header.hasModified_;
        }
        if (Header.damaged_) Out["damaged"] = true;
        if (Header.metadataRename_) Out["metadataRename"] = true;
        if (Header.virtualRoot_) Out["virtualRoot"] = true;
        if (!Header.virtualError_.empty()) Out["virtualError"] = Text(Header.virtualError_);
        return Out;
    }
    Result<ArchiveHeader> DecodeArchiveHeader(const QJsonObject& Object)
    {
        if (Object.size() != 9 + Object.contains("attributeMask") + Object.contains("hasModified") + Object.contains("metadataRename") + Object.contains("virtualRoot") + Object.contains("virtualError") + Object.contains("damaged")
            || (Object.contains("damaged") && !Object["damaged"].isBool())
            || (Object.contains("virtualRoot") && (!Object["virtualRoot"].isBool() || !Object["directory"].toBool()))
            || (Object.contains("virtualError") && (!Object["virtualRoot"].toBool() || !String(Object["virtualError"], 1024))) || (Object.contains("metadataRename") && !Object["metadataRename"].isBool()) || !Object["rebuildEncrypted"].isBool() || !String(Object["name"], 1024) || Object["name"].toString().isEmpty() || !Object["directory"].isBool() || !Object["encrypted"].isBool() || !Object["modifiedUtcMs"].isString()) return Invalid();
        auto Size = WireUnsigned(Object["size"]), Packed = WireUnsigned(Object["packedSize"]), Attributes = WireUnsigned(Object["attributes"]), Crc = WireUnsigned(Object["crc"]);
        if (!Size.HasValue() || !Packed.HasValue() || !Attributes.HasValue() || !Crc.HasValue() || Attributes.Value() > UINT32_MAX || Crc.Value() > UINT32_MAX) return Invalid();
        bool Ok = false; auto Time = Object["modifiedUtcMs"].toString().toLongLong(&Ok); if (!Ok) return Invalid();
        ArchiveHeader Header{Object["name"].toString().toStdString(), Size.Value(), Packed.Value(), static_cast<std::uint32_t>(Attributes.Value()), static_cast<std::uint32_t>(Crc.Value()), Time, Object["directory"].toBool(), Object["encrypted"].toBool(), Object["rebuildEncrypted"].toBool(), Object["metadataRename"].toBool(), Object["virtualRoot"].toBool(), Object["virtualError"].toString().toStdString()};
        Header.damaged_ = Object["damaged"].toBool();
        if (Object.contains("attributeMask") || Object.contains("hasModified")) {
            const int Mask = Object["attributeMask"].toInt(-1);
            if ((Mask & ~0x27) || !Object["hasModified"].isBool()) return Invalid();
            Header.attributeMask_ = uint32_t(Mask); Header.hasModified_ = Object["hasModified"].toBool();
        }
        return Header;
    }
    namespace
    {
        constexpr std::uint8_t Directory = 1, Encrypted = 2, RebuildEncrypted = 4, MetadataRename = 8, VirtualRoot = 16, HasMask = 32, HasModified = 64, Damaged = 128;
        constexpr qsizetype RecordFixed = ArchiveRecordLimit - 2 * 3 * 1024;
        template <typename Value> void Put(char*& Out, Value Item) { qToLittleEndian(Item, Out); Out += sizeof(Value); }
        template <typename Value> Value Take(const char*& In) { const auto Item = qFromLittleEndian<Value>(In); In += sizeof(Value); return Item; }
        // The same limit as in the JSON form: 1,024 UTF-16 units without a null.
        bool RecordText(QByteArrayView Value)
        {
            return !Value.contains('\0') && QUtf8StringView(Value).isValidUtf8() && (Value.size() <= 1024 || QString::fromUtf8(Value).size() <= 1024);
        }
    }
    Result<Unit> AppendArchiveRecord(const ArchiveHeader& Header, QByteArray& Out)
    {
        QByteArray Name = QByteArray::fromStdString(Header.name_), Problem = QByteArray::fromStdString(Header.virtualError_);
        for (auto* Value : {&Name, &Problem}) if (!QUtf8StringView(*Value).isValidUtf8()) *Value = QString::fromUtf8(*Value).toUtf8();
        if (Name.isEmpty() || !RecordText(Name) || !RecordText(Problem)) return Invalid();
        const auto Start = Out.size(), Size = RecordFixed + Name.size() + Problem.size();
        Out.resizeForOverwrite(Start + Size); char* At = Out.data() + Start;
        Put(At, quint32(Size)); Put(At, quint64(Header.size_)); Put(At, quint64(Header.packedSize_)); Put(At, quint32(Header.attributes_)); Put(At, quint32(Header.crc_));
        Put(At, qint64(Header.modifiedUtcMs_));
        Put(At, quint8((Header.directory_ ? Directory : 0) | (Header.encrypted_ ? Encrypted : 0) | (Header.rebuildEncrypted_ ? RebuildEncrypted : 0)
            | (Header.metadataRename_ ? MetadataRename : 0) | (Header.virtualRoot_ ? VirtualRoot : 0) | (Header.attributeMask_ ? HasMask : 0) | (Header.hasModified_ ? HasModified : 0) | (Header.damaged_ ? Damaged : 0)));
        Put(At, quint8(Header.attributeMask_.value_or(0))); Put(At, quint16(Name.size())); Put(At, quint16(Problem.size()));
        std::memcpy(At, Name.constData(), std::size_t(Name.size())); std::memcpy(At + Name.size(), Problem.constData(), std::size_t(Problem.size()));
        return Unit{};
    }
    Result<std::vector<ArchiveHeader>> DecodeArchiveRecords(const QByteArray& Bytes)
    {
        std::vector<ArchiveHeader> Out;
        const char* At = Bytes.constData(), * const End = At + Bytes.size();
        while (At != End)
        {
            if (End - At < RecordFixed) return Invalid();
            const auto Left = End - At; const qsizetype Size = Take<quint32>(At);
            ArchiveHeader Header;
            Header.size_ = Take<quint64>(At); Header.packedSize_ = Take<quint64>(At); Header.attributes_ = Take<quint32>(At); Header.crc_ = Take<quint32>(At);
            Header.modifiedUtcMs_ = Take<qint64>(At);
            const auto Flags = Take<quint8>(At), Mask = Take<quint8>(At); const qsizetype Name = Take<quint16>(At), Problem = Take<quint16>(At);
            if (Size > Left || Size != RecordFixed + Name + Problem || !Name || !RecordText({At, Name}) || !RecordText({At + Name, Problem})
                || ((Flags & VirtualRoot) && !(Flags & Directory)) || (Problem && !(Flags & VirtualRoot)) || (Mask & ~0x27) || (Mask && !(Flags & HasMask)))
                return Invalid();
            Header.name_.assign(At, std::size_t(Name)); Header.virtualError_.assign(At + Name, std::size_t(Problem));
            Header.directory_ = Flags & Directory; Header.encrypted_ = Flags & Encrypted; Header.rebuildEncrypted_ = Flags & RebuildEncrypted;
            Header.metadataRename_ = Flags & MetadataRename; Header.virtualRoot_ = Flags & VirtualRoot; Header.hasModified_ = Flags & HasModified; Header.damaged_ = Flags & Damaged;
            if (Flags & HasMask) Header.attributeMask_ = Mask;
            Out.push_back(std::move(Header)); At += Name + Problem;
        }
        return Out;
    }
    QJsonObject EncodeSevenZipSettings(const SevenZipCreateSettings& Settings)
    {
        const auto Optional = [](auto Value) { return Value ? QJsonValue(QString::number(*Value)) : QJsonValue(QJsonValue::Null); };
        QJsonObject Value{{"version", 1}, {"level", int(Settings.level_)}, {"method", int(Settings.method_)},
            {"dictionary", Optional(Settings.dictionaryBytes_)}, {"word", Optional(Settings.wordSize_)}, {"threads", Optional(Settings.threads_)},
            {"solidMode", int(Settings.solid_)}, {"solidBytes", Optional(Settings.solidBlockBytes_)},
            {"encrypt", Settings.encrypt_}, {"header", Settings.encryptHeaders_}};
        if (!Settings.verifyContents_) Value["verifyContents"] = false;
        return Value;
    }
    Result<SevenZipCreateSettings> DecodeSevenZipSettings(const QJsonObject& Object)
    {
        if ((Object.contains("verifyContents") && !Object["verifyContents"].isBool()) || Object.size() != 10 + int(Object.contains("verifyContents")) || Object["version"] != 1 || !Object["encrypt"].isBool() || !Object["header"].isBool()) return Invalid();
        SevenZipCreateSettings Out;
        const auto Level = Object["level"].toInt(-1), Method = Object["method"].toInt(-1), Solid = Object["solidMode"].toInt(-1);
        if (Level < 0 || Level > 9 || Object["level"].toDouble(-1) != Level || Method < 0 || Method > int(SevenZipMethod::PerFile)
            || Object["method"].toDouble(-1) != Method || Solid < 0 || Solid > 2 || Object["solidMode"].toDouble(-1) != Solid) return Invalid();
        Out.level_ = unsigned(Level); Out.method_ = SevenZipMethod(Method); Out.solid_ = ArchiveSolidMode(Solid);
        Out.verifyContents_ = Object["verifyContents"].toBool(true);
        Out.encrypt_ = Object["encrypt"].toBool(); Out.encryptHeaders_ = Object["header"].toBool();
        for (const auto& [Key, Target] : {std::pair{"dictionary", &Out.dictionaryBytes_}, {"solidBytes", &Out.solidBlockBytes_}}) {
            if (Object[Key].isNull()) continue; auto Value = WireUnsigned(Object[Key]);
            if (!Value.HasValue() || !Value.Value()) return Invalid(); *Target = Value.Value();
        }
        for (const auto& [Key, Target] : {std::pair{"word", &Out.wordSize_}, {"threads", &Out.threads_}}) {
            if (Object[Key].isNull()) continue; auto Value = WireUnsigned(Object[Key]);
            if (!Value.HasValue() || !Value.Value() || Value.Value() > UINT_MAX) return Invalid(); *Target = unsigned(Value.Value());
        }
        return Out;
    }
    QJsonObject EncodeArchiveUpdate(const ArchiveUpdate& Update)
    {
        QJsonArray Added, Removed; for (const auto& Name : Update.add_) Added.append(Text(Name)); for (const auto& Name : Update.remove_) Removed.append(Text(Name));
        QJsonObject Object{{"archive", Text(Update.archive_)}, {"inputDirectory", Text(Update.inputDirectory_)}, {"add", Added}, {"remove", Removed}, {"maxOutputBytes", QString::number(Update.maxOutputBytes_)}, {"encrypt", Update.encrypt_}};
        if (Update.creation_) Object["creation"] = QJsonObject{{"level", int(Update.creation_->level_)}, {"solid", Update.creation_->solid_}};
        if (Update.creation_ && Update.creation_->advanced_) {
            auto Creation = Object["creation"].toObject(); Creation["advanced"] = EncodeSevenZipSettings(*Update.creation_->advanced_); Object["creation"] = Creation;
        }
        if (!Update.metadataOrigins_.empty()) { QJsonArray Origins; for (const auto& Name : Update.metadataOrigins_) Origins.append(Text(Name)); Object["metadataOrigins"] = Origins; }
        if (!Update.reuseData_.empty()) { QJsonArray Flags; for (bool Flag : Update.reuseData_) Flags.append(Flag); Object["reuseData"] = Flags; }
        if (Update.createNew_) Object["createNew"] = true;
        if (!Update.sourcePaths_.empty()) { QJsonArray Paths; for (const auto& Path : Update.sourcePaths_) Paths.append(Text(Path)); Object["sourcePaths"] = Paths; }
        return Object;
    }
    Result<ArchiveUpdate> DecodeArchiveUpdate(const QJsonObject& Object)
    {
        if (Object.size() != 6 + Object.contains("creation") + Object.contains("metadataOrigins") + Object.contains("reuseData") + Object.contains("createNew") + Object.contains("sourcePaths") || !Object["encrypt"].isBool() || !String(Object["archive"], 32768) || !String(Object["inputDirectory"], 32768) || !Object["add"].isArray() || !Object["remove"].isArray()) return Invalid();
        auto Limit = WireUnsigned(Object["maxOutputBytes"]); if (!Limit.HasValue() || !Limit.Value()) return Invalid();
        ArchiveUpdate Out; Out.archive_ = Object["archive"].toString().toStdString(); Out.inputDirectory_ = Object["inputDirectory"].toString().toStdString(); Out.maxOutputBytes_ = Limit.Value();
        Out.encrypt_ = Object["encrypt"].toBool();
        if (Object.contains("createNew")) { if (Object["createNew"] != QJsonValue(true)) return Invalid(); Out.createNew_ = true; }
        if (Object.contains("creation")) {
            const auto Options = Object["creation"].toObject(); const auto Level = Options["level"].toInt(-1);
            if (Options.size() != 2 + Options.contains("advanced") || !Options["solid"].isBool() || Level < 0 || Level > 9 || Options["level"].toDouble(-1) != Level) return Invalid();
            Out.creation_ = ArchiveCreationOptions{unsigned(Level), Options["solid"].toBool()};
            if (Options.contains("advanced")) {
                auto Advanced = DecodeSevenZipSettings(Options["advanced"].toObject()); if (!Advanced.HasValue()) return Advanced.Failure();
                if (Advanced.Value().level_ != unsigned(Level) || Advanced.Value().encrypt_ != Out.encrypt_
                    || (Advanced.Value().solid_ != ArchiveSolidMode::Off) != Out.creation_->solid_) return Invalid();
                Out.creation_->advanced_ = std::move(Advanced.Value());
            }
        }
        for (const auto& [Key, Target] : {std::pair{"add", &Out.add_}, {"remove", &Out.remove_}})
        {
            const auto Names = Object[Key].toArray();
            for (const auto Name : Names) { if (!String(Name, 4096)) return Invalid(); Target->push_back(Name.toString().toStdString()); }
        }
        if (Object.contains("metadataOrigins")) {
            if (!Object["metadataOrigins"].isArray() || Object["metadataOrigins"].toArray().size() != qsizetype(Out.add_.size())) return Invalid();
            for (const auto Name : Object["metadataOrigins"].toArray()) {
                if (!Name.isString() || (!Name.toString().isEmpty() && !String(Name, 4096))) return Invalid();
                Out.metadataOrigins_.push_back(Name.toString().toStdString());
            }
        }
        if (Object.contains("reuseData")) {
            if (!Object["reuseData"].isArray() || Object["reuseData"].toArray().size() != qsizetype(Out.add_.size())) return Invalid();
            for (const auto Flag : Object["reuseData"].toArray()) { if (!Flag.isBool()) return Invalid(); Out.reuseData_.push_back(Flag.toBool()); }
        }
        if (Object.contains("sourcePaths")) {
            if (!Object["sourcePaths"].isArray() || Object["sourcePaths"].toArray().size() != qsizetype(Out.add_.size())) return Invalid();
            for (const auto Path : Object["sourcePaths"].toArray()) { if (!String(Path, 32768)) return Invalid(); Out.sourcePaths_.push_back(Path.toString().toStdString()); }
        }
        return Out;
    }
    QJsonObject EncodeContext(const OperationContext& Context, unsigned MaximumMilliseconds)
    {
        if (Context.passwordPrompt_) MaximumMilliseconds = std::max(MaximumMilliseconds, 180000u);
        const auto Maximum = static_cast<long long>(std::min(MaximumMilliseconds, 3600000u));
        const auto Milliseconds = Context.deadline_ == std::chrono::steady_clock::time_point::max() ? Maximum
            : std::clamp(static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Context.deadline_ - std::chrono::steady_clock::now()).count()), 0LL, Maximum);
        // v1 hosts only understand this bounded legacy envelope. v2 carries
        // the independent policy and caller deadline outside this shim.
        return {{"maxEntries", QString::number(Context.EnumerationLimit())}, {"pageItems", QString::number(Context.maxPageItems_)}, {"milliseconds", QString::number(Milliseconds)}};
    }
    Result<OperationContext> DecodeContext(const QJsonObject& Object)
    {
        if (Object.size() != 3) return Invalid();
        auto Entries = WireUnsigned(Object["maxEntries"]), Page = WireUnsigned(Object["pageItems"]), Time = WireUnsigned(Object["milliseconds"]);
        if (!Entries.HasValue() || !Page.HasValue() || !Time.HasValue() || !Entries.Value() || Entries.Value() > SIZE_MAX || !Page.Value() || Page.Value() > 100000 || Time.Value() > 3600000) return Invalid();
        OperationContext Context; Context.maxEnumerationEntries_ = Entries.Value(); Context.maxPageItems_ = Page.Value();
        Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(Time.Value()); return Context;
    }
    QJsonObject EncodeContextV2(const OperationContext& Context)
    {
        QJsonObject Value{{"entries", QString::number(Context.maxEnumerationEntries_)}, {"page", QString::number(Context.maxPageItems_)},
            {"read", QString::number(std::min(Context.maxReadBytes_, std::size_t(WirePayloadLimit)))}, {"automatic", Context.workload_.IsAutomatic()},
            {"autoBytes", QString::number(Context.workload_.automaticFileBytes_)}, {"autoEntries", QString::number(Context.workload_.automaticEntries_)},
            {"autoDepth", QString::number(Context.workload_.automaticDepth_)}, {"autoRatio", QString::number(Context.workload_.automaticExpansionRatio_)}};
        Value["milliseconds"] = Context.deadline_ == std::chrono::steady_clock::time_point::max() ? QJsonValue(QJsonValue::Null)
            : QJsonValue(QString::number(std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::milliseconds>(Context.deadline_ - std::chrono::steady_clock::now()).count())));
        if (Context.contentCache_) {
            const auto& Policy = *Context.contentCache_;
            // The worker needs no reason why nothing may be stored.
            Value["contentCache"] = QJsonObject{{"directory", Policy.privateReading_ ? QString() : QString::fromStdString(Policy.directory_)},
                {"limit", QString::number(Policy.privateReading_ ? 0 : Policy.limitBytes_)}, {"front", QString::number(Policy.frontBytes_)}, {"keep", Policy.keepOpen_}};
        }
        return Value;
    }
    Result<OperationContext> DecodeContextV2(const QJsonObject& Object)
    {
        if (Object.size() != 9 + Object.contains("attributeMask") + Object.contains("hasModified") + Object.contains("metadataRename") + Object.contains("contentCache") || (Object.contains("metadataRename") && !Object["metadataRename"].isBool()) || !Object["automatic"].isBool()) return Invalid();
        auto Entries = WireUnsigned(Object["entries"]), Page = WireUnsigned(Object["page"]), Read = WireUnsigned(Object["read"]),
            Bytes = WireUnsigned(Object["autoBytes"]), Count = WireUnsigned(Object["autoEntries"]), Depth = WireUnsigned(Object["autoDepth"]), Ratio = WireUnsigned(Object["autoRatio"]);
        if (!Entries.HasValue() || Entries.Value() > SIZE_MAX || !Page.HasValue() || !Page.Value() || Page.Value() > 100000
            || !Read.HasValue() || !Read.Value() || Read.Value() > WirePayloadLimit || !Bytes.HasValue() || !Count.HasValue()
            || !Depth.HasValue() || Depth.Value() > SIZE_MAX || !Ratio.HasValue()) return Invalid();
        OperationContext Context; Context.maxEnumerationEntries_ = Entries.Value(); Context.maxPageItems_ = Page.Value(); Context.maxReadBytes_ = Read.Value();
        Context.workload_ = {Object["automatic"].toBool() ? WorkloadIntent::Automatic : WorkloadIntent::Explicit, Bytes.Value(), Count.Value(), std::size_t(Depth.Value()), Ratio.Value()};
        if (!Object["milliseconds"].isNull())
        {
            auto Time = WireUnsigned(Object["milliseconds"]); if (!Time.HasValue()) return Invalid();
            const auto Now = std::chrono::steady_clock::now();
            const auto Remaining = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::time_point::max() - Now).count();
            if (Time.Value() > std::uint64_t(Remaining)) return Invalid();
            Context.deadline_ = Now + std::chrono::milliseconds(Time.Value());
        }
        if (Object.contains("contentCache"))
        {
            const auto Cache = Object["contentCache"].toObject();
            const auto Limit = WireUnsigned(Cache["limit"]), Front = WireUnsigned(Cache["front"]);
            if (Cache.size() != 4 || !Cache["directory"].isString() || !Cache["keep"].isBool() || !Limit.HasValue() || !Front.HasValue()) return Invalid();
            Context.contentCache_ = ContentCachePolicy{Cache["directory"].toString().toStdString(), Limit.Value(), Cache["keep"].toBool(), false, Front.Value()};
        }
        return Context;
    }
}
