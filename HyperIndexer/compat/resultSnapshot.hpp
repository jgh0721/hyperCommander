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
        struct Hit { quint32 source_, index_; };
        struct Source { std::shared_ptr<const VolumeView> view_; QList<SearchRow> delta_; };
        std::vector<Source> sources_;
        std::vector<Hit> hits_;
        struct Cursor { quint32 at_, end_; SearchRow row_; };
        std::vector<Cursor> heads_;
        std::vector<quint32> merged_;
        Sort sort_;
        SortColumn column_ = SortColumn::Name;
        quint64 folders_ = 0;
        bool service_ = false;

        SearchRow row(Hit H) const
        {
            const auto& Source = sources_[H.source_ / 2];
            auto R = H.source_ % 2 ? Source.delta_[H.index_] : Source.view_->base_->Row(H.index_);
            if (R.attributes_ & FILE_ATTRIBUTE_DIRECTORY) {
                if (service_) R.size_ = 0;
                else if (!(H.source_ % 2)) {
                    R.size_ = Source.view_->changes_.empty() ? Source.view_->base_->TreeSize(H.index_) : Source.view_->Folder(R.path_).value_or(0);
                }
            }
            return R;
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
            hits_.clear(); sources_.clear(); heads_.clear(); merged_.clear(); folders_ = 0; service_ = bool(Caller);
            sort_ = S;
            if (Text.size() > 4096 || !SearchExpression(Text, true, {}, Flags).Valid()) return false;
            column_ = S.property_ == 1 ? SortColumn::Path : S.property_ == 2 ? SortColumn::Size :
                S.property_ == 5 ? SortColumn::Modified : SortColumn::Name;
            const auto Less = [&](Hit A, Hit B) { return less(row(A), row(B)); };
            std::function<bool(const SearchRow&)> Visible;
            if (Caller) Visible = [Caller](const SearchRow& Row) { return Caller->Allows(Row); };
            for (const auto& View : Catalog.snapshot()) {
                if (Stop) return false;
                if (!View || !View->base_) continue;
                SearchRequest Request{Text, "everything", {}};
                Request.sort_ = column_;
                Request.sdkFlags_ = Flags;
                auto Selected = View->base_->Select(Request, Stop, View->hidden_, View->sorted_, Visible);
                if (Stop || Selected.count_ > 8000000 - hits_.size()) return false;
                if (!Selected.count_) continue;
                const auto From = hits_.size();
                const auto Source = quint32(sources_.size() * 2);
                sources_.push_back({View, std::move(Selected.delta_)});
                qsizetype Rank = 0;
                for (const auto I : View->base_->Sorted(column_)) {
                    if (I < Selected.base_.size() && Selected.base_.testBit(Selected.nameRanks_ ? Rank : I)) hits_.push_back({Source, I});
                    ++Rank;
                }
                const auto Split = hits_.size();
                for (qsizetype I = 0; I < sources_.back().delta_.size(); ++I) hits_.push_back({Source + 1, quint32(I)});
                if (S.property_ == 2 || S.property_ == 3 || S.property_ == 8) {
                    std::stable_sort(hits_.begin() + From, hits_.end(), Less);
                } else if (Split < hits_.size()) {
                    std::inplace_merge(hits_.begin() + From, hits_.begin() + Split, hits_.end(), Less);
                }
                if (hits_.size() == From) return false;
                const auto Begin = hits_.begin() + From;
                if (S.descending_) std::reverse(Begin, hits_.end());
                const auto IsFolder = [&](Hit H) {
                    const auto& V = sources_[H.source_ / 2];
                    return bool((H.source_ % 2 ? V.delta_[H.index_].attributes_ : V.view_->base_->Attributes(H.index_)) & FILE_ATTRIBUTE_DIRECTORY);
                };
                if (S.mixed_) folders_ += std::count_if(Begin, hits_.end(), IsFolder);
                else {
                    const auto Mid = std::stable_partition(Begin, hits_.end(), [&](Hit H) { return IsFolder(H) == S.foldersFirst_; });
                    folders_ += S.foldersFirst_ ? Mid - Begin : hits_.end() - Mid;
                }
                heads_.push_back({quint32(From), quint32(hits_.size()), row(*Begin)});
            }
            std::make_heap(heads_.begin(), heads_.end(), [this](const Cursor& A, const Cursor& B) { return later(A, B); });
            return !Stop;
        }
        quint64 Total() const { return hits_.size(); }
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
                merged_.push_back(Head.at_++);
                if (Head.at_ == Head.end_) heads_.pop_back();
                else {
                    Head.row_ = row(hits_[Head.at_]);
                    std::push_heap(heads_.begin(), heads_.end(), Later);
                }
            }
            return true;
        }
        SearchRow Row(quint64 At) const { return row(hits_.at(sources_.size() <= 1 ? size_t(At) : merged_.at(size_t(At)))); }
        bool VisibleTo(const std::shared_ptr<service::QueryAccess>& Caller, const std::atomic_bool& Stop) const
        {
            if (!service_) return !Caller;
            if (!Caller) return false;
            for (const auto H : hits_) if (Stop || !Caller->Allows(row(H))) return false;
            return true;
        }
    };
}
