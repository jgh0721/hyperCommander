#include "stdafx.h"
#include "metaStore.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "metaJson.hpp"
#ifdef HC_TAG_METRICS
#include "metaStoreMetrics.hpp"
#include <QThread>
#include <atomic>
#endif
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
#include "UniqueLibs/document/sqlite/sqliteApi.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
/// 외부 라이브러리
#include <QTemporaryDir>
#include <QThreadPool>
#include <QScopeGuard>
#include <QtEndian>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::meta
{
#ifdef HC_TAG_METRICS
    namespace {
        std::atomic<int> mainOpens{0}, workerOpens{0};
    }
    std::pair<int,int> StoreThreadCounts()
    {
        return {mainOpens.load(),workerOpens.load()};
    }
#endif
    namespace {
        using sqlite::Connection;
        using sqlite::Statement;
        using Args = QList<QVariant>;
        constexpr int Application = 0x48435447; // HCTG

        const auto Schema = R"sql(
CREATE TABLE IF NOT EXISTS volume(id INTEGER PRIMARY KEY,guid TEXT UNIQUE,serial INTEGER,fs TEXT,last_online INTEGER);
CREATE TABLE IF NOT EXISTS file(id INTEGER PRIMARY KEY,vol INTEGER REFERENCES volume(id),fid BLOB,id_src INTEGER,
 size INTEGER,mtime INTEGER,ctime INTEGER,kind INTEGER,state INTEGER,read_at INTEGER,seen_at INTEGER,missing_since INTEGER,
 sidecar_rev TEXT,provset TEXT,error TEXT,truncated INTEGER,UNIQUE(vol,fid,id_src));
CREATE TABLE IF NOT EXISTS path(file INTEGER REFERENCES file(id) ON DELETE CASCADE,dir TEXT,name TEXT,unc_key TEXT,
 PRIMARY KEY(dir,name));
CREATE INDEX IF NOT EXISTS by_file ON path(file);
CREATE TABLE IF NOT EXISTS prov(file INTEGER REFERENCES file(id) ON DELETE CASCADE,provider TEXT,version INTEGER,read_at INTEGER,
 PRIMARY KEY(file,provider));
CREATE TABLE IF NOT EXISTS field(id INTEGER PRIMARY KEY,key TEXT UNIQUE,display TEXT,type INTEGER,namespace TEXT);
CREATE TABLE IF NOT EXISTS value(file INTEGER REFERENCES file(id) ON DELETE CASCADE,field INTEGER REFERENCES field(id),
 ord INTEGER,text TEXT,num REAL,truncated INTEGER,exp INTEGER,json BLOB,PRIMARY KEY(file,field,ord)) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS art(hash BLOB PRIMARY KEY,w INTEGER,h INTEGER,mime TEXT,thumb BLOB);
CREATE TABLE IF NOT EXISTS file_art(file INTEGER REFERENCES file(id) ON DELETE CASCADE,role INTEGER,idx INTEGER,
 hash BLOB REFERENCES art(hash), PRIMARY KEY(file,role,idx));
CREATE TABLE IF NOT EXISTS lookup(source TEXT,account TEXT,lang TEXT,qkey TEXT,at INTEGER,exp INTEGER,json TEXT,
 PRIMARY KEY(source,account,lang,qkey));
PRAGMA application_id=0x48435447;
PRAGMA user_version=1;
)sql";

        storage::Error failure(QString Reason)
        {
            return {storage::ErrorCategory::Unavailable,Reason.toStdString()};
        }

        bool bind(Statement& Stmt, const Args& Values)
        {
            if (!Stmt.Valid()) return false;
            int I = 0;
            for (const auto& V : Values) if (!Stmt.Bind(++I,V)) return false;
            return true;
        }

        bool exec(Connection& Db, const QString& Sql, const Args& Values)
        {
            Statement Stmt(Db,Sql);
            return bind(Stmt,Values) && Stmt.Step() == SQLITE_DONE;
        }

        QVariant scalar(Connection& Db, const QString& Sql, const Args& Values = {})
        {
            Statement Stmt(Db,Sql);
            if (!bind(Stmt,Values) || Stmt.Step() != SQLITE_ROW) return {};
            return Stmt.Value(0);
        }

        bool local(const QString& Path)
        {
            const auto Name = QDir::fromNativeSeparators(Path);
            if (Name.startsWith("//") || Name.mid(1,2) != ":/" || QFileInfo(Name).fileName() != "meta.db") return false;
            const auto Type = GetDriveTypeW(Name.left(3).replace('/','\\').toStdWString().c_str());
            if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE && Type != DRIVE_RAMDISK) return false;
            // A mapped share and a junction into a share must both bypass SQLite.
            for (auto I = Name.indexOf('/',3); ; I = Name.indexOf('/',I+1)) {
                const auto Attr = GetFileAttributesW(QDir::toNativeSeparators(I < 0 ? Name : Name.left(I)).toStdWString().c_str());
                if (Attr != INVALID_FILE_ATTRIBUTES && (Attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
                if (I < 0) break;
            }
            return true;
        }

        QByteArray header(const QString& Path)
        {
            QFile F(Path);
            return F.open(QIODevice::ReadOnly) ? F.read(100) : QByteArray{};
        }

        // Never infer corruption from NOTADB (including a newer journal format), an open
        // failure, or a failed mode switch. Require our header and exclusive ownership
        // of every surviving file, then keep the handles locked throughout the rename.
        bool quarantine(const QString& Path, const QByteArray& Before)
        {
            if (Before.size() != 100 || !Before.startsWith("SQLite format 3") ||
                qFromBigEndian<quint32>(Before.data()+68) != Application || qFromBigEndian<quint32>(Before.data()+60) != 1
                || uchar(Before[18]) > 3 || uchar(Before[19]) > 3) return false;
            struct Part { HANDLE handle_; QString path_; };
            QList<Part> Parts;
            const auto Close = qScopeGuard([&] { for (const auto& P : Parts) CloseHandle(P.handle_); });
            for (const auto Suffix : {"","-wal","-wal2","-shm","-journal"}) {
                const auto Name = QDir::toNativeSeparators(Path+Suffix);
                const auto Handle = CreateFileW(Name.toStdWString().c_str(),GENERIC_READ|DELETE,0,nullptr,OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                if (Handle == INVALID_HANDLE_VALUE) {
                    if (*Suffix && GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                    return false;
                }
                Parts.append({Handle,Name});
                BY_HANDLE_FILE_INFORMATION Info{};
                if (!GetFileInformationByHandle(Handle,&Info) || Info.nNumberOfLinks != 1 ||
                    (Info.dwFileAttributes & (FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_REPARSE_POINT))) return false;
                if (!*Suffix) {
                    char Check[100];
                    DWORD N = 0;
                    if (!ReadFile(Handle,Check,100,&N,nullptr) || N != 100 || memcmp(Check,Before.data(),100)) return false;
                }
            }
            const auto Rename = [](HANDLE Handle, const QString& To) {
                const auto N = DWORD(To.size()*sizeof(wchar_t));
                QByteArray Buffer(sizeof(FILE_RENAME_INFO)+N,0);
                auto* Info = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
                Info->FileNameLength = N;
                memcpy(Info->FileName,To.utf16(),N);
                return SetFileInformationByHandle(Handle,FileRenameInfo,Info,DWORD(Buffer.size()));
            };
            const auto Prefix = QDir::toNativeSeparators(Path) + ".corrupt-" + QUuid::createUuid().toString(QUuid::Id128);
            for (int I = int(Parts.size())-1; I >= 0; --I) {
                if (Rename(Parts[I].handle_,Prefix+Parts[I].path_.mid(Path.size()))) continue;
                for (++I; I < Parts.size(); ++I) Rename(Parts[I].handle_,Parts[I].path_);
                return false;
            }
            return true;
        }

        std::unique_ptr<Connection> openDb(const QString& Path, const StoreOptions& Options, bool Write, QString& Error)
        {
#ifdef HC_TAG_METRICS
            ++(QThread::isMainThread() ? mainOpens : workerOpens);
#endif
            if (!local(Path)) { Error = "tag-cache-remote"; return {}; }
            if (Write && !QDir().mkpath(QFileInfo(Path).absolutePath())) { Error = "tag-cache-directory"; return {}; }
            for (int Pass = 0; Pass < 2; ++Pass) {
                const auto Before = header(Path);
                auto Db = Connection::Open(Path,{.readOnly_=!Write,.create_=Write,.busyTimeoutMs_=Options.busyMs_},&Error);
                if (!Db) return {};
                const auto Version = scalar(*Db,"PRAGMA user_version");
                if (!Version.isValid() || !scalar(*Db,"SELECT count(*) FROM sqlite_schema").isValid()) {
                    Error = Db->ErrorMessage();
                    if (!Write || Pass || (Db->ErrorCode() & 255) != SQLITE_CORRUPT) return {};
                    Db.reset();
                    if (Before.size() == 100 && (Before[18] == 3 || Before[19] == 3)) {
                        // Stock SQLite cannot interpret WAL2. Test the library, never switch the suspect file.
                        QTemporaryDir Scratch;
                        if (!Scratch.isValid()) return {};
                        const auto Probe = Connection::Open(Scratch.filePath("mode.db"),{.create_=true},nullptr);
                        if (!Probe || scalar(*Probe,"PRAGMA journal_mode=wal2").toString() != "wal2") return {};
                    }
                    if (!quarantine(Path,Before)) return {};
                    continue;
                }
                const auto Id = scalar(*Db,"PRAGMA application_id");
                if (!Id.isValid() || Version.toInt() > 1 || Version.toInt() < 0 ||
                    (Version.toInt() == 1 && Id.toInt() != Application) ||
                    (!Version.toInt() && (Id.toInt() || !Write || scalar(*Db,"SELECT count(*) FROM sqlite_schema").toInt()))) {
                    Error = "tag-cache-version";
                    return {};
                }
                if (!Write) return Db;
                if (!Db->Exec("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF; PRAGMA journal_size_limit=16777216;"
                    "PRAGMA wal_autocheckpoint=4096",&Error)) return {};
                auto Mode = scalar(*Db,"PRAGMA journal_mode").toString();
                if (!Version.toInt() && Mode != "wal" && Mode != "wal2") {
                    if (Options.wal2_) Mode = scalar(*Db,"PRAGMA journal_mode=wal2").toString();
                    if (Mode != "wal2") Mode = scalar(*Db,"PRAGMA journal_mode=wal").toString();
                }
                if (Mode != "wal" && Mode != "wal2") { Error = "tag-cache-journal: " + Db->ErrorMessage(); return {}; }
                const auto Page = scalar(*Db,"PRAGMA page_size").toLongLong();
                if (!Page || !scalar(*Db,"PRAGMA max_page_count="+QString::number(qMax(1LL,Options.capacity_/Page))).isValid()
                    || !Db->Exec("BEGIN IMMEDIATE",&Error)) { if (Error.isEmpty()) Error = Db->ErrorMessage(); return {}; }
                if (!Version.toInt() && !Db->Exec(Schema,&Error)) return {};
                return Db;
            }
            return {};
        }

        // Serialize the entire transaction including open/mode selection across HC tabs.
        // Other processes arbitrate through BEGIN IMMEDIATE and SQLite's busy timeout.
        QThreadPool& writer();

        template<class F>
        StoreResult write(const QString& Path, const StoreOptions& Options, F Action, bool Background = false)
        {
            auto Task = std::make_shared<std::packaged_task<StoreResult()>>([=]() -> StoreResult {
                QString Error;
                const auto Lowered = Background && SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
                const auto Restore = qScopeGuard([&] { if (Lowered) SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_END); });
                auto Db = openDb(Path,Options,true,Error);
                if (!Db) return failure(Error);
                if (!Action(*Db)) return failure(Db->ErrorMessage());
                if (!Db->Exec("COMMIT",&Error)) return failure(Error);
                return storage::Unit{};
            });
            auto Result = Task->get_future();
            writer().start([Task] { (*Task)(); });
            return Result.get();
        }

        QThreadPool& writer()
        {
            static QThreadPool Pool;
            static const bool Ready = (Pool.setMaxThreadCount(1),true);
            Q_UNUSED(Ready);
            return Pool;
        }

        QString alias(const FileKey& Key)
        {
            auto Name = QDir::cleanPath(QDir::fromNativeSeparators(Key.path_));
            return Name.startsWith("//") ? Name.toCaseFolded() : Name;
        }
        QString volume(const FileKey& Key)
        {
            if (!Key.volumeGuid_.isNull()) return Key.volumeGuid_.toString(QUuid::WithoutBraces);
            const auto Name = alias(Key);
            if (Name.startsWith("//")) return Name.section('/',0,3);
            if (Key.volumeSerial_) return "serial:" + QString::number(Key.volumeSerial_);
            return Name.left(2).toUpper();
        }
        QString sidecar(const FileKey& Key)
        {
            return Key.sidecarRev_ ? QString::fromUtf8(QJsonDocument(RevisionJson(*Key.sidecarRev_)).toJson(QJsonDocument::Compact)) : "";
        }
        qint64 find(Connection& Db, const FileKey& Key)
        {
            if (!Key.IsValid()) return 0;
            const auto Name = alias(Key);
            const auto Vol = scalar(Db,"SELECT id FROM volume WHERE guid=? AND serial=?",{volume(Key),Key.volumeSerial_});
            if (!Vol.isValid()) return 0;
            if (Key.idSource_ == IdSource::PathOnly)
                return scalar(Db,"SELECT f.id FROM path p JOIN file f ON p.file=f.id WHERE dir=? AND name=? AND f.vol=? AND f.fid IS NULL",
                    {QFileInfo(Name).path(),QFileInfo(Name).fileName(),Vol}).toLongLong();
            return scalar(Db,"SELECT id FROM file WHERE vol=? AND fid=? AND id_src=?",
                {Vol,Key.fileId_,int(Key.idSource_)}).toLongLong();
        }

        bool store(Connection& Db, const ReadResult& R, const QString& Engine, qint64 Now)
        {
            const auto& K = R.key_;
            if (!K.IsValid() || R.fields_.size() > limits::Fields || R.state_ == ReadState::Miss || R.state_ == ReadState::Stale) return false;
            const auto V = volume(K);
            if (!exec(Db,"INSERT INTO volume(guid,serial,last_online) VALUES(?,?,?) ON CONFLICT(guid) DO UPDATE SET last_online=excluded.last_online",
                {V,K.volumeSerial_,Now})) return false;
            const auto Vol = scalar(Db,"SELECT id FROM volume WHERE guid=? AND serial=?",{V,K.volumeSerial_});
            if (!Vol.isValid()) return false;
            auto Id = find(Db,K);
            if (!Id) {
                if (!exec(Db,"INSERT INTO file(vol,fid,id_src) VALUES(?,?,?)",
                    {Vol,K.fileId_.isEmpty() ? QVariant() : QVariant(K.fileId_),int(K.idSource_)})) return false;
                Id = sqlite3_last_insert_rowid(Db.Handle());
            }
            const auto Name = alias(K);
            if (!exec(Db,"INSERT OR REPLACE INTO path(file,dir,name,unc_key) VALUES(?,?,?,?)",
                {Id,QFileInfo(Name).path(),QFileInfo(Name).fileName(),Name.startsWith("//") ? Name : QString()})
                || !exec(Db,"UPDATE file SET size=?,mtime=?,ctime=?,state=?,read_at=?,seen_at=?,missing_since=NULL,"
                    "sidecar_rev=?,provset=?,error=?,truncated=?,kind=? WHERE id=?",
                    {K.rev_.size_,K.rev_.mtime_,K.rev_.ctime_,int(R.state_),Now,Now,sidecar(K),Engine,R.errorCode_,
                        R.truncated_,QFileInfo(Name).suffix().toLower(),Id})
                || !exec(Db,"DELETE FROM value WHERE file=?",{Id}) || !exec(Db,"DELETE FROM file_art WHERE file=?",{Id})
                || !exec(Db,"DELETE FROM prov WHERE file=?",{Id})
                || !exec(Db,"INSERT INTO prov VALUES(?,?,1,?)",{Id,"hc_tag_core",Now})) return false;
            const auto Versions = tag::Versions(QFileInfo(Name).suffix(),K.sidecarRev_.has_value());
            for (auto It = Versions.cbegin(); It != Versions.cend(); ++It)
                if (!exec(Db,"INSERT INTO prov VALUES(?,?,?,?)",{Id,It.key(),It.value(),Now})) return false;
            // Evict the least recently seen records before reaching SQLite's hard page cap.
            const auto Pages = scalar(Db,"PRAGMA page_count").toLongLong();
            if (Pages > 100 && Pages - scalar(Db,"PRAGMA freelist_count").toLongLong() >
                scalar(Db,"PRAGMA max_page_count").toLongLong()*95/100) {
                if (!exec(Db,"DELETE FROM file WHERE id IN (SELECT id FROM file WHERE id<>? ORDER BY seen_at LIMIT 64)",{Id})
                    || !Db.Exec("DELETE FROM art WHERE NOT EXISTS(SELECT 1 FROM file_art WHERE file_art.hash=art.hash)")) return false;
            }
            auto Count = scalar(Db,"SELECT count(*) FROM field WHERE key GLOB 'tag.raw.*'").toInt();
            int Total = 0;
            for (auto It = R.fields_.cbegin(); It != R.fields_.cend(); ++It) {
                if (It.value().isEmpty() || It.key().isEmpty()) return false;
                auto Field = scalar(Db,"SELECT id FROM field WHERE key=?",{It.key()});
                if (!Field.isValid()) {
                    const auto Raw = tag::ParseRawId(It.key());
                    if (It.key().startsWith("tag.raw.")) {
                        if (!tag::CanRegister(It.key(),Count)) {
                            if (!exec(Db,"UPDATE file SET truncated=1 WHERE id=?",{Id})) return false;
                            continue;
                        }
                        ++Count;
                    }
                    if (!exec(Db,"INSERT INTO field(key,display,type,namespace) VALUES(?,?,?,?)",
                        {It.key(),Raw ? Raw->name_ : It.key(),int(It.value().first().value_.index()),Raw ? Raw->namespace_ : QString()})) return false;
                    Field = sqlite3_last_insert_rowid(Db.Handle());
                }
                int Ord = 0;
                for (auto Item : It.value()) {
                    if (++Total > limits::Fields || std::holds_alternative<BinaryRef>(Item.value_)) return false;
                    if (auto* Str = std::get_if<QString>(&Item.value_); Str && Str->toUtf8().size() > limits::PreviewBytes) Item = Preview(*Str);
                    const auto Json = ValueJson(Item);
                    QVariant Number;
                    if (const auto* Integer = std::get_if<qint64>(&Item.value_)) Number = *Integer;
                    if (const auto* Real = std::get_if<double>(&Item.value_)) Number = *Real;
                    if (!exec(Db,"INSERT INTO value(file,field,ord,text,num,truncated,json) VALUES(?,?,?,?,?,?,?)",
                        {Id,Field,Ord++,Json["value"].toVariant().toString(),Number,Item.truncated_,
                            QJsonDocument(Json).toJson(QJsonDocument::Compact)})) return false;
                }
            }
            return true;
        }

        ReadResult read(Connection& Db, const FileKey& K, const QString& Engine, const FieldScope& Scope, qint64 Now)
        {
            ReadResult R{ReadState::Miss,K};
            const auto Id = find(Db,K);
            if (!Id) return R;
            Statement Row(Db,"SELECT state,error,truncated,f.read_at FROM file f JOIN prov p ON p.file=f.id "
                "WHERE f.id=? AND f.size=? AND f.mtime=? AND f.ctime=? AND f.sidecar_rev=? AND f.provset=? "
                "AND p.provider=? AND p.version=1 AND f.missing_since IS NULL");
            if (!bind(Row,{Id,K.rev_.size_,K.rev_.mtime_,K.rev_.ctime_,sidecar(K),Engine,"hc_tag_core"}) || Row.Step()!=SQLITE_ROW) {
                R.state_ = ReadState::Stale;
                return R;
            }
            const auto Versions = tag::Versions(QFileInfo(K.path_).suffix(),K.sidecarRev_.has_value());
            for (auto It = Versions.cbegin(); It != Versions.cend(); ++It)
                if (scalar(Db,"SELECT version FROM prov WHERE file=? AND provider=?",{Id,It.key()}).toInt()!=It.value())
                    return {ReadState::Stale,K};
            R.state_ = ReadState(Row.Value(0).toInt());
            R.errorCode_ = Row.Value(1).toString();
            R.truncated_ = Row.Value(2).toBool();
            if (R.state_ != ReadState::Hit) {
                if (R.state_ != ReadState::Unsupported && Now-Row.Value(3).toLongLong() >= 7*86400) R.state_ = ReadState::Stale;
                return R;
            }
            Statement Values(Db,"SELECT d.key,v.json,v.exp FROM value v JOIN field d ON d.id=v.field WHERE file=? ORDER BY field,ord");
            if (!bind(Values,{Id})) return {ReadState::Miss,K};
            int Code, N = 0;
            while ((Code = Values.Step()) == SQLITE_ROW) {
                const auto Key = Values.Value(0).toString();
                if (Key.startsWith("tag.raw.") && !Scope.raw_ && !Scope.fields_.contains(Key)) continue;
                if (!Scope.fields_.isEmpty() && !Scope.fields_.contains(Key) && !(Scope.raw_ && Key.startsWith("tag.raw."))) continue;
                if (Values.Value(2).isValid() && Values.Value(2).toLongLong() <= Now) return {ReadState::Stale,K};
                const auto Value = ParseValue(QJsonDocument::fromJson(Values.Value(1).toByteArray()).object());
                if (!Value || ++N > limits::Fields) return {ReadState::Miss,K};
                R.fields_[Key].append(*Value);
            }
            return Code == SQLITE_DONE ? R : ReadResult{ReadState::Miss,K};
        }
    }

    SqliteMetaStore::SqliteMetaStore(QString Database, QString Engine, StoreOptions Options)
        : database_(QDir::cleanPath(QDir::fromNativeSeparators(Database))), engine_(std::move(Engine)), options_(Options) {}

    QList<ReadResult> SqliteMetaStore::ReadBatch(const QList<FileKey>& Keys, const FieldScope& Scope, CancelToken Cancel)
    {
        QList<ReadResult> Results;
        QString Error;
        auto Db = openDb(database_,options_,false,Error);
        if (Db && !Db->Exec("BEGIN",&Error)) Db.reset();
        for (const auto& K : Keys) {
            if (Cancel.stop_requested() || !Db) Results.append(ReadResult{ReadState::Miss,K,0,{},Cancel.stop_requested() ? error::Cancelled : Error});
            else Results.append(read(*Db,K,engine_,Scope,options_.now_()));
        }
        return Results;
    }

    QList<ReadResult> SqliteMetaStore::ReadFolder(const QString& Dir, CancelToken Cancel)
    {
        QList<ReadResult> Results;
        QString Error;
        auto Db = openDb(database_,options_,false,Error);
        if (!Db || !Db->Exec("BEGIN")) return Results;
        Statement Rows(*Db,"SELECT v.guid,v.serial,f.fid,f.id_src,p.name,f.size,f.mtime,f.ctime,f.sidecar_rev "
            "FROM path p JOIN file f ON p.file=f.id JOIN volume v ON f.vol=v.id WHERE p.dir=? ORDER BY p.name");
        FileKey Folder;
        Folder.path_ = Dir;
        if (!bind(Rows,{alias(Folder)})) return Results;
        while (!Cancel.stop_requested() && Rows.Step()==SQLITE_ROW) {
            FileKey K{QUuid(Rows.Value(0).toString()),quint64(Rows.Value(1).toLongLong()),Rows.Value(2).toByteArray(),
                IdSource(Rows.Value(3).toInt()),QDir(Dir).filePath(Rows.Value(4).toString()),
                {Rows.Value(5).toLongLong(),Rows.Value(6).toLongLong(),Rows.Value(7).toLongLong()}};
            if (!Rows.Value(8).toString().isEmpty()) K.sidecarRev_ = ParseRevision(QJsonDocument::fromJson(Rows.Value(8).toByteArray()).object());
            Results.append(read(*Db,K,engine_,{},options_.now_()));
        }
        return Results;
    }

    QByteArray SqliteMetaStore::Lookup(const QString& Source,const QString& Account,const QString& Lang,const QString& Query,qint64 Now)
    {
        QString Error;
        if (auto Db=openDb(database_,options_,false,Error))
            return scalar(*Db,"SELECT json FROM lookup WHERE source=? AND account=? AND lang=? AND qkey=? AND at<=? AND exp>? AND length(json)<=2097152",
                {Source,Account,Lang,Query,Now,Now}).toByteArray();
        return {};
    }

    StoreResult SqliteMetaStore::PutLookup(const QString& Source,const QString& Account,const QString& Lang,const QString& Query,
        qint64 Now,qint64 Expires,const QByteArray& Json)
    {
        return write(database_,options_,[&](Connection& Db) {
            return Source!="Plex" && Json.size()<=2097152 && Expires>Now &&
                exec(Db,"INSERT OR REPLACE INTO lookup(source,account,lang,qkey,at,exp,json) VALUES(?,?,?,?,?,?,?)",
                    {Source,Account,Lang,Query,Now,Expires,QString::fromUtf8(Json)});
        });
    }

    QStringList SqliteMetaStore::RawFields()
    {
        QString Error;
        QStringList Result;
        if (auto Db = openDb(database_,options_,false,Error)) {
            Statement Keys(*Db,"SELECT key FROM field WHERE key GLOB 'tag.raw.*' ORDER BY key LIMIT 20000");
            while (Keys.Valid() && Keys.Step()==SQLITE_ROW) {
                const auto Id = Keys.Value(0).toString();
                if (tag::CanRegister(Id,Result.size())) Result.append(Id);
            }
        }
        return Result;
    }

    // The outer join preserves a successful file that has none of the requested keys.
    // Restrict projection at the join, never in WHERE (empty is different from stale).
    void SqliteMetaStore::ScanFolder(const QString& Dir, const QStringList& Fields, CancelToken Cancel,
        const std::function<void(const ReadResult&)>& Visit)
    {
        if (Fields.isEmpty() || Fields.size()>limits::Fields || Cancel.stop_requested()) return;
        QString Error;
        auto Db = openDb(database_,options_,false,Error);
        if (!Db) return;
        FileKey Folder;
        Folder.path_ = Dir;
        Args Values;
        for (const auto& Id : Fields) Values.append(Id);
        Values.append(alias(Folder));
        Values.append(engine_);
        const auto Sql = QStringLiteral(
            "SELECT p.name,f.size,f.mtime,f.ctime,f.sidecar_rev,d.key,v.json,v.exp,"
            "(SELECT group_concat(provider||'='||version,',') FROM prov WHERE file=f.id),f.state "
            "FROM path p JOIN file f ON p.file=f.id "
            "LEFT JOIN value v ON v.file=f.id AND v.field IN (SELECT id FROM field WHERE key IN (%1)) "
            "LEFT JOIN field d ON d.id=v.field "
            "WHERE p.dir=? AND f.provset=? AND (f.state=0 OR (f.state=5 AND f.error='tag-format')) AND f.truncated=0 AND f.missing_since IS NULL "
            "ORDER BY p.name,v.field,v.ord").arg(QStringList(Fields.size(),QStringLiteral("?")).join(','));
        Statement Rows(*Db,Sql);
        if (!bind(Rows,Values)) return;
        const auto Now = options_.now_();
        QString Name;
        ReadResult R;
        int Code = SQLITE_DONE, Count = 0;
        while (!Cancel.stop_requested() && (Code=Rows.Step())==SQLITE_ROW) {
            const auto Next = Rows.Value(0).toString();
            if (Next != Name) {
                if (R.state_==ReadState::Hit || R.state_==ReadState::Unsupported) Visit(R);
                R = {};
                Count = 0;
                Name = Next;
                R.key_.path_ = QDir(Dir).filePath(Name);
                R.key_.rev_ = {Rows.Value(1).toLongLong(),Rows.Value(2).toLongLong(),Rows.Value(3).toLongLong()};
                const auto Side = Rows.Value(4).toString();
                if (!Side.isEmpty()) {
                    R.key_.sidecarRev_ = ParseRevision(QJsonDocument::fromJson(Side.toUtf8()).object());
                    if (!R.key_.sidecarRev_) continue;
                }
                const auto Versions = tag::Versions(QFileInfo(Name).suffix(),R.key_.sidecarRev_.has_value());
                const auto Recorded = Rows.Value(8).toString().split(',');
                if (!Recorded.contains("hc_tag_core=1") || Versions.isEmpty()) continue;
                if (std::any_of(Versions.keyValueBegin(),Versions.keyValueEnd(),[&](const auto& V) {
                    return !Recorded.contains(V.first+'='+QString::number(V.second));
                })) continue;
                R.state_ = ReadState(Rows.Value(9).toInt());
            }
            if (R.state_!=ReadState::Hit || !Rows.Value(5).isValid()) continue;
            const auto V = ParseValue(QJsonDocument::fromJson(Rows.Value(6).toByteArray()).object());
            if (!V || ++Count>limits::Fields || (Rows.Value(7).isValid() && Rows.Value(7).toLongLong()<=Now))
                R.state_ = ReadState::Stale;
            else R.fields_[Rows.Value(5).toString()].append(*V);
        }
        if (!Cancel.stop_requested() && Code==SQLITE_DONE && (R.state_==ReadState::Hit || R.state_==ReadState::Unsupported)) Visit(R);
    }

    StoreResult SqliteMetaStore::Put(const ReadResult& Result)
    {
        return PutBatch({Result});
    }

    StoreResult SqliteMetaStore::PutBatch(const QList<ReadResult>& Results)
    {
        return write(database_,options_,[&](Connection& Db) {
            const auto Now = options_.now_();
            for (const auto& R : Results) if (!store(Db,R,engine_,Now)) return false;
            return true;
        });
    }

    StoreResult SqliteMetaStore::Move(const FileKey& From, const FileKey& To)
    {
        return write(database_,options_,[&](Connection& Db) {
            auto R = read(Db,From,engine_,{.raw_=true},options_.now_());
            if (R.state_ != ReadState::Hit || !To.IsValid()) return false;
            R.key_ = To;
            const auto Old = QFileInfo(alias(From));
            return exec(Db,"DELETE FROM path WHERE file=? AND dir=? AND name=?",{find(Db,From),Old.path(),Old.fileName()})
                && store(Db,R,engine_,options_.now_()) && Db.Exec("DELETE FROM file WHERE NOT EXISTS(SELECT 1 FROM path WHERE path.file=file.id)");
        });
    }

    StoreResult SqliteMetaStore::Invalidate(const FileKey& Key)
    {
        return write(database_,options_,[&](Connection& Db) { return exec(Db,"DELETE FROM file WHERE id=?",{find(Db,Key)}); });
    }

    StoreResult SqliteMetaStore::Clear()
    {
        // Keep the database identity and all other files (including journal.db).
        // Existing readers can complete their WAL snapshots during the transaction.
        if (!QFileInfo::exists(database_)) return storage::Unit{};
        return write(database_,options_,[](Connection& Db) {
            return Db.Exec("DELETE FROM file; DELETE FROM volume; DELETE FROM field; DELETE FROM art; DELETE FROM lookup");
        });
    }

    StoreResult SqliteMetaStore::MarkMissing(const FileKey& Key)
    {
        return write(database_,options_,[&](Connection& Db) {
            return exec(Db,"UPDATE file SET missing_since=coalesce(missing_since,?) WHERE id=? AND state<>?",
                {QDateTime::currentSecsSinceEpoch(),find(Db,Key),int(ReadState::Denied)});
        });
    }

    StoreOptions StoreOptions::FromCache(const QJsonObject& Cache)
    {
        StoreOptions Store;
        Store.capacity_ = Cache["maxBytes"].toInteger(Store.capacity_);
        Store.missingDays_ = Cache["missingDays"].toInt(Store.missingDays_);
        Store.offlineDays_ = Cache["offlineVolumeDays"].toInt(Store.offlineDays_);
        Store.thumbnails_ = Cache["artwork256"].toBool(Store.thumbnails_);
        return Store;
    }

    namespace {
        // Both the meter and eviction policy use live pages in one SQLite snapshot.
        std::optional<CacheUsage> usage(Connection& Db)
        {
            const auto Page = scalar(Db,"PRAGMA page_size").toLongLong();
            const auto Pages = scalar(Db,"PRAGMA page_count");
            const auto Free = scalar(Db,"PRAGMA freelist_count");
            const auto Files = scalar(Db,"SELECT count(*) FROM file");
            if (!Page || !Pages.isValid() || !Free.isValid() || !Files.isValid()) return {};
            return CacheUsage{Page*(Pages.toLongLong()-Free.toLongLong()),Files.toLongLong()};
        }

        bool trimCache(Connection& Db, qint64 Limit)
        {
            // Reducing max_page_count cannot shrink a pre-existing database.
            // Evict the oldest files in bounded batches, including unreferenced art.
            for (;;) {
                if (!Db.Exec("DELETE FROM art WHERE NOT EXISTS(SELECT 1 FROM file_art WHERE file_art.hash=art.hash)")) return false;
                const auto Current = usage(Db);
                if (!Current) return false;
                if (Current->bytes_ <= Limit || !Current->files_) break;
                const auto Excess = double(Current->bytes_-Limit) / Current->bytes_;
                const auto Count = qBound(1LL,qint64(Current->files_*Excess),4096LL);
                if (!exec(Db,"DELETE FROM file WHERE id IN (SELECT id FROM file ORDER BY seen_at,id LIMIT ?)",{Count})) return false;
            }
            return Db.Exec("DELETE FROM field WHERE NOT EXISTS(SELECT 1 FROM value WHERE value.field=field.id)");
        }
    }

    std::optional<CacheUsage> SqliteMetaStore::Usage() const
    {
        if (!QFileInfo::exists(database_)) return CacheUsage{};
        QString Error;
        auto Db = openDb(database_,options_,false,Error);
        if (!Db || !Db->Exec("BEGIN")) return {};
        return usage(*Db);
    }

    StoreResult SqliteMetaStore::Maintain(qint64 Now, bool VerifyLocal, CleanupCount* Removed)
    {
        if (Removed) *Removed = {};
        if (!QFileInfo::exists(database_)) return storage::Unit{};
        const auto Lowered = VerifyLocal && SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
        const auto Restore = qScopeGuard([&] { if (Lowered) SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_END); });
        // Check only attached local roots. Never probe UNC paths, mapped drives,
        // junctions or removable media through a stale drive letter.
        QHash<QString,QString> Online;
        if (VerifyLocal) {
            const DWORD Drives = GetLogicalDrives();
            for (int I = 0; I < 26; ++I) {
                if (!(Drives & (1u << I))) continue;
                const auto Drive = QString(QChar(ushort('A' + I))) + ":";
                const auto Root = (Drive + "\\").toStdWString();
                const auto Type = GetDriveTypeW(Root.c_str());
                if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE && Type != DRIVE_RAMDISK) continue;
                const auto Handle = CreateFileW(Root.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
                if (Handle == INVALID_HANDLE_VALUE) continue;
                FILE_ID_INFO Id{};
                if (GetFileInformationByHandleEx(Handle,FileIdInfo,&Id,sizeof Id))
                    Online.insert(Drive,"serial:" + QString::number(Id.VolumeSerialNumber));
                CloseHandle(Handle);
            }
        }

        // Check stale paths outside the writer transaction. Only single-path
        // entries can be marked missing without checking every hard link.
        if (!Online.isEmpty() && options_.missingDays_ > 0) {
            qint64 After = 0;
            for (;;) {
                struct Check { qint64 id_, read_; QString path_, guid_; bool missing_; };
                QList<Check> Batch;
                {
                    QString Error;
                    auto Db = openDb(database_,options_,false,Error);
                    if (!Db) return failure(Error);
                    Statement Rows(*Db,"SELECT f.id,f.read_at,p.dir,p.name,v.guid,f.missing_since FROM file f "
                        "JOIN path p ON p.file=f.id JOIN volume v ON v.id=f.vol "
                        "WHERE f.id>? AND f.state<>? AND (f.missing_since IS NOT NULL OR f.seen_at<=?) "
                        "AND coalesce(p.unc_key,'')='' AND (SELECT count(*) FROM path WHERE file=f.id)=1 ORDER BY f.id LIMIT 512");
                    if (!bind(Rows,{After,int(ReadState::Denied),Now-86400})) return failure(Db->ErrorMessage());
                    int Step;
                    while ((Step = Rows.Step()) == SQLITE_ROW) {
                        After = Rows.Value(0).toLongLong();
                        Batch.append({After,Rows.Value(1).toLongLong(),QDir(Rows.Value(2).toString()).filePath(Rows.Value(3).toString()),
                            Rows.Value(4).toString(),!Rows.Value(5).isNull()});
                    }
                    if (Step != SQLITE_DONE) return failure(Db->ErrorMessage());
                }
                if (Batch.isEmpty()) break;
                QList<Check> Changes;
                for (auto Item : Batch) {
                    const auto Drive = Item.path_.left(2).toUpper();
                    if (!Online.contains(Drive) || (Item.guid_ != Drive && Online.value(Drive) != Item.guid_)) continue;
                    if (Item.path_.mid(1,2) != ":/" || Item.path_ != QDir::cleanPath(Item.path_)) continue;
                    bool Missing = false;
                    for (auto End = Item.path_.indexOf('/',3); ; End = Item.path_.indexOf('/',End+1)) {
                        const auto Part = End < 0 ? Item.path_ : Item.path_.left(End);
                        const auto Attr = GetFileAttributesW(QDir::toNativeSeparators(Part).toStdWString().c_str());
                        if (Attr == INVALID_FILE_ATTRIBUTES) {
                            const auto Code = GetLastError();
                            Missing = Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND;
                            break;
                        }
                        if (End < 0 || (Attr & FILE_ATTRIBUTE_REPARSE_POINT)) break;
                    }
                    if (Item.missing_ == Missing) continue;
                    Item.missing_ = Missing;
                    Changes.append(Item);
                }
                if (!Changes.isEmpty()) {
                    auto Updated = write(database_,options_,[&](Connection& Db) {
                        for (const auto& Item : Changes)
                            if (!exec(Db,"UPDATE file SET missing_since=? WHERE id=? AND read_at=? AND "
                                "EXISTS(SELECT 1 FROM path WHERE file=? AND dir=? AND name=?)",
                                {Item.missing_ ? QVariant(Now) : QVariant(),Item.id_,Item.read_,Item.id_,
                                    QFileInfo(Item.path_).path(),QFileInfo(Item.path_).fileName()})) return false;
                        return true;
                    },VerifyLocal);
                    if (!Updated.HasValue()) return Updated;
                }
                if (Batch.size() < 512) break;
            }
        }
        CleanupCount Count;
        const auto Result = write(database_,options_,[&](Connection& Db) {
            const auto Files = scalar(Db,"SELECT count(*) FROM file"), Art = scalar(Db,"SELECT count(*) FROM art");
            if (!Files.isValid() || !Art.isValid()) return false;
            for (auto It = Online.cbegin(); It != Online.cend(); ++It)
                if (!exec(Db,"UPDATE volume SET last_online=? WHERE guid IN (?,?)",{Now,It.key(),It.value()})) return false;
            if (options_.missingDays_ > 0 && !exec(Db,"DELETE FROM file WHERE missing_since<=? AND "
                "(?=0 OR vol IN (SELECT id FROM volume WHERE last_online=?))",
                {Now-86400LL*options_.missingDays_,int(VerifyLocal),Now})) return false;
            if (options_.offlineDays_ > 0 && !exec(Db,"DELETE FROM file WHERE vol IN (SELECT id FROM volume WHERE last_online<=?)",
                {Now-86400LL*options_.offlineDays_})) return false;
            if (!exec(Db,"DELETE FROM lookup WHERE exp<=?",{Now})) return false;
            if (!Db.Exec("DELETE FROM file WHERE NOT EXISTS(SELECT 1 FROM path WHERE path.file=file.id)")) return false;
            if (!options_.thumbnails_ && !Db.Exec("DELETE FROM file_art; DELETE FROM art")) return false;
            if (!trimCache(Db,options_.capacity_)) return false;
            const auto Left = scalar(Db,"SELECT count(*) FROM file"), Kept = scalar(Db,"SELECT count(*) FROM art");
            if (!Left.isValid() || !Kept.isValid()) return false;
            Count = {Files.toLongLong()-Left.toLongLong(),Art.toLongLong()-Kept.toLongLong()};
            return true;
        },VerifyLocal);
        if (Removed && Result.HasValue()) *Removed = Count;
        return Result;
    }

    StoreResult SqliteMetaStore::PutThumbnail(const FileKey& Key,int Role,int Index,const QByteArray& Hash,
        int Width,int Height,const QString& Mime,const QByteArray& Encoded)
    {
        if (!options_.thumbnails_ || Hash.size()!=32 || Width<1 || Height<1 || Width>256 || Height>256 || Encoded.size()>512*1024)
            return failure("tag-thumbnail");
        return write(database_,options_,[&](Connection& Db) {
            const auto Id = find(Db,Key);
            return Id && exec(Db,"INSERT OR IGNORE INTO art VALUES(?,?,?,?,?)",{Hash,Width,Height,Mime,Encoded})
                && exec(Db,"INSERT OR REPLACE INTO file_art VALUES(?,?,?,?)",{Id,Role,Index,Hash});
        });
    }

    std::optional<ReadResult> ReadCached(const QString& Database, const FileKey& Key, const QString& Engine)
    {
        const auto Result = SqliteMetaStore(Database,Engine).ReadBatch({Key}).first();
        if (Result.state_ != ReadState::Hit || Result.truncated_) return {};
        return Result;
    }

    bool CacheRead(const QString& Database, const ReadResult& Result, const QString& Engine)
    {
        return Result.state_ == ReadState::Hit && SqliteMetaStore(Database,Engine).Put(Result).HasValue();
    }
}
