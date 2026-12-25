#include "stdafx.h"
#include "recycleBin.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/nativeFilePath.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QSet>
#include <QtEndian>
#include <aclapi.h>
#include <sddl.h>
#include <shared_mutex>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcRecycleBin, "hc.recycle.bin")

namespace hc::recycle
{
    using namespace hc::storage;
    namespace
    {
        constexpr auto BinName = "$Recycle.Bin";
        constexpr qint64 EpochDelta = 11644473600000LL;
        // 32,767자 경로까지. 이보다 큰 $I 는 휴지통 기록이 아니다.
        constexpr qint64 InfoLimit = 28 + 2 * 32768;

        std::wstring native(const QString& Path) { return hc::storage::native::FilePath(Path).toStdWString(); }

        // $I 는 만들어진 뒤 바뀌지 않는다. 수정 시각과 크기가 같으면 다시 열지 않는다.
        struct Cached { quint64 written_ = 0, size_ = 0; std::optional<InfoRecord> record_; };
        std::shared_mutex CacheLock;
        QHash<QString, Cached> Cache;
        constexpr qsizetype CacheLimit = 200000;

        std::optional<InfoRecord> readFile(const QString& Path, Cached* Stamp = nullptr)
        {
            const auto File = CreateFileW(native(Path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (File == INVALID_HANDLE_VALUE) return {};
            const auto Close = qScopeGuard([&] { CloseHandle(File); });
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!GetFileInformationByHandle(File, &Info) || Info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return {};
            const auto Size = quint64(Info.nFileSizeHigh) << 32 | Info.nFileSizeLow;
            if (Stamp) {
                Stamp->size_ = Size;
                Stamp->written_ = quint64(Info.ftLastWriteTime.dwHighDateTime) << 32 | Info.ftLastWriteTime.dwLowDateTime;
            }
            if (Size < 28 || Size > quint64(InfoLimit)) return {};
            QByteArray Bytes(qsizetype(Size), Qt::Uninitialized);
            DWORD Read = 0;
            if (!ReadFile(File, Bytes.data(), DWORD(Bytes.size()), &Read, nullptr)) return {};
            Bytes.resize(Read);
            return ParseInfo(Bytes);
        }
    }

    std::optional<InfoRecord> ParseInfo(const QByteArray& Bytes)
    {
        if (Bytes.size() < 24) return {};
        const auto* Data = reinterpret_cast<const uchar*>(Bytes.constData());
        InfoRecord Record;
        const auto Version = qFromLittleEndian<qint64>(Data);
        // 1판은 언제나 260자 칸을 채운다. 잘린 기록의 앞부분을 이름으로 쓰지 않는다.
        if ((Version != 1 && Version != 2) || (Version == 1 && Bytes.size() < 24 + 260 * 2)) return {};
        Record.version_ = int(Version);
        Record.size_ = qFromLittleEndian<quint64>(Data + 8);
        const auto Ticks = qFromLittleEndian<qint64>(Data + 16);
        Record.deletedUtcMs_ = Ticks > 0 ? Ticks / 10000 - EpochDelta : 0;
        qsizetype Offset = 24, Characters = 260;
        if (Version == 2) {
            if (Bytes.size() < 28) return {};
            const auto Count = qFromLittleEndian<quint32>(Data + 24);
            if (!Count || Count > 32768) return {};
            Offset = 28; Characters = Count;
        }
        Characters = qMin(Characters, (Bytes.size() - Offset) / 2);
        if (Characters <= 0 || (Version == 2 && Characters != qsizetype(qFromLittleEndian<quint32>(Data + 24)))) return {};
        QString Path(Characters, Qt::Uninitialized);
        for (qsizetype Index = 0; Index < Characters; ++Index) Path[Index] = QChar(qFromLittleEndian<quint16>(Data + Offset + Index * 2));
        if (const auto End = Path.indexOf(QChar::Null); End >= 0) Path.truncate(End);
        // 셸이 적는 경로는 언제나 절대 경로다. 다른 값은 원래 이름으로 쓰지 않는다.
        if (LeafName(Path).isEmpty() || LeafName(Path).contains(u':') || !QDir::isAbsolutePath(Path) || LeafName(Path) == u"." || LeafName(Path) == u"..") return {};
        if (Path.startsWith(QStringLiteral("\\\\?\\")) && Path.size() > 6 && Path[5] == u':') Path.remove(0, 4);
        Record.originalPath_ = std::move(Path);
        return Record;
    }

    QByteArray EncodeInfo(const InfoRecord& Record)
    {
        const bool Fixed = Record.version_ == 1;
        const auto Characters = Fixed ? 260 : Record.originalPath_.size() + 1;
        QByteArray Bytes((Fixed ? 24 : 28) + Characters * 2, '\0');
        auto* Data = reinterpret_cast<uchar*>(Bytes.data());
        qToLittleEndian<qint64>(Record.version_, Data);
        qToLittleEndian<quint64>(Record.size_, Data + 8);
        qToLittleEndian<qint64>((Record.deletedUtcMs_ + EpochDelta) * 10000, Data + 16);
        if (!Fixed) qToLittleEndian<quint32>(quint32(Characters), Data + 24);
        const auto Count = qMin<qsizetype>(Record.originalPath_.size(), Characters - 1);
        for (qsizetype Index = 0; Index < Count; ++Index)
            qToLittleEndian<quint16>(Record.originalPath_[Index].unicode(), Data + (Fixed ? 24 : 28) + Index * 2);
        return Bytes;
    }

    std::optional<InfoRecord> ReadInfo(const QString& InfoPath)
    {
        const auto Path = QDir::toNativeSeparators(InfoPath);
        WIN32_FILE_ATTRIBUTE_DATA Data{};
        if (!GetFileAttributesExW(native(Path).c_str(), GetFileExInfoStandard, &Data)) return {};
        const auto Written = quint64(Data.ftLastWriteTime.dwHighDateTime) << 32 | Data.ftLastWriteTime.dwLowDateTime;
        const auto Size = quint64(Data.nFileSizeHigh) << 32 | Data.nFileSizeLow;
        const auto Key = Path.toCaseFolded();
        {
            std::shared_lock Lock(CacheLock);
            if (const auto It = Cache.constFind(Key); It != Cache.cend() && It->written_ == Written && It->size_ == Size) return It->record_;
        }
        Cached Value;
        Value.record_ = readFile(Path, &Value);
        // 잠깐 잠긴 기록을 '모름' 으로 굳히지 않는다.
        if (Value.record_) {
            std::unique_lock Lock(CacheLock);
            if (Cache.size() >= CacheLimit) Cache.clear();
            Cache.insert(Key, Value);
        }
        return Value.record_;
    }

    std::optional<InfoRecord> KnownInfo(const QString& ContentPath)
    {
        const auto Info = InfoPath(ContentPath);
        if (Info.isEmpty()) return {};
        {
            std::shared_lock Lock(CacheLock);
            if (const auto It = Cache.constFind(Info.toCaseFolded()); It != Cache.cend()) return It->record_;
        }
        return ReadInfo(Info);
    }

    bool IsContentName(QStringView Name) { return Name.size() > 2 && Name[0] == u'$' && (Name[1] == u'R' || Name[1] == u'r'); }
    bool IsInfoName(QStringView Name) { return Name.size() > 2 && Name[0] == u'$' && (Name[1] == u'I' || Name[1] == u'i'); }

    QString LeafName(const QString& Path)
    {
        auto End = Path.size();
        while (End > 0 && (Path[End - 1] == u'\\' || Path[End - 1] == u'/')) --End;
        auto Start = End;
        while (Start > 0 && Path[Start - 1] != u'\\' && Path[Start - 1] != u'/') --Start;
        return Path.mid(Start, End - Start);
    }

    QString ParentFolder(const QString& Path)
    {
        auto End = Path.size() - LeafName(Path).size();
        while (End > 0 && (Path[End - 1] == u'\\' || Path[End - 1] == u'/')) --End;
        auto Parent = QDir::toNativeSeparators(Path.left(End));
        if (Parent.size() == 2 && Parent[1] == u':') Parent += u'\\';
        return Parent;
    }

    QString InfoPath(const QString& ContentPath)
    {
        const auto Name = LeafName(ContentPath);
        if (!IsContentName(Name)) return {};
        auto Path = QDir::toNativeSeparators(ContentPath);
        while (Path.endsWith(u'\\')) Path.chop(1);
        Path[Path.size() - Name.size() + 1] = u'I';
        return Path;
    }

    const QString& CurrentSid()
    {
        static const QString Sid = [] {
            HANDLE Token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) return QString{};
            const auto Close = qScopeGuard([&] { CloseHandle(Token); });
            DWORD Size = 0; GetTokenInformation(Token, TokenUser, nullptr, 0, &Size);
            std::vector<BYTE> Buffer(Size);
            LPWSTR Text = nullptr;
            if (!Size || !GetTokenInformation(Token, TokenUser, Buffer.data(), Size, &Size)
                || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(Buffer.data())->User.Sid, &Text)) return QString{};
            const auto Value = QString::fromWCharArray(Text);
            LocalFree(Text);
            return Value;
        }();
        return Sid;
    }

    QString BinRoot(const QString& VolumeRoot)
    {
        auto Root = QDir::toNativeSeparators(VolumeRoot);
        if (!Root.endsWith(u'\\')) Root += u'\\';
        return Root + BinName;
    }

    QString OwnFolder(const QString& VolumeRoot)
    {
        const auto Root = BinRoot(VolumeRoot), Own = Root + u'\\' + CurrentSid();
        if (GetFileAttributesW(native(Own).c_str()) != INVALID_FILE_ATTRIBUTES) return Own;
        DWORD Flags = 0;
        const auto Volume = Root.chopped(qsizetype(qstrlen(BinName)));
        const bool Shared = GetVolumeInformationW(native(Volume).c_str(), nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0) && !(Flags & FILE_PERSISTENT_ACLS);
        return Shared ? Root : Own;
    }

    bool Place::Own() const { return shared_ || !sid_.isEmpty() && sid_.compare(CurrentSid(), Qt::CaseInsensitive) == 0; }
    QString Place::RootPath() const { return kind_ == Kind::None ? QString{} : volume_ + BinName; }

    Place Locate(const QString& Path)
    {
        Place Result;
        if (!Path.contains(QLatin1String(BinName), Qt::CaseInsensitive)) return Result;
        const auto Parts = QDir::toNativeSeparators(Path).split(u'\\', Qt::SkipEmptyParts);
        if (Parts.size() < 2 || Parts[0].size() != 2 || Parts[0][1] != u':') return Result;
        const int At = int(std::distance(Parts.begin(), std::find_if(Parts.begin(), Parts.end(),
            [](const QString& Part) { return Part.compare(QLatin1String(BinName), Qt::CaseInsensitive) == 0; })));
        if (At >= Parts.size()) return Result;
        const auto Volume = Parts.mid(0, At).join(u'\\') + u'\\';
        // 드라이브 루트가 아니면 볼륨을 탑재한 폴더다. 이름만 같은 일반 폴더를 휴지통으로 바꾸지 않는다.
        if (At != 1 && GetFileAttributesW(native(BinRoot(Volume) + u'\\' + CurrentSid()).c_str()) == INVALID_FILE_ATTRIBUTES) return Result;
        Result.volume_ = Volume;
        Result.kind_ = Place::Kind::Root;
        if (Parts.size() == At + 1) return Result;
        if (IsContentName(Parts[At + 1]) || IsInfoName(Parts[At + 1])) {
            Result.shared_ = true; Result.kind_ = Place::Kind::Item;
            Result.item_ = Volume + Parts.mid(At, 2).join(u'\\');
            if (Parts.size() > At + 2) { Result.inner_ = Parts.mid(At + 2).join(u'\\'); Result.kind_ = Place::Kind::Inside; }
            return Result;
        }
        if (!Parts[At + 1].startsWith(QStringLiteral("S-1-"), Qt::CaseInsensitive)) { Result = {}; return Result; }
        Result.sid_ = Parts[At + 1]; Result.kind_ = Place::Kind::User;
        if (Parts.size() == At + 2) return Result;
        Result.item_ = Volume + Parts.mid(At, 3).join(u'\\'); Result.kind_ = Place::Kind::Item;
        if (Parts.size() == At + 3) return Result;
        Result.inner_ = Parts.mid(At + 3).join(u'\\'); Result.kind_ = Place::Kind::Inside;
        return Result;
    }

    bool IsShellBin(const Locator& At)
    {
        return At.kind_ == LocatorKind::Shell && QString::fromStdString(At.root_).compare(QLatin1String(ShellLocation), Qt::CaseInsensitive) == 0;
    }

    QStringList BinVolumes()
    {
        QStringList Roots;
        wchar_t Volume[MAX_PATH + 1]{};
        const auto Search = FindFirstVolumeW(Volume, DWORD(std::size(Volume)));
        if (Search == INVALID_HANDLE_VALUE) return Roots;
        const auto Close = qScopeGuard([&] { FindVolumeClose(Search); });
        do {
            const auto Type = GetDriveTypeW(Volume);
            if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE && Type != DRIVE_RAMDISK) continue;
            std::vector<wchar_t> Names(1024);
            DWORD Length = 0;
            if (!GetVolumePathNamesForVolumeNameW(Volume, Names.data(), DWORD(Names.size()), &Length)) {
                if (GetLastError() != ERROR_MORE_DATA) continue;
                Names.resize(Length + 1);
                if (!GetVolumePathNamesForVolumeNameW(Volume, Names.data(), DWORD(Names.size()), &Length)) continue;
            }
            QString Best;
            for (const auto* Name = Names.data(); *Name; Name += wcslen(Name) + 1) {
                const auto Path = QString::fromWCharArray(Name);
                if (Best.isEmpty() || Path.size() < Best.size()) Best = Path;
            }
            if (!Best.isEmpty()) Roots.append(Best);
        } while (FindNextVolumeW(Search, Volume, DWORD(std::size(Volume))));
        Roots.sort(Qt::CaseInsensitive);
        return Roots;
    }

    void Describe(EntrySnapshot& Entry, const std::optional<InfoRecord>& Info)
    {
        const auto Path = QString::fromStdString(Entry.locator_.root_);
        // 현재 폴더와 이름으로 경로를 만들지 않게 실제 경로를 항목이 들고 있다.
        Entry.hints_["filesystemPath"] = Entry.locator_.root_;
        if (!Info) { Entry.name_ = LeafName(Path).toStdString(); return; }
        Entry.name_ = LeafName(Info->originalPath_).toStdString();
        Entry.hints_[OriginalHint] = Info->originalPath_.toStdString();
        if (Info->deletedUtcMs_) Entry.hints_[DeletedHint] = std::to_string(Info->deletedUtcMs_);
        Entry.hints_[SizeHint] = std::to_string(Info->size_);
    }

    QString OriginalPath(const EntrySnapshot& Entry)
    {
        const auto It = Entry.hints_.find(OriginalHint);
        return It == Entry.hints_.end() ? QString{} : QString::fromStdString(It->second);
    }
    std::optional<qint64> DeletedUtcMs(const EntrySnapshot& Entry)
    {
        const auto It = Entry.hints_.find(DeletedHint);
        if (It == Entry.hints_.end()) return {};
        bool Ok = false; const auto Value = QByteArray::fromStdString(It->second).toLongLong(&Ok);
        return Ok ? std::optional(Value) : std::nullopt;
    }
    std::optional<quint64> RecordedSize(const EntrySnapshot& Entry)
    {
        const auto It = Entry.hints_.find(SizeHint);
        if (It == Entry.hints_.end()) return {};
        bool Ok = false; const auto Value = QByteArray::fromStdString(It->second).toULongLong(&Ok);
        return Ok ? std::optional(Value) : std::nullopt;
    }

    Result<Listing> ReadFolder(IStorageProvider& Reader, const QString& Folder, const OperationContext& Context)
    {
        Listing Output;
        const auto Id = Reader.Id();
        auto Browse = Context;
        // 파일마다 열어 확인하지 않는다. 휴지통 항목의 크기 · 시각은 폴더 목록의 값으로 충분하고, 작업은 실행할 때 다시 확인한다.
        Browse.freshEnumerationMetadata_ = false; Browse.allowUnavailableChildMetadata_ = true;
        Browse.incrementalEnumeration_ = false; Browse.maxPageItems_ = 4096;
        auto Cursor = Reader.Enumerate({LocatorKind::Local, Folder.toStdString()}, Browse).get();
        if (!Cursor.HasValue()) {
            if (Cursor.Failure().category_ == ErrorCategory::NotFound) return Output;
            return Cursor.Failure();
        }
        Output.exists_ = true;
        struct Found { QString path_; std::optional<InfoRecord> record_; std::shared_ptr<EntrySnapshot> entry_; };
        QHash<QString, Found> Infos;
        std::vector<EntrySnapshot> Contents;
        for (;;) {
            auto Page = Cursor.Value()->Next(Browse.maxPageItems_, Browse).get();
            if (!Page.HasValue()) return Page.Failure();
            for (auto& Entry : Page.Value().entries_) {
                const auto Name = QString::fromStdString(Entry.name_);
                if (IsInfoName(Name) && !Entry.directory_) {
                    Found Value{QDir::toNativeSeparators(QString::fromStdString(Entry.locator_.root_)), {}, {}};
                    if (const auto Hint = Entry.hints_.find(RecordHint); Hint != Entry.hints_.end()) {
                        Value.record_ = ParseInfo(QByteArray::fromBase64(QByteArray::fromStdString(Hint->second)));
                        // 이 파일은 다시 열 수 없다. 작업 기록과 화면이 같은 이름을 쓰게 남겨 둔다.
                        if (Value.record_) { std::unique_lock Lock(CacheLock); Cache.insert(Value.path_.toCaseFolded(), {0, 0, Value.record_}); }
                        Entry.hints_.erase(RecordHint); Value.entry_ = std::make_shared<EntrySnapshot>(std::move(Entry));
                    }
                    Infos.insert(Name.mid(2).toCaseFolded(), std::move(Value));
                }
                // $Recycle.Bin 을 바로 읽을 때( FAT32 · exFAT ) 섞여 있는 사용자 폴더는 지운 항목이 아니다.
                else if (Name.compare(QStringLiteral("desktop.ini"), Qt::CaseInsensitive) != 0 && !(Entry.directory_ && Name.startsWith(QStringLiteral("S-1-"), Qt::CaseInsensitive)))
                    Contents.push_back(std::move(Entry));
            }
            if (Page.Value().end_) break;
        }
        Output.items_.resize(Contents.size());
        for (std::size_t Index = 0; Index < Contents.size(); ++Index) {
            auto& Item = Output.items_[Index];
            Item.entry_ = std::move(Contents[Index]);
            Item.contentPath_ = QString::fromStdString(Item.entry_.locator_.root_);
            const auto Name = QString::fromStdString(Item.entry_.name_);
            if (!IsContentName(Name)) continue;
            auto Info = Infos.take(Name.mid(2).toCaseFolded());
            Item.infoPath_ = std::move(Info.path_); Item.info_ = std::move(Info.record_); Item.infoEntry_ = std::move(Info.entry_);
        }
        for (const auto& Info : std::as_const(Infos)) Output.orphanInfo_.append(Info.path_);
        // 작은 파일을 하나씩 여는 비용이 대부분이다. 5,000개에서 1.7초( 한 줄 ) → 0.5초( 여덟 줄 ).
        std::atomic_size_t Next{0};
        const auto Work = [&] {
            for (auto Index = Next++; Index < Output.items_.size(); Index = Next++) {
                if (Index % 32 == 0 && Context.Check(Id)) return;
                auto& Item = Output.items_[Index];
                if (!Item.infoPath_.isEmpty() && !Item.info_) Item.info_ = ReadInfo(Item.infoPath_);
                Describe(Item.entry_, Item.info_);
                // 탐색기의 휴지통처럼 숨김 · 시스템 파일도 언제나 보인다. 실제 속성은 작업할 때 다시 읽는다.
                Item.entry_.attributes_ &= ~quint32(FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
            }
        };
        {
            std::vector<std::jthread> Workers;
            const auto Count = std::min<std::size_t>(8, Output.items_.size() / 16);
            for (std::size_t Index = 1; Index < Count; ++Index) Workers.emplace_back(Work);
            Work();
        }
        if (const auto Failure = Context.Check(Id)) return *Failure;
        Output.unknown_ = int(std::count_if(Output.items_.begin(), Output.items_.end(), [](const Item& Item) { return !Item.info_; }));
        return Output;
    }

    QByteArray FileNameMap(const QStringList& Paths)
    {
        std::vector<OutputName> Names; bool Any = false;
        for (const auto& Path : Paths) {
            const auto Original = OriginalName(Path); Any |= !Original.isEmpty();
            Names.push_back({{}, Original.isEmpty() ? LeafName(Path) : Original, QFileInfo(Path).isDir()});
        }
        if (!Any) return {};
        MakeUnique(Names);
        QString Text; for (const auto& Name : Names) { Text += Name.name_; Text += QChar::Null; }
        Text += QChar::Null;
        return QByteArray(reinterpret_cast<const char*>(Text.utf16()), Text.size() * qsizetype(sizeof(char16_t)));
    }

    bool ForgetTaken(const QStringList& ContentPaths)
    {
        bool Changed = false;
        for (const auto& Path : ContentPaths) {
            const auto Info = InfoPath(Path);
            if (Info.isEmpty() || Locate(Path).kind_ != Place::Kind::Item) continue;
            if (GetFileAttributesW(native(Path).c_str()) != INVALID_FILE_ATTRIBUTES) continue;
            if (const auto Code = GetLastError(); Code != ERROR_FILE_NOT_FOUND && Code != ERROR_PATH_NOT_FOUND) continue;
            Changed |= DeleteFileW(native(Info).c_str()) != FALSE;
        }
        return Changed;
    }

    QString OriginalName(const QString& ContentPath)
    {
        const auto Info = InfoPath(ContentPath);
        if (Info.isEmpty()) return {};
        if (const auto Record = ReadInfo(Info)) return LeafName(Record->originalPath_);
        // 작업 기록은 항목이 사라진 뒤에도 원래 이름으로 보여야 한다.
        std::shared_lock Lock(CacheLock);
        const auto It = Cache.constFind(QDir::toNativeSeparators(Info).toCaseFolded());
        return It != Cache.cend() && It->record_ ? LeafName(It->record_->originalPath_) : QString{};
    }

    QString DisplayPath(const QString& Path)
    {
        const auto At = Locate(Path);
        if (At.kind_ == Place::Kind::None) return Path;
        auto Text = QObject::tr("휴지통");
        if (At.item_.isEmpty()) return At.IsView() ? QStringLiteral("%1 (%2)").arg(Text, At.volume_.chopped(1)) : Path;
        const auto Name = OriginalName(At.item_);
        Text += u'\\' + (Name.isEmpty() ? LeafName(At.item_) : Name);
        return At.inner_.isEmpty() ? Text : Text + u'\\' + At.inner_;
    }

    void MakeUnique(std::vector<OutputName>& Names)
    {
        const auto Key = [](const QString& Folder, const QString& Name) { return QString(Folder + u'\\' + Name).toCaseFolded(); };
        QSet<QString> Used;
        QHash<QString, int> Count;
        for (const auto& Name : Names) ++Count[Key(Name.folder_, Name.name_)];
        for (auto& Name : Names) {
            if (!Used.contains(Key(Name.folder_, Name.name_))) { Used.insert(Key(Name.folder_, Name.name_)); continue; }
            const auto Dot = Name.directory_ ? -1 : Name.name_.lastIndexOf(u'.');
            const auto Stem = Dot > 0 ? Name.name_.left(Dot) : Name.name_, Suffix = Dot > 0 ? Name.name_.mid(Dot) : QString{};
            for (int Number = 2;; ++Number) {
                const auto Candidate = QStringLiteral("%1 (%2)%3").arg(Stem).arg(Number).arg(Suffix);
                // 함께 꺼내는 다른 항목의 원래 이름도 비켜 간다.
                if (Used.contains(Key(Name.folder_, Candidate)) || Count.contains(Key(Name.folder_, Candidate))) continue;
                Name.name_ = Candidate; Used.insert(Key(Name.folder_, Candidate)); break;
            }
        }
    }

    unsigned long InheritPermissions(const QString& Path)
    {
        auto Text = native(Path);
        PACL Current = nullptr; PSECURITY_DESCRIPTOR Descriptor = nullptr;
        if (const auto Code = GetNamedSecurityInfoW(Text.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Current, nullptr, &Descriptor)) return Code;
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        SECURITY_DESCRIPTOR_CONTROL Control = 0; DWORD Revision = 0;
        if (!GetSecurityDescriptorControl(Descriptor, &Control, &Revision)) return GetLastError();
        if (!Current || Control & SE_DACL_PROTECTED) return ERROR_SUCCESS;
        // 옛 상속 항목을 빼고 돌려주면 Windows 가 새 상위 폴더의 권한으로 채우고, 폴더면 아래까지 고친다.
        std::vector<DWORD> Buffer(Current->AclSize / sizeof(DWORD) + 1);
        auto* Explicit = reinterpret_cast<PACL>(Buffer.data());
        if (!InitializeAcl(Explicit, DWORD(Buffer.size() * sizeof(DWORD)), Current->AclRevision)) return GetLastError();
        for (DWORD Index = 0; Index < Current->AceCount; ++Index) {
            ACE_HEADER* Ace = nullptr;
            if (!GetAce(Current, Index, reinterpret_cast<void**>(&Ace))) return GetLastError();
            if (Ace->AceFlags & INHERITED_ACE) continue;
            if (!AddAce(Explicit, Current->AclRevision, MAXDWORD, Ace, Ace->AceSize)) return GetLastError();
        }
        return SetNamedSecurityInfoW(Text.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, Explicit, nullptr);
    }
}
