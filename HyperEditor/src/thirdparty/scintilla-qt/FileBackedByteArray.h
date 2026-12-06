#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace Scintilla::Internal {

/// Byte storage for the Scintilla gap buffer. Small buffers use the heap;
/// large allocations use a file mapping so Windows can reclaim cold pages.
class FileBackedByteArray {
	struct Mapping;
	std::vector<char> local;
	std::unique_ptr<Mapping> mapping;
	std::size_t length = 0;
public:
	FileBackedByteArray() noexcept;
	~FileBackedByteArray();
	FileBackedByteArray(const FileBackedByteArray &) = delete;
	FileBackedByteArray &operator=(const FileBackedByteArray &) = delete;

	[[nodiscard]] std::size_t size() const noexcept { return length; }
	[[nodiscard]] char *data() noexcept;
	[[nodiscard]] const char *data() const noexcept;
	[[nodiscard]] char &operator[](std::size_t index) noexcept { return data()[index]; }
	[[nodiscard]] const char &operator[](std::size_t index) const noexcept { return data()[index]; }
	void reserve(std::size_t requested);
	void resize(std::size_t requested);
	void clear() noexcept;
	void shrink_to_fit();
};

}
