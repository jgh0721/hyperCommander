#include "documentRecoveryStore.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QStringList>
#include <QUuid>
#include <set>
#include <algorithm>
#include <limits>
#include <map>
#include <utility>

namespace hc::document
{
    using namespace storage;
    namespace
    {
        Error Failure(const char* Code) { return {ErrorCategory::Unavailable, Code, {"document-recovery"}, {}, true}; }
        bool IdValid(const std::string& Id)
        { return Id.size() == 32 && QRegularExpression("^[0-9a-f]{32}$").match(QString::fromStdString(Id)).hasMatch(); }
        bool Unsigned(const QJsonValue& Value, std::uint64_t& Number)
        {
            if (!Value.isString()) return false;
            bool Valid = false; const auto Text = Value.toString();
            Number = Text.toULongLong(&Valid);
            return Valid && QString::number(Number) == Text;
        }
        bool Hex(const std::string& Text)
        {
            return Text.size() == 64 && std::all_of(Text.begin(), Text.end(),
                [](unsigned char Ch) { return (Ch >= '0' && Ch <= '9') || (Ch >= 'a' && Ch <= 'f'); });
        }
        bool TextValid(const QJsonValue& Value, int Limit = 32768)
        {
            if (!Value.isString()) return false;
            const auto Text = Value.toString();
            return Text.size() <= Limit && !Text.contains(QChar(0)) && QString::fromUtf8(Text.toUtf8()) == Text;
        }
        bool NativeTextValid(const std::string& Text, int Limit = 32768)
        {
            const auto Decoded = QString::fromStdString(Text);
            return Decoded.toStdString() == Text && TextValid(Decoded, Limit);
        }
        bool NativeSourceValid(const SourceIdentity& Identity)
        {
            if (!NativeTextValid(Identity.localPath_) || !NativeTextValid(Identity.sourceToken_)) return false;
            if (!Identity.entry_) return true;
            const auto& Entry = *Identity.entry_;
            if (!NativeTextValid(Entry.id_.providerId_.value_) || !NativeTextValid(Entry.id_.key_)
                || (Entry.id_.revision_ && !NativeTextValid(Entry.id_.revision_->token_))
                || !NativeTextValid(Entry.locator_.root_)) return false;
            return std::all_of(Entry.locator_.nesting_.begin(), Entry.locator_.nesting_.end(),
                [](const auto& Hop) { return NativeTextValid(Hop.provider_) && NativeTextValid(Hop.entry_); });
        }
        bool ModelValid(const ExternalModelRevision& Model)
        {
            return Model.epoch_ && !Model.savepoint_.empty() && Model.savepoint_.size() <= 128
                && std::all_of(Model.savepoint_.begin(), Model.savepoint_.end(),
                    [](unsigned char Ch) { return Ch >= 0x21 && Ch <= 0x7e; });
        }
        bool ExternalValid(const RecoverySnapshot& Snapshot)
        {
            const auto& Document = Snapshot.document_;
            const bool Dirty = Document.model_.epoch_ != Document.savedModel_.epoch_
                || Document.model_.savepoint_ != Document.savedModel_.savepoint_;
            return Document.contentMode_ == DocumentContentMode::ExternalModel
                && Hex(Snapshot.bundleSha256_) && (hc::document::IsWebDocumentFormat(Snapshot.format_))
                && Snapshot.engineSchema_ == RecoveryEngineSchema && !Snapshot.bytes_.empty()
                && Document.generation_ && Document.revision_ && Document.savedRevision_ <= Document.revision_
                && ModelValid(Document.model_) && ModelValid(Document.savedModel_)
                && (Document.model_.epoch_ != Document.savedModel_.epoch_
                    || Document.savedModel_.changeSequence_ <= Document.model_.changeSequence_)
                && Document.dirty_ == Dirty && !Snapshot.viewId_.empty()
                && NativeTextValid(Snapshot.viewId_, 128) && NativeSourceValid(Document.source_);
        }
        QJsonObject Model(const ExternalModelRevision& Revision)
        {
            return {{"epoch", QString::number(Revision.epoch_)},
                {"changeSequence", QString::number(Revision.changeSequence_)},
                {"savepoint", QString::fromStdString(Revision.savepoint_)}};
        }
        bool ReadModel(const QJsonValue& Value, ExternalModelRevision& Revision)
        {
            if (!Value.isObject()) return false;
            const auto Json = Value.toObject();
            if (Json.size() != 3 || !Unsigned(Json["epoch"], Revision.epoch_)
                || !Unsigned(Json["changeSequence"], Revision.changeSequence_)
                || !TextValid(Json["savepoint"], 128)) return false;
            Revision.savepoint_ = Json["savepoint"].toString().toStdString(); return ModelValid(Revision);
        }
        bool ExternalSourceValid(const QJsonObject& Json, const QJsonObject& Record)
        {
            if (!TextValid(Json["localPath"]) || !TextValid(Json["sourceToken"])
                || !TextValid(Json["inputSha256"], 64) || Json["localPath"] != Record["sourcePath"]
                || Json["sourceToken"] != Record["sourceToken"]) return false;
            const auto InputHash = Json["inputSha256"].toString().toStdString();
            if (!InputHash.empty() && !Hex(InputHash)) return false;
            if (!Json.contains("provider")) return Json.size() == 3;
            if (Json.size() != 10 || !TextValid(Json["provider"]) || !TextValid(Json["key"])
                || !TextValid(Json["revision"]) || !TextValid(Json["locatorRoot"])
                || !Json["nesting"].isArray() || Json["nesting"].toArray().size() > 128) return false;
            const auto Scope = Json["scope"], Kind = Json["locatorKind"];
            if ((Scope != QJsonValue(int(IdentityScope::Persistent)) && Scope != QJsonValue(int(IdentityScope::NavigationSession)))
                || !Kind.isDouble() || Kind.toDouble(-1) != Kind.toInt(-1)
                || Kind.toInt(-1) < 0 || Kind.toInt(-1) > int(LocatorKind::Plugin)) return false;
            for (const auto& Hop : Json["nesting"].toArray()) {
                if (!Hop.isObject() || Hop.toObject().size() != 2
                    || !TextValid(Hop.toObject()["provider"]) || !TextValid(Hop.toObject()["entry"])) return false;
            }
            return true;
        }
        auto Stamp(const DocumentSnapshot& Document)
        { return std::pair{Document.generation_, Document.revision_}; }
        bool IndexedAtLeast(const QJsonObject& Item, const DocumentSnapshot& Document)
        {
            std::uint64_t Generation = 1, Revision = 0;
            // Legacy indexes have no generation; use their record when readable.
            if (!Unsigned(Item["revision"], Revision)) return false;
            if (Item.contains("generation") && (!Unsigned(Item["generation"], Generation) || !Generation)) return false;
            return std::pair{Generation, Revision} >= Stamp(Document);
        }
        Result<Unit> WriteBytes(const QString& Path, const QByteArray& Bytes, const char* Code)
        {
            QSaveFile File(Path); File.setDirectWriteFallback(false);
            if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size() || !File.commit())
                return RecoveryWriteFailure(File, Code);
            return Unit{};
        }
        bool StoreBytes(const QString& Path, const QByteArray& Bytes)
        {
            return WriteBytes(Path, Bytes, "document-recovery-write").HasValue();
        }
        Result<QJsonArray> Index(const QString& Root)
        {
            QFile File(Root + "/index.json"); if (!File.exists()) return QJsonArray{};
            if (!File.open(QIODevice::ReadOnly)) return Failure("document-recovery-index-read");
            QJsonParseError Parse; const auto Document = QJsonDocument::fromJson(File.readAll(), &Parse);
            const auto Json = Document.object();
            if (Parse.error != QJsonParseError::NoError || !Document.isObject() || Json["schemaVersion"] != QJsonValue(1) || !Json["entries"].isArray()) return Failure("document-recovery-index-schema");
            for (const auto& Value : Json["entries"].toArray()) {
                if (!Value.isObject()) return Failure("document-recovery-index-schema");
                const auto Item = Value.toObject(); std::uint64_t Revision = 0, Generation = 0;
                const auto Name = Item["path"].toString();
                if ((Item.size() != 3 && Item.size() != 4) || !IdValid(Item["documentId"].toString().toStdString())
                    || !Unsigned(Item["revision"], Revision) || !TextValid(Item["path"])
                    || QFileInfo(Name).fileName() != Name || !Name.startsWith(Item["documentId"].toString() + "-")
                    || !Name.endsWith(".snapshot.json")
                    || (Item.size() == 4 && (!Unsigned(Item["generation"], Generation) || !Generation)))
                    return Failure("document-recovery-index-schema");
            }
            return Json["entries"].toArray();
        }
        bool ReadsBack(const QString& Path, const QByteArray& Bytes)
        {
            QFile File(Path);
            return File.open(QIODevice::ReadOnly) && File.size() == Bytes.size() && File.readAll() == Bytes;
        }
        // The edits of a large text lie beside its record under the same name.
        QString EditsName(const QString& Snapshot) { return Snapshot.chopped(qstrlen(".snapshot.json")) + ".hcedits"; }
        bool PutIndex(const QString& Root, const QJsonArray& Entries)
        { return StoreBytes(Root + "/index.json", QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"entries", Entries}}).toJson(QJsonDocument::Compact)); }
        QJsonObject Source(const SourceIdentity& Identity)
        {
            QJsonObject Json{{"localPath", QString::fromStdString(Identity.localPath_)},
                {"sourceToken", QString::fromStdString(Identity.sourceToken_)}};
            if (Identity.entry_) {
                const auto& Entry = *Identity.entry_; QJsonArray Nesting;
                for (const auto& Hop : Entry.locator_.nesting_) Nesting.append(QJsonObject{{"provider", QString::fromStdString(Hop.provider_)}, {"entry", QString::fromStdString(Hop.entry_)}});
                Json["provider"] = QString::fromStdString(Entry.id_.providerId_.value_);
                Json["key"] = QString::fromStdString(Entry.id_.key_);
                Json["revision"] = Entry.id_.revision_ ? QString::fromStdString(Entry.id_.revision_->token_) : QString{};
                Json["scope"] = int(Entry.id_.scope_); Json["locatorKind"] = int(Entry.locator_.kind_);
                Json["locatorRoot"] = QString::fromStdString(Entry.locator_.root_); Json["nesting"] = Nesting;
            }
            return Json;
        }
    }
    namespace
    {
        bool Retired(const QString& Root, const DocumentSnapshot& Document)
        {
            QFile File(Root + "/" + QString::fromStdString(Document.id_) + ".retired");
            if (!File.exists()) return false;
            if (!File.open(QIODevice::ReadOnly)) return true;
            const auto Json = QJsonDocument::fromJson(File.readAll()).object();
            std::uint64_t Generation = 0, Revision = 0;
            if (!Unsigned(Json["generation"], Generation) || !Unsigned(Json["revision"], Revision)) return true;
            return Generation ? Stamp(Document) <= std::pair{Generation, Revision} : Document.revision_ <= Revision;
        }
        constexpr std::uint64_t PositionLimit = std::numeric_limits<std::int64_t>::max();
        QJsonObject TextState(const TextRecoveryState& State)
        {
            return {{"encoding", QString::fromStdString(State.encoding_)}, {"eol", QString::fromStdString(State.lineEnding_)},
                {"bom", State.bom_}, {"untitled", State.untitled_}, {"baselineSha256", QString::fromStdString(State.baselineSha256_)},
                {"anchor", QString::number(State.anchor_)}, {"caret", QString::number(State.caret_)},
                {"firstLine", QString::number(State.firstLine_)}, {"xOffset", QString::number(State.xOffset_)},
                {"firstSubLine", QString::number(State.firstSubLine_)}, {"suffix", QString::fromStdString(State.suffix_)},
                {"untitledNumber", QString::number(State.untitledNumber_)}};
        }
        // Records written before firstSubLine/suffix/untitledNumber (9 fields) stay readable as text, unnumbered.
        bool ReadTextState(const QJsonObject& Json, TextRecoveryState& State)
        {
            const bool Extended = Json.size() == 12;
            if ((Json.size() != 9 && !Extended) || !TextValid(Json["encoding"], 128) || !Json["bom"].isBool() || !Json["untitled"].isBool()) return false;
            if (Extended) {
                const auto Suffix = Json["suffix"].toString();
                State.suffix_ = QStringList{"txt", "md", "markdown", "htm", "html", "rst"}.contains(Suffix) ? Suffix.toStdString() : std::string("txt");
                std::uint64_t SubLine = 0, Number = 0;
                if (!Unsigned(Json["firstSubLine"], SubLine) || SubLine > PositionLimit || !Unsigned(Json["untitledNumber"], Number) || Number > 0x7fffffff) return false;
                State.firstSubLine_ = static_cast<std::int64_t>(SubLine); State.untitledNumber_ = static_cast<std::int64_t>(Number);
            }
            State.encoding_ = Json["encoding"].toString().toStdString(); State.lineEnding_ = Json["eol"].toString().toStdString();
            State.baselineSha256_ = Json["baselineSha256"].toString().toStdString();
            State.bom_ = Json["bom"].toBool(); State.untitled_ = Json["untitled"].toBool();
            if (State.encoding_.empty() || (State.lineEnding_ != "CRLF" && State.lineEnding_ != "LF" && State.lineEnding_ != "CR")
                || (!State.baselineSha256_.empty() && !Hex(State.baselineSha256_))) return false;
            for (const auto& Field : {std::pair{"anchor", &State.anchor_}, {"caret", &State.caret_}, {"firstLine", &State.firstLine_}, {"xOffset", &State.xOffset_}}) {
                std::uint64_t Value = 0;
                if (!Unsigned(Json[Field.first], Value) || Value > PositionLimit) return false;
                *Field.second = static_cast<std::int64_t>(Value);
            }
            return true;
        }
        // A position past the end is no reason to refuse the text.
        void ClampPositions(TextRecoveryState& State, std::uint64_t Bytes)
        {
            const auto End = static_cast<std::int64_t>(std::min(Bytes, PositionLimit));
            State.anchor_ = std::min(State.anchor_, End); State.caret_ = std::min(State.caret_, End);
            State.firstLine_ = std::min(State.firstLine_, End);
        }
        QJsonObject TextFiles(const RecoveryTextFiles& Files, const RecoverySnapshot& Record)
        {
            QJsonObject Json{{"edits", QString::fromStdString(Files.edits_)}, {"editsBytes", QString::number(Files.editsBytes_)},
                {"base", QString::fromStdString(Files.base_)}, {"baseBytes", QString::number(Files.baseBytes_)},
                {"textBytes", QString::number(Files.textBytes_)}, {"textHash", QString::number(Files.textHash_)},
                {"encoding", QString::fromStdString(Record.nativeEncoding_)}, {"bom", Record.nativeBom_}};
            if (Files.original_) {
                const auto& Original = *Files.original_;
                Json["original"] = QJsonObject{{"path", QString::fromStdString(Original.path_)}, {"sha256", QString::fromStdString(Original.sha256_)},
                    {"size", QString::number(Original.size_)}, {"modifiedUtcMs", QString::number(Original.modifiedUtcMs_)},
                    {"encoding", QString::fromStdString(Original.encoding_)}, {"bom", Original.bom_}};
            }
            return Json;
        }
        bool ReadTextFiles(const QJsonObject& Json, const QString& Id, RecoverySnapshot& Record)
        {
            RecoveryTextFiles Files;
            const auto Edits = Json["edits"].toString(), Base = Json["base"].toString();
            if (!QRegularExpression("^" + Id + "-\\d+-[0-9a-f]{32}\\.hcedits$").match(Edits).hasMatch()
                || !QRegularExpression("^" + Id + "-[0-9a-f]{32}\\.hcbase$").match(Base).hasMatch()
                || !Unsigned(Json["editsBytes"], Files.editsBytes_) || !Unsigned(Json["baseBytes"], Files.baseBytes_)
                || !Unsigned(Json["textBytes"], Files.textBytes_) || !Unsigned(Json["textHash"], Files.textHash_)
                || !TextValid(Json["encoding"], 128) || !Json["bom"].isBool()) return false;
            Files.edits_ = Edits.toStdString(); Files.base_ = Base.toStdString();
            Record.nativeEncoding_ = Json["encoding"].toString().toStdString(); Record.nativeBom_ = Json["bom"].toBool();
            if (Json.contains("original")) {
                const auto Item = Json["original"].toObject(); RecoveryOriginal Original; std::uint64_t Modified = 0;
                if (!TextValid(Item["path"]) || !Hex(Item["sha256"].toString().toStdString()) || !Unsigned(Item["size"], Original.size_)
                    || !Unsigned(Item["modifiedUtcMs"], Modified) || Modified > PositionLimit || !TextValid(Item["encoding"], 128) || !Item["bom"].isBool()) return false;
                Original.path_ = Item["path"].toString().toStdString(); Original.sha256_ = Item["sha256"].toString().toStdString();
                Original.modifiedUtcMs_ = static_cast<std::int64_t>(Modified);
                Original.encoding_ = Item["encoding"].toString().toStdString(); Original.bom_ = Item["bom"].toBool();
                Files.original_ = std::move(Original);
            }
            Record.files_ = std::move(Files); return true;
        }
    }
    Result<RecoverySnapshot> DocumentRecoveryStore::Store(RecoverySnapshot Snapshot)
    {
        // Running out of memory while a large text is written must not end the program that still holds it.
        try { return store(std::move(Snapshot)); }
        catch (const std::exception&) { return Failure("document-recovery-write"); }
    }
    Result<Unit> DocumentRecoveryStore::storeText(RecoverySnapshot& Snapshot, const QString& EditsName) const
    {
        const auto& Text = *Snapshot.native_;
        const auto State = Snapshot.textState_ ? Snapshot.textState_ : std::make_shared<RecoveryTextState>();
        const auto Fits = [&](const RecoveryEdits& Edits) { return Edits.FileBytes() <= Text.Size() / 4; };
        const auto Id = QString::fromStdString(Snapshot.document_.id_);
        auto Base = State->base(); RecoveryEdits Edits;
        if (Base) Edits = Base->Describe(Text);
        if ((!Base || !Fits(Edits)) && Snapshot.original_ && Snapshot.original_->text_.Size()) {
            const auto Known = Base && Base->Text().SameRoot(Snapshot.original_->text_);
            if (!Known) {
                auto Fresh = std::make_shared<RecoveryTextBase>(Id, Snapshot.original_->text_, Snapshot.original_);
                if (auto Described = Fresh->Describe(Text); Fits(Described)) { Base = std::move(Fresh); Edits = std::move(Described); }
            }
        }
        if (!Base || !Fits(Edits)) { Base = std::make_shared<RecoveryTextBase>(Id, Text, std::nullopt); Edits = Base->Describe(Text); }
        // The original can stand in only while someone goes on to write the base, and only if it is still unchanged.
        if (!Base->Stored() && !(Snapshot.textState_ && Base->Original() && RecoveryOriginalPresent(*Base->Original()))) {
            if (auto Written = Base->Write(root_, State->stop_.get_token()); !Written.HasValue()) return Written.Failure();
        }
        State->setBase(Base);
        // The sections must describe exactly this text; a wrong record would only show when it is needed.
        std::uint64_t Hash = 0; std::size_t View = 0, Used = 0;
        for (const auto& Item : Edits.sections_) {
            if (!Item.inserted_) { Base->Text().AppendHash(Hash, Item.offset_, Item.size_); continue; }
            for (std::size_t Left = Item.size_; Left;) {
                const auto Part = Edits.inserted_[View].substr(Used, Left);
                TextSnapshot::AppendHash(Hash, Part); Left -= Part.size(); Used += Part.size();
                if (Used == Edits.inserted_[View].size()) { ++View; Used = 0; }
            }
        }
        if (Hash != Text.ContentHash()) return Failure("document-recovery-write");
        const auto Path = root_ + "/" + EditsName;
        auto Sha256 = WriteRecoveryEdits(Path, Edits); if (!Sha256.HasValue()) return Sha256.Failure();
        if (auto Checked = ReadRecoveryEdits(Path, Sha256.Value(), Base->Text().Size(), [](QByteArrayView) { return true; }, {}); !Checked.HasValue()) {
            QFile::remove(Path); return Failure("document-recovery-write");
        }
        Snapshot.checksum_ = Sha256.Value().toHex().toStdString();
        RecoveryTextFiles Files; Files.edits_ = EditsName.toStdString(); Files.editsBytes_ = Edits.FileBytes();
        Files.base_ = Base->Name().toStdString(); Files.baseBytes_ = Base->Text().Size();
        Files.textBytes_ = Text.Size(); Files.textHash_ = Text.ContentHash();
        Files.original_ = Base->Original(); if (Files.original_) Files.original_->text_ = {};
        Snapshot.files_ = std::move(Files);
        return Unit{};
    }
    Result<Unit> DocumentRecoveryStore::CompleteText(const std::shared_ptr<RecoveryTextState>& State) const
    {
        const auto Base = State ? State->base() : nullptr;
        if (!Base) return Unit{};
        try { return Base->Write(root_, State->stop_.get_token()); }
        catch (const std::exception&) { return Failure("document-recovery-base-write"); }
    }
    bool DocumentRecoveryStore::removeGeneration(const QString& Name) const
    {
        if (QFileInfo(Name).fileName() != Name || !Name.endsWith(".snapshot.json")) return false;
        const auto Remove = [this](const QString& File) { return !QFileInfo::exists(root_ + "/" + File) || QFile::remove(root_ + "/" + File); };
        return Remove(Name) && Remove(EditsName(Name));
    }
    void DocumentRecoveryStore::removeUnusedBases(const QString& Id) const
    {
        const QDir Root(root_);
        const auto Bases = Root.entryList({Id + "-*.hcbase"}, QDir::Files); if (Bases.isEmpty()) return;
        QSet<QString> Used;
        for (const auto& Edits : Root.entryList({Id + "-*.hcedits"}, QDir::Files)) {
            QFile File(root_ + "/" + Edits.chopped(qstrlen(".hcedits")) + ".snapshot.json");
            if (!File.exists()) continue;
            const auto Name = File.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(File.readAll()).object()["files"].toObject()["base"].toString() : QString{};
            if (Name.isEmpty()) return;     // an unreadable record may need any of them
            Used.insert(Name);
        }
        // The base of an open document is held open and stays: later records refer to it again.
        for (const auto& Name : Bases) if (!Used.contains(Name)) QFile::remove(root_ + "/" + Name);
    }
    Result<RecoverySnapshot> DocumentRecoveryStore::store(RecoverySnapshot Snapshot)
    {
        const bool Large = Snapshot.native_ && qint64(Snapshot.native_->Size()) >= RecoveryTextLimits::Current().minimum_;
        if (Snapshot.text_) { Snapshot.nativeEncoding_ = Snapshot.text_->encoding_; Snapshot.nativeBom_ = Snapshot.text_->bom_; }
        if (Snapshot.native_ && !Large) Snapshot.bytes_ = Snapshot.text_ ? Snapshot.native_->Bytes() : Snapshot.native_->SerializedBytes();
        if (!IdValid(Snapshot.document_.id_)) return Failure("document-recovery-budget");
        if (!Snapshot.document_.generation_ || Snapshot.document_.savedRevision_ > Snapshot.document_.revision_)
            return Failure("document-recovery-generation");
        if (Snapshot.text_) {
            TextRecoveryState Checked;
            if (Snapshot.viewId_ != "text" || Snapshot.document_.contentMode_ != DocumentContentMode::InlineBytes
                || !ReadTextState(TextState(*Snapshot.text_), Checked)
                || (!Large && QString::fromUtf8(Snapshot.bytes_).toUtf8().toStdString() != Snapshot.bytes_))
                return Failure("document-recovery-text-schema");
        }
        const bool External = Snapshot.document_.contentMode_ == DocumentContentMode::ExternalModel;
        if ((Snapshot.document_.contentMode_ != DocumentContentMode::InlineBytes && !External)
            || (External && (Large || !ExternalValid(Snapshot)))
            || (!External && (!Snapshot.bundleSha256_.empty() || !Snapshot.format_.empty() || Snapshot.engineSchema_)))
            return Failure("document-recovery-external-model");
        if (!QDir().mkpath(root_)) return Failure("document-recovery-directory");
        const auto Id = QString::fromStdString(Snapshot.document_.id_);
        const auto Name = Id + "-" + QString::number(Snapshot.document_.revision_) + "-" + QUuid::createUuid().toString(QUuid::Id128) + ".snapshot.json";
        // The text of a large document is written before the store is locked: other windows must not wait for it.
        // Nothing refers to these files until the index does.
        if (Large) {
            if (Retired(root_, Snapshot.document_)) return Failure("document-recovery-retired");
            if (auto Written = storeText(Snapshot, EditsName(Name)); !Written.HasValue()) return Written.Failure();
        }
        auto Discard = qScopeGuard([&] { removeGeneration(Name); });
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        auto Existing = Index(root_); if (!Existing.HasValue()) return Existing.Failure();
        if (Retired(root_, Snapshot.document_)) return Failure("document-recovery-retired");
        // Native generation/revision order wins over completion time. Reject
        // stale/equal completions before publishing files, index or P0 alias.
        for (const auto& Value : Existing.Value()) {
            auto Item = Value.toObject();
            if (Item["documentId"] != Id) continue;
            if (!Item.contains("generation")) {
                auto Previous = Read((root_ + "/" + Item["path"].toString()).toStdString());
                if (Previous.HasValue()) Item["generation"] = QString::number(Previous.Value().document_.generation_);
            }
            if (IndexedAtLeast(Item, Snapshot.document_))
                return Error{ErrorCategory::StaleRevision, "document-recovery-stale"};
        }
        auto Alias = Read((root_ + "/" + Id + ".json").toStdString());
        if (Alias.HasValue() && Alias.Value().document_.id_ == Snapshot.document_.id_
            && Stamp(Alias.Value().document_) >= Stamp(Snapshot.document_))
            return Error{ErrorCategory::StaleRevision, "document-recovery-stale"};
        const auto Bytes = QByteArray::fromStdString(Snapshot.bytes_);
        if (!Large) Snapshot.checksum_ = hc::crypto::Sha256::Hash(Bytes).toHex().toStdString();
        Snapshot.utcMs_ = QDateTime::currentMSecsSinceEpoch();
        Snapshot.snapshotPath_ = (root_ + "/" + Name).toStdString();
        QJsonObject Record{{"schemaVersion", 2}, {"documentId", Id}, {"viewId", QString::fromStdString(Snapshot.viewId_)},
            {"sourcePath", QString::fromStdString(Snapshot.document_.source_.localPath_)},
            {"sourceToken", QString::fromStdString(Snapshot.document_.source_.sourceToken_)},
            {"source", Source(Snapshot.document_.source_)}, {"generation", QString::number(Snapshot.document_.generation_)},
            {"revision", QString::number(Snapshot.document_.revision_)}, {"savedRevision", QString::number(Snapshot.document_.savedRevision_)},
            {"utcMs", QString::number(Snapshot.utcMs_)}, {"sha256", QString::fromStdString(Snapshot.checksum_)},
            {"bytes", QString::fromLatin1(Bytes.toBase64())}};
        if (Snapshot.viewId_ == "pdf" && !Snapshot.ownerWindow_.empty()) Record["ownerWindow"] = QString::fromStdString(Snapshot.ownerWindow_);
        if (Snapshot.text_) {
            Record["schemaVersion"] = 4; Record["payloadEncoding"] = "utf-8";
            Record["text"] = TextState(*Snapshot.text_); Record["ownerWindow"] = QString::fromStdString(Snapshot.ownerWindow_);
        }
        if (Large) {
            // Versions that know schemas 1 to 4 skip this record and leave its files alone.
            Record["schemaVersion"] = 5; Record.remove("bytes"); Record["files"] = TextFiles(*Snapshot.files_, Snapshot);
        }
        if (External) {
            auto Identity = Record["source"].toObject();
            Identity["inputSha256"] = QString::fromStdString(Snapshot.document_.source_.inputSha256_);
            Record["source"] = Identity;
            Record["schemaVersion"] = 3; Record["contentMode"] = "externalModel";
            Record["bundleSha256"] = QString::fromStdString(Snapshot.bundleSha256_);
            Record["format"] = QString::fromStdString(Snapshot.format_);
            Record["engineSchema"] = int(Snapshot.engineSchema_);
            Record["model"] = Model(Snapshot.document_.model_);
            Record["savedModel"] = Model(Snapshot.document_.savedModel_);
            Record["dirty"] = Snapshot.document_.dirty_;
            if (!ExternalSourceValid(Identity, Record)) return Failure("document-recovery-source");
        }
        const auto Payload = QJsonDocument(Record).toJson(QJsonDocument::Compact);
        // Older generations go only after the disk returned this one complete.
        const auto Path = QString::fromStdString(Snapshot.snapshotPath_);
        if (auto Saved = WriteBytes(Path, Payload, "document-recovery-write"); !Saved.HasValue()) return Saved.Failure();
        if (!ReadsBack(Path, Payload)) return Failure("document-recovery-write");
        QJsonArray Next; Next.append(QJsonObject{{"documentId", Id}, {"generation", QString::number(Snapshot.document_.generation_)}, {"revision", QString::number(Snapshot.document_.revision_)}, {"path", Name}});
        QStringList Pins;
        for (const auto& SessionId : Sessions()) {
            auto Session = ReadSession(SessionId);
            if (!Session.HasValue()) continue;
            for (const auto& Item : Session.Value()["documents"].toArray()) Pins.append(Item.toObject()["snapshot"].toString());
        }
        QStringList Retired; int Previous = 0;
        for (const auto& Value : Existing.Value()) {
            const auto Item = Value.toObject();
            if (Item["documentId"] == Id && ++Previous >= 3 && !Pins.contains(Item["path"].toString())) Retired.append(Item["path"].toString());
            else Next.append(Item);
        }
        // A snapshot is immutable and complete before its index is published.
        // A failed index update leaves the previous indexed generations intact.
        if (!PutIndex(root_, Next)) return Failure("document-recovery-index-write");
        Discard.dismiss();
        // Compatibility alias for the P0 host harness; recovery enumeration uses
        // indexed immutable generations and never trusts incomplete orphan files.
        StoreBytes(root_ + "/" + Id + ".json", Payload);
        for (const auto& Old : Retired) removeGeneration(Old);
        removeUnusedBases(Id);
        // The receipt outlives the text it confirms.
        Snapshot.native_.reset(); Snapshot.original_.reset(); Snapshot.textState_.reset();
        return Snapshot;
    }
    Result<RecoverySnapshot> DocumentRecoveryStore::Read(const std::string& Path)
    {
        const auto Canonical = QFileInfo(QString::fromStdString(Path)).canonicalFilePath();
        const auto Root = QFileInfo(root_).canonicalFilePath();
        if (Root.isEmpty() || Canonical.isEmpty() || QFileInfo(Canonical).absolutePath() != Root || !Canonical.endsWith(".json"))
            return Failure("document-recovery-path");
        QFile File(Canonical);
        if (!File.open(QIODevice::ReadOnly)) return Failure("document-recovery-read");
        QJsonParseError Parse; const auto Document = QJsonDocument::fromJson(File.readAll(), &Parse);
        const auto Json = Document.object(); const auto Schema = Json["schemaVersion"].toInt();
        const auto Bytes = QByteArray::fromBase64(Json["bytes"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        const auto Id = Json["documentId"].toString().toStdString(); bool RevisionValid = false;
        const auto Revision = Json["revision"].toString().toULongLong(&RevisionValid);
        if (Parse.error != QJsonParseError::NoError || !Document.isObject() || Schema < 1 || Schema > 5
            || !IdValid(Id) || !RevisionValid
            || (Schema == 5 ? Json.contains("bytes") || !Hex(Json["sha256"].toString().toStdString())
                : Bytes.toBase64() != Json["bytes"].toString().toLatin1() || hc::crypto::Sha256::Hash(Bytes).toHex() != Json["sha256"].toString().toLatin1()))
            return Failure("document-recovery-checksum-or-schema");
        RecoverySnapshot Result; Result.document_.id_ = Id; Result.document_.revision_ = Revision;
        if (Schema == 5) {
            if (!ReadTextFiles(Json["files"].toObject(), QString::fromStdString(Id), Result)) return Failure("document-recovery-text-schema");
            // Enough to pass over a record that lost its text; Restore() checks the content.
            if (QFileInfo(Root + "/" + QString::fromStdString(Result.files_->edits_)).size() != qint64(Result.files_->editsBytes_)) return Failure("document-recovery-damaged");
        }
        if (Schema >= 2) {
            bool GenerationValid = false, SavedValid = false;
            Result.document_.generation_ = Json["generation"].toString().toULongLong(&GenerationValid);
            Result.document_.savedRevision_ = Json["savedRevision"].toString().toULongLong(&SavedValid);
            if (!GenerationValid || !Result.document_.generation_ || !SavedValid || Result.document_.savedRevision_ > Revision) return Failure("document-recovery-generation");
        }
        if (Retired(root_, Result.document_)) return Failure("document-recovery-retired");
        if (Schema == 4 || (Schema == 5 && Json.contains("text"))) {
            TextRecoveryState State;
            if (Json["viewId"] != QJsonValue("text") || Json["payloadEncoding"] != QJsonValue("utf-8")
                || !ReadTextState(Json["text"].toObject(), State) || QString::fromUtf8(Bytes).toUtf8() != Bytes)
                return Failure("document-recovery-text-schema");
            ClampPositions(State, Schema == 5 ? Result.files_->textBytes_ : std::uint64_t(Bytes.size()));
            Result.text_ = std::move(State);
        }
        if (Result.text_ || Json["viewId"] == "pdf") {
            Result.ownerWindow_ = Json["ownerWindow"].toString().toStdString();
            if (!Result.ownerWindow_.empty() && !IdValid(Result.ownerWindow_)) return Failure("document-recovery-owner");
        }
        Result.document_.source_.localPath_ = Json["sourcePath"].toString().toStdString();
        Result.document_.source_.sourceToken_ = Json["sourceToken"].toString().toStdString();
        const auto Identity = Json["source"].toObject();
        // Bound nested origin metadata before constructing the native locator.
        if (Schema == 3 && !ExternalSourceValid(Identity, Json)) return Failure("document-recovery-external-schema");
        if (Identity.contains("provider")) {
            EntrySnapshot Entry; Entry.id_.providerId_ = {Identity["provider"].toString().toStdString()}; Entry.id_.key_ = Identity["key"].toString().toStdString();
            Entry.id_.scope_ = Identity["scope"].toInt() == int(IdentityScope::Persistent) ? IdentityScope::Persistent : IdentityScope::NavigationSession;
            if (!Identity["revision"].toString().isEmpty()) Entry.id_.revision_ = ResourceRevision{Identity["revision"].toString().toStdString()};
            const auto Kind = Identity["locatorKind"].toInt(-1);
            if (Kind < 0 || Kind > int(LocatorKind::Plugin)) return Failure("document-recovery-source");
            Entry.locator_.kind_ = LocatorKind(Kind); Entry.locator_.root_ = Identity["locatorRoot"].toString().toStdString();
            for (auto Value : Identity["nesting"].toArray()) Entry.locator_.nesting_.push_back({Value.toObject()["provider"].toString().toStdString(), Value.toObject()["entry"].toString().toStdString()});
            Result.document_.source_.entry_ = std::move(Entry);
        }
        if (Schema == 3) {
            std::uint64_t Generation = 0, Saved = 0, CanonicalRevision = 0;
            bool TimeValid = false; const auto TimeText = Json["utcMs"].toString();
            const auto Time = TimeText.toLongLong(&TimeValid);
            Result.document_.contentMode_ = DocumentContentMode::ExternalModel;
            Result.bundleSha256_ = Json["bundleSha256"].toString().toStdString();
            Result.format_ = Json["format"].toString().toStdString();
            Result.engineSchema_ = RecoveryEngineSchema;
            Result.document_.dirty_ = Json["dirty"].toBool();
            Result.viewId_ = Json["viewId"].toString().toStdString();
            Result.bytes_ = Bytes.toStdString();
            if (Json.size() != 19 || Json["schemaVersion"] != QJsonValue(3)
                || Json["contentMode"] != QJsonValue("externalModel")
                || Json["engineSchema"] != QJsonValue(int(RecoveryEngineSchema))
                || !TextValid(Json["bundleSha256"], 64) || !TextValid(Json["format"], 4)
                || !TextValid(Json["viewId"], 128) || !Json["dirty"].isBool()
                || !TextValid(Json["sourcePath"]) || !TextValid(Json["sourceToken"])
                || !Unsigned(Json["generation"], Generation) || !Unsigned(Json["revision"], CanonicalRevision)
                || !Unsigned(Json["savedRevision"], Saved) || !TimeValid || Time < 1 || QString::number(Time) != TimeText
                || !ReadModel(Json["model"], Result.document_.model_)
                || !ReadModel(Json["savedModel"], Result.document_.savedModel_)
                || !ExternalSourceValid(Identity, Json) || !ExternalValid(Result))
                return Failure("document-recovery-external-schema");
            Result.document_.source_.inputSha256_ = Identity["inputSha256"].toString().toStdString();
            // Serialized provider/token metadata cannot restore a live grant.
            Result.document_.source_.sourceToken_.clear();
        } else if (Json.contains("contentMode") || Json.contains("model") || Json.contains("savedModel")
            || Json.contains("bundleSha256") || Json.contains("engineSchema")
            || Json["viewId"] == QJsonValue("rhwp") || Json["viewId"] == QJsonValue("hwp")
            || hc::document::IsWebDocumentFormat(Json["viewId"].toString())) {
            return Failure("document-recovery-external-schema");
        }
        // Persisted identity is information, never a renewed provider authority.
        Result.document_.source_.originalWritable_ = false;
        Result.bytes_ = Bytes.toStdString(); Result.checksum_ = Json["sha256"].toString().toStdString();
        Result.snapshotPath_ = Canonical.toStdString(); Result.utcMs_ = Json["utcMs"].toString().toLongLong();
        Result.viewId_ = Json["viewId"].toString("text").toStdString(); return Result;
    }
    Result<RecoverySnapshot> DocumentRecoveryStore::Restore(const std::string& Path, const OperationContext& Context)
    {
        auto Record = Read(Path);
        if (!Record.HasValue() || !Record.Value().files_) return Record;
        const auto Complete = [&](RecoverySnapshot Item) -> Result<RecoverySnapshot> {
            if (!Item.files_) return Item;
            try {
                auto Text = ReadRecoveryText(root_, Item, Context); if (!Text.HasValue()) return Text.Failure();
                Item.native_ = std::move(Text.Value()); return Item;
            } catch (const std::exception&) { return Failure("document-recovery-damaged"); }
        };
        auto Restored = Complete(Record.Value());
        if (Restored.HasValue() || Context.Check({"document-recovery"})) return Restored;
        const auto Newest = Record.Value().document_;
        std::vector<RecoverySnapshot> Older;
        if (auto Entries = Index(root_); Entries.HasValue()) for (const auto& Value : Entries.Value()) {
            const auto Item = Value.toObject(); if (Item["documentId"].toString().toStdString() != Newest.id_) continue;
            auto Previous = Read((root_ + "/" + Item["path"].toString()).toStdString());
            if (Previous.HasValue() && Previous.Value().document_.id_ == Newest.id_ && Stamp(Previous.Value().document_) < Stamp(Newest)) Older.push_back(std::move(Previous.Value()));
        }
        std::sort(Older.begin(), Older.end(), [](const auto& Left, const auto& Right) { return Stamp(Left.document_) > Stamp(Right.document_); });
        for (auto& Item : Older) {
            auto Previous = Complete(std::move(Item));
            if (Previous.HasValue()) {
                // Removing the restored record later must also remove the damaged one.
                Previous.Value().document_.generation_ = Newest.generation_; Previous.Value().document_.revision_ = Newest.revision_;
                Previous.Value().olderGeneration_ = true; return Previous;
            }
            if (Context.Check({"document-recovery"})) return Previous;
        }
        return Restored;
    }
    QByteArray DocumentRecoveryStore::Preview(const RecoverySnapshot& Record, qsizetype Limit) const
    {
        if (Record.files_) return ReadRecoveryStart(root_, *Record.files_, Limit);
        return QByteArray(Record.bytes_.data(), std::min(Limit, qsizetype(Record.bytes_.size())));
    }
    Result<std::vector<RecoverySnapshot>> DocumentRecoveryStore::List()
    {
        return List({});
    }
    Result<std::vector<RecoverySnapshot>> DocumentRecoveryStore::List(const DocumentId& Only)
    {
        auto Entries = Index(root_); if (!Entries.HasValue()) return Entries.Failure();
        std::set<DocumentId> Seen; std::vector<RecoverySnapshot> Result;
        std::map<DocumentId, std::size_t> Selected;
        for (const auto& Value : Entries.Value()) {
            const auto Item = Value.toObject(); const auto Name = Item["path"].toString();
            if (!Only.empty() && Item["documentId"].toString().toStdString() != Only) continue;
            auto Record = Read((root_ + "/" + Name).toStdString());
            std::uint64_t Revision = 0, Generation = 0;
            if (!Record.HasValue() || Record.Value().document_.id_ != Item["documentId"].toString().toStdString()
                || !Unsigned(Item["revision"], Revision) || Record.Value().document_.revision_ != Revision
                || (Item.contains("generation") && (!Unsigned(Item["generation"], Generation)
                    || Record.Value().document_.generation_ != Generation))) continue;
            const auto Id = Record.Value().document_.id_;
            const auto Previous = Selected.find(Id);
            if (Previous == Selected.end()) {
                Selected[Id] = Result.size(); Seen.insert(Id); Result.push_back(std::move(Record.Value()));
            } else if (Stamp(Record.Value().document_) > Stamp(Result[Previous->second].document_))
                Result[Previous->second] = std::move(Record.Value());
        }
        // 뷰어가 만든 세션은 색인에 올린 사본만 가리킨다.
        if (!Only.empty()) return Result;
        // Import valid P0 aliases without exposing unindexed P1 generations.
        for (const auto& Name : QDir(root_).entryList({"*.json"}, QDir::Files)) {
            if (!QRegularExpression("^[0-9a-f]{32}\\.json$").match(Name).hasMatch()) continue;
            auto Record = Read((root_ + "/" + Name).toStdString());
            if (Record.HasValue() && Seen.insert(Record.Value().document_.id_).second) Result.push_back(std::move(Record.Value()));
        }
        return Result;
    }
    Result<Unit> DocumentRecoveryStore::Remove(const DocumentId& Id, std::uint64_t ThroughRevision)
    { return RemoveThrough(Id, 0, ThroughRevision); }
    Result<Unit> DocumentRecoveryStore::RemoveThrough(const DocumentId& Id, std::uint64_t Generation, std::uint64_t ThroughRevision)
    {
        if (!IdValid(Id)) return Failure("document-recovery-id");
        if (!QDir().mkpath(root_)) return Failure("document-recovery-directory");
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        auto Entries = Index(root_); if (!Entries.HasValue()) return Entries.Failure();
        if (!Generation) {
            Generation = 1;
            for (const auto& Value : Entries.Value()) if (Value.toObject()["documentId"].toString().toStdString() == Id)
                Generation = std::max<std::uint64_t>(Generation, Value.toObject()["generation"].toString("1").toULongLong());
        }
        // Publish the deletion fence first: even a write that has not started cannot resurrect it.
        const auto Fence = root_ + "/" + QString::fromStdString(Id) + ".retired";
        QFile Previous(Fence);
        if (Previous.exists()) {
            if (!Previous.open(QIODevice::ReadOnly)) return Failure("document-recovery-cleanup");
            const auto Old = QJsonDocument::fromJson(Previous.readAll()).object(); Previous.close();
            std::uint64_t OldGeneration = 0, OldRevision = 0;
            if (!Unsigned(Old["generation"], OldGeneration) || !Unsigned(Old["revision"], OldRevision)) return Failure("document-recovery-cleanup");
            if (std::pair{OldGeneration, OldRevision} > std::pair{Generation, ThroughRevision}) { Generation = OldGeneration; ThroughRevision = OldRevision; }
        }
        if (!StoreBytes(Fence, QJsonDocument(QJsonObject{{"generation", QString::number(Generation)}, {"revision", QString::number(ThroughRevision)}}).toJson(QJsonDocument::Compact)))
            return Failure("document-recovery-cleanup");
        QJsonArray Next; QStringList Retired; bool Remaining = false;
        for (auto Value : Entries.Value()) {
            const auto Item = Value.toObject();
            if (Item["documentId"].toString().toStdString() == Id && (Generation ? std::pair{Item["generation"].toString("1").toULongLong(), Item["revision"].toString().toULongLong()} <= std::pair{Generation, ThroughRevision} : Item["revision"].toString().toULongLong() <= ThroughRevision))
                Retired.append(Item["path"].toString());
            else { Next.append(Item); if (Item["documentId"].toString().toStdString() == Id) Remaining = true; }
        }
        if (!PutIndex(root_, Next)) return Failure("document-recovery-index-write");
        for (const auto& Name : Retired) if (Name.startsWith(QString::fromStdString(Id) + "-") && !removeGeneration(Name)) return Failure("document-recovery-cleanup");
        removeUnusedBases(QString::fromStdString(Id));
        const auto Alias = root_ + "/" + QString::fromStdString(Id) + ".json";
        if (!Remaining && QFileInfo::exists(Alias)) {
            auto Record = Read(Alias.toStdString());
            if ((!Record.HasValue() || Record.Value().document_.revision_ <= ThroughRevision) && !QFile::remove(Alias)) return Failure("document-recovery-cleanup");
        }
        return Unit{};
    }
    bool DocumentRecoveryStore::IsRetired(const DocumentSnapshot& Document) const
    { return !IdValid(Document.id_) || Retired(root_, Document); }
    QString DocumentRecoveryStore::SessionLockPath(const QString& Id) const
    { return IdValid(Id.toStdString()) ? root_ + "/sessions/" + Id + ".lock" : QString{}; }
    QStringList DocumentRecoveryStore::Sessions() const
    {
        QStringList Result;
        for (const auto& Name : QDir(root_ + "/sessions").entryList({"*.json"}, QDir::Files)) {
            const auto Id = Name.chopped(5); if (IdValid(Id.toStdString())) Result.append(Id);
        }
        return Result;
    }
    Result<QJsonObject> DocumentRecoveryStore::ReadSession(const QString& Id) const
    {
        if (!IdValid(Id.toStdString())) return Failure("document-hotexit-session-id");
        QFile File(root_ + "/sessions/" + Id + ".json");
        if (!File.open(QIODevice::ReadOnly) || File.size() > 1024 * 1024) return Failure("document-hotexit-session-read");
        QJsonParseError Error; const auto Json = QJsonDocument::fromJson(File.readAll(), &Error).object();
        if (Error.error != QJsonParseError::NoError || Json["schemaVersion"] != QJsonValue(1)
            || Json["windowId"] != Id || !Json["documents"].isArray() || Json["documents"].toArray().size() > 16)
            return Failure("document-hotexit-session-schema");
        for (const auto& Value : Json["documents"].toArray()) {
            const auto Item = Value.toObject(); const auto Name = Item["snapshot"].toString();
            if (!IdValid(Item["documentId"].toString().toStdString()) || !TextValid(Item["path"])) return Failure("document-hotexit-session-schema");
            if (!Name.isEmpty() && (QFileInfo(Name).fileName() != Name || !Name.endsWith(".snapshot.json")
                || !Name.startsWith(Item["documentId"].toString() + "-") || !Hex(Item["sha256"].toString().toStdString())))
                return Failure("document-hotexit-session-schema");
        }
        return Json;
    }
    Result<Unit> DocumentRecoveryStore::StoreSession(const QString& Id, const QJsonObject& Session)
    {
        if (!IdValid(Id.toStdString()) || !QDir().mkpath(root_ + "/sessions")) return Failure("document-hotexit-session-directory");
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        for (const auto& Item : Session["documents"].toArray()) {
            const auto Record = Item.toObject(); if (Record["snapshot"].toString().isEmpty()) continue;
            auto ReadBack = Read((root_ + "/" + Record["snapshot"].toString()).toStdString());
            if (!ReadBack.HasValue() || ReadBack.Value().document_.id_ != Record["documentId"].toString().toStdString()
                || ReadBack.Value().checksum_ != Record["sha256"].toString().toStdString()
                || QString::number(ReadBack.Value().document_.generation_) != Record["generation"].toString()
                || QString::number(ReadBack.Value().document_.revision_) != Record["revision"].toString())
                return Failure("document-hotexit-session-snapshot");
        }
        auto Json = Session; Json["schemaVersion"] = 1; Json["windowId"] = Id;
        return WriteBytes(root_ + "/sessions/" + Id + ".json", QJsonDocument(Json).toJson(QJsonDocument::Compact), "document-hotexit-session-write");
    }
    bool DocumentRecoveryStore::RemoveSession(const QString& Id)
    {
        if (!IdValid(Id.toStdString())) return false;
        const auto Path = root_ + "/sessions/" + Id + ".json";
        return !QFileInfo::exists(Path) || QFile::remove(Path);
    }
    Result<std::vector<StoredRecoveryDocument>> DocumentRecoveryStore::Documents() const
    {
        auto Entries = Index(root_); if (!Entries.HasValue()) return Entries.Failure();
        std::map<DocumentId, StoredRecoveryDocument> Found;
        // The P0 alias is rewritten with every generation, so a document's age comes from its snapshot
        // files; an alias alone (a P0 store) dates the document only when there is no snapshot.
        const auto Account = [this](StoredRecoveryDocument& Document, const QString& Name, bool Alias = false) {
            const QFileInfo Info(root_ + "/" + Name); if (!Info.exists()) return;
            Document.files_.append(Name); Document.bytes_ += Info.size();
            if (Alias && Document.newest_.isValid()) return;
            if (!Document.newest_.isValid() || Info.lastModified() > Document.newest_) Document.newest_ = Info.lastModified();
        };
        for (const auto& Value : Entries.Value()) {
            const auto Item = Value.toObject(); const auto Id = Item["documentId"].toString().toStdString();
            auto& Document = Found[Id]; Document.id_ = Id; Account(Document, Item["path"].toString()); Account(Document, EditsName(Item["path"].toString()));
            std::uint64_t Generation = 1, Revision = 0;
            if (Item.contains("generation")) Unsigned(Item["generation"], Generation);
            Unsigned(Item["revision"], Revision);
            if (std::pair{Generation, Revision} > std::pair{Document.generation_, Document.revision_}) { Document.generation_ = Generation; Document.revision_ = Revision; }
        }
        for (const auto& Name : QDir(root_).entryList({"*.json"}, QDir::Files)) {
            if (!QRegularExpression("^[0-9a-f]{32}\\.json$").match(Name).hasMatch()) continue;
            auto& Document = Found[Name.chopped(5).toStdString()]; Document.id_ = Name.chopped(5).toStdString(); Account(Document, Name, true);
        }
        for (const auto& Name : QDir(root_).entryList({"*.hcbase"}, QDir::Files))
            if (const auto Document = Found.find(Name.left(32).toStdString()); Document != Found.end() && !Document->second.files_.isEmpty()) Account(Document->second, Name, true);
        std::vector<StoredRecoveryDocument> Result;
        for (auto& [Id, Document] : Found) if (!Document.files_.isEmpty()) Result.push_back(std::move(Document));
        return Result;
    }
    Result<Unit> DocumentRecoveryStore::Drop(const QStringList& Ids)
    {
        if (Ids.isEmpty()) return Unit{};
        for (const auto& Id : Ids) if (!IdValid(Id.toStdString())) return Failure("document-recovery-id");
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        auto Entries = Index(root_); if (!Entries.HasValue()) return Entries.Failure();
        QJsonArray Next; QStringList Removed;
        for (const auto& Value : Entries.Value()) {
            const auto Item = Value.toObject();
            if (Ids.contains(Item["documentId"].toString())) Removed.append(Item["path"].toString()); else Next.append(Item);
        }
        if (Next.size() != Entries.Value().size() && !PutIndex(root_, Next)) return Failure("document-recovery-index-write");
        bool Complete = true;
        for (const auto& Name : Removed) if (!removeGeneration(Name)) Complete = false;
        for (const auto& Id : Ids) removeUnusedBases(Id);
        for (const auto& Id : Ids) for (const auto& Suffix : {QStringLiteral(".json"), QStringLiteral(".retired")}) {
            const auto Path = root_ + "/" + Id + Suffix;
            if (QFileInfo::exists(Path) && !QFile::remove(Path)) Complete = false;
        }
        return Complete ? Result<Unit>(Unit{}) : Result<Unit>(Failure("document-recovery-cleanup"));
    }
    namespace
    {
        // migrated.json of an older store: {"imports":[{"root", "utc", "files"}]}, what was copied where.
        QJsonObject ImportMarker(const QString& Root)
        {
            QFile File(Root + "/migrated.json");
            if (!File.open(QIODevice::ReadOnly) || File.size() > 4 * 1024 * 1024) return {};
            return QJsonDocument::fromJson(File.readAll()).object();
        }
    }
    Result<int> DocumentRecoveryStore::ImportFrom(const QString& Other, const QString& ProfileId)
    {
        if (!QFileInfo(Other).isDir() || QFileInfo(Other).canonicalFilePath() == QFileInfo(root_).canonicalFilePath()) return 0;
        // A copy, never a move: the older store keeps everything until RetireImported, so an import into a
        // folder that disappears later (a test's, a build output's) loses nothing.
        const auto Destination = QFileInfo(root_).absoluteFilePath();
        auto Marker = ImportMarker(Other); auto Imports = Marker["imports"].toArray();
        for (const auto& Value : Imports) if (Value.toObject()["root"].toString().compare(Destination, Qt::CaseInsensitive) == 0) return 0;
        if (!QDir().mkpath(root_ + "/sessions")) return Failure("document-recovery-directory");
        // Both indexes are locked in the same order by every importer, so two processes cannot deadlock.
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        QLockFile OtherLock(Other + "/index.lock"); if (!OtherLock.tryLock(2000)) return Failure("document-recovery-locked");
        auto Old = Index(Other); if (!Old.HasValue()) return Old.Failure();
        auto Current = Index(root_); if (!Current.HasValue()) return Current.Failure();
        const auto Held = [](const QString& Path) {
            QLockFile Probe(Path); Probe.setStaleLockTime(0);
            if (!Probe.tryLock(0)) return true;
            Probe.unlock(); return false;
        };
        // Sessions: this profile's (or unnamed) ones come along, another installation's stay; live ones stay.
        QSet<QString> Copying, Staying, Pinned;
        DocumentRecoveryStore Source(Other);
        for (const auto& Id : Source.Sessions()) {
            if (Held(Source.SessionLockPath(Id))) { Staying.insert(Id); continue; }
            const auto Session = Source.ReadSession(Id);
            if (!Session.HasValue()) continue;
            const auto Profile = Session.Value()["profileId"].toString();
            if (!Profile.isEmpty() && Profile != ProfileId) { Staying.insert(Id); continue; }
            Copying.insert(Id);
            for (const auto& Item : Session.Value()["documents"].toArray()) Pinned.insert(Item.toObject()["snapshot"].toString());
        }
        const auto Owner = [&Other](const QString& Name) {
            QFile File(Other + "/" + Name); if (!File.open(QIODevice::ReadOnly)) return QString{};
            return QJsonDocument::fromJson(File.readAll()).object()["ownerWindow"].toString();
        };
        const auto Copy = [&](const QString& Name) {
            return QFileInfo::exists(root_ + "/" + Name) || QFile::copy(Other + "/" + Name, root_ + "/" + Name);
        };
        // A large text comes with its record. Its names are unique, so a file of another size is an interrupted copy.
        const auto CopyText = [&](const QString& Snapshot, QStringList& Names) {
            const auto Edits = EditsName(Snapshot);
            if (!QFileInfo::exists(Other + "/" + Edits)) return true;
            QFile Record(Other + "/" + Snapshot); if (!Record.open(QIODevice::ReadOnly)) return false;
            const auto Base = QJsonDocument::fromJson(Record.readAll()).object()["files"].toObject()["base"].toString();
            for (const auto& File : {Base, Edits}) {
                const QFileInfo From(Other + "/" + File), To(root_ + "/" + File);
                if (File.isEmpty() || QFileInfo(File).fileName() != File || !From.exists()) continue;
                if (!Names.contains(File)) Names.append(File);
                if (To.exists() && To.size() == From.size()) continue;
                QFile::remove(To.filePath());
                if (!QFile::copy(From.filePath(), To.filePath())) return false;
            }
            return true;
        };
        std::set<std::pair<std::string, std::pair<std::uint64_t, std::uint64_t>>> Known;
        for (const auto& Value : Current.Value()) {
            const auto Item = Value.toObject(); std::uint64_t Generation = 1, Revision = 0;
            if (Item.contains("generation")) Unsigned(Item["generation"], Generation);
            Unsigned(Item["revision"], Revision); Known.insert({Item["documentId"].toString().toStdString(), {Generation, Revision}});
        }
        QJsonArray Next = Current.Value(); QStringList Copied; QSet<QString> CopiedIds, StayingIds; int Count = 0;
        for (const auto& Value : Old.Value()) {
            const auto Item = Value.toObject(); const auto Name = Item["path"].toString(); const auto Id = Item["documentId"].toString();
            if (!Pinned.contains(Name) && Staying.contains(Owner(Name))) { StayingIds.insert(Id); continue; }
            if (!QFileInfo::exists(Other + "/" + Name)) continue;
            std::uint64_t Generation = 1, Revision = 0;
            if (Item.contains("generation")) Unsigned(Item["generation"], Generation);
            Unsigned(Item["revision"], Revision);
            Copied.append(Name);
            if (Known.contains({Id.toStdString(), {Generation, Revision}})) continue;   // an earlier, interrupted import
            if (!CopyText(Name, Copied) || !Copy(Name)) return Failure("document-recovery-import");
            Next.append(Item); if (!CopiedIds.contains(Id)) ++Count; CopiedIds.insert(Id);
        }
        // P0 aliases without an index entry are recoverable documents too.
        for (const auto& Name : QDir(Other).entryList({"*.json"}, QDir::Files)) {
            if (!QRegularExpression("^[0-9a-f]{32}\\.json$").match(Name).hasMatch()) continue;
            const auto Id = Name.chopped(5);
            if (StayingIds.contains(Id) || Staying.contains(Owner(Name))) continue;
            Copied.append(Name);
            if (!Copy(Name)) return Failure("document-recovery-import");
            if (!CopiedIds.contains(Id)) ++Count;
            CopiedIds.insert(Id);
        }
        for (const auto& Id : CopiedIds) {
            const auto Fence = Id + ".retired";
            if (QFileInfo::exists(Other + "/" + Fence)) { Copied.append(Fence); Copy(Fence); }
        }
        if (Next.size() != Current.Value().size() && !PutIndex(root_, Next)) return Failure("document-recovery-index-write");
        // Sessions follow their snapshots; the count is of documents, not of windows.
        for (const auto& Id : Copying) {
            const auto Name = "sessions/" + Id + ".json"; Copied.append(Name);
            if (!Copy(Name)) return Failure("document-recovery-import");
        }
        Imports.append(QJsonObject{{"root", Destination}, {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}, {"files", QJsonArray::fromStringList(Copied)}});
        Marker["imports"] = Imports;
        // Without the marker the next start copies again; the copies above already skip what is there.
        StoreBytes(Other + "/migrated.json", QJsonDocument(Marker).toJson(QJsonDocument::Compact));
        return Count;
    }
    Result<int> DocumentRecoveryStore::RetireImported(const QDateTime& Before)
    {
        // On an older store: once every import is older than Before, the copied files leave this store.
        // Copies nobody imported (another installation's sessions) stay for that installation.
        const auto Imports = ImportMarker(root_)["imports"].toArray();
        if (Imports.isEmpty()) return 0;
        QSet<QString> Files;
        for (const auto& Value : Imports) {
            const auto When = QDateTime::fromString(Value.toObject()["utc"].toString(), Qt::ISODate);
            if (!When.isValid() || When > Before) return 0;
            for (const auto& Name : Value.toObject()["files"].toArray()) Files.insert(Name.toString());
        }
        QLockFile Lock(root_ + "/index.lock"); if (!Lock.tryLock(2000)) return Failure("document-recovery-locked");
        auto Entries = Index(root_); if (!Entries.HasValue()) return Entries.Failure();
        QJsonArray Next; for (const auto& Value : Entries.Value()) if (!Files.contains(Value.toObject()["path"].toString())) Next.append(Value);
        if (!PutIndex(root_, Next)) return Failure("document-recovery-index-write");
        static const QRegularExpression Session("^sessions/[0-9a-f]{32}\\.json$");
        int Removed = 0;
        for (const auto& Name : Files)
            if ((QFileInfo(Name).fileName() == Name || Session.match(Name).hasMatch()) && QFile::remove(root_ + "/" + Name)) ++Removed;
        QFile::remove(root_ + "/migrated.json");
        // Nothing of anyone's left: the folder goes with its leftovers (fences, temporary originals).
        if (Next.isEmpty() && Sessions().isEmpty()) {
            Lock.unlock(); QDir(root_).removeRecursively(); QDir().rmdir(QFileInfo(root_).absolutePath());
        }
        return Removed;
    }

}
