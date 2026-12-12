#include "stdafx.h"
#include "volumeView.hpp"
#include "query/nameOrder.hpp"
#include <QDir>
#include <set>
#include <queue>
#include <limits>

namespace hc::index
{
    namespace
    {
        constexpr unsigned MaxDepth = 512;

        bool FolderAttributes(quint32 Attributes) { return Attributes & FILE_ATTRIBUTE_DIRECTORY; }

        bool NameComponent(QByteArrayView Name)
        {
            return !Name.empty() && !Name.contains('/') && !Name.contains('\\') && !Name.contains('\0')
                && Name != "." && Name != "..";
        }

        bool Marked(const QBitArray& Bits, quint32 I) { return I < Bits.size() && Bits.testBit(I); }

        bool SameLocation(const TreeEntry& A, const TreeEntry& B)
        {
            return A.kind_ == B.kind_ && A.parent_ == B.parent_ && A.name_ == B.name_
                && FolderAttributes(A.attributes_) == FolderAttributes(B.attributes_);
        }

        QString ChildPath(QStringView Parent, QStringView Child)
        {
            auto Path = Parent.toString();
            if (!Path.endsWith('/')) Path += '/';
            Path += Child;
            return Path;
        }
    }

    FileKey VolumeView::BaseParent(quint32 I) const
    {
        const auto Parent = base_->Parent(I);
        return Parent == VolumeRoot ? ScopeRootKey : base_->FileId(Parent);
    }

    bool VolumeView::Suppressed(quint32 I) const
    {
        return overridden_.contains(I) || Marked(orphaned_, I);
    }

    QString VolumeView::resolvePath(FileKey Key, quint32 BaseRow) const
    {
        QStringList Parts;
        for (unsigned Depth = 0; Depth <= MaxDepth; ++Depth) {
            if (BaseRow == VolumeRoot) {
                if (Key == ScopeRootKey) return Parts.empty() ? base_->Root() : ChildPath(base_->Root(), Parts.join('/'));
                const auto Entry = entries_.constFind(Key);
                if (Entry != entries_.cend()) {
                    if (Entry->kind_ != EntryKind::Present || (!Parts.empty() && !FolderAttributes(Entry->attributes_))
                        || !NameComponent(Entry->name_)) return {};
                    Parts.prepend(QString::fromUtf8(Entry->name_));
                    Key = Entry->parent_;
                    continue;
                }
                const auto Rows = base_->Find(Key);
                if (Rows.empty() || (!Parts.empty() && !FolderAttributes(base_->Attributes(Rows.front())))) return {};
                BaseRow = Rows.front();
            }
            const auto Name = base_->FileName(BaseRow);
            if (!NameComponent(Name)) return {};
            Parts.prepend(QString::fromUtf8(Name));
            const auto Parent = base_->Parent(BaseRow);
            if (Parent == VolumeRoot) Key = ScopeRootKey;
            else if (Parent >= BaseRow || !FolderAttributes(base_->Attributes(Parent))) return {};
            else if (overridden_.contains(Parent)) Key = base_->FileId(Parent);
            else { BaseRow = Parent; continue; }
            BaseRow = VolumeRoot;
        }
        return {};
    }

    QString VolumeView::ActualPath(quint32 I) const
    {
        if (Suppressed(I)) return {};
        return Marked(displaced_, I) ? resolvePath({}, I) : base_->PathOf(I);
    }

    QString VolumeView::ActualPath(FileKey Key) const
    {
        if (Key == ScopeRootKey) return base_->Root();
        if (entries_.contains(Key)) return resolvePath(Key);
        for (const auto I : base_->Find(Key))
            if (const auto Path = ActualPath(I); !Path.isEmpty()) return Path;
        return {};
    }

    SearchRow VolumeView::ActualRow(quint32 I) const
    {
        return {ActualPath(I), base_->Size(I), base_->Modified(I), base_->Attributes(I)};
    }

    std::optional<SearchRow> VolumeView::ActualRow(FileKey Key) const
    {
        const auto Entry = entries_.constFind(Key);
        if (Entry != entries_.cend()) {
            if (auto Path = resolvePath(Key); !Path.isEmpty())
                return SearchRow{std::move(Path), Entry->Size(), Entry->modified_, Entry->attributes_};
            return {};
        }
        for (const auto I : base_->Find(Key))
            if (auto Row = ActualRow(I); !Row.path_.isEmpty()) return Row;
        return {};
    }

    bool VolumeView::VisitChildren(FileKey Parent, const std::function<bool(Node)>& Visit, bool IncludeHidden) const
    {
        auto BaseParentRow = VolumeRoot;
        if (Parent != ScopeRootKey) {
            const auto Rows = base_->Find(Parent);
            if (!Rows.empty() && FolderAttributes(base_->Attributes(Rows.front()))) BaseParentRow = Rows.front();
        }
        if (Parent == ScopeRootKey || BaseParentRow != VolumeRoot) {
            for (const auto I : base_->Children(BaseParentRow)) {
                if (!(IncludeHidden ? overridden_.contains(I) : Suppressed(I)) && !Visit({base_->FileId(I), I})) return false;
            }
        }
        const auto Children = children_.constFind(Parent);
        if (Children != children_.cend())
            for (const auto Key : *Children)
                if ((IncludeHidden || !unreachable_.contains(Key)) && !Visit({Key})) return false;
        return true;
    }

    bool VolumeView::VisitTree(FileKey Root, const std::function<bool(Node)>& Visit, const std::atomic_bool& Stop, bool IncludeHidden) const
    {
        if (!IncludeHidden && Root != ScopeRootKey && ActualPath(Root).isEmpty()) return true;
        QSet<FileKey> Descended;
        if (IncludeHidden) Descended.insert(Root);
        std::vector<Node> Work;
        const auto Queue = [&](Node Child) { Work.push_back(Child); return !Stop; };
        if (!VisitChildren(Root, Queue, IncludeHidden)) return false;
        while (!Work.empty() && !Stop) {
            const auto Node = Work.back();
            Work.pop_back();
            if (!Visit(Node)) return false;
            const auto Attributes = Node.baseRow_ == VolumeRoot ? entries_.value(Node.key_).attributes_ : base_->Attributes(Node.baseRow_);
            if (FolderAttributes(Attributes) && (!IncludeHidden || !Descended.contains(Node.key_))) {
                if (IncludeHidden) Descended.insert(Node.key_);
                if (!VisitChildren(Node.key_, Queue, IncludeHidden)) return false;
            }
        }
        return !Stop;
    }

    std::optional<VolumeView::Node> VolumeView::Locate(QStringView Path) const
    {
        const auto Target = QDir::cleanPath(QDir::fromNativeSeparators(Path.toString()));
        const auto& Root = base_->Root();
        if (!Target.compare(Root, Qt::CaseInsensitive)) return Node{ScopeRootKey};
        const auto Prefix = Root.endsWith('/') ? Root : Root + '/';
        if (!Target.startsWith(Prefix, Qt::CaseInsensitive)) return {};
        if (const auto I = base_->Locate(Target); I && !Suppressed(*I) && !Marked(displaced_, *I))
            return Node{base_->FileId(*I), *I};

        FileKey Parent = ScopeRootKey;
        auto Remaining = QStringView(Target).sliced(Prefix.size());
        for (;;) {
            const auto Slash = Remaining.indexOf('/');
            const auto Component = Slash < 0 ? Remaining : Remaining.first(Slash);
            std::optional<Node> Match;
            VisitChildren(Parent, [&](Node Item) {
                const auto Entry = entries_.constFind(Item.key_);
                const auto Name = Item.baseRow_ == VolumeRoot ? QByteArrayView(Entry->name_) : base_->FileName(Item.baseRow_);
                if (QString::fromUtf8(Name).compare(Component, Qt::CaseInsensitive)) return true;
                const auto Attributes = Item.baseRow_ == VolumeRoot ? Entry->attributes_ : base_->Attributes(Item.baseRow_);
                if (Slash >= 0 && !FolderAttributes(Attributes)) return true;
                Match = Item;
                return false;
            });
            if (Slash < 0 || !Match) return Match;
            Parent = Match->key_;
            Remaining = Remaining.sliced(Slash + 1);
        }
    }

    bool VolumeView::childBefore(FileKey A, FileKey B) const
    {
        const auto Left = entries_.constFind(A), Right = entries_.constFind(B);
        const auto Name = order::Name(QString::fromUtf8(Left->name_), QString::fromUtf8(Right->name_));
        return Name ? Name < 0 : Left->name_ < Right->name_;
    }

    void VolumeView::applyFile(const DeltaRecord& Record, std::span<const quint32> Rows)
    {
        const auto Key = Record.id_;
        const auto& Entry = Record.entry_;
        const auto Previous = entries_.constFind(Key);
        const bool WasPresent = Previous != entries_.cend() && Previous->kind_ == EntryKind::Present;
        const bool IsPresent = Entry.kind_ == EntryKind::Present;
        const bool SameChild = WasPresent && IsPresent && SameLocation(*Previous, Entry);
        const auto Before = [&](FileKey A, FileKey B) { return childBefore(A, B); };

        if (WasPresent && !SameChild) {
            auto Children = children_.find(Previous->parent_);
            auto& Siblings = Children.value();
            const auto [First, Last] = std::equal_range(Siblings.begin(), Siblings.end(), Key, Before);
            if (const auto At = std::find(First, Last, Key); At != Last) Siblings.erase(At);
            if (Siblings.isEmpty()) children_.erase(Children);
            if (!unreachable_.remove(Key)) --visibleChanges_;
        }

        if (Previous == entries_.cend()) {
            for (const auto I : Rows) {
                overridden_.insert(I);
                if (Marked(orphaned_, I)) --orphanedCount_;
                changeFolderBytes(BaseParent(I), base_->Size(I), false);
            }
        }
        if (WasPresent && IsPresent && Previous->parent_ == Entry.parent_) {
            const auto OldSize = Previous->size_;
            if (Entry.size_ > OldSize) changeFolderBytes(Entry.parent_, Entry.size_ - OldSize, true);
            else if (Entry.size_ < OldSize) changeFolderBytes(Entry.parent_, OldSize - Entry.size_, false);
        } else {
            if (WasPresent) changeFolderBytes(Previous->parent_, Previous->size_, false);
            if (IsPresent) changeFolderBytes(Entry.parent_, Entry.size_, true);
        }

        if (Entry.kind_ == EntryKind::Deleted && Rows.empty()) entries_.remove(Key);
        else entries_.insert(Key, Entry);
        if (IsPresent && !SameChild) {
            auto& Siblings = children_[Entry.parent_];
            Siblings.insert(std::lower_bound(Siblings.begin(), Siblings.end(), Key, Before), Key);
            if (resolvePath(Key).isEmpty()) unreachable_.insert(Key);
            else ++visibleChanges_;
        }
    }

    void VolumeView::ApplyTree(const QList<DeltaRecord>& Records)
    {
        // File changes cannot affect the reachability or ordering of another
        // key. Leave the directory topology and completeness intact.
        const auto HasDirectoryChange = [&](const DeltaRecord& Record) {
            if (Record.id_ == ScopeRootKey) return false;
            if (FolderAttributes(Record.entry_.attributes_)) return true;
            const auto Previous = entries_.constFind(Record.id_);
            if (Previous != entries_.cend() && FolderAttributes(Previous->attributes_)) return true;
            const auto Rows = base_->Find(Record.id_);
            return !Rows.empty() && FolderAttributes(base_->Attributes(Rows.front()));
        };
        if (std::none_of(Records.cbegin(), Records.cend(), HasDirectoryChange)) {
            if (entries_.isEmpty() && !base_->IncompleteFolders().empty()) rebuildCompleteness();
            for (const auto& Record : Records)
                if (Record.id_ != ScopeRootKey) applyFile(Record, base_->Find(Record.id_));
            return;
        }

        // 단독으로 추가된 빈 폴더는 기존 행의 경로·순서·합계를 바꾸지 않는다.
        // 이전에 부모보다 먼저 도착한 자식이 있다면 도달 가능성과 합계를 모두 다시 계산한다.
        if (Records.size() == 1) {
            const auto& Record = Records.front();
            const auto& Entry = Record.entry_;
            if (Entry.kind_ == EntryKind::Present && FolderAttributes(Entry.attributes_)
                && !(Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) && !Entry.size_
                && !entries_.contains(Record.id_) && !children_.contains(Record.id_)
                && base_->Find(Record.id_).empty() && NameComponent(Entry.name_)
                && (Entry.parent_ == ScopeRootKey || !ActualPath(Entry.parent_).isEmpty())) {
                if (entries_.isEmpty() && !base_->IncompleteFolders().empty()) rebuildCompleteness();
                applyFile(Record, {});
                return;
            }
        }

        bool Topology = false;
        for (const auto& Record : Records) {
            if (Record.id_ == ScopeRootKey) continue;
            const auto Rows = base_->Find(Record.id_);
            const auto Previous = entries_.constFind(Record.id_);
            const auto& Entry = Record.entry_;
            const bool Directory = FolderAttributes(Entry.attributes_)
                || (Previous != entries_.cend() && FolderAttributes(Previous->attributes_))
                || (!Rows.empty() && FolderAttributes(base_->Attributes(Rows.front())));
            Topology |= Directory && (Previous == entries_.cend() || !SameLocation(*Previous, Entry));
            for (const auto I : Rows) overridden_.insert(I);
            if (Entry.kind_ == EntryKind::Deleted && Rows.empty()) entries_.remove(Record.id_);
            else entries_.insert(Record.id_, Entry);
        }

        if (Topology) {
            rebuildMarks();
            displacedCount_ = displaced_.count(true);
            rebuildPathOrder();
        }
        children_.clear();
        unreachable_.clear();
        visibleChanges_ = 0;
        for (auto It = entries_.cbegin(); It != entries_.cend(); ++It) {
            if (It->kind_ != EntryKind::Present) continue;
            children_[It->parent_].append(It.key());
            if (resolvePath(It.key()).isEmpty()) unreachable_.insert(It.key());
            else ++visibleChanges_;
        }
        orphanedCount_ = orphaned_.count(true);
        for (const auto I : overridden_) if (Marked(orphaned_, I)) --orphanedCount_;
        for (auto& Children : children_)
            std::sort(Children.begin(), Children.end(), [&](FileKey A, FileKey B) { return childBefore(A, B); });
        rebuildSizes();
        rebuildCompleteness();
    }

    void VolumeView::rebuildMarks()
    {
        displaced_ = {};
        orphaned_ = {};
        std::vector<quint32> Folders;
        for (const auto I : overridden_)
            if (FolderAttributes(base_->Attributes(I))) Folders.push_back(I);
        // An override nested inside a base subtree decides whether that branch is
        // still reachable, even if it now lives outside the old ancestor.
        std::sort(Folders.begin(), Folders.end());
        for (const auto I : Folders) {
            const auto Key = base_->FileId(I);
            const auto Path = resolvePath(Key);
            const bool Orphaned = Path.isEmpty();
            const bool Displaced = !Orphaned && Path != base_->PathOf(I);
            if (!Orphaned && !Displaced && displaced_.isEmpty()) continue;
            if (displaced_.isEmpty()) {
                displaced_.resize(base_->Count());
                orphaned_.resize(base_->Count());
            }
            for (const auto Row : base_->DescendantCandidates(I)) {
                if (!base_->IsDescendant(Row, I)) continue;
                displaced_.setBit(Row, Displaced);
                orphaned_.setBit(Row, Orphaned);
            }
        }
    }

    void VolumeView::rebuildSizes()
    {
        QHash<FileKey, FolderDelta> Direct;
        for (auto It = entries_.cbegin(); It != entries_.cend(); ++It) {
            const auto& Entry = It.value();
            const auto Rows = base_->Find(It.key());
            quint64 BaseTree = 0;
            for (const auto I : Rows) {
                const auto Directory = FolderAttributes(base_->Attributes(I));
                const auto Bytes = Directory ? base_->StoredTreeSize(I) : base_->Size(I);
                if (Directory) BaseTree = Bytes;
                if (Bytes) Direct[BaseParent(I)].removed_ += Bytes;
            }
            if (Entry.kind_ == EntryKind::Present) {
                const auto Bytes = FolderAttributes(Entry.attributes_) ? BaseTree : Entry.size_;
                if (Bytes) Direct[Entry.parent_].added_ += Bytes;
            }
        }

        sizeDeltas_.clear();
        for (auto It = Direct.cbegin(); It != Direct.cend(); ++It) {
            const auto& Bytes = It.value();
            if (Bytes.added_ > Bytes.removed_) changeFolderBytes(It.key(), Bytes.added_ - Bytes.removed_, true);
            else if (Bytes.added_ < Bytes.removed_) changeFolderBytes(It.key(), Bytes.removed_ - Bytes.added_, false);
        }
    }

    void VolumeView::changeFolderBytes(FileKey Parent, quint64 Bytes, bool Add)
    {
        // A suppressed branch contributes neither its base bytes nor its
        // local corrections to its former ancestors.
        if (!Bytes || (Parent != ScopeRootKey && ActualPath(Parent).isEmpty())) return;
        for (unsigned Depth = 0; Depth <= MaxDepth; ++Depth) {
            auto& Total = sizeDeltas_[Parent];
            auto& Same = Add ? Total.added_ : Total.removed_;
            auto& Opposite = Add ? Total.removed_ : Total.added_;
            const auto Cancel = std::min(Bytes, Opposite);
            Opposite -= Cancel;
            Same += Bytes - Cancel;
            if (!Total.added_ && !Total.removed_) sizeDeltas_.remove(Parent);
            if (Parent == ScopeRootKey) break;
            const auto Entry = entries_.constFind(Parent);
            if (Entry != entries_.cend()) Parent = Entry->parent_;
            else {
                const auto Rows = base_->Find(Parent);
                if (Rows.empty()) break;
                Parent = BaseParent(Rows.front());
            }
        }
    }

    void VolumeView::rebuildCompleteness()
    {
        incompleteTrees_.clear();
        const auto Mark = [&](FileKey Key) {
            if (ActualPath(Key).isEmpty()) return;
            while (!incompleteTrees_.contains(Key)) {
                incompleteTrees_.insert(Key);
                if (Key == ScopeRootKey) break;
                const auto Entry = entries_.constFind(Key);
                if (Entry != entries_.cend()) Key = Entry->parent_;
                else {
                    const auto Rows = base_->Find(Key);
                    if (Rows.empty()) break;
                    Key = BaseParent(Rows.front());
                }
            }
        };
        for (const auto I : base_->IncompleteFolders())
            if (!Suppressed(I)) Mark(base_->FileId(I));
        for (auto It = entries_.cbegin(); It != entries_.cend(); ++It)
            if (It->kind_ == EntryKind::Present && It->Incomplete()) Mark(It.key());
    }

    const VolumeView::PathPart& VolumeView::pathPartAt(size_t Rank) const
    {
        return *std::prev(std::upper_bound(pathParts_.begin(), pathParts_.end(), Rank,
            [](size_t Position, const PathPart& Part) { return Position < Part.rank_; }));
    }

    quint32 VolumeView::PathRowAt(size_t Rank) const
    {
        const auto Order = base_->Sorted(SortColumn::Path);
        if (pathParts_.empty()) return Order[Rank];
        const auto& Part = pathPartAt(Rank);
        return Order[Part.first_ + Rank - Part.rank_];
    }

    SearchRow VolumeView::OrderedPathRowAt(size_t Rank) const
    {
        // Binary searches need the comparison path even for a suppressed row.
        // Its original leaf remains the comparison key of this base position.
        auto Row = base_->Row(PathRowAt(Rank));
        if (!pathParts_.empty()) {
            const auto& Part = pathPartAt(Rank);
            if (!Part.oldPrefix_.isEmpty()) Row.path_.replace(0, Part.oldPrefix_.size(), Part.newPrefix_);
        }
        return Row;
    }

    qsizetype VolumeView::MarkBaseScope(QStringView Scope, QBitArray& Visible, const std::atomic_bool& Stop) const
    {
        const auto ParentPathAt = [&](size_t Rank) {
            // All rows grouped under one parent have the same projected path.
            // Use the ordering path while finding the interval, including gaps
            // left by suppressed base rows.
            auto Row = OrderedPathRowAt(Rank);
            Row.path_.truncate(Row.path_.lastIndexOf('/'));
            return Row.path_;
        };
        const auto Compare = [&](size_t Rank) {
            const auto Path = ParentPathAt(Rank);
            QStringView A(Path), B(Scope);
            for (;;) {
                const auto X = A.indexOf('/'), Y = B.indexOf('/');
                if (const auto C = order::Name(X < 0 ? A : A.first(X), Y < 0 ? B : B.first(Y))) return C;
                if (Y < 0) return 0;
                if (X < 0) return -1;
                A = A.sliced(X + 1);
                B = B.sliced(Y + 1);
            }
        };
        const auto Boundary = [&](size_t First, int CompareAt) {
            auto Last = size_t(base_->Count());
            while (First < Last) {
                const auto Middle = First + (Last - First) / 2;
                if (Compare(Middle) < CompareAt) First = Middle + 1;
                else Last = Middle;
            }
            return First;
        };
        const auto First = Boundary(0, 0), Last = Boundary(First, 1);
        const auto Order = base_->Sorted(SortColumn::Path);
        const auto Prefix = Scope.endsWith('/') ? Scope.toString() : Scope.toString() + '/';
        qsizetype Count = 0;
        const auto MarkPart = [&](const PathPart& Part) {
            const auto Begin = std::max(First, Part.rank_), End = std::min(Last, Part.rank_ + Part.end_ - Part.first_);
            quint32 Previous = VolumeRoot;
            bool Match = false;
            for (auto Rank = Begin; Rank < End && !Stop; ++Rank) {
                const auto Row = Order[Part.first_ + Rank - Part.rank_];
                const auto Parent = base_->Parent(Row);
                if (Parent != Previous) {
                    const auto Path = ParentPathAt(Rank);
                    Match = !Path.compare(Scope, Qt::CaseInsensitive) || Path.startsWith(Prefix, Qt::CaseInsensitive);
                    Previous = Parent;
                }
                if (Match && !Suppressed(Row)) {
                    Visible.setBit(Row);
                    ++Count;
                }
            }
        };
        if (pathParts_.empty()) MarkPart({0, Order.size(), 0, {}, {}});
        else for (const auto& Part : pathParts_) MarkPart(Part);
        return Count;
    }

    void VolumeView::rebuildPathOrder()
    {
        pathParts_.clear();
        if (!displacedCount_) return;
        const auto Order = base_->Sorted(SortColumn::Path);
        struct Move { quint32 row_; QString from_, to_; };
        struct Edge { size_t at_, move_; bool begin_; };
        std::vector<Move> Moves;
        std::vector<Edge> Edges;
        for (const auto I : overridden_) {
            if (!FolderAttributes(base_->Attributes(I))) continue;
            auto Path = resolvePath(base_->FileId(I));
            if (Path.isEmpty()) continue;
            const auto Candidates = base_->DescendantCandidates(I);
            if (Candidates.empty()) continue;
            const auto MoveId = Moves.size();
            Moves.push_back({I, base_->PathOf(I), std::move(Path)});
            const auto Origin = size_t(Candidates.data() - Order.data());
            for (auto At = Candidates.begin(); At != Candidates.end();) {
                while (At != Candidates.end() && !base_->IsDescendant(*At, I)) ++At;
                const auto First = At;
                while (At != Candidates.end() && base_->IsDescendant(*At, I)) ++At;
                if (At == First) break;
                Edges.push_back({Origin + size_t(First - Candidates.begin()), MoveId, true});
                Edges.push_back({Origin + size_t(At - Candidates.begin()), MoveId, false});
            }
        }
        std::sort(Edges.begin(), Edges.end(), [](const Edge& A, const Edge& B) { return A.at_ < B.at_; });

        struct Run { size_t first_, end_, move_; };
        constexpr auto Unchanged = std::numeric_limits<size_t>::max();
        std::vector<Run> Runs;
        std::set<std::pair<quint32, size_t>> Active;
        size_t Begin = 0;
        // Split nested moves at their original boundaries. Each piece retains
        // the segment's order because every parent in it shares one prefix.
        for (const auto& Edge : Edges) {
            if (Begin < Edge.at_) Runs.push_back({Begin, Edge.at_, Active.empty() ? Unchanged : Active.rbegin()->second});
            Begin = Edge.at_;
            const auto Key = std::pair{Moves[Edge.move_].row_, Edge.move_};
            if (Edge.begin_) Active.insert(Key);
            else Active.erase(Key);
        }
        if (Begin < Order.size()) Runs.push_back({Begin, Order.size(), Unchanged});
        if (Runs.size() <= 1) return;

        const auto ParentAt = [&](size_t Rank, size_t MoveId) {
            auto Path = base_->PathOf(base_->Parent(Order[Rank]));
            if (MoveId != Unchanged) {
                const auto& Move = Moves[MoveId];
                Path.replace(0, Move.from_.size(), Move.to_);
            }
            return Path;
        };
        struct Head { Run run_; QString parent_; };
        const auto Later = [](const Head& A, const Head& B) { return order::Parent(A.parent_, B.parent_) > 0; };
        std::priority_queue<Head, std::vector<Head>, decltype(Later)> Pending(Later);
        for (const auto& Run : Runs) Pending.push({Run, ParentAt(Run.first_, Run.move_)});
        size_t Rank = 0;
        while (!Pending.empty()) {
            auto Current = Pending.top().run_;
            Pending.pop();
            auto End = Current.end_;
            if (!Pending.empty()) {
                const auto& Key = Pending.top().parent_;
                const auto Rest = Order.subspan(Current.first_ + 1, End - Current.first_ - 1);
                End = Current.first_ + 1 + size_t(std::partition_point(Rest.begin(), Rest.end(), [&](const quint32& I) {
                    const auto At = size_t(&I - Order.data());
                    return order::Parent(ParentAt(At, Current.move_), Key) <= 0;
                }) - Rest.begin());
            }
            const auto Old = Current.move_ == Unchanged ? QString{} : Moves[Current.move_].from_;
            const auto New = Current.move_ == Unchanged ? QString{} : Moves[Current.move_].to_;
            if (!pathParts_.empty() && pathParts_.back().end_ == Current.first_
                && pathParts_.back().oldPrefix_ == Old && pathParts_.back().newPrefix_ == New) pathParts_.back().end_ = End;
            else pathParts_.push_back({Current.first_, End, Rank, Old, New});
            Rank += End - Current.first_;
            if (End != Current.end_) {
                Current.first_ = End;
                Pending.push({Current, ParentAt(End, Current.move_)});
            }
        }
    }

    NameIndex::Selection VolumeView::Select(const SearchRequest& Request, const std::atomic_bool& Stop,
        const std::function<bool(const SearchRow&)>& Visible) const
    {
        return base_->Select(Request, Stop, *this, Visible);
    }

    bool VolumeView::Compact(const QString& Destination, const std::atomic_bool& Stop) const
    {
        CollectedTree Tree;
        Tree.Reserve(EntryCount());
        const auto& Incomplete = base_->IncompleteFolders();
        struct Child { Node item_; quint32 parent_; };
        std::vector<Child> Work;
        const auto Push = [&](FileKey Key, quint32 Parent) {
            return VisitChildren(Key, [&](Node Item) {
                Work.push_back({Item, Parent});
                return !Stop;
            });
        };
        if (!Push(ScopeRootKey, VolumeRoot)) return false;
        while (!Work.empty() && !Stop) {
            const auto [Node, Parent] = Work.back();
            Work.pop_back();
            const auto I = Node.baseRow_;
            const auto Row = quint32(Tree.Count());
            quint32 Attributes;
            if (I != VolumeRoot) {
                Attributes = base_->Attributes(I);
                if (std::binary_search(Incomplete.begin(), Incomplete.end(), I)) Tree.incomplete_.push_back(Row);
                if (!Tree.Append(base_->FileName(I), Parent, Attributes, base_->Size(I), base_->Modified(I), Node.key_)) return false;
            } else {
                const auto Entry = entries_.constFind(Node.key_);
                Attributes = Entry->attributes_;
                if (Entry->Incomplete()) Tree.incomplete_.push_back(Row);
                if (!Tree.Append(Entry->name_, Parent, Attributes, Entry->Size(), Entry->modified_, Node.key_)) return false;
            }
            if (FolderAttributes(Attributes) && !Push(Node.key_, Row)) return false;
        }
        Tree.skippedDirectories_ = Tree.incomplete_.size();
        return !Stop && Tree.Count() == size_t(EntryCount())
            && NameIndex::Pack(base_->Root(), Destination, Tree, Stop, base_->Collector());
    }

    qsizetype VolumeView::EntryCount() const
    {
        return base_->Count() - overridden_.size() - orphanedCount_ + visibleChanges_;
    }

    std::optional<quint64> VolumeView::Folder(const QString& Path) const
    {
        const auto Folder = Locate(Path);
        if (!Folder) return {};
        auto BaseRow = Folder->baseRow_;
        if (Folder->key_ != ScopeRootKey) {
            const auto Entry = entries_.constFind(Folder->key_);
            const auto Attributes = BaseRow == VolumeRoot ? Entry->attributes_ : base_->Attributes(BaseRow);
            if (!FolderAttributes(Attributes) || (Attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
            if (BaseRow == VolumeRoot) {
                const auto Rows = base_->Find(Folder->key_);
                if (!Rows.empty()) BaseRow = Rows.front();
            }
        }
        const bool HasBase = BaseRow != VolumeRoot || Folder->key_ == ScopeRootKey;
        if (entries_.isEmpty() ? (HasBase && !base_->CompleteTree(BaseRow)) : incompleteTrees_.contains(Folder->key_)) return {};
        const auto Bytes = sizeDeltas_.value(Folder->key_);
        const auto Base = HasBase ? base_->StoredTreeSize(BaseRow) : 0;
        return Base + Bytes.added_ - std::min(Base + Bytes.added_, Bytes.removed_);
    }
}
