#include "FileBackedScrapStack.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace Scintilla::Internal {

namespace {
// A run of small deletions fills ever larger blocks, 16 MiB to 256 MiB with the default limit.
constexpr std::size_t largestBlockShift = 4;
}

ScrapStack::ScrapStack(std::size_t memoryLimit_) noexcept : memoryLimit(memoryLimit_) {
}

std::size_t ScrapStack::Length() const noexcept {
	return blocks.empty() ? memory.length() : blocks.back()->start + blocks.back()->used;
}

void ScrapStack::Truncate(std::size_t length) noexcept {
	while (!blocks.empty() && blocks.back()->start >= length)
		blocks.pop_back();
	if (!blocks.empty())
		blocks.back()->used = length - blocks.back()->start;
	else if (length < memory.length())
		memory.resize(length);
}

void ScrapStack::Clear() noexcept {
	blocks.clear();
	memory.clear();
	current = 0;
}

const char *ScrapStack::Push(const char *text, std::size_t length) {
	const std::size_t start = current;
	const auto last = std::find_if(blocks.rbegin(), blocks.rend(),
		[start](const auto &block) { return block->start < start; });
	if (last == blocks.rend() && start <= memory.length() && length <= memoryLimit && start <= memoryLimit - length) {
		Truncate(start);
		memory.append(text, length);
		current = start + length;
		return memory.data() + start;
	}
	Block *target = last == blocks.rend() ? nullptr : last->get();
	if (!target || length > target->capacity - (start - target->start)) {
		// Allocate first: when the disk is full the existing undo and redo text stays intact.
		auto block = std::make_unique<Block>();
		block->start = start;
		block->capacity = std::max(length, memoryLimit << std::min(blocks.size(), largestBlockShift));
		block->bytes.reserve(block->capacity);
		blocks.reserve(blocks.size() + 1);
		Truncate(start);
		target = block.get();
		blocks.push_back(std::move(block));
	} else {
		Truncate(start);
	}
	const std::size_t offset = start - target->start;
	target->bytes.resize(std::max(target->bytes.size(), offset + length));
	char *destination = target->bytes.data() + offset;
	std::memcpy(destination, text, length);
	target->used = offset + length;
	current = start + length;
	return destination;
}

void ScrapStack::SetCurrent(std::size_t position) noexcept {
	current = position;
}

void ScrapStack::MoveForward(std::size_t length) noexcept {
	if ((current + length) <= Length()) {
		current += length;
	}
}

void ScrapStack::MoveBack(std::size_t length) noexcept {
	if (current >= length) {
		current -= length;
	}
}

const char *ScrapStack::CurrentText() const noexcept {
	return TextAt(current);
}

const char *ScrapStack::TextBefore(std::size_t length) const noexcept {
	return TextAt(current - length);
}

const char *ScrapStack::TextAt(std::size_t position) const noexcept {
	const auto after = std::upper_bound(blocks.begin(), blocks.end(), position,
		[](std::size_t value, const auto &block) { return value < block->start; });
	if (after == blocks.begin())
		return memory.data() + position;
	const Block &block = **std::prev(after);
	return block.bytes.data() + (position - block.start);
}

}
