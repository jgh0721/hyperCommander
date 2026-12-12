#include "stdafx.h"
#include "contentCatalog.hpp"

/// 모듈
#include "contentSegmentReader.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QFile>
#include <QScopeGuard>
#include <algorithm>
#include <bit>
#include <numeric>

namespace hc::index::content
{
    namespace
    {
        static_assert(std::endian::native == std::endian::little);

        template<typename T>
        bool rows(QByteArrayView Bytes, std::span<const T>& Output)
        {
            if (Bytes.size() % sizeof(T) || reinterpret_cast<uintptr_t>(Bytes.data()) % alignof(T)) return false;
            Output = {reinterpret_cast<const T*>(Bytes.data()), size_t(Bytes.size()) / sizeof(T)};
            return true;
        }

        template<typename T>
        void append(QByteArray& Bytes, const T& Value)
        {
            Bytes.append(reinterpret_cast<const char*>(&Value), sizeof(Value));
        }

        template<typename T>
        bool write(QIODevice& Output, const T& Value)
        {
            return Output.write(reinterpret_cast<const char*>(&Value), sizeof(Value)) == sizeof(Value);
        }

        bool validStatus(DocStatus Status, bool Removed = false)
        {
            return Status.reserved_ == 0 && Status.state_ <= (Removed ? DocState::Removed : DocState::Excluded);
        }

        void track(CatalogStats& Stats, DocStatus Status, int Change)
        {
            Stats.files_ += Change;
            if (Status.Searchable()) Stats.documents_ += Change;
            if (Status.state_ == DocState::Truncated) Stats.truncated_ += Change;
            if (Status.state_ == DocState::Failed) Stats.failed_ += Change;
        }
    }

    size_t qHash(const ContentKey& Key, size_t Seed) noexcept
    {
        return qHashMulti(qHashBits(Key.sha256_.data(), Key.sha256_.size(), Seed), Key.originalBytes_, Key.extractor_, Key.version_);
    }

    bool ContentCatalog::Open(std::shared_ptr<const ContentSegmentReader> Base, bool KeepUnreferenced)
    {
        ContentCatalog Next;
        if (Base) {
            if (!rows(Base->Section("files"), Next.files_) || !rows(Base->Section("refs"), Next.refs_)
                || !rows(Base->Section("contents"), Next.contents_) || !rows(Base->Section("hashes"), Next.hashes_)
                || Next.hashes_.size() != Next.contents_.size()) return false;
            // 원본 SHA-256은 contents에 한 번만 두며 hashes는 키 순서의 행 번호만 보유한다.
            Next.stats_.contents_ = Next.contents_.size();
            if (KeepUnreferenced)
                Next.stats_.contents_ = std::ranges::count_if(Next.contents_, [](const auto& Row) { return Row.refCount_ != 0; });
            if (!Next.contents_.empty()) Next.maxId_ = Next.contents_.back().id_;
            // 병합으로 ID가 듬성해져도 ID를 바꾸지 않고 64개 단위 비트 순위로 매핑 행을 찾는다.
            // 삭제가 많은 드문 볼륨은 최대 ID에 비례해 메모리를 쓰지 않도록 이진 탐색을 유지한다.
            if (Next.maxId_ > Next.contents_.size() && Next.maxId_ <= 2 * Next.contents_.size()) {
                Next.contentBlocks_.resize((uint64_t(Next.maxId_) + 63) / 64);
                for (size_t I = 0; I < Next.contents_.size(); ++I) {
                    const auto Id = Next.contents_[I].id_;
                    if (!Id || Id > Next.maxId_ || (I && Next.contents_[I - 1].id_ >= Id)) return false;
                    auto& Block = Next.contentBlocks_[(Id - 1) / 64];
                    if (!Block.present_) Block.first_ = uint32_t(I);
                    Block.present_ |= uint64_t(1) << ((Id - 1) % 64);
                }
            }
            for (const auto& Row : Next.files_) {
                if (!validStatus(Row.status_)) return false;
                track(Next.stats_, Row.status_, 1);
            }
            Next.base_ = std::move(Base);
        }
        *this = std::move(Next);
        return true;
    }

    bool ContentCatalog::Replay(QByteArrayView Files, QByteArrayView Contents)
    {
        std::span<const CatalogContent> Added;
        std::span<const CatalogFile> Changed;
        if (!rows(Contents, Added) || !rows(Files, Changed)) return false;
        for (const auto& Row : Added)
            if (!validStatus(Row.status_) || Row.status_.state_ == DocState::Excluded || !Add(Row)) return false;
        for (const auto& Row : Changed) {
            if (!validStatus(Row.status_, true)
                || (Row.content_ && !Content(Row.content_))
                || (Row.status_.Searchable() && !Row.content_)) return false;
            Apply(Row);
        }
        return true;
    }

    std::span<const CatalogFile>::iterator ContentCatalog::baseFile(FileKey Key) const
    {
        return std::lower_bound(files_.begin(), files_.end(), Key, [](const CatalogFile& Row, FileKey Want) { return Row.key_ < Want; });
    }

    std::optional<CatalogFile> ContentCatalog::File(FileKey Key) const
    {
        const auto Changed = changes_.constFind(Key);
        if (Changed != changes_.cend())
            return Changed->status_.state_ == DocState::Removed ? std::nullopt : std::optional(*Changed);
        const auto Base = baseFile(Key);
        return Base != files_.end() && Base->key_ == Key ? std::optional(*Base) : std::nullopt;
    }

    std::span<const CatalogContent>::iterator ContentCatalog::baseContent(ContentId Id) const
    {
        if (contents_.empty() || !Id || Id > contents_.back().id_) return contents_.end();
        if (!contentBlocks_.isEmpty()) {
            const auto& Block = contentBlocks_[(Id - 1) / 64];
            const auto Bit = uint64_t(1) << ((Id - 1) % 64);
            if (!(Block.present_ & Bit)) return contents_.end();
            return contents_.begin() + Block.first_ + std::popcount(Block.present_ & (Bit - 1));
        }
        if (contents_.size() >= Id && contents_[Id - 1].id_ == Id) return contents_.begin() + (Id - 1);
        const auto It = std::lower_bound(contents_.begin(), contents_.end(), Id,
            [](const CatalogContent& Row, ContentId Want) { return Row.id_ < Want; });
        return It != contents_.end() && It->id_ == Id ? It : contents_.end();
    }

    std::optional<CatalogContent> ContentCatalog::Content(ContentId Id) const
    {
        const auto Base = baseContent(Id);
        if (Base != contents_.end()) return *Base;
        const auto Added = added_.constFind(Id);
        return Added != added_.cend() ? std::optional(*Added) : std::nullopt;
    }

    std::optional<CatalogContent> ContentCatalog::Find(const ContentKey& Key) const
    {
        const auto Added = addedKeys_.constFind(Key);
        if (Added != addedKeys_.cend()) return Content(*Added);
        size_t First = 0, Last = hashes_.size();
        while (First < Last) {
            const auto I = First + (Last - First) / 2;
            if (hashes_[I] >= contents_.size()) return std::nullopt;
            if (contents_[hashes_[I]].key_ < Key) First = I + 1;
            else Last = I;
        }
        if (First == hashes_.size() || hashes_[First] >= contents_.size()) return std::nullopt;
        const auto& Row = contents_[hashes_[First]];
        return Row.key_ == Key ? std::optional(Row) : std::nullopt;
    }

    ContentId ContentCatalog::NextId() const { return maxId_ == UINT32_MAX ? NoContent : maxId_ + 1; }

    bool ContentCatalog::Add(const CatalogContent& Content)
    {
        if (!Content.id_ || this->Content(Content.id_) || Find(Content.key_) || Content.refOffset_ || Content.refCount_) return false;
        maxId_ = std::max(maxId_, Content.id_);
        added_.insert(Content.id_, Content);
        addedKeys_.insert(Content.key_, Content.id_);
        return true;
    }

    uint64_t ContentCatalog::RefCount(ContentId Id) const
    {
        const auto Row = Content(Id);
        return Row ? uint64_t(int64_t(Row->refCount_) + refDeltas_.value(Id)) : 0;
    }

    void ContentCatalog::changeRef(ContentId Id, int Change)
    {
        if (!Id) return;
        const auto Previous = RefCount(Id);
        const auto Next = refDeltas_.value(Id) + Change;
        if (Next) refDeltas_.insert(Id, Next);
        else refDeltas_.remove(Id);
        if (!Previous && Change > 0) ++stats_.contents_;
        if (Previous == 1 && Change < 0) --stats_.contents_;
    }

    void ContentCatalog::Apply(const CatalogFile& Row)
    {
        const auto Previous = File(Row.key_);
        const auto OldId = Previous ? Previous->content_ : NoContent;
        const auto NewId = Row.status_.state_ != DocState::Removed ? Row.content_ : NoContent;
        if (Previous) track(stats_, Previous->status_, -1);
        if (Row.status_.state_ != DocState::Removed) track(stats_, Row.status_, 1);
        if (OldId != NewId) {
            changeRef(OldId, -1);
            changeRef(NewId, 1);
        }
        markBaseEdit(OldId);
        if (NewId != OldId) markBaseEdit(NewId);
        if (OldId) overlayRefs_.remove(OldId, Row.key_);
        if (NewId) overlayRefs_.insert(NewId, Row.key_);
        changes_.insert(Row.key_, Row);
    }

    void ContentCatalog::markBaseEdit(ContentId Id)
    {
        const auto It = baseContent(Id);
        if (It == contents_.end()) return;
        if (baseEdits_.isEmpty()) {
            baseEdits_.resize(contents_.size());
            baseUnreferenced_.resize(contents_.size());
        }
        const auto Ordinal = It - contents_.begin();
        baseEdits_.setBit(Ordinal);
        baseUnreferenced_.setBit(Ordinal, int64_t(It->refCount_) + refDeltas_.value(Id) == 0);
    }

    std::optional<ContentCatalog::References> ContentCatalog::RefKeys(ContentId Id) const
    {
        References Result;
        const auto Base = baseContent(Id);
        if (Base != contents_.end()) {
            if (Base->refOffset_ > refs_.size() || Base->refCount_ > refs_.size() - Base->refOffset_) return std::nullopt;
            const auto Ordinal = Base - contents_.begin();
            Result.edited_ = !baseEdits_.isEmpty() && baseEdits_.testBit(Ordinal);
            if (Result.edited_ && baseUnreferenced_.testBit(Ordinal)) return References{};
            Result.base_ = refs_.subspan(size_t(Base->refOffset_), Base->refCount_);
            // 편집되지 않은 기본 참조는 델타 해시 표를 찾지 않고 그대로 펼친다.
            if (!Result.edited_) return Result;
        }
        const auto [First, End] = overlayRefs_.equal_range(Id);
        if (First != End) {
            Result.overlayFirst_ = First;
            Result.overlayEnd_ = End;
        } else if (Base == contents_.end() && !added_.contains(Id)) {
            return std::nullopt;
        }
        return Result;
    }

    bool ContentCatalog::visitRefKeys(ContentId Id, const std::function<bool(FileKey, bool)>& Visit) const
    {
        const auto Keys = RefKeys(Id);
        if (!Keys) return false;
        for (auto Key : Keys->base_)
            if ((!Keys->edited_ || !RefChanged(Key)) && !Visit(Key, false)) return false;
        return std::all_of(Keys->overlayFirst_, Keys->overlayEnd_,
            [&](FileKey Key) { return Visit(Key, true); });
    }

    bool ContentCatalog::VisitRefs(ContentId Id, const std::function<bool(const CatalogFile&)>& Visit) const
    {
        return visitRefKeys(Id, [&](FileKey Key, bool Changed) {
            if (Changed) {
                const auto File = changes_.constFind(Key);
                return File != changes_.cend() && File->content_ == Id && Visit(*File);
            }
            const auto File = baseFile(Key);
            return File != files_.end() && File->key_ == Key && File->content_ == Id && Visit(*File);
        });
    }

    bool ContentCatalog::VisitRefKeys(ContentId Id, const std::function<bool(FileKey)>& Visit) const
    {
        return visitRefKeys(Id, [&](FileKey Key, bool) { return Visit(Key); });
    }

    bool ContentCatalog::VisitFiles(const std::function<bool(const CatalogFile&)>& Visit) const
    {
        auto Edits = changes_.values();
        std::sort(Edits.begin(), Edits.end(), [](const CatalogFile& A, const CatalogFile& B) { return A.key_ < B.key_; });
        auto Base = files_.begin();
        for (const auto& Edit : Edits) {
            for (; Base != files_.end() && Base->key_ < Edit.key_; ++Base)
                if (!Visit(*Base)) return false;
            if (Base != files_.end() && Base->key_ == Edit.key_) ++Base;
            if (Edit.status_.state_ != DocState::Removed && !Visit(Edit)) return false;
        }
        return std::all_of(Base, files_.end(), Visit);
    }

    bool ContentCatalog::VisitContents(const std::function<bool(const CatalogContent&)>& Visit) const
    {
        return visitContents(Visit, false);
    }

    bool ContentCatalog::visitContents(const std::function<bool(const CatalogContent&)>& Visit, bool KeepUnreferenced) const
    {
        for (const auto& Row : contents_)
            if ((KeepUnreferenced || int64_t(Row.refCount_) + refDeltas_.value(Row.id_) > 0) && !Visit(Row)) return false;
        auto Added = added_.values();
        std::sort(Added.begin(), Added.end(), [](const auto& A, const auto& B) { return A.id_ < B.id_; });
        for (const auto& Row : Added)
            if ((KeepUnreferenced || RefCount(Row.id_)) && !Visit(Row)) return false;
        return true;
    }

    std::optional<std::vector<ReconcileChange>> ContentCatalog::Reconcile(const NameSnapshot& Snapshot) const
    {
        if (!Snapshot) return std::nullopt;
        std::vector<bool> SeenBase(files_.size());
        QSet<FileKey> SeenOverlay, Changed;
        const bool Ok = Snapshot([&](FileKey Key, const FileMeta& Meta) {
            const auto Base = baseFile(Key);
            const CatalogFile* Existing = nullptr;
            if (Base != files_.end() && Base->key_ == Key) {
                SeenBase[size_t(Base - files_.begin())] = true;
                Existing = &*Base;
            }
            if (const auto Edit = changes_.constFind(Key); Edit != changes_.cend()) {
                SeenOverlay.insert(Key);
                Existing = Edit->status_.state_ == DocState::Removed ? nullptr : &*Edit;
            }
            if (!Existing || Existing->meta_.size_ != Meta.size_ || Existing->meta_.modified_ != Meta.modified_
                || Existing->meta_.format_ != Meta.format_)
                Changed.insert(Key);
            return true;
        });
        if (!Ok) return std::nullopt;
        std::vector<ReconcileChange> Result;
        for (auto Key : Changed) Result.push_back({Key, false});
        for (size_t I = 0; I < files_.size(); ++I)
            if (!SeenBase[I] && !changes_.contains(files_[I].key_)) Result.push_back({files_[I].key_, true});
        for (auto It = changes_.cbegin(); It != changes_.cend(); ++It)
            if (It->status_.state_ != DocState::Removed && !SeenOverlay.contains(It.key())) Result.push_back({It.key(), true});
        std::sort(Result.begin(), Result.end(), [](const auto& A, const auto& B) { return A.key_ < B.key_; });
        return Result;
    }

    CatalogSections ContentCatalog::BuildBase(DocumentId SegmentDocuments) const
    {
        CatalogSections Output;
        VisitFiles([&](const CatalogFile& Row) { append(Output.files_, Row); return true; });
        if (!VisitContents([&](CatalogContent Row) {
            const auto RefOffset = Output.refs_.size() / sizeof(FileKey);
            std::vector<FileKey> Keys;
            if (!VisitRefKeys(Row.id_, [&](FileKey Key) { Keys.push_back(Key); return true; })) return false;
            std::sort(Keys.begin(), Keys.end());
            for (auto Key : Keys) append(Output.refs_, Key);
            Row.refOffset_ = RefOffset;
            Row.refCount_ = uint32_t(Keys.size());
            append(Output.contents_, Row);
            return true;
        })) return {};
        std::span<const CatalogContent> Contents;
        if (!rows(Output.contents_, Contents)) return {};
        std::vector<uint32_t> Hashes(Contents.size());
        std::iota(Hashes.begin(), Hashes.end(), uint32_t{});
        std::sort(Hashes.begin(), Hashes.end(), [&](uint32_t A, uint32_t B) { return Contents[A].key_ < Contents[B].key_; });
        Output.hashes_ = QByteArray(reinterpret_cast<const char*>(Hashes.data()), qsizetype(Hashes.size() * sizeof(uint32_t)));
        Output.tomb_ = QByteArray((uint64_t(SegmentDocuments) + 7) / 8, char(0));
        return Output;
    }

    uint64_t ContentCatalog::OverlayBytes() const
    {
        // 값, 해시 슬롯 여유분, 참조 노드와 갱신 오버레이의 정렬 사본까지 행마다 여유를 둔다.
        return uint64_t(changes_.size()) * 128 + uint64_t(added_.size()) * 320
            + uint64_t(overlayRefs_.size()) * 48 + uint64_t(refDeltas_.size()) * 32;
    }

    bool ContentCatalog::visitSortedRefKeys(ContentId Id, std::vector<FileKey>& AddedRefs,
        const std::function<bool(FileKey)>& Visit) const
    {
        const auto Keys = RefKeys(Id);
        if (!Keys) return false;
        AddedRefs.clear();
        for (auto It = Keys->overlayFirst_; It != Keys->overlayEnd_; ++It) AddedRefs.push_back(*It);
        std::sort(AddedRefs.begin(), AddedRefs.end());
        auto Added = AddedRefs.begin();
        for (const auto Key : Keys->base_) {
            if (Keys->edited_ && RefChanged(Key)) continue;
            for (; Added != AddedRefs.end() && *Added < Key; ++Added)
                if (!Visit(*Added)) return false;
            if (!Visit(Key)) return false;
        }
        return std::all_of(Added, AddedRefs.end(), Visit);
    }

    std::array<SegmentStreamSection, format::CatalogSections.size()> ContentCatalog::CheckpointSections(
        const std::atomic_bool* Cancel) const
    {
        const auto Stopped = [Cancel] { return Cancel && Cancel->load(std::memory_order_relaxed); };
        return {{
            {"files", nullptr, [this, Stopped](QIODevice& Output) {
                return VisitFiles([&](const CatalogFile& Row) { return !Stopped() && write(Output, Row); });
            }},
            {"refs", nullptr, [this, Stopped](QIODevice& Output) {
                std::vector<FileKey> Added;
                return visitContents([&](const CatalogContent& Row) {
                    return !Stopped() && visitSortedRefKeys(Row.id_, Added, [&](FileKey Key) { return write(Output, Key); });
                }, true);
            }},
            {"contents", nullptr, [this, Stopped](QIODevice& Output) {
                uint64_t Offset = 0;
                return visitContents([&](CatalogContent Row) {
                    const auto Count = RefCount(Row.id_);
                    if (Stopped() || Count > UINT32_MAX) return false;
                    Row.refOffset_ = Offset;
                    Row.refCount_ = uint32_t(Count);
                    Offset += Count;
                    return write(Output, Row);
                }, true);
            }},
            {"hashes", nullptr, [this, Stopped](QIODevice& Output) {
                auto Added = added_.values();
                std::sort(Added.begin(), Added.end(), [](const auto& A, const auto& B) { return A.id_ < B.id_; });
                std::vector<uint32_t> Hashes(Added.size());
                std::iota(Hashes.begin(), Hashes.end(), uint32_t(0));
                std::sort(Hashes.begin(), Hashes.end(), [&](uint32_t A, uint32_t B) { return Added[A].key_ < Added[B].key_; });
                auto Next = Hashes.begin();
                const auto WriteAdded = [&](uint32_t Ordinal) { return write(Output, uint32_t(contents_.size() + Ordinal)); };
                // 구축 중에는 참조가 사라진 ID도 보존하므로 이전 행 번호를 그대로 쓸 수 있다.
                for (const auto Old : hashes_) {
                    if (Stopped() || Old >= contents_.size()) return false;
                    for (; Next != Hashes.end() && Added[*Next].key_ < contents_[Old].key_; ++Next)
                        if (!WriteAdded(*Next)) return false;
                    if (!write(Output, Old)) return false;
                }
                return std::all_of(Next, Hashes.end(), [&](uint32_t Ordinal) { return !Stopped() && WriteAdded(Ordinal); });
            }},
            {"tomb", nullptr, [](QIODevice&) { return true; }}
        }};
    }

    bool ContentCatalog::WriteBase(const std::array<QFile*, format::CatalogSections.size()>& Files,
        DocumentId SegmentDocuments, const std::atomic_bool* Cancel) const
    {
        const auto [FileRows, Refs, Contents, Hashes, Tomb] = Files;
        const auto Stopped = [&] { return Cancel && Cancel->load(std::memory_order_relaxed); };
        if (!VisitFiles([&](const CatalogFile& Row) { return !Stopped() && write(*FileRows, Row); })) return false;

        std::vector<FileKey> AddedRefs;
        if (!VisitContents([&](CatalogContent Row) {
            if (Stopped()) return false;
            Row.refOffset_ = Refs->pos() / sizeof(FileKey);
            if (!visitSortedRefKeys(Row.id_, AddedRefs, [&](FileKey Key) { return write(*Refs, Key); })) return false;
            const auto Count = uint64_t(Refs->pos() / sizeof(FileKey)) - Row.refOffset_;
            if (!Count || Count > UINT32_MAX) return false;
            Row.refCount_ = uint32_t(Count);
            return write(*Contents, Row);
        }) || !Contents->flush()) return false;

        if (const auto Bytes = Contents->size()) {
            auto* Mapped = Contents->map(0, Bytes);
            if (!Mapped) return false;
            const auto Unmap = qScopeGuard([&] { Contents->unmap(Mapped); });
            const std::span Image(reinterpret_cast<const CatalogContent*>(Mapped), size_t(Bytes) / sizeof(CatalogContent));
            const auto BaseMax = contents_.empty() ? NoContent : contents_.back().id_;
            const auto FirstAdded = std::upper_bound(Image.begin(), Image.end(), BaseMax,
                [](ContentId Value, const CatalogContent& Row) { return Value < Row.id_; }) - Image.begin();
            std::vector<uint32_t> AddedHashes(Image.size() - FirstAdded);
            std::iota(AddedHashes.begin(), AddedHashes.end(), uint32_t(FirstAdded));
            std::sort(AddedHashes.begin(), AddedHashes.end(), [&](uint32_t A, uint32_t B) { return Image[A].key_ < Image[B].key_; });
            auto Added = AddedHashes.begin();
            const auto NewOrdinal = [&](ContentId Id) -> std::optional<uint32_t> {
                if (Id && Id <= Image.size() && Image[Id - 1].id_ == Id) return Id - 1;
                const auto It = std::lower_bound(Image.begin(), Image.end(), Id,
                    [](const CatalogContent& Row, ContentId Want) { return Row.id_ < Want; });
                if (It == Image.end() || It->id_ != Id) return std::nullopt;
                return uint32_t(It - Image.begin());
            };
            // 기본 해시 순서를 재사용하고, 메모리에서 정렬한 추가 항목만 끼워 넣는다.
            for (const auto Old : hashes_) {
                if (Stopped() || Old >= contents_.size()) return false;
                const auto Ordinal = NewOrdinal(contents_[Old].id_);
                if (!Ordinal) continue;
                for (; Added != AddedHashes.end() && Image[*Added].key_ < Image[*Ordinal].key_; ++Added)
                    if (!write(*Hashes, *Added)) return false;
                if (!write(*Hashes, *Ordinal)) return false;
            }
            for (; Added != AddedHashes.end(); ++Added)
                if (Stopped() || !write(*Hashes, *Added)) return false;
            if (uint64_t(Hashes->pos()) != Image.size() * sizeof(uint32_t)) return false;
        }
        constexpr std::array<char, 4096> Zero{};
        for (auto Left = (uint64_t(SegmentDocuments) + 7) / 8; Left;) {
            const auto Bytes = std::min<uint64_t>(Left, Zero.size());
            if (Tomb->write(Zero.data(), Bytes) != Bytes) return false;
            Left -= Bytes;
        }
        return std::all_of(Files.begin(), Files.end(), [](QFile* File) { return File->flush(); });
    }

}
