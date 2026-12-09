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
        bool WithinFolder(const QString& Path, const QString& Folder)
        {
            return Path.compare(Folder, Qt::CaseInsensitive) == 0 || Path.startsWith(Folder.endsWith('/') ? Folder : Folder + '/', Qt::CaseInsensitive);
        }
    }

    ContentIndex::ContentIndex(const QString& Data, const QJsonObject& Config, const QStringList& IndexedRoots)
        : dbPath_(QDir(Data).filePath("content.db")), data_(QDir::cleanPath(Data)),
          excluded_(ContentExcludedFolders(Config["exclude"].toVariant().toStringList())),
          documents_(Config["office"].toBool()), text_(Config["text"].toBool(true)), maxBytes_(std::clamp(Config["maxFileKb"].toInteger(512), qint64(1), qint64(16384)) * 1024)
    {
        pool_.setMaxThreadCount(1);
        revision_ = QRandomGenerator::global()->generate64() | 1;
        const auto ConfiguredRoots = Config["roots"].toVariant().toStringList();
        for (const auto& Path : ConfiguredRoots.isEmpty() ? IndexedRoots : ConfiguredRoots) {
            const auto Root = QDir::cleanPath(QDir::fromNativeSeparators(Path));
            if (!VolumeId(Root).isEmpty() && !roots_.contains(Root, Qt::CaseInsensitive)) roots_.append(Root);
        }
    }
    ContentIndex::~ContentIndex()
    {
        stop_ = true;
        pool_.waitForDone();
    }
    bool ContentIndex::includes(const QString& Path) const
    {
        if (WithinFolder(Path, data_) || !std::any_of(roots_.begin(), roots_.end(), [&](const QString& Root) { return WithinFolder(Path, Root); })) return false;
        const auto Parts = Path.split('/');
        for (const auto& Item : excluded_)
            if (QDir::isAbsolutePath(Item) ? WithinFolder(Path, Item) : Parts.contains(Item, Qt::CaseInsensitive)) return false;
        return true;
    }
    void ContentIndex::Refresh(bool Rebuild)
    {
        std::lock_guard Lock(mutex_);
        refresh_ = true;
        rebuild_ |= Rebuild;
        schedule();
    }
    void ContentIndex::Changed(const QStringList& Paths)
    {
        std::lock_guard Lock(mutex_);
        for (const auto& Path : Paths) if (includes(Path)) paths_.insert(Path);
        if (paths_.size() > 100000) { paths_.clear(); refresh_ = true; }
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
        auto Db = Open(dbPath_, true);
        bool Ok = Db && Exec(Db.get(), "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;"
            "CREATE TABLE IF NOT EXISTS docs(id INTEGER PRIMARY KEY,path TEXT NOT NULL UNIQUE,mtime INTEGER NOT NULL,size INTEGER NOT NULL);"
            "CREATE VIRTUAL TABLE IF NOT EXISTS terms USING fts5(body,tokenize='hcko1');");
        for (;;) {
            QSet<QString> Paths;
            bool Full, Rebuild;
            {
                std::lock_guard Lock(mutex_);
                if (!Ok || stop_ || (!refresh_ && paths_.empty())) {
                    failed_ = !Ok;
                    if (!Ok) ready_ = false;
                    running_ = false;
                    return;
                }
                Paths.swap(paths_);
                Full = std::exchange(refresh_, false);
                Rebuild = std::exchange(rebuild_, false);
            }
            if (Full) Ok = scan(Db.get(), Rebuild);
            if (Ok && !Paths.empty()) {
                Ok = Exec(Db.get(), "BEGIN IMMEDIATE");
                for (const auto& Path : Paths) {
                    if (!Ok || stop_) break;
                    Ok = update(Db.get(), Path, true);
                }
                Ok = Ok && !stop_ && Exec(Db.get(), "COMMIT");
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
    bool ContentIndex::scan(sqlite3* Db, bool Rebuild)
    {
        if (!Exec(Db, "CREATE TEMP TABLE IF NOT EXISTS seen(path TEXT PRIMARY KEY);DELETE FROM seen;BEGIN IMMEDIATE;")) return false;
        bool Ok = false;
        const auto Rollback = qScopeGuard([&] { if (!Ok) Exec(Db, "ROLLBACK"); });
        QStringList Work = roots_;
        auto Seen = Prepare(Db, "INSERT OR IGNORE INTO seen VALUES(?1)");
        if (!Seen) return false;
        while (!Work.empty() && !stop_) {
            const auto Folder = Work.takeLast();
            const QFileInfo Info(Folder);
            if (!includes(Folder) || Info.isSymLink() || Info.isJunction()) continue;
            const auto Children = QDir(Folder).entryInfoList(QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Unsorted);
            for (const auto& Child : Children) {
                if (stop_) return false;
                const auto Path = Child.absoluteFilePath();
                if (!includes(Path) || Child.isJunction()) continue;
                if (Child.isDir()) { Work.append(Path); continue; }
                if (Child.size() == 0 || Child.size() > maxBytes_ || (DocumentFormat(Child.suffix().toLower()) ? !documents_ : !text_)) continue;
                sqlite3_reset(Seen.get());
                if (!Bind(Seen.get(), 1, Path.toUtf8()) || sqlite3_step(Seen.get()) != SQLITE_DONE || !update(Db, Path, Rebuild)) return false;
            }
        }
        Ok = !stop_ && Exec(Db, "DELETE FROM terms WHERE rowid IN (SELECT id FROM docs WHERE path NOT IN (SELECT path FROM seen));"
            "DELETE FROM docs WHERE path NOT IN (SELECT path FROM seen);COMMIT;");
        return Ok;
    }
    bool ContentIndex::update(sqlite3* Db, const QString& Path, bool Force)
    {
        const QFileInfo Info(Path);
        const auto Key = Path.toUtf8();
        auto Check = Prepare(Db, "SELECT id,mtime,size FROM docs WHERE path=?1");
        if (!Check || !Bind(Check.get(), 1, Key)) return false;
        const int Found = sqlite3_step(Check.get());
        if (Found != SQLITE_DONE && Found != SQLITE_ROW) return false;
        const auto Stamp = Info.lastModified().toMSecsSinceEpoch();
        if (Found == SQLITE_ROW) {
            if (!Force && sqlite3_column_int64(Check.get(), 1) == Stamp && sqlite3_column_int64(Check.get(), 2) == Info.size()) return true;
            const auto Id = sqlite3_column_int64(Check.get(), 0);
            Check.reset();
            auto Remove = Prepare(Db, "DELETE FROM terms WHERE rowid=?1");
            if (!Remove || sqlite3_bind_int64(Remove.get(), 1, Id) != SQLITE_OK || sqlite3_step(Remove.get()) != SQLITE_DONE) return false;
            Remove = Prepare(Db, "DELETE FROM docs WHERE id=?1");
            if (!Remove || sqlite3_bind_int64(Remove.get(), 1, Id) != SQLITE_OK || sqlite3_step(Remove.get()) != SQLITE_DONE) return false;
        }
        if (!Info.isFile() || Info.isSymLink() || Info.size() > maxBytes_ || Info.size() == 0) return true;
        QFile File(Path);
        if (!File.open(QIODevice::ReadOnly)) return true;
        const auto Bytes = File.read(maxBytes_ + 1);
        if (Bytes.size() != Info.size() || File.error() != QFileDevice::NoError) return true;
        QString Text;
        const auto Format = Info.suffix().toLower();
        if (DocumentFormat(Format)) {
            if (!documents_) return true;
            Text = ExtractDocument(Format, Bytes, stop_);
            if (Text.isEmpty()) return true;
        } else {
            if (!text_) return true;
            const auto Decoded = document::DecodeDocumentText(Bytes);
            if (!Decoded.HasValue()) return true;
            Text = Decoded.Value().text_;
        }
        if (Text.contains(QChar::Null) || std::any_of(Text.begin(), Text.end(), [](QChar C) {
            return C.unicode() < 0x20 && !C.isSpace();
        })) return true;
        auto Insert = Prepare(Db, "INSERT INTO docs(path,mtime,size) VALUES(?1,?2,?3)");
        if (!Insert || !Bind(Insert.get(), 1, Key) || sqlite3_bind_int64(Insert.get(), 2, Stamp) != SQLITE_OK
            || sqlite3_bind_int64(Insert.get(), 3, Info.size()) != SQLITE_OK || sqlite3_step(Insert.get()) != SQLITE_DONE) return false;
        const auto Id = sqlite3_last_insert_rowid(Db);
        Insert = Prepare(Db, "INSERT INTO terms(rowid,body) VALUES(?1,?2)");
        return Insert && sqlite3_bind_int64(Insert.get(), 1, Id) == SQLITE_OK && Bind(Insert.get(), 2, Text.normalized(QString::NormalizationForm_C).toCaseFolded().toUtf8())
            && sqlite3_step(Insert.get()) == SQLITE_DONE;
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
        if (!ready_ || Cancel) return false;
        auto Db = Open(dbPath_, false);
        if (!Db) return false;
        sqlite3_progress_handler(Db.get(), 512, [](void* State) { return static_cast<const std::atomic_bool*>(State)->load() ? 1 : 0; }, const_cast<std::atomic_bool*>(&Cancel));
        auto Query = Request.text_.normalized(QString::NormalizationForm_C).toCaseFolded();
        const bool Start = Query.startsWith("startwith:"), End = Query.startsWith("endwith:");
        if (Start || End) Query.remove(0, Query.indexOf(':') + 1);
        if (Query.size() < 2) return false;
        auto Pattern = quickfind::KoreanSearchPattern(Query, "contains");
        if (Start) Pattern = QStringLiteral("(?<![^\\s\\p{P}])(?:") + Pattern + ')';
        if (End) Pattern = "(?:" + Pattern + QStringLiteral(")(?![^\\s\\p{P}])");
        const bool Mixed = std::any_of(Query.begin(), Query.end(), [](QChar C) { return quickfind::ChoseongIndex(C) >= 0; })
            && std::any_of(Query.begin(), Query.end(), [](QChar C) { return C.unicode() >= 0xac00 && C.unicode() <= 0xd7a3; });
        const bool CheckBody = Start || End || Mixed;
        const QRegularExpression Match(CheckBody ? Pattern : QString{});
        auto Find = Prepare(Db.get(), CheckBody
            ? "SELECT d.path,d.size,d.mtime,t.body FROM terms t JOIN docs d ON d.id=t.rowid WHERE terms MATCH ?1 ORDER BY d.path"
            : "SELECT d.path,d.size,d.mtime FROM terms t JOIN docs d ON d.id=t.rowid WHERE terms MATCH ?1 ORDER BY d.path");
        auto Phrase = Query;
        Phrase.replace('"', "\"\"");
        if (!Find || !Bind(Find.get(), 1, ('"' + Phrase + '"').toUtf8())) return false;
        Revision = revision_;
        if (Request.revision_ && Revision != Request.revision_) return false;
        const auto Scope = QDir::fromNativeSeparators(Request.scope_);
        int Result;
        while ((Result = sqlite3_step(Find.get())) == SQLITE_ROW) {
            if (Cancel) return false;
            const auto* Bytes = reinterpret_cast<const char*>(sqlite3_column_text(Find.get(), 0));
            const QByteArrayView Utf8(Bytes, sqlite3_column_bytes(Find.get(), 0));
            const auto Path = QString::fromUtf8(Utf8);
            if ((!Scope.isEmpty() && !WithinFolder(Path, Scope)) || !includes(Path)) continue;
            if (CheckBody && !Match.match(Field(Find.get(), 3)).hasMatch()) continue;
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
