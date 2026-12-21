#pragma once
#include "indexCatalog.hpp"
#include "query/nameOrder.hpp"
#include "query/searchExpression.hpp"
#include "service/queryAccess.hpp"

namespace hc::index::compat
{
    struct Sort {
        quint32 property_ = 0;
        bool descending_ = false, mixed_ = false, foldersFirst_ = true;
    };

    class ResultSnapshot
    {
        struct Source {
            std::shared_ptr<const VolumeView> view_;
            QList<SearchRow> delta_;
            std::vector<quint32> hits_;
            quint32 first_;
        };
        std::vector<Source> sources_;
        struct Cursor { size_t source_; quint32 at_; SearchRow row_; };
        std::vector<Cursor> heads_;
        std::vector<quint32> merged_;
        Sort sort_;
        SortColumn column_ = SortColumn::Name;
        quint32 total_ = 0;
        quint64 folders_ = 0;
        bool service_ = false;

        SearchRow row(const Source& Volume, quint32 Index) const
        {
            const auto Count = quint32(Volume.view_->base_->Count());
            auto Result = Index < Count ? Volume.view_->ActualRow(Index) : Volume.delta_[Index - Count];
            if (Result.attributes_ & FILE_ATTRIBUTE_DIRECTORY) {
                if (service_) Result.size_ = 0;
                else Result.size_ = Volume.view_->entries_.empty() && Index < Count
                    ? Volume.view_->base_->TreeSize(Index) : Volume.view_->Folder(Result.path_).value_or(0);
            }
            return Result;
        }
        bool less(const SearchRow& X, const SearchRow& Y) const
        {
            if (sort_.property_ == 3) {
                if (const int C = order::Name(Extension(X), Extension(Y))) return C < 0;
            }
            if (sort_.property_ == 8 && X.attributes_ != Y.attributes_) return X.attributes_ < Y.attributes_;
            return order::Less(X, Y, column_);
        }
        bool later(const Cursor& A, const Cursor& B) const
        {
            const bool FolderA = A.row_.attributes_ & FILE_ATTRIBUTE_DIRECTORY, FolderB = B.row_.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
            if (!sort_.mixed_ && FolderA != FolderB) return FolderA != sort_.foldersFirst_;
            return sort_.descending_ ? less(A.row_, B.row_) : less(B.row_, A.row_);
        }
    public:
        static QString Extension(const SearchRow& R)
        {
            if (R.attributes_ & FILE_ATTRIBUTE_DIRECTORY) return {};
            const auto Name = order::Leaf(R.path_);
            const auto Dot = Name.lastIndexOf('.');
            return Dot < 1 ? QString{} : Name.sliced(Dot + 1).toString();
        }
        bool Build(IndexCatalog& Catalog, const QString& Text, quint32 Flags, Sort S, const std::atomic_bool& Stop,
            const std::shared_ptr<service::QueryAccess>& Caller)
        {
            sources_.clear(); heads_.clear(); merged_.clear(); total_ = 0; folders_ = 0; service_ = bool(Caller);
            sort_ = S;
            Flags &= SdkOptions; // SDK 고유 비트를 네이티브 검색 옵션으로 해석하지 않는다.
            if (Text.size() > 4096 || !SearchExpression(Text, true, {}, Flags).Valid()) return false;
            column_ = S.property_ == 1 ? SortColumn::Path : S.property_ == 2 ? SortColumn::Size :
                S.property_ == 5 ? SortColumn::Modified : SortColumn::Name;

            std::function<bool(const SearchRow&)> Visible;
            if (Caller) Visible = [Caller](const SearchRow& Row) { return Caller->Allows(Row); };
            for (const auto& View : Catalog.snapshot()) {
                if (Stop) return false;
                if (!View || !View->base_) continue;
                SearchRequest Request{Text, "everything", {}};
                Request.sort_ = column_;
                Request.sdkFlags_ = Flags;
                auto Selected = View->Select(Request, Stop, Visible);
                if (Stop || Selected.count_ > 8000000 - total_) return false;
                if (!Selected.count_) continue;
                const auto BaseCount = quint32(View->base_->Count());
                if (quint64(BaseCount) + Selected.delta_.size() > UINT32_MAX) return false;
                auto& Volume = sources_.emplace_back(Source{View, std::move(Selected.delta_), {}, total_});
                auto& Hits = Volume.hits_;
                Hits.reserve(Selected.count_);
                qsizetype Rank = 0;
                const auto Order = View->base_->Sorted(column_);
                const auto Append = [&](std::span<const quint32> Rows) {
                    for (const auto I : Rows) {
                        if (I < Selected.base_.size() && Selected.base_.testBit(Selected.nameRanks_ ? Rank : I)) Hits.push_back(I);
                        ++Rank;
                    }
                };
                if (column_ == SortColumn::Path && !View->PathParts().empty())
                    for (const auto& Part : View->PathParts()) Append(Order.subspan(Part.first_, Part.end_ - Part.first_));
                else Append(Order);
                const auto Split = Hits.size();
                for (qsizetype I = 0; I < Volume.delta_.size(); ++I) Hits.push_back(BaseCount + quint32(I));
                const auto Attributes = [&](quint32 I) {
                    return I < BaseCount ? View->base_->Attributes(I) : Volume.delta_[I - BaseCount].attributes_;
                };
                const auto IsFolder = [&](quint32 I) { return bool(Attributes(I) & FILE_ATTRIBUTE_DIRECTORY); };
                const auto SameExtension = [&] {
                    if (Split != Hits.size() || Hits.empty()) return false;
                    const auto Extension = [&](quint32 I) -> QByteArrayView {
                        if (IsFolder(I)) return {};
                        const auto Name = View->base_->FileName(I);
                        const auto Dot = Name.lastIndexOf('.');
                        return Dot < 1 ? QByteArrayView{} : Name.sliced(Dot + 1);
                    };
                    const auto First = Extension(Hits.front());
                    return std::all_of(Hits.begin() + 1, Hits.end(), [&](quint32 I) { return Extension(I) == First; });
                };
                const auto Less = [&](quint32 A, quint32 B) { return less(row(Volume, A), row(Volume, B)); };
                if (S.property_ == 8 && Split == Hits.size()) {
                    // Base rows arrive in name order, which also breaks attribute ties.
                    std::stable_sort(Hits.begin(), Hits.end(), [&](quint32 A, quint32 B) { return Attributes(A) < Attributes(B); });
                } else if ((S.property_ == 2 && std::any_of(Hits.begin(), Hits.end(), IsFolder))
                    || (S.property_ == 3 && !SameExtension()) || S.property_ == 8)
                    std::stable_sort(Hits.begin(), Hits.end(), Less);
                else if (Split < Hits.size())
                    std::inplace_merge(Hits.begin(), Hits.begin() + Split, Hits.end(), Less);
                if (Hits.empty()) return false;
                if (S.descending_) std::reverse(Hits.begin(), Hits.end());
                if (S.mixed_) folders_ += std::count_if(Hits.begin(), Hits.end(), IsFolder);
                else {
                    const auto Mid = std::stable_partition(Hits.begin(), Hits.end(), [&](quint32 I) { return IsFolder(I) == S.foldersFirst_; });
                    folders_ += S.foldersFirst_ ? Mid - Hits.begin() : Hits.end() - Mid;
                }
                total_ += quint32(Hits.size());
                heads_.push_back({sources_.size() - 1, 0, row(Volume, Hits.front())});
            }
            std::make_heap(heads_.begin(), heads_.end(), [this](const Cursor& A, const Cursor& B) { return later(A, B); });
            return !Stop;
        }
        quint64 Total() const { return total_; }
        quint64 Folders() const { return folders_; }
        // Keep the per-volume lists immutable for snapshot access checks. Merge only as far as a client reads.
        bool PreparePage(quint64 End, const std::atomic_bool& Stop)
        {
            if (sources_.size() <= 1) return !Stop;
            const auto Later = [this](const Cursor& A, const Cursor& B) { return later(A, B); };
            while (merged_.size() < End) {
                if (Stop || heads_.empty()) return false;
                std::pop_heap(heads_.begin(), heads_.end(), Later);
                auto& Head = heads_.back();
                const auto& Volume = sources_[Head.source_];
                merged_.push_back(Volume.first_ + Head.at_++);
                if (Head.at_ == Volume.hits_.size()) heads_.pop_back();
                else {
                    Head.row_ = row(Volume, Volume.hits_[Head.at_]);
                    std::push_heap(heads_.begin(), heads_.end(), Later);
                }
            }
            return true;
        }
        SearchRow Row(quint64 At) const
        {
            if (sources_.size() == 1) return row(sources_.front(), sources_.front().hits_.at(size_t(At)));
            const auto Slot = merged_.at(size_t(At));
            const auto Volume = std::prev(std::upper_bound(sources_.begin(), sources_.end(), Slot,
                [](quint32 I, const Source& Value) { return I < Value.first_; }));
            return row(*Volume, Volume->hits_.at(Slot - Volume->first_));
        }
        bool VisibleTo(const std::shared_ptr<service::QueryAccess>& Caller, const std::atomic_bool& Stop) const
        {
            if (!service_) return !Caller;
            if (!Caller) return false;
            for (const auto& Volume : sources_)
                for (const auto I : Volume.hits_) if (Stop || !Caller->Allows(row(Volume, I))) return false;
            return true;
        }
    };
}
