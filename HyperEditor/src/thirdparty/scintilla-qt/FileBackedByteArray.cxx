#include "FileBackedByteArray.h"

#include <algorithm>
#include <limits>
#include <new>
#include <QTemporaryFile>
#include "UniqueLibs/scratchSession.hpp"

namespace Scintilla::Internal {

namespace {
constexpr std::size_t mappingThreshold = 16 * 1024 * 1024;
}

struct FileBackedByteArray::Mapping {
	QTemporaryFile file{hc::scratch::Session::Current().Template(QStringLiteral("text-buffer"))};
	char *bytes = nullptr;
	std::size_t capacity;

	explicit Mapping(std::size_t Requested) : capacity(Requested) {
		if (Requested > static_cast<std::size_t>(std::numeric_limits<qint64>::max()) ||
			!file.open() || !file.resize(static_cast<qint64>(Requested)))
			throw std::bad_alloc();
		bytes = reinterpret_cast<char *>(file.map(0, static_cast<qint64>(Requested)));
		if (!bytes)
			throw std::bad_alloc();
	}
	~Mapping() {
		if (bytes)
			file.unmap(reinterpret_cast<uchar *>(bytes));
	}
};

FileBackedByteArray::FileBackedByteArray() noexcept = default;
FileBackedByteArray::~FileBackedByteArray() = default;

char *FileBackedByteArray::data() noexcept {
	return mapping ? mapping->bytes : local.data();
}

const char *FileBackedByteArray::data() const noexcept {
	return mapping ? mapping->bytes : local.data();
}

void FileBackedByteArray::reserve(std::size_t requested) {
	if (!mapping && requested < mappingThreshold) {
		local.reserve(requested);
		return;
	}
	if (mapping && requested <= mapping->capacity)
		return;
	auto replacement = std::make_unique<Mapping>(requested);
	if (length != 0)
		std::copy_n(data(), length, replacement->bytes);
	mapping = std::move(replacement);
	std::vector<char>().swap(local);
}

void FileBackedByteArray::resize(std::size_t requested) {
	if (requested > length)
		reserve(requested);
	// The gap never exposes uninitialized bytes. The file's extension is
	// zero-filled by the OS on demand, without touching every page here.
	if (!mapping)
		local.resize(requested);
	length = requested;
}

void FileBackedByteArray::clear() noexcept {
	length = 0;
	local.clear();
	mapping.reset();
}

void FileBackedByteArray::shrink_to_fit() {
	local.shrink_to_fit();
}

}
