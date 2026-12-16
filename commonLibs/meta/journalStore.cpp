#include "stdafx.h"
#include "journalStore.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
#include "UniqueLibs/document/sqlite/sqliteApi.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "metaJson.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "commonLibs/Qt/sha256.hpp"
#include <QLockFile>
#include <QScopeGuard>
#include <winternl.h>
#include "commonLibs/storage/nativePath.hpp"

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcJournal, "hc.MetaJournal")

namespace hc::meta
{
    namespace {
        using sqlite::Connection;
        using sqlite::Statement;
        using Args = QList<QVariant>;
        constexpr int Application = 0x48434a31;
        constexpr auto Schema = R"sql(
CREATE TABLE run(id TEXT PRIMARY KEY,actor TEXT NOT NULL,started INTEGER NOT NULL,state INTEGER NOT NULL);
CREATE TABLE entry(run TEXT REFERENCES run(id),seq INTEGER,path TEXT NOT NULL,old_key BLOB NOT NULL,new_key BLOB,
 old_hash BLOB NOT NULL,new_hash BLOB,recovery TEXT,copy TEXT,state INTEGER NOT NULL,expires INTEGER,
 undone INTEGER DEFAULT 0,attributes INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(run,seq));
CREATE UNIQUE INDEX active ON entry(path COLLATE NOCASE) WHERE state < 3;
CREATE TABLE change(run TEXT,seq INTEGER,ord INTEGER,key TEXT NOT NULL,type INTEGER NOT NULL,
 before BLOB NOT NULL,after BLOB NOT NULL,path_hash INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(run,seq,ord),FOREIGN KEY(run,seq) REFERENCES entry);
CREATE TABLE backup(run TEXT,seq INTEGER,offset INTEGER,original BLOB,replacement BLOB,digest BLOB,
 PRIMARY KEY(run,seq,offset),FOREIGN KEY(run,seq) REFERENCES entry);
PRAGMA application_id=0x48434a31;
PRAGMA user_version=3;
)sql";

        bool bindArgs(Statement& Query, const Args& Values)
        {
            if (!Query.Valid()) return false;
            int I = 0;
            for (const auto& V : Values) if (!Query.Bind(++I, V)) return false;
            return true;
        }
        bool execute(Connection& Db, const QString& Sql, const Args& Values)
        {
            Statement Query(Db, Sql);
            return bindArgs(Query, Values) && Query.Step() == SQLITE_DONE;
        }
        QVariant scalar(Connection& Db, const QString& Sql)
        {
            Statement Query(Db, Sql);
            return Query.Valid() && Query.Step() == SQLITE_ROW ? Query.Value(0) : QVariant{};
        }
        bool transaction(Connection& Db, const std::function<bool()>& Work)
        {
            if (!Db.Exec("BEGIN IMMEDIATE")) return false;
            if (Work() && Db.Exec("COMMIT")) return true;
            Db.Exec("ROLLBACK");
            return false;
        }
        QByteArray encode(const FileKey& Key)
        {
            ReadResult Record;
            Record.key_ = Key;
            return QJsonDocument(ResultJson(Record)).toJson(QJsonDocument::Compact);
        }
        QByteArray encode(const QList<TagValue>& Values)
        {
            QJsonArray Items;
            for (const auto& Value : Values) Items.append(ValueJson(Value));
            return QJsonDocument(Items).toJson(QJsonDocument::Compact);
        }
        bool decode(const QByteArray& Data, Type Kind, QList<TagValue>& Values)
        {
            for (const auto& V : QJsonDocument::fromJson(Data).array()) {
                auto Value = ParseValue(V.toObject());
                if (!Value || Value->truncated_ || int(Value->value_.index()) != int(Kind)) return false;
                Values.append(*Value);
            }
            return encode(Values) == Data;
        }
        QByteArray digest(const QByteArray& Bytes) { return crypto::Sha256::Hash(Bytes); }
        bool same(const FileKey& A, const FileKey& B)
        {
            if (B.idSource_ == IdSource::PathOnly)
                return A.idSource_ == B.idSource_ && A.path_ == B.path_ && !NetworkShare(B.path_).isEmpty()
                    && A.rev_.size_ == B.rev_.size_;
            return !A.fileId_.isEmpty() && A.fileId_ == B.fileId_ && A.volumeSerial_ == B.volumeSerial_
                && A.idSource_ == B.idSource_ && A.volumeGuid_ == B.volumeGuid_;
        }
        bool validRanges(const JournalEntry& Entry)
        {
            qint64 End = 0, Total = 0;
            for (const auto& Range : Entry.ranges_) {
                auto Size = Range.original_.size();
                if (Size == 0 || Size != Range.replacement_.size() || Range.offset_ < End ||
                    Range.offset_ > Entry.edit_.expected_.rev_.size_ - Size || (Total += Size) > (8 << 20)) return false;
                End = Range.offset_ + Size;
            }
            return true;
        }
    }

    QString NetworkShare(const QString& Path)
    {
        const auto Name = QString(Path).replace('\\','/');
        if (!Name.startsWith("//") || Name.contains(':') || Name.contains('?') || Name.contains('*') ||
            Name != QDir::cleanPath(Name) || Name.contains(QChar::Null)) return {};
        const auto Parts = Name.mid(2).split('/');
        if (Parts.size()<3) return {};
        for (const auto& Part : Parts)
            if (Part.isEmpty() || Part.endsWith('.') || Part.endsWith(' ')) return {};
        return Name.section('/',0,3).toCaseFolded();
    }

    std::optional<FileKey> OpenedKey(void* File, const QString& Path, IdSource NetworkId)
    {
        FILE_BASIC_INFO Basic{};
        FILE_STANDARD_INFO Info{};
        struct { quint64 serial_; char id_[16]; } Id{};
        wchar_t Fs[32]{};
        if (GetFileType(File) != FILE_TYPE_DISK || !GetFileInformationByHandleEx(File, FileBasicInfo, &Basic, sizeof Basic)
            || !GetFileInformationByHandleEx(File, FileStandardInfo, &Info, sizeof Info) || Info.Directory || Info.DeletePending
            || Info.NumberOfLinks != 1 || Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return {};
        if (!NetworkShare(Path).isEmpty()) {
            FileKey Key;
            Key.path_ = Path;
            Key.rev_ = {Info.EndOfFile.QuadPart, Basic.LastWriteTime.QuadPart, Basic.ChangeTime.QuadPart};
            Key.idSource_ = NetworkId;
            if (NetworkId == IdSource::PathOnly) return Key;
            if (NetworkId == IdSource::Index64) {
                using QueryFile = NTSTATUS (NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
                static const auto Query = reinterpret_cast<QueryFile>(
                    GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationFile"));
                IO_STATUS_BLOCK Status{};
                LARGE_INTEGER Index{};
                // FileInternalInformation (6) exposes the server's 64-bit index.
                if (!Query || Query(File,&Status,&Index,sizeof Index,FILE_INFORMATION_CLASS(6)) != 0 ||
                    Status.Information != sizeof Index || !Index.QuadPart) return {};
                Key.fileId_ = QByteArray(reinterpret_cast<const char*>(&Index),sizeof Index);
            } else {
                if (!GetFileInformationByHandleEx(File,FILE_INFO_BY_HANDLE_CLASS(18),&Id,sizeof Id)) return {};
                Key.volumeSerial_ = Id.serial_;
                Key.fileId_ = QByteArray(Id.id_,16);
                if (Key.fileId_ == QByteArray(16,0)) return {};
            }
            return Key;
        }
        if (!GetFileInformationByHandleEx(File, FILE_INFO_BY_HANDLE_CLASS(18), &Id, sizeof Id)
            || !GetVolumeInformationByHandleW(File, nullptr, 0, nullptr, nullptr, nullptr, Fs, 32)
            || (_wcsicmp(Fs, L"NTFS") && _wcsicmp(Fs, L"ReFS"))) return {};
        return FileKey{{}, Id.serial_, QByteArray(Id.id_,16), !_wcsicmp(Fs,L"ReFS") ? IdSource::Refs128 : IdSource::Ntfs128,
            Path, {Info.EndOfFile.QuadPart, Basic.LastWriteTime.QuadPart, Basic.ChangeTime.QuadPart}};
    }

    QByteArray FileDigest(void* File, const QList<RangeBackup>& Overlay, std::stop_token Stop)
    {
        LARGE_INTEGER Length{};
        if (!GetFileSizeEx(File, &Length) || !SetFilePointerEx(File, {}, nullptr, FILE_BEGIN)) return {};
        crypto::Sha256 Hash;
        QByteArray Block(1 << 20, Qt::Uninitialized);
        for (qint64 At = 0; At < Length.QuadPart;) {
            DWORD Read = 0;
            if (Stop.stop_requested() || !ReadFile(File, Block.data(), DWORD(std::min<qint64>(Block.size(), Length.QuadPart-At)), &Read, nullptr) || !Read) return {};
            for (const auto& Range : Overlay) {
                const auto Start = std::max(At, Range.offset_);
                const auto End = std::min(At + Read, Range.offset_ + Range.original_.size());
                if (Start < End) memcpy(Block.data() + (Start-At), Range.original_.constData() + (Start-Range.offset_), End-Start);
            }
            Hash.AddData(QByteArrayView(Block.constData(), Read));
            At += Read;
        }
        return Hash.Result();
    }

    JournalStore::JournalStore(const QString& Database)
    {
        const auto Name = QDir::fromNativeSeparators(Database);
        const auto Dir = QFileInfo(Name).absolutePath();
        if (Name.mid(1,2) != ":/" || !Name.endsWith("/journal.db") || QDir::cleanPath(Name) != Name) return;
        auto Type = GetDriveTypeW(QDir::toNativeSeparators(Name.left(3)).toStdWString().c_str());
        if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE && Type != DRIVE_RAMDISK) return;
        for (auto I = Name.indexOf('/',3); ; I = Name.indexOf('/',I+1)) {
            const auto Attr = GetFileAttributesW(QDir::toNativeSeparators(I < 0 ? Name : Name.left(I)).toStdWString().c_str());
            if (Attr != INVALID_FILE_ATTRIBUTES && Attr & FILE_ATTRIBUTE_REPARSE_POINT) return;
            if (I < 0) break;
        }
        if (!QDir().mkpath(Dir)) return;
        lock_ = std::make_unique<QLockFile>(Name + ".lock");
        lock_->setStaleLockTime(0);
        if (!lock_->tryLock(0)) return;
        const bool New = !QFileInfo::exists(Name);
        if (New && (QFileInfo::exists(Name+"-wal") || QFileInfo::exists(Name+"-shm") || QFileInfo::exists(Name+"-journal"))) return;
        if (!New && QFileInfo(Name).size() < 100) return;
        for (const auto& Suffix : {"","-wal","-shm","-journal"}) {
            const auto Path = QDir::toNativeSeparators(Name+Suffix).toStdWString();
            auto Handle = CreateFileW(Path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (Handle==INVALID_HANDLE_VALUE) {
                if (GetLastError()==ERROR_FILE_NOT_FOUND) continue;
                return;
            }
            BY_HANDLE_FILE_INFORMATION Info{};
            bool Safe = GetFileInformationByHandle(Handle,&Info) && Info.nNumberOfLinks==1 &&
                !(Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY));
            CloseHandle(Handle);
            if (!Safe) return;
        }
        auto Db = Connection::Open(Name, {.create_ = New, .busyTimeoutMs_ = 100}, nullptr);
        if (!Db || !Db->Exec("PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL")) return;
        const auto Version = scalar(*Db,"PRAGMA user_version").toInt();
        if (!New && (scalar(*Db,"PRAGMA application_id").toInt() != Application || (Version<1 || Version>3)
            || scalar(*Db,"PRAGMA integrity_check").toString() != "ok" || scalar(*Db,"PRAGMA journal_mode").toString() != "wal")) return;
        if (New && scalar(*Db,"PRAGMA journal_mode=WAL").toString() != "wal") return;
        if (!transaction(*Db, [&] {
            if (New) return Db->Exec(Schema);
            if (Version==1 && !Db->Exec("ALTER TABLE change ADD COLUMN path_hash INTEGER NOT NULL DEFAULT 0; PRAGMA user_version=2")) return false;
            if (Version<3 && scalar(*Db,"SELECT count(*) FROM pragma_table_info('entry') WHERE name='attributes'").toInt()==0 &&
                !Db->Exec("ALTER TABLE entry ADD COLUMN attributes INTEGER NOT NULL DEFAULT 0")) return false;
            if (Version<3 && !Db->Exec("PRAGMA user_version=3")) return false;
            return Db->Exec("SELECT run,seq,path,state,attributes FROM entry LIMIT 0; SELECT path_hash FROM change LIMIT 0");
        })) return;
        if (!Db->Exec("CREATE TABLE IF NOT EXISTS rule_action("
            "run TEXT REFERENCES run(id),seq INTEGER,group_id INTEGER,action TEXT,target TEXT,"
            "source BLOB NOT NULL,after_key BLOB,backup_key BLOB,reason TEXT,undone INTEGER DEFAULT 0,"
            "PRIMARY KEY(run,seq))")) return;
        db_ = std::move(Db);
    }
    JournalStore::~JournalStore() = default;

    bool JournalStore::BeginRule(const QString& Run)
    {
        return db_ && !Run.isEmpty() && execute(*db_,"INSERT INTO run VALUES(?,?,?,0)",
            {Run,"rule",QDateTime::currentSecsSinceEpoch()});
    }

    bool JournalStore::Record(const RuleRecord& E)
    {
        if (!db_ || E.run_.isEmpty() || E.seq_<0 || !E.source_.IsValid() || E.source_.fileId_.isEmpty()) return false;
        return execute(*db_,"INSERT INTO rule_action(run,seq,group_id,action,target,source,reason) VALUES(?,?,?,?,?,?,?)",
            {E.run_,E.seq_,E.group_,E.action_,E.target_,encode(E.source_),"rule-incomplete"});
    }

    bool JournalStore::Finish(const RuleRecord& E)
    {
        return db_ && execute(*db_,"UPDATE rule_action SET after_key=?,backup_key=?,reason=?,undone=? "
            "WHERE run=? AND seq=? AND undone=0",
            {E.after_.IsValid() ? encode(E.after_) : QByteArray{}, E.backup_.IsValid() ? encode(E.backup_) : QByteArray{},
             E.reason_,int(E.undone_),E.run_,E.seq_}) && scalar(*db_,"SELECT changes()").toInt()==1;
    }

    std::optional<QList<RuleRecord>> JournalStore::Records(const QString& Run) const
    {
        if (!db_ || Run.isEmpty()) return {};
        Statement Query(*db_,"SELECT seq,group_id,action,target,source,after_key,backup_key,reason FROM rule_action "
            "WHERE run=? AND undone=0 ORDER BY seq DESC");
        if (!bindArgs(Query,{Run})) return {};
        QList<RuleRecord> Rows;
        int Step;
        while ((Step=Query.Step())==SQLITE_ROW) {
            auto& E = Rows.emplaceBack();
            E.run_ = Run;
            E.seq_ = Query.Value(0).toInt();
            E.group_ = Query.Value(1).toInt();
            E.action_ = Query.Value(2).toString();
            E.target_ = Query.Value(3).toString();
            E.reason_ = Query.Value(7).toString();
            int Column = 4;
            for (auto* Key : {&E.source_,&E.after_,&E.backup_}) {
                const auto Raw = Query.Value(Column++).toByteArray();
                if (Raw.isEmpty() && Key!=&E.source_) continue;
                const auto Parsed = ParseResult(Raw);
                if (!Parsed || !Parsed->key_.IsValid() || Parsed->key_.fileId_.isEmpty()) return {};
                *Key = Parsed->key_;
            }
        }
        if (Step!=SQLITE_DONE) return {};
        return Rows;
    }

    bool JournalStore::Prepare(const JournalEntry& Entry, const QString& Actor)
    {
        const auto& Key = Entry.edit_.expected_;
        if (!db_ || Entry.run_.isEmpty() || Entry.seq_ < 0 || !Key.IsValid() || (Key.fileId_.isEmpty() && NetworkShare(Key.path_).isEmpty()) ||
            Entry.edit_.changes_.isEmpty() || Entry.beforeHash_.size()!=32 || !validRanges(Entry)
            || (Entry.ranges_.isEmpty() ? Entry.recovery_.isEmpty() : Entry.afterHash_.size()!=32)) return false;
        auto& Db = *db_;
        return transaction(Db, [&] {
            if (!execute(Db,"INSERT OR IGNORE INTO run VALUES(?,?,?,0)",{Entry.run_, Actor, QDateTime::currentSecsSinceEpoch()})
                || !execute(Db,"INSERT INTO entry(run,seq,path,old_key,old_hash,recovery,copy,state,expires,new_key,new_hash,attributes) VALUES(?,?,?,?,?,?,?,0,?,?,?,?)",
                    {Entry.run_,Entry.seq_,Key.path_,encode(Key),Entry.beforeHash_,Entry.recovery_,Entry.copy_,Entry.expires_,
                     Entry.after_.IsValid() ? encode(Entry.after_) : QByteArray{}, Entry.afterHash_,qint64(Entry.attributes_)})) return false;
            int Ord = 0;
            for (const auto& C : Entry.edit_.changes_) {
                QList<TagValue> Before, After;
                if (!C.key_.startsWith("tag.") || C.raw_!=tag::ParseRawId(C.key_) || !decode(encode(C.before_),C.type_,Before) || !decode(encode(C.values_),C.type_,After)
                    || !execute(Db,"INSERT INTO change VALUES(?,?,?,?,?,?,?,?)",{Entry.run_,Entry.seq_,Ord++,C.key_,int(C.type_),encode(Before),encode(After),int(Key.idSource_==IdSource::PathOnly)})) return false;
            }
            for (const auto& R : Entry.ranges_) {
                if (!execute(Db,"INSERT INTO backup VALUES(?,?,?,?,?,?)",{Entry.run_,Entry.seq_,R.offset_,R.original_,R.replacement_,digest(R.original_)})) return false;
            }
            return execute(Db,"UPDATE run SET state=0 WHERE id=? AND actor=?",{Entry.run_,Actor}) && scalar(Db,"SELECT changes()").toInt()==1;
        });
    }

    bool JournalStore::Candidate(const JournalEntry& Entry)
    {
        if (!db_ || !Entry.after_.IsValid() || Entry.afterHash_.size()!=32 || Entry.after_.path_ != Entry.edit_.expected_.path_) return false;
        return transaction(*db_, [&] {
            return execute(*db_,"UPDATE entry SET new_key=?,new_hash=? WHERE run=? AND seq=? AND state=0 AND old_hash=? AND length(coalesce(new_hash,''))=0",
                {encode(Entry.after_), Entry.afterHash_, Entry.run_, Entry.seq_, Entry.beforeHash_}) && scalar(*db_,"SELECT changes()").toInt()==1;
        });
    }

    bool JournalStore::Advance(JournalEntry& Entry, Phase Next)
    {
        if (!db_ || Entry.phase_ >= Phase::Done || (Next != Phase::Failed && (int(Next) != int(Entry.phase_)+1 ||
            !Entry.after_.IsValid() || Entry.afterHash_.size()!=32))) return false;
        const bool Ok = transaction(*db_, [&] {
            return execute(*db_,"UPDATE entry SET state=?,new_key=? WHERE run=? AND seq=? AND state=? AND old_key=? AND (new_hash=? OR ?=4)",
                {int(Next), Entry.after_.IsValid() ? encode(Entry.after_) : QByteArray{}, Entry.run_,Entry.seq_,int(Entry.phase_),encode(Entry.edit_.expected_),Entry.afterHash_,int(Next)})
                && scalar(*db_,"SELECT changes()").toInt()==1
                && execute(*db_,"UPDATE run SET state=(SELECT CASE WHEN min(state)<3 THEN 0 ELSE max(state) END FROM entry WHERE run=?) WHERE id=?",
                    {Entry.run_,Entry.run_});
        });
        if (Ok) Entry.phase_ = Next;
        return Ok;
    }

    std::optional<QList<JournalEntry>> JournalStore::Entries(const QString& Run) const
    {
        if (!db_) return {};
        Statement Rows(*db_, "SELECT run,seq,path,old_key,new_key,old_hash,new_hash,recovery,copy,state,expires,attributes FROM entry "
            "WHERE (?=1 OR run=?) AND undone=0 ORDER BY run,seq DESC");
        if (!bindArgs(Rows,{int(Run.isEmpty()),Run})) return {};
        QList<JournalEntry> Items;
        int Step = 0;
        while ((Step = Rows.Step()) == SQLITE_ROW) {
            auto& E = Items.emplaceBack();
            E.run_ = Rows.Value(0).toString();
            E.seq_ = Rows.Value(1).toInt();
            auto Before = ParseResult(Rows.Value(3).toByteArray());
            if (!Before || Before->key_.path_ != Rows.Value(2).toString() || (Before->key_.fileId_.isEmpty() && NetworkShare(Before->key_.path_).isEmpty())) return {};
            E.edit_.expected_ = Before->key_;
            if (!Rows.Value(4).toByteArray().isEmpty()) {
                auto After = ParseResult(Rows.Value(4).toByteArray());
                if (!After || After->key_.path_ != Before->key_.path_ || After->key_.idSource_ != Before->key_.idSource_) return {};
                E.after_ = After->key_;
            }
            E.beforeHash_ = Rows.Value(5).toByteArray();
            E.afterHash_ = Rows.Value(6).toByteArray();
            E.recovery_ = Rows.Value(7).toString();
            E.copy_ = Rows.Value(8).toString();
            E.phase_ = Phase(Rows.Value(9).toInt());
            E.expires_ = Rows.Value(10).toLongLong();
            E.attributes_ = Rows.Value(11).toUInt();
            if (E.phase_ < Phase::Prepared || E.phase_ > Phase::Failed || E.beforeHash_.size()!=32 ||
                (E.phase_ != Phase::Failed && E.phase_ != Phase::Prepared && (!E.after_.IsValid() || E.afterHash_.size()!=32))) return {};
            Statement Changes(*db_,"SELECT key,type,before,after,path_hash FROM change WHERE run=? AND seq=? ORDER BY ord");
            if (!bindArgs(Changes,{E.run_,E.seq_})) return {};
            while ((Step=Changes.Step()) == SQLITE_ROW) {
                if (Changes.Value(4).toInt()!=int(E.edit_.expected_.idSource_==IdSource::PathOnly)) return {};
                auto& C = E.edit_.changes_.emplaceBack();
                C.key_ = Changes.Value(0).toString();
                C.raw_ = tag::ParseRawId(C.key_);
                C.type_ = Type(Changes.Value(1).toInt());
                if (!C.key_.startsWith("tag.") || C.type_ < Type::Text || C.type_ > Type::Binary ||
                    !decode(Changes.Value(2).toByteArray(),C.type_,C.before_) || !decode(Changes.Value(3).toByteArray(),C.type_,C.values_)) return {};
            }
            if (Step != SQLITE_DONE || E.edit_.changes_.isEmpty()) return {};
            Statement Ranges(*db_,"SELECT offset,original,replacement,digest FROM backup WHERE run=? AND seq=? ORDER BY offset");
            if (!bindArgs(Ranges,{E.run_,E.seq_})) return {};
            while ((Step=Ranges.Step()) == SQLITE_ROW) {
                auto& R = E.ranges_.emplaceBack();
                R = {Ranges.Value(0).toLongLong(),Ranges.Value(1).toByteArray(),Ranges.Value(2).toByteArray()};
                if (digest(R.original_) != Ranges.Value(3).toByteArray()) return {};
            }
            if (Step != SQLITE_DONE || !validRanges(E)) return {};
        }
        if (Step != SQLITE_DONE) return {};
        return Items;
    }

    Evidence JournalStore::Inspect(const JournalEntry& Entry) const
    {
        const auto& Before = Entry.edit_.expected_;
        auto File = CreateFileW(storage::native::ExtendedPath(Before.path_.toStdWString()).c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        const auto OpenError=GetLastError();
        const bool Created=Entry.recovery_==":new-xmp:" && Before.path_.endsWith(".xmp",Qt::CaseInsensitive) &&
            Before.rev_==Revision{} && Entry.beforeHash_==digest("new-xmp");
        if (File == INVALID_HANDLE_VALUE) return Created && OpenError==ERROR_FILE_NOT_FOUND ? Evidence::Original : Evidence::Unavailable;
        auto Close = qScopeGuard([&] { CloseHandle(File); });
        const auto Key = OpenedKey(File, Before.path_,Before.idSource_);
        if (!Key) return Evidence::Unavailable;
        const auto Hash = FileDigest(File);
        if (Hash.size()!=32 || OpenedKey(File, Before.path_,Before.idSource_) != Key) return Evidence::Unavailable;
        if (same(*Key,Before) && Hash == Entry.beforeHash_) {
            if (Before.idSource_==IdSource::PathOnly && Key->rev_!=Before.rev_ &&
                (Entry.phase_!=Phase::Done || Key->rev_.mtime_!=Before.rev_.mtime_))
                return Evidence::External;
            return Evidence::Original;
        }
        if (same(*Key,Entry.after_) && Hash == Entry.afterHash_) {
            if (Entry.phase_>=Phase::Verified)
                return Key->rev_==Entry.after_.rev_ ? Evidence::Replacement : Evidence::External;
            // A rename changes ChangeTime. Before the final revision was recorded,
            // require both payloads to prove publication on an ID-less share.
            if (!Created && Before.idSource_==IdSource::PathOnly && Entry.ranges_.isEmpty()) {
                if ((Key->rev_.mtime_!=Entry.after_.rev_.mtime_ && Key->rev_.mtime_!=Before.rev_.mtime_) ||
                    !Entry.recovery_.startsWith(Before.path_+".hc-") || !Entry.recovery_.endsWith(".bak"))
                    return Evidence::External;
                auto Backup = CreateFileW(storage::native::ExtendedPath(Entry.recovery_.toStdWString()).c_str(),
                    GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                if (Backup==INVALID_HANDLE_VALUE) return Evidence::Unavailable;
                const auto Release = qScopeGuard([&] { CloseHandle(Backup); });
                const auto Saved = OpenedKey(Backup,Entry.recovery_);
                if (!Saved || Saved->rev_.size_!=Before.rev_.size_ || Saved->rev_.mtime_!=Before.rev_.mtime_ ||
                    FileDigest(Backup)!=Entry.beforeHash_ || OpenedKey(Backup,Entry.recovery_)!=Saved) return Evidence::External;
            }
            return Evidence::Replacement;
        }
        if (!Entry.ranges_.isEmpty() && same(*Key,Before) && FileDigest(File,Entry.ranges_) == Entry.beforeHash_) return Evidence::RecoverableRange;
        return Evidence::External;
    }

    namespace {
        // Only a verified original may regain the attributes recorded before replacement.
        bool restoreAttributes(const JournalEntry& E)
        {
            if (!E.attributes_ || !E.ranges_.isEmpty() || E.recovery_==":new-xmp:") return true;
            const auto& Before=E.edit_.expected_;
            auto File=CreateFileW(storage::native::ExtendedPath(Before.path_.toStdWString()).c_str(),
                GENERIC_READ|FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (File==INVALID_HANDLE_VALUE) return false;
            const auto Close=qScopeGuard([&]{ CloseHandle(File); });
            const auto Key=OpenedKey(File,Before.path_,Before.idSource_);
            if (!Key || !same(*Key,Before) || FileDigest(File)!=E.beforeHash_) return false;
            FILE_BASIC_INFO Info{};
            if (!GetFileInformationByHandleEx(File,FileBasicInfo,&Info,sizeof Info)) return false;
            if (Info.FileAttributes==E.attributes_) return true;
            FILE_BASIC_INFO Set{};
            Set.FileAttributes=E.attributes_;
            return SetFileInformationByHandle(File,FileBasicInfo,&Set,sizeof Set);
        }
    }

    bool JournalStore::Reconcile()
    {
        auto Items = Entries();
        if (!Items) return false;
        for (auto& E : *Items) {
            if (E.phase_ >= Phase::Done) {
                if (E.phase_==Phase::Done && E.expires_==1 && !expireOne(E)) return false;
                continue;
            }
            switch (Inspect(E)) {
            case Evidence::Original:
                if (!restoreAttributes(E)) break;
                if (!Advance(E,Phase::Failed)) return false;
                break;
            case Evidence::Replacement:
                // The exact candidate hash was verified and committed before publishing.
                if (E.phase_ == Phase::Prepared && !Advance(E, Phase::Replaced)) return false;
                if (E.phase_ == Phase::Verified && !Advance(E, Phase::Done)) return false;
                if (E.phase_==Phase::Done && E.expires_==1 && !expireOne(E)) return false;
                break;
            default: break;
            }
        }
        return true;
    }

    bool JournalStore::Undo(const QString& Run, const std::function<bool(const JournalEntry&)>& Restore)
    {
        if (Run.isEmpty() || !Restore) return false;
        auto Items = Entries(Run);
        if (!Items) return false;
        for (const auto& E : *Items) {
            if (E.phase_ != Phase::Done) continue;
            if (Inspect(E) != Evidence::Replacement || !Restore(E) || Inspect(E) != Evidence::Original || !restoreAttributes(E) ||
                !execute(*db_,"UPDATE entry SET undone=1 WHERE run=? AND seq=? AND state=3",{Run,E.seq_})) return false;
        }
        return true;
    }

    bool JournalStore::DiscardVerified(const JournalEntry& Entry)
    {
        // A durable Done row must exist before touching the recovery file.
        if (!db_ || Entry.phase_!=Phase::Done || Entry.expires_!=1 || !Entry.ranges_.isEmpty()) return false;
        Statement Check(*db_,"SELECT recovery,old_key,old_hash FROM entry WHERE run=? AND seq=? AND state=3 AND expires=1 AND undone=0");
        if (!Check.Bind(1,Entry.run_) || !Check.Bind(2,Entry.seq_) || Check.Step()!=SQLITE_ROW ||
            Check.Value(0).toString()!=Entry.recovery_ || Check.Value(1).toByteArray()!=encode(Entry.edit_.expected_) ||
            Check.Value(2).toByteArray()!=Entry.beforeHash_) return false;
        return expireOne(Entry);
    }

    bool JournalStore::expireOne(const JournalEntry& E)
    {
        if (!E.recovery_.isEmpty() && E.recovery_!=":new-xmp:") {
            const auto Path=E.recovery_;
            if (!Path.startsWith(E.edit_.expected_.path_+".hc-") || !Path.endsWith(".bak")) return true;
            auto File=CreateFileW(storage::native::ExtendedPath(Path.toStdWString()).c_str(),GENERIC_READ|DELETE,0,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (File==INVALID_HANDLE_VALUE) {
                if (GetLastError()!=ERROR_FILE_NOT_FOUND) return true;
            } else {
                auto Close=qScopeGuard([&]{ CloseHandle(File); });
                const auto& Before=E.edit_.expected_;
                const auto Key=OpenedKey(File,Before.path_,Before.idSource_);
                FILE_DISPOSITION_INFO Delete{TRUE};
                if (!Key || !same(*Key,Before) || (Before.idSource_==IdSource::PathOnly && Key->rev_.mtime_!=Before.rev_.mtime_) ||
                    FileDigest(File)!=E.beforeHash_ || OpenedKey(File,Before.path_,Before.idSource_)!=Key ||
                    !SetFileInformationByHandle(File,FileDispositionInfo,&Delete,sizeof Delete)) return true;
            }
        }
        return transaction(*db_,[&] {
            return execute(*db_,"DELETE FROM backup WHERE run=? AND seq=?",{E.run_,E.seq_})
                && execute(*db_,"UPDATE entry SET recovery=NULL,expires=0 WHERE run=? AND seq=? AND state=3",{E.run_,E.seq_});
        });
    }

    bool JournalStore::Expire(qint64 Now)
    {
        auto Items=Entries();
        if (!Items) return false;
        for (const auto& E : *Items)
            if (E.phase_==Phase::Done && E.expires_>0 && E.expires_<=Now && !expireOne(E)) return false;
        return true;
    }
}
