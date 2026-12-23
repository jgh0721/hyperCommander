#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "FileBackedByteArray.h"

namespace Scintilla::Internal {

/// Text of the undo history. Upstream keeps it in one std::string, which is reallocated and copied
/// as it grows. Here the first part stays in memory and the rest goes to file mappings that are
/// never moved, so a large deletion needs neither private memory nor a second copy while growing.
/// The text of one push is always contiguous; positions count from the start of the history.
class ScrapStack {
	struct Block {
		std::size_t start = 0;
		std::size_t used = 0;
		std::size_t capacity = 0;
		FileBackedByteArray bytes;
	};
	std::size_t memoryLimit;
	std::string memory;
	std::vector<std::unique_ptr<Block>> blocks;
	std::size_t current = 0;

	[[nodiscard]] std::size_t Length() const noexcept;
	void Truncate(std::size_t length) noexcept;
public:
	explicit ScrapStack(std::size_t memoryLimit_ = 16 * 1024 * 1024) noexcept;
	void Clear() noexcept;
	const char *Push(const char *text, std::size_t length);
	void SetCurrent(std::size_t position) noexcept;
	void MoveForward(std::size_t length) noexcept;
	void MoveBack(std::size_t length) noexcept;
	[[nodiscard]] const char *CurrentText() const noexcept;
	/// The text of the last push of this length, which ends at the current position.
	[[nodiscard]] const char *TextBefore(std::size_t length) const noexcept;
	[[nodiscard]] const char *TextAt(std::size_t position) const noexcept;
	[[nodiscard]] std::size_t Blocks() const noexcept { return blocks.size(); }
};

}
