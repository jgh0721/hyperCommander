#include "stdafx.h"
#include "directoryApply.hpp"
#include "saveRecovery.hpp"
#include "requestFile.hpp"
#include "directoryText.hpp"
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include "session.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSet>
#include <algorithm>
#include <io.h>

namespace hc::compare
{
    namespace
    {
        using Evidence = QMap<QString, QJsonObject>;
        struct Action
        {
            QString path_, kind_;
            std::optional<storage::EntrySnapshot> source_;
            QJsonObject desired_;
            std::optional<std::array<storage::EntrySnapshot, 3>> merge_;
            QString encoding_;
        };
        storage::Locator locator(const QString& Path)
        { return {Path.startsWith("//") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Path.toUtf8().toStdString()}; }
        template<class T> T require(storage::Result<T> Value)
        { if (!Value.HasValue()) throw Failure(Value.Failure().code_); return std::move(Value.Value()); }
        storage::OperationContext context(const Budget& Limits)
        { storage::OperationContext ctx; ctx.deadline_ = Limits.deadline_; ctx.workerRead_ = true; ctx.denyConcurrentMutation_ = true; return ctx; }
        auto writer(const QString& Path)
        { const auto at = locator(Path); return storage::MakeNativeWritableStorage(at.kind_, storage::MakeNativeReadProvider(at.kind_)); }
        QJsonObject json(const QByteArray& Data)
        {
            QJsonParseError error; const auto doc = QJsonDocument::fromJson(Data, &error);
            if (error.error != QJsonParseError::NoError || !doc.isObject()) throw Failure("DirectoryJsonInvalid"); return doc.object();
        }
        void keys(const QJsonObject& Object, const QStringList& Expected)
        { auto actual = Object.keys(), wanted = Expected; actual.sort(); wanted.sort(); if (actual != wanted) throw Failure("DirectorySchemaInvalid"); }
        QString text(const QJsonObject& Object, const QString& Key)
        { if (!Object[Key].isString()) throw Failure("DirectorySchemaInvalid"); return Object[Key].toString(); }
        QString relative(const QJsonObject& Object)
        {
            const auto path = text(Object, "path");
            if (path.isEmpty() || path.size() > 32760 || path.startsWith('/') || path.contains('\\') || path.contains(':')) throw Failure("DirectoryRelativePathInvalid");
            // Reuse the native component validator without requiring this path to exist.
            const auto checked = CheckedDirectoryPath(QDir::tempPath() + '/' + path);
            if (!checked.startsWith(CheckedDirectoryPath(QDir::tempPath()) + '/', Qt::CaseInsensitive)) throw Failure("DirectoryRelativePathInvalid");
            return path;
        }
        QString identity(const QString& Revision)
        {
            // Native directory revisions already contain creation time + volume/file ID and omit child mtime.
            if (Revision.startsWith("directory:")) return Revision;
            const auto at = Revision.indexOf(":identity:"); if (at < 0) throw Failure("DirectoryIdentityUnavailable"); return Revision.mid(at);
        }
        bool sameEvidence(const QJsonObject& A, const QJsonObject& B)
        {
            if (A.isEmpty() || B.isEmpty()) return A.isEmpty() == B.isEmpty();
            if (A["directory"] != B["directory"]) return false;
            if (A["directory"].toBool()) return identity(A["revision"].toString()) == identity(B["revision"].toString());
            return A == B;
        }
        bool desired(const Action& Action, const QJsonObject& Evidence)
        {
            if (Action.kind_ == "remove") return Evidence.isEmpty();
            if (Action.kind_ == "mkdir") return Evidence["directory"].toBool();
            if (Evidence.isEmpty() || Evidence["directory"].toBool() || Evidence["sha256"] != Action.desired_["sha256"] || Evidence["size"] != Action.desired_["size"]) return false;
            const auto wanted = Action.desired_["copy"].toObject(), actual = Evidence["copy"].toObject();
            // DACL inheritance may change the final descriptor. Its observed value
            // is recorded durably and verified on resume; an ambiguous ACL commit is never adopted.
            if (wanted.contains("dacl") && (!actual["dacl"].isString() || !actual["protected"].isBool())) return false;
            for (auto it = wanted.cbegin(); it != wanted.cend(); ++it)
                if (it.key() != "dacl" && it.key() != "protected" && actual[it.key()] != it.value()) return false;
            return true;
        }
        Evidence inventory(const QJsonObject& Object, storage::CopyOptions Copy)
        {
            keys(Object, {"path", "exists", "revision", "entries"});
            if (!Object["exists"].isBool() || !Object["entries"].isArray()) throw Failure("DirectorySchemaInvalid");
            Evidence result;
            const auto entries = Object["entries"].toArray();
            if (Object["exists"].toBool())
                result.insert({}, QJsonObject{{"directory", true}, {"revision", text(Object, "revision")}, {"size", "0"}, {"sha256", ""}});
            else if (!entries.isEmpty() || !text(Object, "revision").isEmpty()) throw Failure("DirectorySchemaInvalid");
            for (const auto& value : entries)
            {
                if (!value.isObject()) throw Failure("DirectorySchemaInvalid"); auto entry = value.toObject();
                QStringList expectedKeys{"path", "directory", "size", "revision", "sha256"};
                if (!entry["directory"].toBool() && DirectoryCopyExtras(Copy)) { expectedKeys.append("copy"); if (!entry["copy"].isObject()) throw Failure("DirectorySchemaInvalid"); }
                keys(entry, expectedKeys);
                const auto path = relative(entry).toCaseFolded();
                if (result.contains(path) || !entry["directory"].isBool()) throw Failure("DirectorySchemaInvalid");
                bool ok = false; const auto size = text(entry, "size"); size.toULongLong(&ok); if (!ok) throw Failure("DirectorySchemaInvalid");
                identity(text(entry, "revision")); const auto digest = text(entry, "sha256");
                if (entry["directory"].toBool() ? !digest.isEmpty() : digest.size() != 64) throw Failure("DirectorySchemaInvalid");
                entry.remove("path"); result.insert(path, entry);
            }
            return result;
        }
        Evidence capture(const DirectorySnapshot& Snapshot, const Budget& Limits, storage::CopyOptions Copy, const std::optional<DirectoryTransferScope>& Scope)
        {
            Evidence result;
            result.insert({}, DirectoryEntryEvidence(Snapshot.entry_, Limits, Copy));
            for (auto it = Snapshot.entries_.cbegin(); it != Snapshot.entries_.cend(); ++it)
                if (!Scope || Scope->Contains(it.key())) result.insert(it.key(), DirectoryEntryEvidence(Snapshot.Expand(*it), Limits, Copy));
            return result;
        }
        void validateEvidence(const Evidence& Expected, const Evidence& Actual)
        {
            if (Expected.size() != Actual.size()) throw Failure("DirectorySnapshotMismatch");
            for (auto it = Expected.cbegin(); it != Expected.cend(); ++it)
                if (!Actual.contains(it.key()) || !sameEvidence(it.value(), Actual.value(it.key()))) throw Failure("DirectorySnapshotMismatch");
        }
        QJsonObject inspect(const QString& Path, const Budget& Limits, storage::CopyOptions Copy)
        {
            CheckedDirectoryPath(Path); const auto entry = require(writer(Path)->Inspect(locator(Path), context(Limits)));
            return entry ? DirectoryEntryEvidence(*entry, Limits, Copy) : QJsonObject{};
        }
        void append(QFile& File, const QJsonObject& Event)
        {
            const auto bytes = QJsonDocument(Event).toJson(QJsonDocument::Compact) + "\r\n";
            if (File.size() + bytes.size() > directoryPlanLimit || File.write(bytes) != bytes.size() || !File.flush() || File.handle() < 0)
                throw Failure("DirectoryJournalWriteFailed");
            const auto handle = _get_osfhandle(File.handle());
            if (handle == -1 || !FlushFileBuffers(reinterpret_cast<HANDLE>(handle))) throw Failure("DirectoryJournalFlushFailed");
        }
        void copy(const Action& Action, const QString& Destination, const QJsonObject& Before, Result& Value, const Budget& Limits, storage::CopyOptions Copy)
        {
            const auto& source = *Action.source_; const auto provider = storage::MakeNativeReadProvider(source.locator_.kind_); auto ctx = context(Limits);
            ctx.expectedWriteBytes_ = source.size_;
            const auto bound = require(provider->Resolve(source.locator_, ctx).get());
            if (bound.id_.revision_ != source.id_.revision_) throw Failure("DirectorySourceChanged");
            const auto input = require(provider->OpenRead(bound.id_, ctx).get());
            auto destination = writer(Destination); storage::DestinationExpectation expected;
            if (!Before.isEmpty()) expected = {true, storage::ResourceRevision{Before["revision"].toString().toStdString()}};
            auto options = Copy; options.verify_ = true;
            if (DirectoryCopyExtras(Copy) && DirectoryCopyEvidence(source, Limits, Copy) != Action.desired_["copy"].toObject()) throw Failure("DirectorySourceChanged");
            SaveRecoveryJournal saveJournal; ctx.writeCheckpoint_ = saveJournal.Checkpoint();
            auto opened = destination->BeginCopy(locator(Destination), expected, options, ctx);
            saveJournal.Track(Value.recovery_); auto output = require(std::move(opened));
            try
            {
                require(output->ConfigureCopy(bound, options, ctx));
                if (Copy.metadata_) require(output->SetMetadata({bound.modifiedUtcMs_, bound.attributes_}, ctx));
                std::uint64_t size = 0;
                for (;;)
                {
                    Limits.Check(); const auto chunk = require(input->Read(1024 * 1024, ctx).get());
                    if (!chunk.bytes_.empty())
                    { require(output->Append(chunk.bytes_, ctx)); require(output->RecordSourceBytes(chunk.bytes_, ctx)); }
                    size += chunk.bytes_.size();
                    if (chunk.eof_) break; if (chunk.bytes_.empty()) throw Failure("ReadMadeNoProgress");
                }
                if (QString::number(size) != Action.desired_["size"] || QString::fromStdString(require(output->RecordedSourceSha256())) != Action.desired_["sha256"] ||
                    require(provider->Stat(bound.id_, ctx).get()).id_.revision_ != source.id_.revision_) throw Failure("DirectorySourceChanged");
                while (!require(output->AdvanceCopyExtras(std::numeric_limits<std::uint64_t>::max(), ctx)).done_) Limits.Check();
                if (DirectoryCopyExtras(Copy) && DirectoryCopyEvidence(source, Limits, Copy) != Action.desired_["copy"].toObject()) throw Failure("DirectorySourceChanged");
                while (!require(output->VerifyContent(ctx))) Limits.Check();
                Limits.Check(); const auto receipt = require(output->Commit(ctx));
                if (!receipt.destinationCommitted_) throw Failure("NotCommitted");
                Value.commit_ = "Partial";
                saveJournal.Complete(receipt, Value.warnings_, Value.recovery_);
            }
            catch (...)
            {
                const auto aborted = output->Abort();
                if (!aborted.HasValue()) Value.warnings_.append(QString::fromStdString(aborted.Failure().code_));
                throw;
            }
        }
    }
    namespace
    {
        const DirectorySnapshot& mutationTree(const Request& Input, const Result& Comparison, int Side)
        {
            if (Input.readOnlyInputs_ || !Comparison.directoryComplete_ || Comparison.completion_ != "Complete" || !Comparison.directories_
                || Side < 0 || Side > (Input.file3_.isEmpty() ? 1 : 2) || std::size_t(Side) >= Comparison.directories_->size())
                throw Failure("DirectoryMutationRequiresWritableComparison");
            return (*Comparison.directories_)[Side];
        }
        Request mutationGuard(const Request& Input, int Side)
        {
            auto Guard = Input;
            const std::array Roots{Input.file1_, Input.file2_, Input.file3_.isEmpty() ? Input.base_ : Input.file3_};
            for (int I = 0; I < 3; ++I) if (I != Side && !Roots[I].isEmpty()) Guard.protectedInputs_.append(Roots[I]);
            return Guard;
        }
        storage::EntrySnapshot mutationEntry(const DirectorySnapshot& Tree, const QString& Path, const Budget& Limits)
        {
            Limits.Check();
            const auto Found = Tree.entries_.constFind(Path.toCaseFolded());
            if (Found == Tree.entries_.cend() || Found->link_) throw Failure("DirectoryMutationSelectionMissing");
            const auto Entry = Tree.Expand(*Found);
            const auto Provider = storage::MakeNativeReadProvider(Entry.locator_.kind_);
            auto Current = require(Provider->Resolve(Entry.locator_, context(Limits)).get());
            if (!Entry.id_.revision_ || Current.id_.revision_ != Entry.id_.revision_) throw Failure("DirectorySourceChanged");
            // The compact comparison snapshot omits the provider ID required by native mutations.
            return Current;
        }
        template<class Items, class Apply>
        Result applyMutations(const Items& Values, QString Operation, const QString& Outcome, Apply Mutation)
        {
            Result Value; Value.operation_ = std::move(Operation);
            for (const auto& Item : Values)
            {
                try { Mutation(Item); Value.commit_ = "Partial"; }
                catch (const Failure& Error) { Value.error_ = QString::fromStdString(Error.code_); return Value; }
                catch (const std::exception& Error) { Value.error_ = QString::fromUtf8(Error.what()); return Value; }
            }
            if (Value.commit_ == "Partial") Value.commit_ = "Committed";
            Value.completion_ = "Complete"; Value.outcome_ = Outcome; Value.exitCode_ = 0; return Value;
        }
    }
    Result RenameDirectoryEntry(const Request& Input, const Result& Comparison, int Side, const QString& Path, const QString& Name, const Budget& Limits)
    {
        auto Value = RenameDirectoryEntries(Input, Comparison, Side, {{Path, Name}}, Limits);
        if (!Value.error_.isEmpty()) throw Failure(Value.error_.toStdString());
        return Value;
    }
    Result RenameDirectoryEntries(const Request& Input, const Result& Comparison, int Side,
        const QList<std::pair<QString, QString>>& Names, const Budget& Limits)
    {
        const auto& Tree = mutationTree(Input, Comparison, Side);
        const auto Guard = mutationGuard(Input, Side);
        const auto Context = context(Limits);
        struct Rename { storage::EntrySnapshot entry_; QString from_, to_; };
        QList<Rename> Items;
        QSet<QString> Sources, Destinations;
        for (const auto& [Path, Name] : Names)
        {
            if (Name.isEmpty() || Name == "." || Name == ".." || std::any_of(Name.cbegin(), Name.cend(), [](QChar Char) {
                return Char.unicode() < 32 || QStringLiteral("/\\:<>\"|?*").contains(Char);
            }))
                throw Failure("DirectoryRenameInvalidName");
            auto Entry = mutationEntry(Tree, Path, Limits);
            const auto From = CheckedDirectoryPath(QString::fromStdString(Entry.locator_.root_));
            if (QFileInfo(From).fileName() == Name) continue;
            // Retain the requested spelling for a case-only rename.
            const auto To = QDir(QFileInfo(From).absolutePath()).filePath(Name);
            const auto Destination = CheckedDirectoryPath(To).toCaseFolded();
            CheckProtectedInputs(Guard, {From, To}, Limits);
            if (Sources.contains(From.toCaseFolded()) || Destinations.contains(Destination)
                || (Destination != From.toCaseFolded() && require(writer(From)->Inspect(locator(To), Context))))
                throw Failure("DirectoryRenameDestinationExists");
            Sources.insert(From.toCaseFolded()); Destinations.insert(Destination);
            Items.push_back({std::move(Entry), From, To});
        }
        // Apply nested items first so renaming a parent keeps the selected child paths valid.
        std::sort(Items.begin(), Items.end(), [](const auto& A, const auto& B) { return A.from_.count('/') > B.from_.count('/'); });
        return applyMutations(Items, "directory-rename", "Renamed", [&](const auto& Item) {
            Limits.Check(); require(writer(Item.from_)->Rename(Item.entry_, locator(Item.to_), Context));
        });
    }
    Result DeleteDirectoryEntries(const Request& Input, const Result& Comparison, int Side,
        const QStringList& Paths, bool Recycle, const Budget& Limits)
    {
        const auto& Tree = mutationTree(Input, Comparison, Side);
        const auto Guard = mutationGuard(Input, Side);
        auto Context = context(Limits);
        QMap<QString, storage::EntrySnapshot> Roots;
        for (const auto& Path : Paths) Roots.insert(Path.toCaseFolded(), mutationEntry(Tree, Path, Limits));
        QList<storage::EntrySnapshot> Items;
        for (auto It = Roots.cbegin(); It != Roots.cend(); ++It)
        {
            bool Nested = false;
            for (auto Slash = It.key().lastIndexOf('/'); Slash >= 0; Slash = It.key().lastIndexOf('/', Slash - 1))
                if (Roots.contains(It.key().left(Slash))) { Nested = true; break; }
            if (Nested) continue;
            const auto Path = CheckedDirectoryPath(QString::fromStdString(It->locator_.root_));
            CheckProtectedInputs(Guard, {Path}, Limits);
            if (It->directory_ && !Recycle)
            {
                const auto Contents = CaptureDirectory(Path, {}, Limits);
                if (Contents.entry_.id_.revision_ != It->id_.revision_) throw Failure("DirectorySourceChanged");
                const auto Prefix = It.key() + '/';
                for (auto Before = Tree.entries_.lowerBound(Prefix); Before != Tree.entries_.cend() && Before.key().startsWith(Prefix); ++Before)
                {
                    const auto Current = Contents.entries_.constFind(Before.key().mid(Prefix.size()));
                    if (Current == Contents.entries_.cend() || Current->revision_ != Before->revision_) throw Failure("DirectorySourceChanged");
                }
                for (auto Child = Contents.entries_.cend(); Child != Contents.entries_.cbegin(); )
                {
                    --Child;
                    Limits.Check();
                    if (Child->link_) throw Failure("ReparseDirectoryUnsupported");
                    Items.push_back(mutationEntry(Contents, Child.key(), Limits));
                }
            }
            Items.push_back(It.value());
        }
        return applyMutations(Items, "directory-delete", "Deleted", [&](const auto& Item) {
            Limits.Check();
            const auto Writer = writer(CheckedDirectoryPath(QString::fromStdString(Item.locator_.root_)));
            if (Recycle) require(Writer->Recycle(Item, Context));
            else require(Writer->Remove(Item, Context));
        });
    }
    void ApplyDirectoryPlan(const Request& Input, Result& Value, const Budget& Limits, const std::function<void(std::size_t)>& AfterCommit)
    {
        Value.operation_ = "directory-apply";
        const auto planPath = CheckedDirectoryPath(Input.applyPlan_);
        QFile file(planPath); if (!file.open(QIODevice::ReadOnly) || file.size() > directoryPlanLimit) throw Failure("DirectoryPlanReadFailed");
        const auto bytes = file.readAll(); if (file.error() != QFileDevice::NoError) throw Failure("DirectoryPlanReadFailed"); file.close();
        const auto plan = json(bytes); Value.directoryPlan_ = plan;
        if (!Input.applyPlanDigest_.isEmpty() && Input.applyPlanDigest_ != QString::fromLatin1(hc::crypto::Sha256::Hash(QJsonDocument(plan).toJson(QJsonDocument::Compact)).toHex()))
            throw Failure("DirectoryPlanChanged");
        const bool scoped = plan["schemaVersion"] == 5;
        const bool extended = scoped || plan["schemaVersion"] == 4;
        const bool transfer = plan["schemaVersion"] == 3 || (extended && plan.contains("transfer"));
        const bool textMerge = plan["schemaVersion"] == 2 || (extended && !transfer);
        storage::CopyOptions copyPolicy{false, true, false, false};
        if (extended)
        {
            if (!plan["copyPolicy"].isObject()) throw Failure("DirectorySchemaInvalid"); const auto copy = plan["copyPolicy"].toObject(); keys(copy, {"metadata", "acl", "streams"});
            for (const auto& key : {"metadata", "acl", "streams"}) if (!copy[key].isBool()) throw Failure("DirectorySchemaInvalid");
            copyPolicy = {copy["metadata"].toBool(), true, copy["acl"].toBool(), copy["streams"].toBool()};
        }
        QStringList expectedKeys{"kind", "schemaVersion", "roots", "output", "include", "exclude", "overwrite", "mirror", "actions"};
        std::optional<DirectoryTransferScope> scope;
        if (scoped) {
            expectedKeys.append("selection");
            QStringList paths;
            if (!transfer || !plan["selection"].isArray()) throw Failure("DirectorySchemaInvalid");
            for (const auto& path : plan["selection"].toArray())
                paths.append(relative(QJsonObject{{"path", path}}));
            if (paths.isEmpty()) throw Failure("DirectorySchemaInvalid");
            scope.emplace(paths);
        }
        if (extended) expectedKeys.append("copyPolicy");
        if (transfer) expectedKeys.append("transfer");
        if (textMerge) expectedKeys.append("textMerge"); keys(plan, expectedKeys);
        if (transfer && (plan["transfer"] != true || plan["mirror"] != false)) throw Failure("DirectorySchemaInvalid");
        QString encoding;
        if (textMerge)
        {
            const auto policy = plan["textMerge"].toObject(); keys(policy, {"engine", "encoding"}); encoding = text(policy, "encoding");
            if ((policy["engine"] != "myers-bounded-1" && policy["engine"] != "myers-bounded-2" && policy["engine"] != textEngineVersion) || !QStringList{"", "UTF-8", "UTF-16LE", "UTF-16BE", "CP949"}.contains(encoding)) throw Failure("DirectoryTextPolicyUnsupported");
            if (policy["engine"] != textEngineVersion) for (const auto& action : plan["actions"].toArray())
                if (action.toObject()["choice"] == "merge") throw Failure("DirectoryTextPlanEngineChanged");
        }
        if (plan["kind"] != "HyperCompareDirectoryPlan" || (plan["schemaVersion"] != 1 && !textMerge && !transfer) || !plan["roots"].isArray() ||
            !plan["output"].isObject() || !plan["actions"].isArray() || !plan["overwrite"].isBool() || !plan["mirror"].isBool()) throw Failure("DirectorySchemaInvalid");
        DirectoryPolicy policy;
        for (const auto& key : {QString("include"), QString("exclude")})
        {
            if (!plan[key].isArray()) throw Failure("DirectorySchemaInvalid");
            for (const auto& pattern : plan[key].toArray())
            { if (!pattern.isString()) throw Failure("DirectorySchemaInvalid"); (key == "include" ? policy.include_ : policy.exclude_).append(pattern.toString()); }
        }
        const auto destination = plan["output"].toObject(); const auto output = CheckedDirectoryPath(text(destination, "path"));
        if (QDir(output).isRoot()) throw Failure("DirectoryOutputRootUnsupported");
        const auto journalPath = CheckedDirectoryPath(Input.journal_.isEmpty() ? planPath + ".journal" : Input.journal_);
        CheckProtectedInputs(Input, {output, journalPath}, Limits);
        if (journalPath.compare(planPath, Qt::CaseInsensitive) == 0 || DirectoryPathsOverlap(output, journalPath) || DirectoryPathsOverlap(output, planPath)) throw Failure("DirectoryArtifactOverlapsRoot");
        auto expected = inventory(destination, copyPolicy); std::vector<DirectorySnapshot> roots; std::vector<Evidence> evidence;
        const auto rootList = plan["roots"].toArray(); if (transfer ? rootList.size() != 1 : (rootList.size() < 2 || rootList.size() > 3)) throw Failure("DirectorySchemaInvalid");
        QSet<QString> candidates;
        for (const auto& value : rootList)
        {
            if (!value.isObject()) throw Failure("DirectorySchemaInvalid"); const auto root = value.toObject();
            const auto path = CheckedDirectoryPath(text(root, "path"));
            if (DirectoryPathsOverlap(path, output) || DirectoryPathsOverlap(path, journalPath) || DirectoryPathsOverlap(path, planPath)) throw Failure("DirectoryOutputOverlapsInput");
            roots.push_back(CaptureDirectory(path, policy, Limits)); evidence.push_back(inventory(root, copyPolicy));
            validateEvidence(evidence.back(), capture(roots.back(), Limits, copyPolicy, scope));
            for (auto it = roots.back().entries_.cbegin(); it != roots.back().entries_.cend(); ++it) if (!scope || scope->Contains(it.key())) candidates.insert(it.key());
        }
        if (transfer || plan["mirror"].toBool()) for (auto it = expected.cbegin(); it != expected.cend(); ++it) if (!it.key().isEmpty()) candidates.insert(it.key());
        std::vector<Action> removals, directories, copies;
        if (!expected.contains({})) directories.push_back({{}, "mkdir", {}, {}});
        QSet<QString> seen; QMap<QString, bool> chosen;
        const auto actions = plan["actions"].toArray();
        for (const auto& value : actions)
        {
            Limits.Check(); if (!value.isObject()) throw Failure("DirectorySchemaInvalid"); const auto item = value.toObject();
            keys(item, {"path", "choice", "reason"}); const auto path = relative(item), key = path.toCaseFolded(), choice = text(item, "choice");
            text(item, "reason");
            if (seen.contains(key) || !candidates.contains(key)) throw Failure("DirectoryActionScopeInvalid"); seen.insert(key);
            if (choice == "unresolved") throw Failure("DirectoryDecisionsRequired");
            if (transfer && choice != "left" && choice != "keep") throw Failure("DirectoryChoiceInvalid");
            if (transfer && choice == "keep")
            {
                const auto before = expected.value(key); if (!before.isEmpty()) chosen.insert(key, before["directory"].toBool());
                continue;
            }
            const QStringList roles{"left", "right", "base"}; const auto side = roles.indexOf(choice);
            std::optional<storage::EntrySnapshot> source;
            QJsonObject desiredEntry;
            std::optional<std::array<storage::EntrySnapshot, 3>> mergeInputs;
            if (choice == "merge")
            {
                if (!textMerge || roots.size() != 3 || DirectoryCopyExtras(copyPolicy)) throw Failure("DirectoryChoiceInvalid");
                std::array<storage::EntrySnapshot, 3> inputs;
                for (std::size_t side = 0; side < 3; ++side)
                { if (!roots[side].entries_.contains(key)) throw Failure("DirectoryChoiceInvalid"); inputs[side] = roots[side].Expand(roots[side].entries_.value(key)); }
                const auto merged = MergeDirectoryText(inputs, encoding, Limits); if (!merged) throw Failure("DirectoryTextMergeUnavailable");
                source = inputs[0]; mergeInputs = inputs;
                desiredEntry = {{"directory", false}, {"size", QString::number(merged->size())}, {"sha256", QString::fromLatin1(hc::crypto::Sha256::Hash(*merged).toHex())}};
                chosen.insert(key, false);
            }
            else if (choice != "omit")
            {
                if (side < 0 || std::size_t(side) >= roots.size() || !roots[std::size_t(side)].entries_.contains(key)) throw Failure("DirectoryChoiceInvalid");
                source = roots[std::size_t(side)].Expand(roots[std::size_t(side)].entries_.value(key)); desiredEntry = evidence[std::size_t(side)].value(key);
                chosen.insert(key, source->directory_);
            }
            const auto before = expected.value(key);
            const bool remove = !before.isEmpty() && (!source || before["directory"].toBool() != source->directory_);
            if (remove)
            {
                if (!Input.allowDelete_) throw Failure("DirectoryDeletionAuthorizationRequired");
                removals.push_back({path, "remove", {}, {}});
            }
            if (!source) continue;
            if (source->directory_)
            { if (before.isEmpty() || remove) directories.push_back({path, "mkdir", {}, {}}); }
            else
            {
                if (!before.isEmpty() && !remove && before["sha256"] == desiredEntry["sha256"] && before["size"] == desiredEntry["size"] && before["copy"] == desiredEntry["copy"]) continue;
                if (!before.isEmpty() && !plan["overwrite"].toBool()) throw Failure("OutputExists");
                copies.push_back({path, mergeInputs ? "merge" : "copy", source, desiredEntry, mergeInputs, encoding});
            }
        }
        if (seen != candidates) throw Failure("DirectoryActionScopeInvalid");
        // Every selected child must have a selected directory parent. No implicit resurrection after a deletion choice.
        for (auto it = chosen.cbegin(); it != chosen.cend(); ++it)
        {
            auto parent = it.key();
            while (parent.contains('/'))
            { parent = parent.left(parent.lastIndexOf('/')); if (!chosen.contains(parent) || !chosen.value(parent)) throw Failure("DirectoryParentChoiceConflict"); }
        }
        QSet<QString> removed; for (const auto& action : removals) removed.insert(action.path_.toCaseFolded());
        for (auto it = expected.cbegin(); it != expected.cend(); ++it)
        {
            auto parent = it.key();
            while (parent.contains('/'))
            { parent = parent.left(parent.lastIndexOf('/')); if (removed.contains(parent) && !removed.contains(it.key())) throw Failure("DirectoryPreservedChildConflict"); }
        }
        auto depthOrder = [](const Action& A, const Action& B) {
            const auto ad = A.path_.count('/'), bd = B.path_.count('/'); return ad == bd ? A.path_ < B.path_ : ad < bd;
        };
        std::sort(removals.begin(), removals.end(), [&](const Action& A, const Action& B) { return depthOrder(B, A); });
        std::sort(directories.begin(), directories.end(), depthOrder);
        std::sort(copies.begin(), copies.end(), [](const Action& A, const Action& B) { return A.path_ < B.path_; });
        std::vector<Action> schedule = std::move(removals); schedule.insert(schedule.end(), directories.begin(), directories.end()); schedule.insert(schedule.end(), copies.begin(), copies.end());
        const auto pathOf = [&](const Action& Action) { return Action.path_.isEmpty() ? output : output + '/' + Action.path_; };
        // Serialize all plans targeting this output, including plans with different journal locations.
        const auto lockName = QFileInfo(output).absolutePath() + "/.hypercompare-" + QString::fromLatin1(hc::crypto::Sha256::Hash(output.toCaseFolded().toUtf8()).toHex()) + ".lock";
        CheckedDirectoryPath(lockName); QLockFile lock(lockName); if (!lock.tryLock(0)) throw Failure("DirectoryOutputBusy");
        const auto planDigest = QString::fromLatin1(hc::crypto::Sha256::Hash(QJsonDocument(plan).toJson(QJsonDocument::Compact)).toHex());
        QFile journal(journalPath); std::size_t completed = 0; bool pending = false, pendingCommitted = false; qint64 validBytes = 0;
        if (Input.resume_)
        {
            if (!journal.open(QIODevice::ReadOnly) || journal.size() > directoryPlanLimit) throw Failure("DirectoryJournalReadFailed");
            const auto header = json(journal.readLine(4096));
            if (header["kind"] != "HyperCompareDirectoryJournal" || header["schemaVersion"] != 1 || header["planSha256"] != planDigest) throw Failure("DirectoryJournalMismatch");
            validBytes = journal.pos();
            while (!journal.atEnd())
            {
                Limits.Check(); const auto line = journal.readLine(32768);
                if (!line.endsWith('\n')) { if (!journal.atEnd()) throw Failure("DirectoryJournalInvalid"); break; }
                const auto event = json(line); keys(event, {"index", "phase", "after"});
                if (event["index"].toInteger(-1) != qint64(completed) || completed >= schedule.size()) throw Failure("DirectoryJournalInvalid");
                if (event["phase"] == "pending" && !pending) pending = true;
                else if (event["phase"] == "done" && pending && event["after"].isObject())
                {
                    const auto after = event["after"].toObject(); if (!desired(schedule[completed], after)) throw Failure("DirectoryJournalInvalid");
                    const auto key = schedule[completed].path_.toCaseFolded(); if (after.isEmpty()) expected.remove(key); else expected[key] = after;
                    ++completed; pending = false;
                }
                else throw Failure("DirectoryJournalInvalid");
                validBytes = journal.pos();
            }
            journal.close();
            if (pending)
            {
                const auto& action = schedule[completed]; const auto actual = inspect(pathOf(action), Limits, copyPolicy);
                if (!sameEvidence(expected.value(action.path_.toCaseFolded()), actual))
                {
                    if ((copyPolicy.acl_ && action.kind_ == "copy") || !desired(action, actual))
                    { Value.commit_ = "Partial"; Value.recovery_.append(journalPath); throw Failure("DirectoryRecoveryRequired"); }
                    pendingCommitted = true;
                    const auto key = action.path_.toCaseFolded(); if (actual.isEmpty()) expected.remove(key); else expected[key] = actual;
                }
            }
        }
        else if (QFileInfo::exists(journalPath)) throw Failure("DirectoryJournalExistsUseResume");
        Evidence actual;
        if (QFileInfo::exists(output)) actual = capture(CaptureDirectory(output, {}, Limits), Limits, copyPolicy, scope);
        validateEvidence(expected, actual);
        for (const auto& snapshot : roots) ValidateDirectory(snapshot, policy, Limits);
        if (Input.dryRun_) { Value.outcome_ = "Validated"; Value.exitCode_ = 0; Value.completion_ = "Complete"; return; }
        if (!journal.open(Input.resume_ ? QIODevice::ReadWrite : QIODevice::WriteOnly | QIODevice::NewOnly)) throw Failure("DirectoryJournalOpenFailed");
        if (Input.resume_) { if (!journal.resize(validBytes) || !journal.seek(validBytes)) throw Failure("DirectoryJournalWriteFailed"); }
        else append(journal, {{"kind", "HyperCompareDirectoryJournal"}, {"schemaVersion", 1}, {"planSha256", planDigest}});
        Value.recovery_.append(journalPath);
        if (completed || pending) Value.commit_ = "Partial";
        for (; completed < schedule.size(); ++completed)
        {
            Limits.Check(); const auto& action = schedule[completed]; const auto path = pathOf(action), key = action.path_.toCaseFolded();
            const auto before = inspect(path, Limits, copyPolicy);
            if (!sameEvidence(expected.value(key), before)) throw Failure("DirectoryTargetChanged");
            if (!pending) append(journal, {{"index", qint64(completed)}, {"phase", "pending"}, {"after", QJsonObject{}}});
            if (!(pending && pendingCommitted))
            {
                if (action.kind_ == "copy") copy(action, path, before, Value, Limits, copyPolicy);
                else if (action.kind_ == "merge")
                {
                    const auto data = MergeDirectoryText(*action.merge_, action.encoding_, Limits);
                    if (!data || QString::number(data->size()) != action.desired_["size"] || QString::fromLatin1(hc::crypto::Sha256::Hash(*data).toHex()) != action.desired_["sha256"])
                        throw Failure("DirectorySourceChanged");
                    storage::DestinationExpectation expectation;
                    if (!before.isEmpty()) expectation = {true, storage::ResourceRevision{before["revision"].toString().toStdString()}};
                    SaveRecoveryJournal saveJournal; auto ctx = context(Limits); ctx.writeCheckpoint_ = saveJournal.Checkpoint();
                    const auto saved = document::SaveDocumentBytes(*writer(path), locator(path), expectation,
                        {reinterpret_cast<const std::byte*>(data->constData()), std::size_t(data->size())}, ctx);
                    saveJournal.Track(Value.recovery_); const auto receipt = require(saved);
                    if (!receipt.destinationCommitted_) throw Failure("NotCommitted");
                    Value.commit_ = "Partial";
                    saveJournal.Complete(receipt, Value.warnings_, Value.recovery_);
                }
                else if (action.kind_ == "mkdir") require(writer(path)->MakeDirectory(locator(path), context(Limits)));
                else
                {
                    auto destinationWriter = writer(path); const auto entry = require(destinationWriter->Inspect(locator(path), context(Limits)));
                    if (!entry || !sameEvidence(before, DirectoryEntryEvidence(*entry, Limits, copyPolicy))) throw Failure("DirectoryTargetChanged");
                    require(destinationWriter->Remove(*entry, context(Limits)));
                }
                Value.commit_ = "Partial";
            }
            // Once committed, record evidence even when cancellation arrives between commit and journaling.
            auto recordBudget = Limits; recordBudget.canceled_ = nullptr;
            recordBudget.deadline_ = std::max(Limits.deadline_, std::chrono::steady_clock::now() + std::chrono::seconds(10));
            const auto after = inspect(path, recordBudget, copyPolicy); if (!desired(action, after)) throw Failure("DirectoryCommitVerificationFailed");
            append(journal, {{"index", qint64(completed)}, {"phase", "done"}, {"after", after}});
            if (after.isEmpty()) expected.remove(key); else expected[key] = after; pending = false; pendingCommitted = false;
            if (AfterCommit) AfterCommit(completed + 1);
        }
        Value.commit_ = "Committed"; Value.outcome_ = "Saved"; Value.exitCode_ = 0; Value.completion_ = "Complete";
    }
}
