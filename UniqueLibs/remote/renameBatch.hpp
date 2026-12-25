#pragma once
#include "panelName.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include <QUuid>
#include <map>

namespace hc::remote::panel
{
    // One server rename per scheduler step. The provider verifies identity and refuses replacement,
    // so a name still in use has to become free first: 01→02, 02→03 runs from the end, and names that
    // change places go through one temporary name.
    class RenameBatch final : public operations::IJobTask
    {
      public:
        std::shared_ptr<storage::IWritableStorage> writer_;
        std::vector<std::pair<storage::EntrySnapshot, Location>> moves_;

        operations::JobStep Advance(operations::JobStepContext Context) override
        {
            using namespace operations;
            if (steps_.empty())
                order();
            if (next_ == steps_.size())
                return JobStep{JobState::Completed};
            const auto [Index, Park] = steps_[next_];
            auto &[Entry, Target] = moves_[Index];
            JobStep Step;
            JobProgress Progress;
            Progress.phase_ = JobPhase::ApplyingNames;
            Progress.currentItem_ = Entry.name_;
            Progress.plannedItems_ = moves_.size();
            const auto Fail = [&](const storage::Error &Failure) {
                Step.next_ = JobState::Failed;
                Step.error_ = Failure;
                Step.item_ = ItemOutcome{original(Index).root_, ItemOutcome::Status::Failed, Failure, false, false, Entry};
            };
            if (Park)
            {
                auto Free = Parent(Entry.locator_);
                if (Free)
                    Free = Child(*Free, ".hc-rename-" + QUuid::createUuid().toByteArray(QUuid::Id128).left(12));
                const auto Moved = Free ? writer_->Rename(Entry, *Free, Context.operation_)
                                        : storage::Result<storage::Unit>(storage::Error{storage::ErrorCategory::InvalidRequest, "unsafe-destination-name"});
                if (Moved.HasValue())
                {
                    parked_.emplace(Index, Entry.locator_);
                    Entry.locator_ = *Free;
                    ++next_;
                    // The identity of an entry includes its path. Read it again under the temporary name.
                    if (const auto Now = writer_->Inspect(*Free, Context.operation_); Now.HasValue() && Now.Value())
                        Entry = *Now.Value();
                    else
                        Fail(Now.HasValue() ? storage::Error{storage::ErrorCategory::NotFound, "file.missing"} : Now.Failure());
                }
                else
                    Fail(Moved.Failure());
            }
            else if (const auto Outcome = writer_->Rename(Entry, Target, Context.operation_); Outcome.HasValue())
            {
                parked_.erase(Index);
                ++next_;
                ++done_;
                Step.item_ = ItemOutcome{Target.root_, ItemOutcome::Status::Completed, {}, true, true, Entry};
            }
            else
                Fail(Outcome.Failure());
            Progress.itemsDone_ = done_;
            Step.progress_ = std::move(Progress);
            return Step;
        }
        // A stopped batch must not leave a temporary name behind.
        std::vector<storage::Error> Finalize(operations::JobState) override
        {
            std::vector<storage::Error> Errors;
            storage::OperationContext Context;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            for (const auto &[Index, From] : parked_)
            {
                const auto &At = moves_[Index].first.locator_;
                const auto Now = writer_->Inspect(At, Context);
                auto Back = storage::Result<storage::Unit>(storage::Error{storage::ErrorCategory::NotFound, "file.missing"});
                if (Now.HasValue() && Now.Value())
                    Back = writer_->Rename(*Now.Value(), From, Context);
                else if (!Now.HasValue())
                    Back = Now.Failure();
                if (!Back.HasValue())
                {
                    auto Failure = Back.Failure();
                    Failure.nativePath_ = Uri(At).toStdString();
                    Errors.push_back(std::move(Failure));
                }
            }
            parked_.clear();
            return Errors;
        }

      private:
        struct Move
        {
            size_t index_;
            bool park_;
        };
        std::vector<Move> steps_;
        std::map<size_t, Location> parked_;
        size_t next_ = 0, done_ = 0;

        const Location &original(size_t Index) const
        {
            const auto At = parked_.find(Index);
            return At == parked_.end() ? moves_[Index].first.locator_ : At->second;
        }
        static QString key(const Location &At)
        {
            const auto Text = Uri(At);
            return Text.startsWith("hc://") ? Text.toCaseFolded() : Text;
        }
        void order()
        {
            std::map<QString, size_t> Owners;
            for (size_t I = 0; I < moves_.size(); ++I)
                Owners.emplace(key(moves_[I].first.locator_), I);
            std::vector<bool> Done(moves_.size());
            for (size_t First = 0; First < moves_.size(); ++First)
            {
                // Each target is in use by at most one other source, so the names form chains or rings.
                std::vector<size_t> Chain;
                for (auto I = First; !Done[I];)
                {
                    Done[I] = true;
                    Chain.push_back(I);
                    const auto Owner = Owners.find(key(moves_[I].second));
                    if (Owner == Owners.end() || Owner->second == I)
                        break;
                    I = Owner->second;
                    if (std::ranges::find(Chain, I) != Chain.end())
                        steps_.push_back({I, true});
                }
                for (auto I = Chain.rbegin(); I != Chain.rend(); ++I)
                    steps_.push_back({*I, false});
            }
        }
    };
}
