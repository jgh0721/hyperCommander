#pragma once
#include "mediaConversion.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include <set>

namespace hc::media
{
struct Batch
{
    std::vector<Output> outputs_;
    std::set<size_t> finished_;
};
operations::PreparedJob PrepareJob(std::shared_ptr<Batch> Plan);
} // namespace hc::media
