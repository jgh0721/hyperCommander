#pragma once

#include <QtGlobal>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Scintilla::Internal { class Document; }

namespace hc::text
{
    // Longest line of a text that arrives in chunks. Lines that start and end inside one chunk are not measured,
    // so the result is exact only above the chunk size.
    class LongestLine
    {
    public:
        void Add(std::string_view Chunk);
        qint64 Length() const { return longest_; }

    private:
        qint64 longest_ = 0;
        qint64 open_ = 0;
    };

    // Line feeds that the display of a long line shows and the document does not have.
    class LineParts
    {
    public:
        bool Empty() const { return breaks_.empty(); }
        std::size_t Count() const { return breaks_.size(); }
        void Add(qint64 Source) { breaks_.push_back(Source); }
        qint64 ToDisplay(qint64 Source) const;
        qint64 ToSource(qint64 Display) const;
        // Text taken from the display at DisplayStart without the line feeds that only the display has.
        std::string Strip(std::string Text, qint64 DisplayStart) const;

    private:
        std::vector<qint64> breaks_; // ascending offsets in the document; each has one line feed before it
    };

    // Fills a Scintilla document without an editor, so a worker thread can load a large file while the
    // window keeps painting. The editor thread attaches the result with ScintillaQtDirectBackend::AttachLoaded().
    class TextDocumentLoader
    {
    public:
        // ExpectedBytes picks the document options and the first allocation; the text may end up shorter or longer.
        explicit TextDocumentLoader(qint64 ExpectedBytes);
        ~TextDocumentLoader();
        TextDocumentLoader(const TextDocumentLoader&) = delete;
        TextDocumentLoader& operator=(const TextDocumentLoader&) = delete;

        // UTF-8. False when memory or temporary storage ran out; the loader is then useless.
        bool Append(std::string_view Utf8);
        // Records undo from here on and marks the text as unmodified.
        void Finish();

        qint64 Length() const;
        qint64 Lines() const;
        bool HasStyles() const { return styles_; }
        // For SCI_SETDOCPOINTER. The loader keeps its own reference until it is destroyed.
        qintptr Pointer() const;

        // Options for a document of this size. A text can grow past 2 GiB while it is edited, so the large
        // option starts well below that.
        static int Options(qint64 Bytes);

        // The text with a line feed after every Scale::longLinePart_ bytes of a longer line. Null when memory ran
        // out or Cancelled returned true.
        static std::shared_ptr<TextDocumentLoader> LoadParts(std::string_view Utf8, LineParts& Parts, const std::function<bool()>& Cancelled);

    private:
        Scintilla::Internal::Document* document_ = nullptr;
        bool styles_ = true;
    };

    // Edits between these calls can be dropped without a trace: Ctrl+Y does not bring them back. Document is the
    // value of SCI_GETDOCPOINTER.
    void StartDroppableEdits(qintptr Document);
    void EndDroppableEdits(qintptr Document, bool Keep);
}
