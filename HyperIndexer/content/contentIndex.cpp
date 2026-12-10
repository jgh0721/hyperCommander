#include "stdafx.h"
#include "contentIndex.hpp"
#include "extract.hpp"
#include "hangulTokenizer.hpp"
#include "collect/directoryCollector.hpp"
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "UniqueLibs/koreanSearchPattern.hpp"
#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QScopeGuard>
#include <QRandomGenerator>
#include <QJsonArray>
#include <QDirListing>
#include <QStringTokenizer>
#include <array>
#include <limits>
#include <memory>

namespace hc::index
{
    namespace
    {
        using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        bool Exec(sqlite3* Db, const char* Sql) { return sqlite3_exec(Db, Sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
        Connection Open(const QString& Path, bool Write)
        {
            sqlite3* Handle = nullptr;
            if (!sqlite::Runtime::Load()) return {nullptr, sqlite3_close_v2};
            const auto Result = sqlite3_open_v2(Path.toUtf8(), &Handle, Write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY, nullptr);
            Connection Db(Handle, sqlite3_close_v2);
            if (Result != SQLITE_OK) return {nullptr, sqlite3_close_v2};
            sqlite3_busy_timeout(Handle, 3000);
            if (!RegisterHangulTokenizer(Handle)) return {nullptr, sqlite3_close_v2};
            if (!Exec(Handle, "PRAGMA cache_size=-8192; PRAGMA mmap_size=0;")) return {nullptr, sqlite3_close_v2};
            return Db;
        }
        Statement Prepare(sqlite3* Db, const char* Sql)
        {
            sqlite3_stmt* Stmt = nullptr;
            sqlite3_prepare_v2(Db, Sql, -1, &Stmt, nullptr);
            return {Stmt, sqlite3_finalize};
        }
        bool Bind(sqlite3_stmt* Stmt, int Index, const QByteArray& Bytes)
        {
            return sqlite3_bind_text(Stmt, Index, Bytes.constData(), int(Bytes.size()), SQLITE_TRANSIENT) == SQLITE_OK;
        }
        QString Field(sqlite3_stmt* Stmt, int I)
        {
            const auto* Value = sqlite3_column_text(Stmt, I);
            return Value ? QString::fromUtf8(reinterpret_cast<const char*>(Value), sqlite3_column_bytes(Stmt, I)) : QString{};
        }
        bool ClearBuild(const QString& Stage)
        {
            for (const auto& Suffix : {"", "-wal", "-shm", "-journal"}) {
                const auto Path = Stage + Suffix;
                if (QFileInfo::exists(Path) && !QFile::remove(Path)) return false;
            }
            return true;
        }

        bool WithinFolder(QStringView Path, QStringView Folder)
        {
            return Path.startsWith(Folder, Qt::CaseInsensitive)
                && (Path.size() == Folder.size() || Folder.endsWith(u'/') || Path[Folder.size()] == u'/');
        }
    }

    struct ContentIndex::Writer
    {
        explicit Writer(sqlite3* Db, std::atomic<quint64>* Revision = nullptr)
            : db_(Db), revision_(Revision),
              find_(Prepare(Db, "SELECT id,mtime,size FROM docs WHERE path=?1")),
              removeTerms_(Prepare(Db, "DELETE FROM terms WHERE rowid=?1")),
              removeDoc_(Prepare(Db, "DELETE FROM docs WHERE id=?1")),
              addDoc_(Prepare(Db, "INSERT INTO docs(path,mtime,size) VALUES(?1,?2,?3)")),
              addTerms_(Prepare(Db, "INSERT INTO terms(rowid,body) VALUES(?1,?2)")),
              move_(Prepare(Db, "UPDATE OR IGNORE docs SET path=?1,mtime=?2 WHERE id=?3"))
        {
        }

        explicit operator bool() const { return find_ && removeTerms_ && removeDoc_ && addDoc_ && addTerms_ && move_; }

        bool find(const QByteArray& Path, qint64& Id, qint64& Modified, qint64& Size)
        {
            sqlite3_reset(find_.get());
            const auto Reset = qScopeGuard([&] { sqlite3_reset(find_.get()); });
            if (!Bind(find_.get(), 1, Path)) return false;
            const int Result = sqlite3_step(find_.get());
            Id = Result == SQLITE_ROW ? sqlite3_column_int64(find_.get(), 0) : 0;
            if (Id) {
                Modified = sqlite3_column_int64(find_.get(), 1);
                Size = sqlite3_column_int64(find_.get(), 2);
            }
            return Result == SQLITE_ROW || Result == SQLITE_DONE;
        }

        bool remove(qint64 Id, qint64 Size)
        {
            written_ += Size;
            ++rows_;
            for (auto* Stmt : {removeTerms_.get(), removeDoc_.get()}) {
                sqlite3_reset(Stmt);
                if (sqlite3_bind_int64(Stmt, 1, Id) != SQLITE_OK || sqlite3_step(Stmt) != SQLITE_DONE) return false;
            }
            return true;
        }

        bool add(const QByteArray& Path, qint64 Modified, qint64 Size, const QByteArray& Body)
        {
            auto* Doc = addDoc_.get();
            sqlite3_reset(Doc);
            if (!Bind(Doc, 1, Path) || sqlite3_bind_int64(Doc, 2, Modified) != SQLITE_OK
                || sqlite3_bind_int64(Doc, 3, Size) != SQLITE_OK || sqlite3_step(Doc) != SQLITE_DONE) return false;
            auto* Terms = addTerms_.get();
            sqlite3_reset(Terms);
            // The body remains live until step/reset. Avoid a second full body allocation.
            const bool Ok = sqlite3_bind_int64(Terms, 1, sqlite3_last_insert_rowid(db_)) == SQLITE_OK
                && sqlite3_bind_text(Terms, 2, Body.constData(), int(Body.size()), SQLITE_STATIC) == SQLITE_OK
                && sqlite3_step(Terms) == SQLITE_DONE;
            sqlite3_reset(Terms);
            sqlite3_clear_bindings(Terms);
            written_ += Body.size();
            ++rows_;
            return Ok;
        }

        bool relocate(qint64 Id, const QByteArray& Path, qint64 Modified)
        {
            auto* Stmt = move_.get();
            sqlite3_reset(Stmt);
            ++rows_;
            return Bind(Stmt, 1, Path) && sqlite3_bind_int64(Stmt, 2, Modified) == SQLITE_OK
                && sqlite3_bind_int64(Stmt, 3, Id) == SQLITE_OK && sqlite3_step(Stmt) == SQLITE_DONE
                && sqlite3_changes(db_) == 1;
        }

        // FTS encodes several postings per character. Use a content byte estimate
        // and a row cap so tiny files and a few very large files both make progress.
        bool full() const { return written_ >= 16 * 1024 * 1024 || rows_ >= 2048; }
        bool commit()
        {
            if (!Exec(db_, "COMMIT")) return false;
            if (revision_ && rows_) ++*revision_;
            written_ = rows_ = 0;
            return true;
        }

        sqlite3* db_;
        std::atomic<quint64>* revision_;
        Statement find_, removeTerms_, removeDoc_, addDoc_, addTerms_, move_;
        qint64 written_ = 0;
        int rows_ = 0;
    };

    ContentIndex::ContentIndex(const QString& Data, const QJsonObject& Config, const QStringList& IndexedRoots)
        : dbPath_(QDir(Data).filePath("content.db")), data_(QDir::cleanPath(Data)),
          documents_(Config["office"].toBool()), text_(Config["text"].toBool(true)), maxBytes_(std::clamp(Config["maxFileKb"].toInteger(512), qint64(1), qint64(16384)) * 1024)
    {
        for (const auto& Item : ContentExcludedFolders(Config["exclude"].toVariant().toStringList()))
            (QDir::isAbsolutePath(Item) ? excludedPaths_ : excludedNames_).append(Item);
        pool_.setMaxThreadCount(1);
        revision_ = QRandomGenerator::global()->generate64() | 1;
        const auto ConfiguredRoots = Config["roots"].toVariant().toStringList();
        for (const auto& Path : ConfiguredRoots.isEmpty() ? IndexedRoots : ConfiguredRoots) {
            const auto Root = QDir::cleanPath(QDir::fromNativeSeparators(Path));
            if (!VolumeId(Root).isEmpty() && !roots_.contains(Root, Qt::CaseInsensitive)) roots_.append(Root);
        }
    }
    ContentIndex::~ContentIndex() { Stop(); }

    void ContentIndex::Stop()
    {
        {
            std::lock_guard Lock(mutex_);
            stop_ = true;
        }
        pool_.waitForDone();
        // Reconfiguration may still hold a reader's shared_ptr to this index.
        // Drain its DB handle before the replacement index starts using the same files.
        std::unique_lock Lock(databaseMutex_);
    }
    bool ContentIndex::includes(const QString& Path) const
    {
        if (WithinFolder(Path, data_) || !std::any_of(roots_.begin(), roots_.end(), [&](const QString& Root) { return WithinFolder(Path, Root); })) return false;
        for (const auto& Folder : excludedPaths_) if (WithinFolder(Path, Folder)) return false;
        for (const auto Part : qTokenize(QStringView(Path), u'/')) {
            if (std::any_of(excludedNames_.cbegin(), excludedNames_.cend(), [&](const QString& Name) {
                return Part.compare(Name, Qt::CaseInsensitive) == 0;
            })) return false;
        }
        return true;
    }
    void ContentIndex::Refresh(bool Rebuild)
    {
        std::lock_guard Lock(mutex_);
        refresh_ = true;
        rebuild_ |= Rebuild;
        schedule();
    }
    void ContentIndex::Changed(const QStringList& Paths, const QList<ContentRelocation>& Relocations)
    {
        std::lock_guard Lock(mutex_);
        for (const auto& Path : Paths) if (includes(Path)) paths_.insert(Path, false);
        for (const auto& Change : Relocations) {
            const bool From = includes(Change.from_), To = includes(Change.to_);
            // Each endpoint must have exactly one queued operation before the
            // writer can trust that its indexed body still belongs to the file.
            if (From) paths_.insert(Change.from_, To && !paths_.contains(Change.from_));
            if (To && Change.to_ != Change.from_) paths_.insert(Change.to_, From && !paths_.contains(Change.to_));
            if (From && To) relocations_.append(Change);
        }
        if (paths_.size() > 100000) {
            // USN events can report real data writes with unchanged size and mtime.
            // A metadata-only refresh could miss them after dropping this queue.
            paths_.clear();
            relocations_.clear();
            refresh_ = rebuild_ = true;
        }
        if (!paths_.empty() || refresh_) schedule();
    }
    void ContentIndex::schedule()
    {
        if (running_ || stop_) return;
        running_ = true;
        pool_.start([this] { work(); });
    }
    void ContentIndex::work()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        const auto Restore = qScopeGuard([] { SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END); });
        bool Ok = !std::exchange(cleanupStage_, false) || ClearBuild(dbPath_ + ".build");
        for (;;) {
            QHash<QString, bool> Paths;
            QList<ContentRelocation> Relocations;
            bool Full, Rebuild;
            {
                std::lock_guard Lock(mutex_);
                if (!Ok || stop_ || (!refresh_ && paths_.empty())) {
                    failed_ = !Ok;
                    running_ = false;
                    return;
                }
                Paths.swap(paths_);
                Relocations.swap(relocations_);
                Full = std::exchange(refresh_, false);
                Rebuild = std::exchange(rebuild_, false);
            }
            bool UpgradeBooks = false;
            if (!Rebuild) {
                auto Existing = Open(dbPath_, false);
                auto Version = Existing ? Prepare(Existing.get(), "PRAGMA user_version") : Statement(nullptr, sqlite3_finalize);
                const int Schema = Version && sqlite3_step(Version.get()) == SQLITE_ROW ? sqlite3_column_int(Version.get(), 0) : 0;
                if (Schema > 1) { Ok = false; continue; }
                if (!Schema) {
                    auto Terms = Existing ? Prepare(Existing.get(), "SELECT 1 FROM sqlite_schema WHERE type='table' AND name='terms'")
                        : Statement(nullptr, sqlite3_finalize);
                    // Retain existing postings on upgrade. The smaller FTS
                    // schema is used whenever this index is built from scratch.
                    UpgradeBooks = Terms && sqlite3_step(Terms.get()) == SQLITE_ROW;
                    Rebuild = !UpgradeBooks;
                }
            }
            if (Rebuild && !rebuild()) { Ok = false; continue; }
            auto Db = Open(dbPath_, true);
            if (!Db || !Exec(Db.get(), "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;"
                "PRAGMA wal_autocheckpoint=4096; PRAGMA journal_size_limit=33554432;")) { Ok = false; continue; }
            Writer Write(Db.get(), &revision_);
            Ok = bool(Write);
            if (Ok && (Full || UpgradeBooks) && !Rebuild) {
                Ok = scan(Write, false, UpgradeBooks);
                if (Ok && UpgradeBooks) Ok = Exec(Db.get(), "PRAGMA user_version=1");
            }
            if (Ok && !Paths.empty()) {
                Ok = Exec(Db.get(), "BEGIN IMMEDIATE");
                for (const auto& Change : Relocations) {
                    if (!Ok || stop_) break;
                    if (!Paths.value(Change.from_) || !Paths.value(Change.to_)) continue;
                    if (relocate(Write, Change)) {
                        Paths.remove(Change.from_);
                        Paths.remove(Change.to_);
                    }
                    if (Write.full()) Ok = Write.commit() && Exec(Db.get(), "BEGIN IMMEDIATE");
                }
                for (auto Path = Paths.cbegin(); Path != Paths.cend(); ++Path) {
                    if (!Ok || stop_) break;
                    Ok = update(Write, QFileInfo(Path.key()), true);
                    if (Ok && Write.full()) Ok = Write.commit() && Exec(Db.get(), "BEGIN IMMEDIATE");
                }
                Ok = Ok && !stop_ && Write.commit();
                if (!Ok) Exec(Db.get(), "ROLLBACK");
            }
            if (Ok) {
                auto Count = Prepare(Db.get(), "SELECT count(*) FROM docs");
                if (Count && sqlite3_step(Count.get()) == SQLITE_ROW) documentsCount_ = sqlite3_column_int64(Count.get(), 0);
                updatedMs_ = QDateTime::currentMSecsSinceEpoch();
                ++revision_; ready_ = true; failed_ = false;
            }
        }
    }

    bool ContentIndex::rebuild()
    {
        const auto Stage = dbPath_ + ".build";
        if (!ClearBuild(Stage)) return false;
        const auto Cleanup = qScopeGuard([&] { ClearBuild(Stage); });
        {
            auto Db = Open(Stage, true);
            // The staged DB has no readers. Rollback journaling lets newly
            // allocated pages go straight to the DB without duplicating them in WAL.
            if (!Db || !Exec(Db.get(), "PRAGMA auto_vacuum=INCREMENTAL; PRAGMA journal_mode=DELETE;"
                "PRAGMA locking_mode=EXCLUSIVE; PRAGMA synchronous=FULL;"
                "CREATE TABLE docs(id INTEGER PRIMARY KEY,path TEXT NOT NULL UNIQUE,mtime INTEGER NOT NULL,size INTEGER NOT NULL);"
                "CREATE VIRTUAL TABLE terms USING fts5(body,tokenize='hcko1',detail=full,columnsize=0); PRAGMA user_version=1;")) return false;
            {
                Writer Write(Db.get());
                if (!Write || !scan(Write, true)) return false;
            }
            // Segment merges can release pages before publication. Recover them in
            // small transactions to bound the rollback journal during compaction.
            qint64 PreviousFree = std::numeric_limits<qint64>::max();
            for (;;) {
                auto Free = Prepare(Db.get(), "PRAGMA freelist_count");
                if (!Free || sqlite3_step(Free.get()) != SQLITE_ROW) return false;
                const auto Pages = sqlite3_column_int64(Free.get(), 0);
                if (!Pages) break;
                if (Pages >= PreviousFree) return false;
                PreviousFree = Pages;
                Free.reset();
                if (stop_ || !Exec(Db.get(), "PRAGMA incremental_vacuum(512)")) return false;
            }
        }
        std::unique_lock Lock(databaseMutex_);
        if (stop_) return false;
        if (QFileInfo::exists(dbPath_)) {
            auto Db = Open(dbPath_, true);
            auto Journal = Db ? Prepare(Db.get(), "PRAGMA journal_mode=DELETE") : Statement(nullptr, sqlite3_finalize);
            if (!Journal || sqlite3_step(Journal.get()) != SQLITE_ROW || Field(Journal.get(), 0) != "delete") return false;
        }
        const auto Source = QDir::toNativeSeparators(Stage).toStdWString();
        const auto Destination = QDir::toNativeSeparators(dbPath_).toStdWString();
        if (!MoveFileExW(Source.c_str(), Destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
        ++revision_;
        return true;
    }

    bool ContentIndex::scan(Writer& Db, bool Fresh, bool UpgradeBooks)
    {
        if (!Fresh && !Exec(Db.db_, "CREATE TEMP TABLE seen(path TEXT PRIMARY KEY) WITHOUT ROWID;")) return false;
        if (!Exec(Db.db_, "BEGIN IMMEDIATE")) return false;
        bool Ok = false;
        const auto Rollback = qScopeGuard([&] { if (!Ok) Exec(Db.db_, "ROLLBACK"); });
        auto Seen = Fresh ? Statement(nullptr, sqlite3_finalize) : Prepare(Db.db_, "INSERT OR IGNORE INTO seen VALUES(?1)");
        if (!Fresh && !Seen) return false;
        QStringList Work = roots_;
        while (!Work.empty() && !stop_) {
            const auto Folder = Work.takeLast();
            const QFileInfo Info(Folder);
            if (!includes(Folder) || Info.isSymLink() || Info.isJunction()) continue;
            using Flag = QDirListing::IteratorFlag;
            for (const auto& Entry : QDirListing(Folder, Flag::IncludeHidden)) {
                if (stop_) return false;
                const auto Child = Entry.fileInfo();
                if (Child.isSymLink() || Child.isJunction()) continue;
                const auto Path = Child.absoluteFilePath();
                if (!includes(Path)) continue;
                if (Child.isDir()) { Work.append(Path); continue; }
                const auto Format = Child.suffix().toLower();
                if (!Child.isFile() || Child.size() == 0 || Child.size() > maxBytes_
                    || (DocumentFormat(Format) ? !documents_ : !text_)) continue;
                if (Seen) {
                    sqlite3_reset(Seen.get());
                    if (!Bind(Seen.get(), 1, Path.toUtf8()) || sqlite3_step(Seen.get()) != SQLITE_DONE) return false;
                }
                if (!update(Db, Child, UpgradeBooks && (Format == "epub" || Format == "fb2"))) return false;
                if (!Fresh && Db.full() && (!Db.commit() || !Exec(Db.db_, "BEGIN IMMEDIATE"))) return false;
            }
        }
        if (Seen) {
            // Walk the primary key once while deleting stale rows in bounded batches.
            auto Stale = Prepare(Db.db_, "SELECT id,size FROM docs WHERE id>?1 AND NOT EXISTS"
                "(SELECT 1 FROM seen WHERE seen.path=docs.path) ORDER BY id LIMIT 256");
            if (!Stale) return false;
            qint64 Last = 0;
            while (!stop_) {
                std::array<std::pair<qint64, qint64>, 256> StaleRows;
                size_t Count = 0;
                if (sqlite3_bind_int64(Stale.get(), 1, Last) != SQLITE_OK) return false;
                int Result;
                while ((Result = sqlite3_step(Stale.get())) == SQLITE_ROW)
                    StaleRows[Count++] = {sqlite3_column_int64(Stale.get(), 0), sqlite3_column_int64(Stale.get(), 1)};
                sqlite3_reset(Stale.get());
                if (Result != SQLITE_DONE) return false;
                if (!Count) break;
                for (size_t I = 0; I < Count; ++I) {
                    const auto [Id, Size] = StaleRows[I];
                    if (stop_ || !Db.remove(Id, Size)) return false;
                    if (Db.full() && (!Db.commit() || !Exec(Db.db_, "BEGIN IMMEDIATE"))) return false;
                }
                Last = StaleRows[Count - 1].first;
            }
        }
        Ok = !stop_ && Db.commit();
        return Ok;
    }

    bool ContentIndex::relocate(Writer& Db, const ContentRelocation& Change)
    {
        constexpr quint64 Epoch = 11644473600000ULL;
        const QFileInfo Info(Change.to_);
        if (!Info.isFile() || Info.isSymLink() || quint64(Info.size()) != Change.size_ || Info.size() > maxBytes_
            || QFileInfo(Change.from_).suffix().compare(Info.suffix(), Qt::CaseInsensitive) != 0) return false;
        const auto Stamp = Info.lastModified().toMSecsSinceEpoch();
        if (Stamp != qint64(Change.modified_ / 10000 - Epoch)) return false;
        qint64 Id = 0, Modified = 0, Size = 0;
        if (!Db.find(Change.from_.toUtf8(), Id, Modified, Size) || !Id || Size != Info.size()
            || Modified != qint64(Change.previousModified_ / 10000 - Epoch)) return false;
        return Db.relocate(Id, Change.to_.toUtf8(), Stamp);
    }

    bool ContentIndex::update(Writer& Db, const QFileInfo& Info, bool Force)
    {
        const auto Path = Info.absoluteFilePath();
        const auto Key = Path.toUtf8();
        qint64 Id = 0, Modified = 0, Size = 0;
        if (!Db.find(Key, Id, Modified, Size)) return false;
        const auto Stamp = Info.lastModified().toMSecsSinceEpoch();
        if (Id) {
            if (!Force && Modified == Stamp && Size == Info.size()) return true;
            if (!Db.remove(Id, Size)) return false;
        }
        if (!Info.isFile() || Info.isSymLink() || Info.size() > maxBytes_ || Info.size() == 0) return true;
        const auto Format = Info.suffix().toLower();
        const bool Structured = DocumentFormat(Format);
        if (Structured ? !documents_ : !text_) return true;
        QFile File(Path);
        if (!File.open(QIODevice::ReadOnly)) return true;
        const auto Bytes = File.read(maxBytes_ + 1);
        if (Bytes.size() != Info.size() || File.error() != QFileDevice::NoError) return true;
        QString Text;
        if (Structured) {
            Text = ExtractDocument(Format, Bytes, stop_);
            if (Text.isEmpty()) return true;
        } else {
            auto Decoded = document::DecodeDocumentText(Bytes);
            if (!Decoded.HasValue()) return true;
            Text = std::move(Decoded.Value().text_);
        }
        if (std::any_of(Text.begin(), Text.end(), [](QChar C) {
            return C.unicode() < 0x20 && !C.isSpace();
        })) return true;
        return Db.add(Key, Stamp, Info.size(), Text.normalized(QString::NormalizationForm_C).toCaseFolded().toUtf8());
    }

    SearchPage ContentSnapshot::Page(quint32 Offset, quint32 Limit) const
    {
        SearchPage Result{total_};
        const auto End = std::min<quint64>(rows_.size(), quint64(Offset) + Limit);
        for (auto I = quint64(Offset); I < End; ++I) {
            const auto& Row = rows_[I];
            const auto EndOfPath = I + 1 < rows_.size() ? rows_[I + 1].offset_ : paths_.size();
            Result.rows_.append({QString::fromUtf8(QByteArrayView(paths_).sliced(Row.offset_, EndOfPath - Row.offset_)),
                Row.size_, Row.modified_, FILE_ATTRIBUTE_NORMAL});
        }
        return Result;
    }

    std::optional<SearchPage> ContentIndex::Search(const SearchRequest& Request, const std::atomic_bool& Cancel) const
    {
        SearchPage Page;
        qsizetype Retained = 0;
        if (!search(Request, Cancel, Page.total_, Page.revision_, [&](const QString& Path, QByteArrayView, quint64 Size, quint64 Modified) {
            Retained += sizeof(SearchRow) + Path.size() * sizeof(QChar);
            if (Retained > 32 * 1024 * 1024) return false;
            Page.rows_.append({Path, Size, Modified, FILE_ATTRIBUTE_NORMAL});
            return true;
        })) return {};
        return Page;
    }

    std::optional<ContentSnapshot> ContentIndex::Snapshot(const SearchRequest& Request, const std::atomic_bool& Cancel) const
    {
        auto All = Request;
        All.offset_ = 0;
        All.limit_ = 200000;
        All.revision_ = 0;
        ContentSnapshot Result;
        quint64 Revision = 0;
        if (!search(All, Cancel, Result.total_, Revision, [&](const QString&, QByteArrayView Path, quint64 Size, quint64 Modified) {
            if (Result.paths_.size() + Path.size() + (Result.rows_.size() + 1) * sizeof(ContentSnapshot::Row) > 32 * 1024 * 1024) return false;
            Result.rows_.push_back({Size, Modified, quint32(Result.paths_.size())});
            Result.paths_.append(Path);
            return true;
        }) || Result.rows_.size() != Result.total_) return {};
        return Result;
    }

    bool ContentIndex::search(const SearchRequest& Request, const std::atomic_bool& Cancel, quint64& Total, quint64& Revision,
        const std::function<bool(const QString&, QByteArrayView, quint64, quint64)>& Append) const
    {
        if (!ready_ || Cancel || stop_) return false;
        std::shared_lock Lock(databaseMutex_);
        if (stop_) return false;
        auto Db = Open(dbPath_, false);
        if (!Db) return false;
        std::array Checks{&Cancel, &stop_};
        sqlite3_progress_handler(Db.get(), 512, [](void* State) -> int {
            const auto& Flags = *static_cast<decltype(Checks)*>(State);
            return Flags[0]->load() || Flags[1]->load();
        }, &Checks);
        auto Query = Request.text_.normalized(QString::NormalizationForm_C).toCaseFolded();
        const bool Start = Query.startsWith("startwith:"), End = Query.startsWith("endwith:");
        if (Start || End) Query.remove(0, Query.indexOf(':') + 1);
        if (Query.size() < 2) return false;
        const bool Mixed = std::any_of(Query.begin(), Query.end(), [](QChar C) { return quickfind::ChoseongIndex(C) >= 0; })
            && std::any_of(Query.begin(), Query.end(), [](QChar C) { return C.unicode() >= 0xac00 && C.unicode() <= 0xd7a3; });
        const bool CheckBody = Start || End || Mixed;
        QRegularExpression Match;
        if (CheckBody) {
            auto Pattern = quickfind::KoreanSearchPattern(Query, "contains");
            if (Start) Pattern = QStringLiteral("(?<![^\\s\\p{P}])(?:") + Pattern + ')';
            if (End) Pattern = "(?:" + Pattern + QStringLiteral(")(?![^\\s\\p{P}])");
            Match.setPattern(Pattern);
        }
        // Keep body data out of the sort records. The active MATCH statement
        // holds the read snapshot while the verification statement reads a row.
        auto Find = Prepare(Db.get(), "SELECT d.path,d.size,d.mtime,d.id FROM terms t JOIN docs d ON d.id=t.rowid WHERE terms MATCH ?1 ORDER BY d.path");
        auto Body = CheckBody ? Prepare(Db.get(), "SELECT body FROM terms WHERE rowid=?1") : Statement(nullptr, sqlite3_finalize);
        if (CheckBody && !Body) return false;
        auto Phrase = Query;
        Phrase.replace('"', "\"\"");
        if (!Find || !Bind(Find.get(), 1, ('"' + Phrase + '"').toUtf8())) return false;
        Revision = revision_;
        if (Request.revision_ && Revision != Request.revision_) return false;
        const auto Scope = QDir::fromNativeSeparators(Request.scope_);
        int Result;
        while ((Result = sqlite3_step(Find.get())) == SQLITE_ROW) {
            if (Cancel || stop_) return false;
            const auto* Bytes = reinterpret_cast<const char*>(sqlite3_column_text(Find.get(), 0));
            const QByteArrayView Utf8(Bytes, sqlite3_column_bytes(Find.get(), 0));
            const auto Path = QString::fromUtf8(Utf8);
            if ((!Scope.isEmpty() && !WithinFolder(Path, Scope)) || !includes(Path)) continue;
            if (Body) {
                if (sqlite3_bind_int64(Body.get(), 1, sqlite3_column_int64(Find.get(), 3)) != SQLITE_OK
                    || sqlite3_step(Body.get()) != SQLITE_ROW) return false;
                const auto Matches = Match.match(Field(Body.get(), 0)).hasMatch();
                sqlite3_reset(Body.get());
                if (!Matches) continue;
            }
            const auto Position = Total++;
            if (Position < Request.offset_ || Position - Request.offset_ >= Request.limit_) continue;
            const auto Modified = sqlite3_column_int64(Find.get(), 2);
            if (!Append(Path, Utf8, quint64(sqlite3_column_int64(Find.get(), 1)), quint64(Modified + 11644473600000LL) * 10000)) return false;
        }
        return Result == SQLITE_DONE;
    }
    QJsonObject ContentIndex::Status() const
    {
        return {{"state", failed_ ? "error" : ready_ ? "ready" : "building"}, {"roots", roots_.size()}, {"documents", documentsCount_.load()},
            {"updatedMs", updatedMs_.load()}, {"bytes", QFileInfo(dbPath_).size() + QFileInfo(dbPath_ + "-wal").size()}};
    }
}
