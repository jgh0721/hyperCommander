#include "stdafx.h"
#include "nameIndex.hpp"
#include "volumeView.hpp"
#include "collect/mftCollector.hpp"
#include "query/searchExpression.hpp"
#include "UniqueLibs/koreanSearchPattern.hpp"
#include "query/nameOrder.hpp"
#include <QDir>
#include <QFileInfo>
#include <QLatin1StringMatcher>
#include <QtCore/qt_windows.h>
#include <numeric>

namespace hc::index
{
    namespace
    {
        template<typename T>
        QByteArrayView Bytes(const std::vector<T>& Values)
        {
            return {reinterpret_cast<const char*>(Values.data()), qsizetype(Values.size() * sizeof(T))};
        }

        template<typename T>
        bool Column(const SegmentFile& File, const char* Name, qsizetype Count, std::span<const T>& Out)
        {
            const auto View = File.Section(Name);
            if (!File.Contains(Name) || View.size() % sizeof(T) || View.size() / qsizetype(sizeof(T)) != Count) return false;
            Out = {reinterpret_cast<const T*>(View.data()), size_t(Count)};
            return true;
        }

        QString CleanPath(const QString& Path)
        {
            return QDir::cleanPath(QDir::fromNativeSeparators(Path));
        }
    }

    bool NameIndex::Build(const QString& Root, const QString& Destination, const ScopeRules& Exclude, const std::atomic_bool& Stop, bool RawNtfs)
    {
        CollectedTree Tree;
        bool UsedMft = false;
        if (RawNtfs) {
            try { UsedMft = CollectNtfs(Root, Exclude, Tree, Stop); }
            catch (const std::bad_alloc&) { Tree = {}; }
        }
        if (!UsedMft) {
            Tree = {};
            if (Stop || !CollectDirectory(Root, Exclude, Tree, Stop)) return false;
        }
        return Pack(Root, Destination, Tree, Stop, UsedMft ? "mft" : "directory");
    }

    bool NameIndex::Pack(const QString& Root, const QString& Destination, CollectedTree& Tree,
        const std::atomic_bool& Stop, const QString& Collector)
    {
        const auto Count = Tree.Count();
        auto& Parents = Tree.parents_;
        auto& Attrs = Tree.attributes_;
        auto& Sizes = Tree.sizes_;
        auto& Modified = Tree.modified_;
        auto& Ids = Tree.ids_;
        std::vector<quint32> Folders, IncompleteRows;
        std::vector<quint64> Trees;
        quint64 TotalSize = 0;
        {
            std::vector<quint64> FolderSizes(Count, 0);
            std::vector<quint8> Incomplete(Count, 0);
            for (const auto I : Tree.incomplete_) Incomplete[I] = 1;
            std::vector<quint32>().swap(Tree.incomplete_);
            for (size_t I = Count; I-- > 0;) {
                const auto Size = (Attrs[I] & FILE_ATTRIBUTE_DIRECTORY) ? FolderSizes[I] : Sizes[I];
                if (Parents[I] == VolumeRoot) TotalSize += Size;
                else {
                    FolderSizes[Parents[I]] += Size;
                    Incomplete[Parents[I]] |= Incomplete[I];
                }
            }
            for (quint32 I = 0; I < Count; ++I) {
                if (Incomplete[I]) IncompleteRows.push_back(I);
                if (Attrs[I] & FILE_ATTRIBUTE_DIRECTORY) {
                    Folders.push_back(I);
                    Trees.push_back(FolderSizes[I]);
                }
            }
        }
        std::vector<quint32> ByName(Count);
        std::iota(ByName.begin(), ByName.end(), 0u);
        const auto GetName = [&](quint32 I) { return QString::fromUtf8(Tree.Name(I)); };
        QHash<quint32, QString> ParentPaths;
        const auto ParentPath = [&](quint32 Parent) -> QString {
            if (Parent == VolumeRoot) return {};
            const auto Cached = ParentPaths.constFind(Parent);
            if (Cached != ParentPaths.cend()) return Cached.value();
            QStringList Parts;
            for (auto P = Parent; P != VolumeRoot; P = Parents[P]) Parts.prepend(GetName(P));
            return ParentPaths.insert(Parent, Parts.join('/')).value();
        };
        // Assign one rank per parent directory so sorting files compares only integer keys.
        auto DirectoryIds = Folders;
        for (const auto P : DirectoryIds) ParentPath(P);
        std::sort(DirectoryIds.begin(), DirectoryIds.end(), [&](quint32 A, quint32 B) {
            return order::Parent(ParentPaths.value(A), ParentPaths.value(B)) < 0;
        });
        std::vector<quint32> DirectoryRank(Count);
        for (size_t I = 0; I < DirectoryIds.size(); ++I)
            if (DirectoryIds[I] != VolumeRoot) DirectoryRank[DirectoryIds[I]] = quint32(I + 1);
        const auto Rank = [&](quint32 I) { return Parents[I] == VolumeRoot ? 0u : DirectoryRank[Parents[I]]; };
        QByteArray Keys;
        std::vector<quint64> KeyOffsets;
        KeyOffsets.reserve(Count + 1);
        for (quint32 I = 0; I < Count; ++I) {
            if (Stop) return false;
            KeyOffsets.push_back(Keys.size());
            const auto Key = order::Key(GetName(I));
            if (Key.isEmpty()) return false;
            Keys.append(Key);
        }
        KeyOffsets.push_back(Keys.size());
        const auto KeyAt = [&](quint32 I) { return QByteArrayView(Keys).sliced(KeyOffsets[I], KeyOffsets[I + 1] - KeyOffsets[I]); };
        std::sort(ByName.begin(), ByName.end(), [&](quint32 A, quint32 B) {
            if (const int C = KeyAt(A).compare(KeyAt(B))) return C < 0;
            if (Rank(A) != Rank(B)) return Rank(A) < Rank(B);
            return Tree.Name(A) < Tree.Name(B);
        });
        std::vector<quint32> ByPath(Count);
        {
            // Group by parent rank while retaining the name order inside each directory.
            std::vector<quint32> Next(DirectoryIds.size() + 1);
            for (const auto Parent : Parents) ++Next[Parent == VolumeRoot ? 0u : DirectoryRank[Parent]];
            quint32 Offset = 0;
            for (auto& Length : Next) {
                const auto End = Offset + Length;
                Length = Offset;
                Offset = End;
            }
            for (const auto I : ByName) ByPath[Next[Rank(I)]++] = I;
        }
        ParentPaths.clear();
        Keys.clear();
        std::vector<quint64>().swap(KeyOffsets);
        std::vector<quint32>().swap(DirectoryRank);
        std::vector<quint32>().swap(DirectoryIds);
        auto BySize = ByName, ByModified = ByName;
        std::stable_sort(BySize.begin(), BySize.end(), [&](quint32 A, quint32 B) { return Sizes[A] < Sizes[B]; });
        std::stable_sort(ByModified.begin(), ByModified.end(), [&](quint32 A, quint32 B) { return Modified[A] < Modified[B]; });
        // Store each consecutive equal name and kind once in natural-name order.
        // The row-to-run column preserves the parent-first row IDs used by the journal.
        QByteArray Names;
        std::vector<quint32> LetterMasks;
        std::vector<quint32> RunOffsets, RunStarts;
        QByteArray RowRuns24(Count <= 0x1000000 ? qsizetype(Count) * 3 : 0, Qt::Uninitialized);
        auto* Runs24 = RowRuns24.isEmpty() ? nullptr : RowRuns24.data();
        std::vector<quint32> RowRun(Runs24 ? 0 : Count);
        QBitArray DirectoryBits(Count);
        QByteArrayView Previous;
        bool PreviousFolder = false;
        GramBuilder Grams;
        for (size_t I = 0; I < Count; ++I) {
            if (Stop) return false;
            const auto Row = ByName[I];
            const auto Value = Tree.Name(Row);
            const bool Folder = Attrs[Row] & FILE_ATTRIBUTE_DIRECTORY;
            if (!I || Previous != Value || Folder != PreviousFolder) {
                RunStarts.push_back(quint32(I));
                RunOffsets.push_back(quint32(Names.size()));
                Names.append(Value);
                quint32 Letters = 0;
                for (const char C : Value) {
                    if (quint8(C) >= 128) { Letters = UINT32_MAX; break; }
                    const auto Lower = C | 0x20;
                    if (Lower >= 'a' && Lower <= 'z') Letters |= 1u << (Lower - 'a');
                }
                LetterMasks.push_back(Letters);
                Previous = Value;
                PreviousFolder = Folder;
                Grams.Add(GetName(Row));
            } else if (I % GramBlockSize == 0) Grams.Add(GetName(Row));
            const auto Run = quint32(RunStarts.size() - 1);
            if (Runs24) {
                auto* Out = Runs24 + qsizetype(Row) * 3;
                *Out++ = char(Run); *Out++ = char(Run >> 8); *Out = char(Run >> 16);
            } else RowRun[Row] = Run;
            if (Folder) DirectoryBits.setBit(I);
            if ((I + 1) % GramBlockSize == 0 || I + 1 == Count) Grams.FinishBlock(quint32(I / GramBlockSize));
        }
        Previous = {};
        Tree.names_.clear();
        std::vector<quint32>().swap(Tree.nameOffsets_);
        RunStarts.push_back(quint32(Count));
        RunOffsets.push_back(quint32(Names.size()));
        const auto High = Count ? Ids.front().high_ : 0;
        const bool CommonHigh = std::all_of(Ids.begin(), Ids.end(), [High](FileKey Id) { return Id.high_ == High; });
        std::vector<quint64> LowIds;
        if (CommonHigh) {
            LowIds.reserve(Count);
            for (const auto Id : Ids) LowIds.push_back(Id.low_);
        }
        if (!Runs24 && RunStarts.size() <= 0x1000001) {
            RowRuns24.resize(qsizetype(Count) * 3);
            auto* Out = RowRuns24.data();
            for (const auto Id : RowRun) {
                *Out++ = char(Id); *Out++ = char(Id >> 8); *Out++ = char(Id >> 16);
            }
        }
        if (!RowRuns24.isEmpty()) std::vector<quint32>().swap(RowRun);
        std::vector<PostingRange> Dict;
        QByteArray Postings;
        if (!Grams.Pack(Dict, Postings)) return false;
        std::vector<quint32> ById(Count);
        std::iota(ById.begin(), ById.end(), 0u);
        std::sort(ById.begin(), ById.end(), [&](quint32 A, quint32 B) { return Ids[A] < Ids[B]; });
        if (CommonHigh) std::vector<FileKey>().swap(Ids);
        std::vector<quint32> AttrValues;
        std::vector<quint8> AttrCodes;
        QHash<quint32, quint8> AttrMap;
        AttrCodes.reserve(Count);
        for (const auto Value : Attrs) {
            auto It = AttrMap.constFind(Value);
            if (It == AttrMap.cend()) {
                if (AttrValues.size() == 256) { AttrCodes.clear(); break; }
                It = AttrMap.insert(Value, quint8(AttrValues.size()));
                AttrValues.push_back(Value);
            }
            AttrCodes.push_back(It.value());
        }
        // All byte values have a valid table slot, including when opening damaged data.
        if (!AttrCodes.empty()) AttrValues.resize(256);
        if (Stop) return false;
        const auto Meta = QJsonDocument(QJsonObject{{"root", CleanPath(Root)}, {"volume", VolumeId(Root)},
            {"collector", Collector}, {"nlsVersion", QString::number(order::KeyVersion())}, {"nameOrder", 2}, {"idHigh", QString::number(High)}, {"count", qint64(Count)}, {"totalSize", QString::number(TotalSize)},
            {"skippedDirectories", qint64(Tree.skippedDirectories_)}}).toJson(QJsonDocument::Compact);
        return SegmentFile::Write(Destination, {{"meta.json", Meta}, {"names.u8", Names}, {RowRuns24.isEmpty() ? "row.run" : "row.run24", RowRuns24.isEmpty() ? Bytes(RowRun) : QByteArrayView(RowRuns24)},
            {"run.off", Bytes(RunOffsets)}, {"run.rank", Bytes(RunStarts)}, {"run.letters", Bytes(LetterMasks)}, {"dir.bits", {DirectoryBits.bits(), qsizetype((Count + 7) / 8)}},
            {"post.dict", Bytes(Dict)}, {"post.dat", Postings}, {"parent.u32", Bytes(Parents)}, {"attrs.u32", AttrCodes.empty() ? Bytes(Attrs) : Bytes(AttrValues)}, {"attrs.code", Bytes(AttrCodes)}, {"size.u64", Bytes(Sizes)}, {"mtime.u64", Bytes(Modified)},
            {"tree.u64", Bytes(Trees)}, {"folders", Bytes(Folders)}, {"incomplete.rows", Bytes(IncompleteRows)},
            {CommonHigh ? "id.low" : "id128", CommonHigh ? Bytes(LowIds) : Bytes(Ids)}, {"idsort", Bytes(ById)}, {"sort.name", Bytes(ByName)},
            {"sort.path", Bytes(ByPath)}, {"sort.size", Bytes(BySize)}, {"sort.mtime", Bytes(ByModified)}});
    }

    bool NameIndex::Open(const QString& File, const QString& CurrentRoot)
    {
        if (!file_.Open(File)) return false;
        const auto MetaBytes = file_.Section("meta.json");
        if (MetaBytes.size() > 65536) return false;
        const auto Meta = QJsonDocument::fromJson(MetaBytes.toByteArray()).object();
        const auto Layout = Meta.value("nameOrder").toInt();
        if (Layout != 1 && Layout != 2) return false;
        grouped_ = Layout == 2;
        const auto Count = Meta.value("count").toInteger(-1);
        if (Count < 0 || Count >= VolumeRoot || !file_.Contains("names.u8")) return false;
        if (Meta.contains("nlsVersion") && Meta["nlsVersion"].toString().toULongLong() != order::KeyVersion()) return false;
        const auto Volume = VolumeId(CurrentRoot);
        if (Volume.isEmpty() || Volume != Meta.value("volume").toString()) return false;
        root_ = CleanPath(CurrentRoot);
        // A drive-letter change preserves identity, but a different subdirectory on that volume does not.
        if (root_.mid(2).compare(Meta.value("root").toString().mid(2), Qt::CaseInsensitive)) return false;
        collector_ = Meta.value("collector").toString();
        complete_ = Meta.value("skippedDirectories").toInteger(-1) == 0;
        totalSize_ = Meta.value("totalSize").toString().toULongLong();
        names_ = file_.Section("names.u8");
        postings_ = file_.Section("post.dat");
        idLow_ = {}; ids_ = {};
        if (grouped_) {
            const auto Runs = file_.Section("run.rank").size() / qsizetype(sizeof(quint32));
            const auto Dirs = file_.Section("folders").size() / qsizetype(sizeof(quint32));
            const auto Incomplete = file_.Section("incomplete.rows").size() / qsizetype(sizeof(quint32));
            rowRuns24_ = file_.Section("row.run24");
            directoryBits_ = file_.Section("dir.bits");
            letterMasks_ = {};
            if (file_.Contains("run.letters") && !Column(file_, "run.letters", Runs - 1, letterMasks_)) return false;
            if (Runs < 1 || Runs > Count + 1 || !Column(file_, "run.rank", Runs, runStarts_) || runStarts_.front() || runStarts_.back() != Count
                || !Column(file_, "run.off", Runs, runOffsets_) || runOffsets_.front() || runOffsets_.back() != names_.size()
                || (rowRuns24_.empty() ? !Column(file_, "row.run", Count, offsets_) : rowRuns24_.size() != Count * 3) || directoryBits_.size() != (Count + 7) / 8
                || !Column(file_, "folders", Dirs, folders_) || !Column(file_, "tree.u64", Dirs, folderSizes_)
                || !Column(file_, "incomplete.rows", Incomplete, incompleteRows_)) return false;
            idHigh_ = Meta["idHigh"].toString().toULongLong();
        } else if (!Column(file_, "names.off", Count + 1, offsets_) || offsets_.front() || offsets_.back() != names_.size()
            || !Column(file_, "tree.u64", Count, folderSizes_) || !Column(file_, "incomplete", Count, incomplete_)) return false;
        if (grouped_ && file_.Contains("id.low")) {
            if (!Column(file_, "id.low", Count, idLow_)) return false;
        } else if (!Column(file_, "id128", Count, ids_)) return false;
        attrCodes_ = {};
        if (!file_.Section("attrs.code").empty() && !Column(file_, "attrs.code", Count, attrCodes_)) return false;
        const bool Valid = file_.Contains("post.dat") && Column(file_, "post.dict", file_.Section("post.dict").size() / sizeof(PostingRange), dictionary_)
            && Column(file_, "parent.u32", Count, parents_) && Column(file_, "attrs.u32", attrCodes_.empty() ? Count : 256, attributes_)
            && Column(file_, "size.u64", Count, sizes_) && Column(file_, "mtime.u64", Count, modified_)
            && Column(file_, "idsort", Count, byId_)
            && Column(file_, "sort.name", Count, byName_)
            && Column(file_, "sort.path", Count, byPath_) && Column(file_, "sort.size", Count, bySize_)
            && Column(file_, "sort.mtime", Count, byModified_);
        if (!Valid) return false;
        incompleteFolders_.clear();
        if (!complete_) {
            std::vector<quint32> Incomplete;
            if (grouped_) Incomplete.assign(incompleteRows_.begin(), incompleteRows_.end());
            else for (quint32 I = 0; I < Count; ++I) if (incomplete(I)) Incomplete.push_back(I);
            QSet<quint32> Ancestors;
            for (const auto I : Incomplete) if (I < Count) Ancestors.insert(parents_[I]);
            // The collector emits no children for an inaccessible directory.
            // The mapped completeness column also marks its ancestors.
            for (const auto I : Incomplete) if (I < Count && !Ancestors.contains(I)) incompleteFolders_.push_back(I);
        }
        return true;
    }

    quint64 NameIndex::folderSize(quint32 Index) const
    {
        if (!grouped_) return folderSizes_[Index];
        const auto It = std::lower_bound(folders_.begin(), folders_.end(), Index);
        return It != folders_.end() && *It == Index ? folderSizes_[It - folders_.begin()] : 0;
    }

    bool NameIndex::incomplete(quint32 Index) const
    {
        return grouped_ ? std::binary_search(incompleteRows_.begin(), incompleteRows_.end(), Index) : incomplete_[Index] != 0;
    }

    quint32 NameIndex::runId(quint32 I) const
    {
        if (rowRuns24_.empty()) return offsets_[I];
        const auto* Data = reinterpret_cast<const uchar*>(rowRuns24_.data()) + size_t(I) * 3;
        return quint32(Data[0]) | (quint32(Data[1]) << 8) | (quint32(Data[2]) << 16);
    }

    QByteArrayView NameIndex::runName(quint32 Run) const
    {
        if (size_t(Run) + 1 >= runOffsets_.size()) return {};
        const auto A = runOffsets_[Run], B = runOffsets_[Run + 1];
        return A < B && B <= names_.size() ? names_.sliced(A, B - A) : QByteArrayView{};
    }

    QByteArrayView NameIndex::name(quint32 Index) const
    {
        if (Index >= Count()) return {};
        if (grouped_) return runName(runId(Index));
        const auto Start = offsets_[Index], End = offsets_[Index + 1];
        if (Start >= End || End > names_.size() || names_[End - 1] != '\0') return {};
        return names_.sliced(Start, End - Start - 1);
    }

    QString NameIndex::PathOf(quint32 Index) const
    {
        QStringList Parts;
        while (Index != VolumeRoot) {
            const auto Name = name(Index);
            if (Name.empty() || Name.contains('/') || Name.contains('\\') || Name == "." || Name == ".." || Name.contains('\0')) return {};
            Parts.prepend(QString::fromUtf8(Name));
            const auto Parent = parents_[Index];
            if (Parent != VolumeRoot && Parent >= Index) return {};
            Index = Parent;
        }
        return QDir(root_).filePath(Parts.join('/'));
    }

    std::span<const quint32> NameIndex::Find(FileKey Id) const
    {
        const auto First = std::lower_bound(byId_.begin(), byId_.end(), Id, [&](quint32 I, FileKey Key) {
            return I < Count() && id(I) < Key;
        });
        auto Last = First;
        while (Last != byId_.end() && *Last < Count() && id(*Last) == Id) ++Last;
        return {First, Last};
    }

    SearchRow NameIndex::Row(quint32 Index) const
    {
        return Index < parents_.size() ? SearchRow{PathOf(Index), sizes_[Index], modified_[Index], Attributes(Index)} : SearchRow{};
    }

    std::span<const quint32> NameIndex::subtreeCandidates(QStringView Directory) const
    {
        const auto Compare = [&](quint32 I) {
            if (I >= parents_.size()) return -1;
            const auto Path = parents_[I] == VolumeRoot ? root_ : PathOf(parents_[I]);
            QStringView A(Path), B(Directory);
            for (;;) {
                const auto X = A.indexOf('/'), Y = B.indexOf('/');
                if (const int C = order::Name(X < 0 ? A : A.first(X), Y < 0 ? B : B.first(Y))) return C;
                if (Y < 0) return 0;
                if (X < 0) return -1;
                A = A.sliced(X + 1); B = B.sliced(Y + 1);
            }
        };
        const auto First = std::partition_point(byPath_.begin(), byPath_.end(), [&](quint32 I) { return Compare(I) < 0; });
        const auto Last = std::partition_point(First, byPath_.end(), [&](quint32 I) { return Compare(I) == 0; });
        return {First, Last};
    }

    std::span<const quint32> NameIndex::Children(quint32 Parent) const
    {
        const auto Target = PathOf(Parent);
        if (Target.isEmpty()) return {};
        const auto First = std::lower_bound(byPath_.begin(), byPath_.end(), Target, [&](quint32 I, const QString& P) {
            return order::Parent(PathOf(parents_[I]), P) < 0;
        });
        const auto Last = std::partition_point(First, byPath_.end(), [&](quint32 I) { return parents_[I] == Parent; });
        return {First, Last};
    }

    std::span<const quint32> NameIndex::DescendantCandidates(quint32 Parent) const
    {
        if (Parent == VolumeRoot) return byPath_;
        const auto Path = PathOf(Parent);
        return Path.isEmpty() ? std::span<const quint32>{} : subtreeCandidates(Path);
    }

    bool NameIndex::IsDescendant(quint32 Row, quint32 Parent) const
    {
        if (Parent == VolumeRoot) return Row < Count();
        for (auto I = Row; I < Count() && I > Parent && parents_[I] < I; I = parents_[I])
            if (parents_[I] == Parent) return true;
        return false;
    }

    std::optional<std::vector<quint32>> NameIndex::Subtree(quint32 Root, size_t Limit, const std::atomic_bool& Stop) const
    {
        if (Root >= Count() || !Limit || Stop || incomplete(Root)) return {};
        std::vector<quint32> Rows{Root};
        if (grouped_) {
            const auto Directory = PathOf(Root);
            if (Directory.isEmpty()) return {};
            for (const auto I : subtreeCandidates(Directory)) {
                if (Stop) return {};
                // Natural collation can place a similarly named sibling in the same range.
                // Confirm membership by parent row number before applying a structural delta.
                for (auto At = I; At > Root && At < Count() && parents_[At] < At; At = parents_[At]) {
                    if (parents_[At] != Root) continue;
                    if (Rows.size() == Limit || incomplete(I)) return {};
                    Rows.push_back(I);
                    break;
                }
            }
            std::sort(Rows.begin() + 1, Rows.end());
            return Rows;
        }
        QBitArray Members(Count() - Root);
        Members.setBit(0);
        for (quint32 I = Root + 1; I < Count(); ++I) {
            if (Stop) return {};
            const auto Parent = parents_[I];
            if (Parent < Root || Parent >= I || !Members.testBit(Parent - Root)) continue;
            if (Rows.size() == Limit || incomplete(I)) return {};
            Members.setBit(I - Root);
            Rows.push_back(I);
        }
        return Rows;
    }

    std::optional<quint32> NameIndex::Locate(const QString& Path, QBitArray* Matches, Qt::CaseSensitivity Case) const
    {
        const auto Target = CleanPath(Path);
        const auto Name = QFileInfo(Target).fileName();
        const auto Compare = [&](quint32 I) {
            return order::Name(QString::fromUtf8(name(I)), Name);
        };
        auto It = std::lower_bound(byName_.begin(), byName_.end(), Name, [&](quint32 I, const QString&) { return Compare(I) < 0; });
        std::optional<quint32> Found;
        for (; It != byName_.end(); ++It) {
            const auto I = *It;
            if (I >= parents_.size() || Compare(I) != 0) break;
            if (PathOf(I).compare(Target, Case)) continue;
            if (!Matches) return I;
            Found = I;
            Matches->setBit(I);
        }
        return Found;
    }

    std::optional<quint64> NameIndex::FolderSize(const QString& Path) const
    {
        const auto Target = CleanPath(Path);
        if (!Target.compare(root_, Qt::CaseInsensitive)) return complete_ ? std::optional(totalSize_) : std::nullopt;
        const auto I = Locate(Target);
        if (I && !incomplete(*I) && (Attributes(*I) & FILE_ATTRIBUTE_DIRECTORY) && !(Attributes(*I) & FILE_ATTRIBUTE_REPARSE_POINT)) return folderSize(*I);
        return {};
    }

    std::span<const quint32> NameIndex::Sorted(SortColumn Column) const
    {
        switch (Column) {
        case SortColumn::Size: return bySize_;
        case SortColumn::Modified: return byModified_;
        case SortColumn::Path: return byPath_;
        default: return byName_;
        }
    }

    NameIndex::Selection NameIndex::Select(const SearchRequest& Request, const std::atomic_bool& Stop,
        const VolumeView& View, const std::function<bool(const SearchRow&)>& Visible) const
    {
        const auto& Hidden = View.overridden_;
        const bool PathChanged = View.displacedCount_ != 0;
        const auto& Text = Request.text_;
        const auto& Match = Request.match_;
        const auto& Scope = Request.scope_;
        Selection Result;
        const auto Prefix = Scope.isEmpty() ? QString{} : CleanPath(Scope);
        const auto Under = [](const QString& Path, const QString& Root) {
            return !Path.compare(Root, Qt::CaseInsensitive) || Path.startsWith(Root.endsWith('/') ? Root : Root + '/', Qt::CaseInsensitive);
        };
        if (!Prefix.isEmpty() && !Under(Prefix, root_) && !Under(root_, Prefix)) return Result;
        Result.base_.resize(Count());
        const bool Syntax = Match == "syntax" || Match == "everything";
        const std::optional<SearchExpression> Expression = Syntax ? std::optional<SearchExpression>(std::in_place, Text, Match == "everything", root_, Request.sdkFlags_) : std::nullopt;
        const auto Normal = Text.normalized(QString::NormalizationForm_C);
        const bool Korean = Match.startsWith("korean:");
        auto Kind = Korean ? Match.section(':', 1, 1) : Match;
        const bool Stem = Kind == "endstem";
        if (Stem) Kind = "ends";
        bool Ok = false;
        const auto Composing = Match.section(':', 2, 2).toInt(&Ok);
        const auto Pattern = Korean ? quickfind::KoreanSearchPattern(Normal, Kind, Ok ? Composing : -1)
            : (Kind == "starts" ? QStringLiteral("^") : QString{}) + QRegularExpression::escape(Normal)
                + (Kind == "ends" ? QStringLiteral("$") : QString{});
        QRegularExpression Matcher(Pattern, QRegularExpression::CaseInsensitiveOption);
        Matcher.optimize();
        const auto MatchesName = [&](const QString& Name, quint32 Attributes) {
            const auto Dot = Name.lastIndexOf('.');
            return Stem && !(Attributes & FILE_ATTRIBUTE_DIRECTORY) && Dot > 0 ? Matcher.match(Name.left(Dot)).hasMatch() : Matcher.match(Name).hasMatch();
        };
        const auto InScope = [&](const QString& Path) {
            if (Prefix.isEmpty()) return true;
            return Under(Path, Prefix);
        };
        const bool AllNames = Text.isEmpty() && !Syntax && !Korean;
        // 병합 전 변경 항목(entries_)은 질의마다 모두 훑는다(볼륨당 merge.deltaEntries까지 쌓인다). 경로 문자열(ActualRow)은
        // 부모를 따라 올라가며 만들어 비싸므로, 이름·크기·시각·속성으로 먼저 거르고 남은 항목만 경로를 만든다. ASCII 부분 일치는
        // UTF-8 바이트에서 바로 찾는다. VM 실측(기본 3만 + 변경 6만 항목): everything 1.3 → 64 ms, contains 1.2 → 20 ms였다.
        const bool AsciiNeedle = !Expression && !Korean && Kind == "contains" && !Normal.isEmpty()
            && std::all_of(Normal.cbegin(), Normal.cend(), [](QChar Ch) { return Ch.unicode() < 128; });
        const auto NeedleBytes = AsciiNeedle ? Normal.toLatin1() : QByteArray{};
        const QLatin1StringMatcher DeltaLiteral(QLatin1StringView(NeedleBytes), Qt::CaseInsensitive);
        for (auto It = View.entries_.cbegin(); It != View.entries_.cend(); ++It) {
            if (Stop) return {};
            if (It->kind_ != EntryKind::Present || View.unreachable_.contains(It.key())) continue;
            const auto& Bytes = It->name_;
            QString Name;
            if (AsciiNeedle && std::all_of(Bytes.cbegin(), Bytes.cend(), [](char C) { return quint8(C) < 128; })) {
                if (DeltaLiteral.indexIn(QLatin1StringView(Bytes)) < 0) continue;
            } else {
                if (!AllNames) Name = QString::fromUtf8(Bytes).normalized(QString::NormalizationForm_C);
                if (!Expression && !AllNames && !MatchesName(Name, It->attributes_)) continue;
                if (Expression && Expression->RejectsWithoutPath(Name, {{}, It->Size(), It->modified_, It->attributes_})) continue;
            }
            auto Row = View.ActualRow(It.key());
            if (Row && InScope(Row->path_) && (!Expression || Expression->Matches(Name, *Row)) && (!Visible || Visible(*Row)))
                Result.delta_.append(std::move(*Row));
        }
        std::sort(Result.delta_.begin(), Result.delta_.end(), [&](const SearchRow& A, const SearchRow& B) {
            return order::Less(A, B, Request.sort_);
        });
        Result.count_ = Result.delta_.size();
        // A scoped consumer applies its own matcher after resolving entries. Select
        // descendants in parent-before-child segment order without reconstructing
        // every absolute path on a multi-million-entry volume.
        if (Text.isEmpty() && !Prefix.isEmpty() && !Syntax) {
            const bool WholeVolume = Under(root_, Prefix);
            if (PathChanged && !WholeVolume) {
                const auto ScopeNode = View.Locate(Prefix);
                if (!ScopeNode) return Result;
                const auto Add = [&](quint32 Row) {
                    if (!Visible || Visible(View.ActualRow(Row))) {
                        Result.base_.setBit(Row);
                        ++Result.count_;
                    }
                };
                if (ScopeNode->baseRow_ != VolumeRoot) Add(ScopeNode->baseRow_);
                if (!Visible && !View.PathParts().empty()) {
                    Result.count_ += View.MarkBaseScope(Prefix, Result.base_, Stop);
                    return Result;
                }
                View.VisitTree(ScopeNode->key_, [&](VolumeView::Node Item) {
                    if (Item.baseRow_ != VolumeRoot) Add(Item.baseRow_);
                    return !Stop;
                }, Stop);
                return Result;
            }
            QBitArray Descendants(Count());
            if (!WholeVolume && !Locate(Prefix, &Descendants)) return Result;
            if (!Visible) {
                if (WholeVolume) Result.base_.fill(true);
                else Result.base_ = std::move(Descendants);
                if (View.orphanedCount_) Result.base_ &= ~View.orphaned_;
                for (const auto I : Hidden) Result.base_.clearBit(I);
                Result.count_ += Result.base_.count(true);
                if (!WholeVolume) Result.count_ += View.MarkBaseScope(Prefix, Result.base_, Stop);
                return Result;
            }
            for (quint32 I = 0; I < Count() && !Stop; ++I) {
                const auto Parent = parents_[I];
                if (!WholeVolume && !Descendants.testBit(I) && (Parent >= I || !Descendants.testBit(Parent))) continue;
                Descendants.setBit(I);
                if (Hidden.contains(I) || (View.orphanedCount_ && View.orphaned_.testBit(I))
                    || (Visible && !Visible(View.ActualRow(I)))) continue;
                Result.base_.setBit(I);
                ++Result.count_;
            }
            return Result;
        }
        if (Text.isEmpty() && Scope.isEmpty() && !Visible) {
            Result.base_.fill(true);
            if (View.orphanedCount_) Result.base_ &= ~View.orphaned_;
            for (const auto I : Hidden) Result.base_.clearBit(I);
            Result.count_ += Count() - Hidden.size() - View.orphanedCount_;
            return Result;
        }
        const auto Parent = Expression ? Expression->ExactParent() : std::nullopt;
        std::optional<quint32> ParentId;
        if (Parent && !View.entries_.isEmpty()) {
            if (const auto Node = View.Locate(*Parent)) {
                View.VisitChildren(Node->key_, [&](VolumeView::Node Child) {
                    const auto I = Child.baseRow_;
                    if (I == VolumeRoot) return !Stop;
                    if (!Prefix.isEmpty() || Visible) {
                        const auto R = View.ActualRow(I);
                        if (!InScope(R.path_) || (Visible && !Visible(R))) return !Stop;
                    }
                    Result.base_.setBit(I);
                    if (Request.sort_ == SortColumn::Name) Result.orderedRows_.push_back(I);
                    ++Result.count_;
                    return !Stop;
                });
            }
            return Result;
        }
        if (Parent) {
            ParentId = !Parent->compare(root_, Qt::CaseInsensitive) ? std::optional(VolumeRoot) : Locate(*Parent);
            if (!ParentId) return Result;
        }
        if (ParentId) {
            // sort.path groups equal parent directories, even for an empty parent (drive root).
            const auto ParentPath = [&](quint32 I) {
                if (I >= parents_.size()) return QString{};
                return parents_[I] == VolumeRoot ? root_ : PathOf(parents_[I]);
            };
            const auto Target = *ParentId == VolumeRoot ? root_ : PathOf(*ParentId);
            auto It = std::lower_bound(byPath_.begin(), byPath_.end(), Target,
                [&](quint32 I, const QString& P) { return order::Parent(ParentPath(I), P) < 0; });
            for (; It != byPath_.end() && *It < parents_.size() && parents_[*It] == *ParentId && !Stop; ++It) {
                const auto I = *It;
                if (Hidden.contains(I)) continue;
                if (!Prefix.isEmpty() || Visible) {
                    const auto R = Row(I);
                    if (!InScope(R.path_) || (Visible && !Visible(R))) continue;
                }
                Result.base_.setBit(I);
                if (Request.sort_ == SortColumn::Name) Result.orderedRows_.push_back(I);
                ++Result.count_;
            }
            return Result;
        }
        const auto Blocks = Expression ? Expression->CandidateSet([&](const QString& Term, bool KoreanTerm) {
            return CandidateBlocks(Term, KoreanTerm ? QStringLiteral("korean:contains") : QStringLiteral("contains"), dictionary_, postings_, byName_.size());
        }) : CandidateBlocks(Normal, Match, dictionary_, postings_, byName_.size());
        if (grouped_ && (!Expression || Expression->NameGroups()) && Scope.isEmpty() && !Visible
            && (!PathChanged || !Expression || Expression->GroupPath() < 0)
            && (Request.sort_ == SortColumn::Name || !Expression || Expression->GroupPath() < 0)) {
            Result.nameRanks_ = Request.sort_ == SortColumn::Name;
            const auto MarkRange = [&](quint32 First, quint32 End) {
                if (Result.nameRanks_) {
                    if (End == First + 1) Result.base_.setBit(First);
                    else Result.base_.fill(true, First, End);
                } else {
                    for (auto Rank = First; Rank < End && !Stop; ++Rank) Result.base_.setBit(byName_[Rank]);
                }
            };
            if (const auto Folder = Expression ? Expression->DirectoryFilter() : std::nullopt) {
                auto Directories = QBitArray::fromBits(directoryBits_.data(), Count());
                if (!*Folder) Directories = ~Directories;
                if (Result.nameRanks_) Result.base_ = std::move(Directories);
                else for (quint32 I = 0; I < Count() && !Stop; ++I)
                    if (Directories.testBit(I)) Result.base_.setBit(byName_[I]);
            } else if (const int Letter = Expression ? Expression->SingleLetter() : -1; Letter >= 0 && !letterMasks_.empty()) {
                const quint32 Bit = 1u << Letter;
                for (size_t Run = 0; Run < letterMasks_.size() && !Stop; ++Run) {
                    const auto Mask = letterMasks_[Run];
                    if (!(Mask & Bit)) continue;
                    if (Mask == UINT32_MAX && !Expression->MatchesGroup(runName(quint32(Run)), false)) continue;
                    const auto First = runStarts_[Run], End = runStarts_[Run + 1];
                    if (First >= End || End > Count()) continue;
                    MarkRange(First, End);
                }
            } else {
                const auto PathTerm = Expression ? Expression->GroupPath() : -1;
                std::optional<QSet<quint32>> ScopeParents;
                if (PathTerm >= 0) {
                    const auto Leaf = Expression->DirectoryLeaf(PathTerm);
                    // A literal directory prefix must pass through a directory with this final component.
                    // Use only a required ASCII gram with no special Unicode caseless equivalents.
                    QString Guard, Word;
                    for (const auto Ch : Leaf.toLower()) {
                        if (Ch >= 'a' && Ch <= 'z' && Ch != 'k' && Ch != 's' && Ch != 'i') {
                            Word += Ch;
                            if (Word.size() > Guard.size()) Guard = Word;
                        } else Word.clear();
                    }
                    if (!Leaf.isEmpty() && Expression->MatchesGroupPath(PathTerm, root_ + '/')) ScopeParents.emplace().insert(VolumeRoot);
                    else if (Guard.size() >= 3) {
                        const auto Candidates = CandidateBlocks(Guard, "contains", dictionary_, postings_, byName_.size());
                        if (Candidates) {
                            ScopeParents.emplace();
                            const auto AsciiLeaf = Leaf.toLatin1();
                            for (const auto Block : *Candidates) {
                                const auto End = std::min<quint64>((quint64(Block) + 1) * GramBlockSize, Count());
                                for (quint64 Rank = quint64(Block) * GramBlockSize; Rank < End && !Stop; ++Rank) {
                                    if (!(quint8(directoryBits_[Rank / 8]) & (1u << (Rank % 8)))) continue;
                                    const auto I = byName_[Rank];
                                    const auto Name = name(I);
                                    if (Name.compare(AsciiLeaf, Qt::CaseInsensitive)
                                        && std::all_of(Name.begin(), Name.end(), [](char C) { return quint8(C) < 128; })) continue;
                                    if (Expression->MatchesGroupPath(PathTerm, PathOf(I) + '/')) ScopeParents->insert(I);
                                }
                            }
                            if (ScopeParents->empty()) return Result;
                        }
                    }
                }
                const auto MatchPath = [&](quint32 I) {
                    if (!ScopeParents) return Expression->MatchesGroupPath(PathTerm, PathOf(I));
                    while (I < parents_.size()) {
                        const auto Parent = parents_[I];
                        if (ScopeParents->contains(Parent)) return true;
                        if (Parent >= I) break;
                        I = Parent;
                    }
                    return false;
                };
                // Parent components form contiguous subtrees in sort.path. Filter a narrow subtree directly,
                // then restore name order with the stored run ID (equal runs are already in parent order).
                if (ScopeParents && !ScopeParents->contains(VolumeRoot) && ScopeParents->size() == 1) {
                    const auto Directory = PathOf(*ScopeParents->cbegin());
                    const auto Candidates = subtreeCandidates(Directory);
                    if (Candidates.size() <= std::min<quint64>(65536, Count() / 32 + 32)) {
                        Result.nameRanks_ = false;
                        for (const auto I : Candidates) {
                            if (Stop) break;
                            if (I >= Count() || Hidden.contains(I) || !MatchPath(I)
                                || !Expression->MatchesGroup(name(I), Attributes(I) & FILE_ATTRIBUTE_DIRECTORY)) continue;
                            Result.base_.setBit(I);
                            Result.orderedRows_.push_back(I);
                        }
                        std::stable_sort(Result.orderedRows_.begin(), Result.orderedRows_.end(), [&](quint32 A, quint32 B) {
                            return runId(A) < runId(B);
                        });
                        Result.count_ += Result.orderedRows_.size();
                        return Result;
                    }
                }
                // Each run contains one spelling and one file kind. Quick find can therefore
                // match it once, including Korean composition and file-only stem matching.
                const bool AsciiContains = !Expression && Kind == "contains" && !Normal.isEmpty()
                    && std::all_of(Normal.cbegin(), Normal.cend(), [](QChar Ch) { return Ch.unicode() < 128; });
                const auto Needle = AsciiContains ? Normal.toLatin1() : QByteArray{};
                const QLatin1StringMatcher Literal(QLatin1StringView(Needle), Qt::CaseInsensitive);
                quint32 RequiredLetters = 0;
                for (const auto Ch : Needle.toLower())
                    if (Ch >= 'a' && Ch <= 'z') RequiredLetters |= 1u << (Ch - 'a');
                const bool SingleLetter = Needle.size() == 1 && RequiredLetters;
                const auto MatchesRun = [&](quint32 Run, bool Folder) {
                    if (AsciiContains && !letterMasks_.empty() && letterMasks_[Run] != UINT32_MAX) {
                        if ((letterMasks_[Run] & RequiredLetters) != RequiredLetters) return false;
                        if (SingleLetter) return true;
                        const auto Bytes = runName(Run);
                        return Literal.indexIn(QLatin1StringView(Bytes.data(), Bytes.size())) >= 0;
                    }
                    const auto Bytes = runName(Run);
                    if (Expression) return Expression->MatchesGroup(Bytes, Folder);
                    return MatchesName(QString::fromUtf8(Bytes).normalized(QString::NormalizationForm_C),
                        Folder ? FILE_ATTRIBUTE_DIRECTORY : 0);
                };
                const auto Scan = [&](quint32 First, quint32 End) {
                    auto It = std::upper_bound(runStarts_.begin(), runStarts_.end(), First);
                    if (It == runStarts_.begin()) return;
                    for (auto Run = size_t(It - runStarts_.begin() - 1); Run + 1 < runStarts_.size() && runStarts_[Run] < End; ++Run) {
                        if (Stop) return;
                        const auto A = std::max(First, runStarts_[Run]), B = std::min(End, runStarts_[Run + 1]);
                        if (A >= B) continue;
                        const bool Folder = quint8(directoryBits_[A / 8]) & (1u << (A % 8));
                        if (!MatchesRun(quint32(Run), Folder)) continue;
                        if (PathTerm < 0) MarkRange(A, B);
                        else for (auto Rank = A; Rank < B && !Stop; ++Rank)
                            if (MatchPath(byName_[Rank])) Result.base_.setBit(Rank);
                    }
                };
                if (Blocks) {
                    for (size_t I = 0; I < Blocks->size() && !Stop;) {
                        const auto First = (*Blocks)[I++];
                        auto Last = First;
                        while (I < Blocks->size() && (*Blocks)[I] == Last + 1) Last = (*Blocks)[I++];
                        Scan(First * GramBlockSize, quint32(std::min<quint64>(Count(), (quint64(Last) + 1) * GramBlockSize)));
                    }
                } else Scan(0, quint32(Count()));
            }
            if (View.orphanedCount_) {
                if (!Result.nameRanks_) Result.base_ &= ~View.orphaned_;
                else for (qsizetype Rank = 0; Rank < Count() && !Stop; ++Rank)
                    if (View.orphaned_.testBit(byName_[Rank])) Result.base_.clearBit(Rank);
            }
            if (!Result.nameRanks_) {
                for (const auto I : Hidden) if (I < Count()) Result.base_.clearBit(I);
            } else if (!Hidden.empty()) {
                QSet<quint32> Runs;
                for (const auto I : Hidden) if (I < Count()) Runs.insert(runId(I));
                for (const auto Run : Runs) {
                    if (size_t(Run) + 1 >= runStarts_.size()) continue;
                    const auto End = std::min<size_t>(runStarts_[Run + 1], byName_.size());
                    for (size_t Rank = runStarts_[Run]; Rank < End && !Stop; ++Rank)
                        if (Hidden.contains(byName_[Rank])) Result.base_.clearBit(Rank);
                }
            }
            Result.count_ += Result.base_.count(true);
            return Result;
        }
        auto Order = byName_;
        if (!Blocks && Expression) {
            if (const auto Range = Expression->SizeRange()) {
                if (Range->first > Range->second) return Result;
                const auto First = std::lower_bound(bySize_.begin(), bySize_.end(), Range->first,
                    [&](quint32 I, quint64 Bytes) { return sizes_[I] < Bytes; });
                const auto Last = std::upper_bound(First, bySize_.end(), Range->second,
                    [&](quint64 Bytes, quint32 I) { return Bytes < sizes_[I]; });
                Order = std::span(First, Last);
            }
        }
        // 경로 항이 글자 그대로면(LiteralPaths) 부모 폴더마다 한 번만 경로를 만들어 판정을 기억하고, 항목은 그 판정과 이름으로 본다.
        // 항목마다 전체 경로를 만들면 25만 항목에 0.4초가 걸렸다. 부모 경로를 알 수 없으면(옮겨진 폴더 등) 그 항목만 예전 방식으로 본다.
        const bool ParentShortcut = Expression && Expression->LiteralPaths();
        std::vector<qint32> ParentSlots;
        std::vector<SearchExpression::ParentFacts> ParentFacts;
        std::optional<SearchExpression::ParentFacts> RootFacts;
        if (ParentShortcut) ParentSlots.assign(Count(), -1);
        const auto FactsFor = [&](quint32 Parent) -> const SearchExpression::ParentFacts* {
            if (Parent == VolumeRoot) {
                if (!RootFacts) RootFacts = Expression->Prepare(root_);
                return &*RootFacts;
            }
            if (Parent >= ParentSlots.size()) return nullptr;
            auto& Slot = ParentSlots[Parent];
            if (Slot == -1) {
                const auto ParentPath = View.ActualPath(Parent);
                if (ParentPath.isEmpty()) Slot = -2;
                else {
                    Slot = qint32(ParentFacts.size());
                    ParentFacts.push_back(Expression->Prepare(ParentPath));
                }
            }
            return Slot >= 0 ? &ParentFacts[size_t(Slot)] : nullptr;
        };
        QBitArray Pending(Visible ? qsizetype(Count()) : 0);
        size_t BlockIndex = 0;
        for (size_t Rank = 0; Rank < Order.size(); ++Rank) {
            if (Blocks && Rank % GramBlockSize == 0) {
                if (BlockIndex == Blocks->size()) break;
                Rank = size_t((*Blocks)[BlockIndex++]) * GramBlockSize;
            }
            const auto I = Order[Rank];
            if (Stop || I >= parents_.size()) break;
            if (View.Suppressed(I)) continue;
            QString Path;
            {
                QString Name;
                if (!Expression || Expression->NeedsName()) Name = QString::fromUtf8(name(I)).normalized(QString::NormalizationForm_C);
                const bool Displaced = I < quint32(View.displaced_.size()) && View.displaced_.testBit(qsizetype(I));
                const SearchExpression::ParentFacts* Facts = ParentShortcut && !Displaced ? FactsFor(parents_[I]) : nullptr;
                if (Facts) {
                    if (!Expression->MatchesUnder(*Facts, Name, name(I), {{}, sizes_[I], modified_[I], Attributes(I)})) continue;
                } else {
                    if (Expression && Expression->NeedsPath()) Path = View.ActualPath(I);
                    if (Expression ? !Expression->Matches(Name, {Path, sizes_[I], modified_[I], Attributes(I)}) : !MatchesName(Name, Attributes(I))) continue;
                }
            }
            if (!Prefix.isEmpty()) {
                if (Path.isEmpty()) Path = View.ActualPath(I);
                if (!InScope(Path)) continue;
            }
            if (Visible) {
                // 권한 판정(서비스 모드)은 아래에서 경로 순서로 한꺼번에 한다.
                Pending.setBit(qsizetype(I));
                continue;
            }
            Result.base_.setBit(I);
            ++Result.count_;
        }
        if (Visible && !Stop) {
            // 이름 순서로 판정하면 폴더가 뒤섞여 나와, 폴더마다 조상 폴더부터 다시 열었다(C: 전체 `*` 17초). 경로 순서로 하면
            // 같은 폴더와 조상 폴더가 이어서 나와 열어 둔 핸들과 폴더 판정을 그대로 쓴다. 건수는 계속 보이는 행만 센다.
            for (const auto I : byPath_) {
                if (Stop) break;
                if (I >= quint32(Pending.size()) || !Pending.testBit(qsizetype(I))) continue;
                if (!Visible({View.ActualPath(I), sizes_[I], modified_[I], Attributes(I)})) continue;
                Result.base_.setBit(I);
                ++Result.count_;
            }
        }
        return Result;
    }
}
