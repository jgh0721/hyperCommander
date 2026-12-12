#include "stdafx.h"
#include "directoryCollector.hpp"
#include <QDir>
#include <QScopeGuard>
#include <QtCore/qt_windows.h>
#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <winternl.h>

namespace hc::index
{
    namespace
    {
        using DirectoryHandle = std::shared_ptr<void>;
        struct Directory {
            QString path_;
            quint32 parent_;
            DirectoryHandle containing_;
            QString name_;
            FileKey id_{};
        };
        struct Child {
            QString name_;
            quint32 attributes_;
            quint64 size_;
            quint64 modified_;
            FileKey id_;
        };
        // FILE_ID_EXTD_DIR_INFO is absent under the product's older SDK target.
        struct ExtendedEntry {
            DWORD next_; DWORD index_; LARGE_INTEGER creation_; LARGE_INTEGER access_;
            LARGE_INTEGER write_; LARGE_INTEGER change_; LARGE_INTEGER size_; LARGE_INTEGER allocated_;
            DWORD attributes_; DWORD nameBytes_; DWORD eaBytes_; DWORD reparseTag_;
            FileKey id_; WCHAR name_[1];
        };
        static_assert(offsetof(ExtendedEntry, name_) == 88);

        DirectoryHandle OpenDirectory(const Directory& Item)
        {
            constexpr DWORD Access = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
            constexpr DWORD Share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            HANDLE Handle = INVALID_HANDLE_VALUE;
            if (!Item.containing_) {
                auto Native = QDir::toNativeSeparators(Item.path_);
                if (!Native.startsWith("\\\\?\\")) Native.prepend("\\\\?\\");
                Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()), Access, Share, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            } else {
                using OpenDirectoryFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
                static const auto Open = reinterpret_cast<OpenDirectoryFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenFile"));
                if (!Open || Item.name_.isEmpty() || Item.name_.size() > USHRT_MAX / sizeof(wchar_t)
                    || Item.name_.contains('/') || Item.name_.contains(QChar(92)) || Item.name_.contains(':')) return {};
                UNICODE_STRING Name{};
                Name.Buffer = const_cast<wchar_t*>(reinterpret_cast<const wchar_t*>(Item.name_.utf16()));
                Name.Length = Name.MaximumLength = USHORT(Item.name_.size() * sizeof(wchar_t));
                OBJECT_ATTRIBUTES Attributes{};
                Attributes.Length = sizeof(Attributes);
                Attributes.RootDirectory = Item.containing_.get();
                Attributes.ObjectName = &Name;
                IO_STATUS_BLOCK Status{};
                constexpr ULONG DirectoryOnly = 1, Synchronous = 0x20, OpenReparsePoint = 0x200000;
                if (Open(&Handle, Access, &Attributes, &Status, Share, DirectoryOnly | Synchronous | OpenReparsePoint) < 0)
                    return {};
            }
            if (Handle == INVALID_HANDLE_VALUE) return {};
            DirectoryHandle Owned(Handle, [](HANDLE Value) { CloseHandle(Value); });
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!GetFileInformationByHandle(Handle, &Info) || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
            if (Item.containing_ || Item.id_ != FileKey{}) {
                struct FileId { quint64 serial_; FileKey id_; } Actual{};
                if (!GetFileInformationByHandleEx(Handle, static_cast<FILE_INFO_BY_HANDLE_CLASS>(18), &Actual, sizeof(Actual))
                    || Actual.id_ != Item.id_) return {};
            }
            return Owned;
        }

        bool ReadChildren(HANDLE Handle, std::vector<Child>& Children, const std::atomic_bool& Stop)
        {
            constexpr auto NextPage = static_cast<FILE_INFO_BY_HANDLE_CLASS>(19);
            constexpr auto FirstPage = static_cast<FILE_INFO_BY_HANDLE_CLASS>(20);
            alignas(8) std::array<char, 64 * 1024> Page{};
            auto Class = FirstPage;
            while (!Stop) {
                if (!GetFileInformationByHandleEx(Handle, Class, Page.data(), DWORD(Page.size()))) {
                    return GetLastError() == ERROR_NO_MORE_FILES;
                }
                Class = NextPage;
                size_t Offset = 0;
                for (;;) {
                    constexpr auto Fixed = offsetof(ExtendedEntry, name_);
                    if (Offset > Page.size() - Fixed) return false;
                    const auto& Entry = *reinterpret_cast<const ExtendedEntry*>(Page.data() + Offset);
                    const auto Left = Page.size() - Offset;
                    if ((Entry.nameBytes_ & 1) || Entry.nameBytes_ > Left - Fixed) return false;
                    const auto Name = QString::fromWCharArray(Entry.name_, Entry.nameBytes_ / 2);
                    if (Name != "." && Name != "..") Children.push_back({Name, Entry.attributes_,
                        quint64(Entry.size_.QuadPart), quint64(Entry.write_.QuadPart), Entry.id_});
                    if (!Entry.next_) break;
                    if (Entry.next_ < Fixed + Entry.nameBytes_ || (Entry.next_ % 8) || Entry.next_ > Left) return false;
                    Offset += Entry.next_;
                }
            }
            return false;
        }
    }

    QStringList LocalRoots(bool Removable)
    {
        QStringList Roots;
        const DWORD Drives = GetLogicalDrives();
        for (int I = 0; I < 26; ++I) {
            if (!(Drives & (1u << I))) continue;
            wchar_t Path[]{wchar_t(L'A' + I), L':', L'\\', 0};
            const auto Type = GetDriveTypeW(Path);
            if (Type == DRIVE_FIXED || (Removable && Type == DRIVE_REMOVABLE)) Roots.append(QDir::fromNativeSeparators(QString::fromWCharArray(Path)));
        }
        return Roots;
    }

    QString VolumeId(const QString& Root)
    {
        const auto Native = QDir::toNativeSeparators(QDir::cleanPath(Root));
        if (Native.size() < 3 || !Native[0].isLetter() || Native[1] != ':' || Native[2] != '\\') return {};
        wchar_t Mount[MAX_PATH + 1]{}, Volume[MAX_PATH + 1]{};
        if (!GetVolumePathNameW(reinterpret_cast<LPCWSTR>(Native.utf16()), Mount, DWORD(std::size(Mount)))) return {};
        const auto Type = GetDriveTypeW(Mount);
        if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE) return {};
        if (!GetVolumeNameForVolumeMountPointW(Mount, Volume, DWORD(std::size(Volume)))) return {};
        auto Text = QString::fromWCharArray(Volume);
        return Text.mid(Text.indexOf('{'), 38);
    }

    bool CollectDirectory(const QString& Root, const ScopeRules& Exclude, CollectedTree& Tree, const std::atomic_bool& Stop,
        quint32 EntryLimit, unsigned WorkerLimit, FileKey ExpectedRoot)
    {
        if (VolumeId(Root).isEmpty() || Tree.Count() || !Tree.names_.isEmpty()) return false;
        std::vector<Directory> Work{{QDir::cleanPath(Root), VolumeRoot, {}, {}, ExpectedRoot}};
        std::condition_variable Ready;
        std::mutex Mutex;
        size_t Active = 0;
        bool Done = false;
        bool Failed = false;
        const auto Worker = [&] {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            const auto Restore = qScopeGuard([] { SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END); });
            struct Prepared { const Child* entry_; QByteArray name_; QString descend_; };
            std::vector<Prepared> Batch;
            constexpr size_t BatchSize = 512;
            Batch.reserve(BatchSize);
            std::vector<Child> Children;
            for (;;) {
                Directory Current;
                {
                    std::unique_lock Lock(Mutex);
                    Ready.wait(Lock, [&] { return Done || !Work.empty(); });
                    if (Done) return;
                    ++Active;
                    Current = std::move(Work.back());
                    Work.pop_back();
                }
                Children.clear();
                const auto Handle = OpenDirectory(Current);
                const bool Read = Handle && ReadChildren(Handle.get(), Children, Stop);
                // 경로와 제외 규칙, UTF-8 변환은 작업자별로 준비한다. 부모 핸들은 모든 묶음이 끝날 때까지 유지한다.
                const QDir Parent(Current.path_);
                for (size_t First = 0; Read && !Stop && First < Children.size(); First += BatchSize) {
                    Batch.clear();
                    for (size_t I = First; I < std::min(First + BatchSize, Children.size()); ++I) {
                        const auto& Entry = Children[I];
                        auto Path = Parent.filePath(Entry.name_);
                        if (Exclude.Excludes(Path, Entry.name_, Entry.attributes_, false)) continue;
                        const bool Descend = (Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY)
                            && !(Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT);
                        Batch.push_back({&Entry, Entry.name_.toUtf8(), Descend ? std::move(Path) : QString()});
                    }
                    std::lock_guard Lock(Mutex);
                    if (Failed || Stop) break;
                    for (auto& Item : Batch) {
                        const auto& Entry = *Item.entry_;
                        const auto Index = quint32(Tree.Count());
                        const bool Folder = Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
                        if (Index >= EntryLimit || !Tree.Append(Item.name_, Current.parent_, Entry.attributes_,
                            Folder ? 0 : Entry.size_, Entry.modified_, Entry.id_)) { Failed = true; break; }
                        if (!Item.descend_.isEmpty())
                            Work.push_back({std::move(Item.descend_), Index, Handle, Entry.name_, Entry.id_});
                    }
                    if (Failed) break;
                }
                {
                    std::lock_guard Lock(Mutex);
                    if (!Read) {
                        ++Tree.skippedDirectories_;
                        if (Current.parent_ != VolumeRoot) Tree.incomplete_.push_back(Current.parent_);
                        if (Current.parent_ == VolumeRoot) Failed = true;
                    }
                    --Active;
                    Done = Stop || Failed || (!Active && Work.empty());
                }
                Ready.notify_all();
            }
        };
        {
            std::vector<std::jthread> Workers;
            const auto Count = std::min(Exclude.Threads(), WorkerLimit);
            Workers.reserve(Count);
            for (unsigned I = 0; I < Count; ++I) Workers.emplace_back(Worker);
        }
        return !Failed && !Stop;
    }
}
