#include "TextDocumentLoader.h"
#include "TextScale.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <forward_list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

#include "ScintillaTypes.h"
#include "ILoader.h"
#include "ILexer.h"
#include "Scintilla.h"

#include "Debugging.h"
#include "CharacterCategoryMap.h"
#include "Position.h"
#include "SplitVector.h"
#include "Partitioning.h"
#include "RunStyles.h"
#include "CellBuffer.h"
#include "CharClassify.h"
#include "Decoration.h"
#include "CaseFolder.h"
#include "Document.h"

namespace hc::text
{
    namespace
    {
        // Room for typing after the load: an exact-size allocation copies the whole buffer on the first key.
        constexpr qint64 Headroom = 64 * 1024;
        constexpr std::size_t PartChunk = 256 * 1024;

        bool continues(char Byte) { return (static_cast<unsigned char>(Byte) & 0xc0) == 0x80; }

        Scintilla::Internal::Document& documentAt(qintptr Pointer)
        {
            return *static_cast<Scintilla::Internal::Document*>(reinterpret_cast<Scintilla::IDocumentEditable*>(Pointer));
        }
    }

    void LongestLine::Add(std::string_view Chunk)
    {
        const auto First = Chunk.find_first_of("\r\n");
        if (First == std::string_view::npos) {
            open_ += qint64(Chunk.size());
            longest_ = std::max(longest_, open_);
            return;
        }
        longest_ = std::max(longest_, open_ + qint64(First));
        open_ = qint64(Chunk.size() - Chunk.find_last_of("\r\n") - 1);
        longest_ = std::max(longest_, open_);
    }

    qint64 LineParts::ToDisplay(qint64 Source) const
    {
        return Source + (std::upper_bound(breaks_.begin(), breaks_.end(), Source) - breaks_.begin());
    }

    qint64 LineParts::ToSource(qint64 Display) const
    {
        // Break number I sits at breaks_[I] + I in the display. The position on that line feed belongs to the same place.
        std::size_t Low = 0, High = breaks_.size();
        while (Low < High) {
            const auto Middle = (Low + High) / 2;
            if (breaks_[Middle] + qint64(Middle) < Display) Low = Middle + 1;
            else High = Middle;
        }
        return Display - qint64(Low);
    }

    std::string LineParts::Strip(std::string Text, qint64 DisplayStart) const
    {
        const auto End = DisplayStart + qint64(Text.size());
        std::string Result;
        std::size_t From = 0;
        for (auto Index = std::size_t(DisplayStart - ToSource(DisplayStart)); Index < breaks_.size(); ++Index) {
            const auto At = breaks_[Index] + qint64(Index);
            if (At >= End) break;
            Result.append(Text, From, std::size_t(At - DisplayStart) - From);
            From = std::size_t(At - DisplayStart) + 1;
        }
        if (From == 0) return Text;
        return Result.append(Text, From);
    }

    int TextDocumentLoader::Options(qint64 Bytes)
    {
        const auto Size = Scale::Current().TierOf(Bytes);
        return (Size != Tier::Normal ? SC_DOCUMENTOPTION_TEXT_LARGE : SC_DOCUMENTOPTION_DEFAULT)
            | (Size == Tier::Huge ? SC_DOCUMENTOPTION_STYLES_NONE : 0);
    }

    TextDocumentLoader::TextDocumentLoader(qint64 ExpectedBytes)
    {
        const int Selected = Options(ExpectedBytes);
        styles_ = (Selected & SC_DOCUMENTOPTION_STYLES_NONE) == 0;
        document_ = new Scintilla::Internal::Document(static_cast<Scintilla::DocumentOption>(Selected));
        document_->AddRef();
        document_->SetUndoCollection(false);
        try {
            document_->Allocate(static_cast<Sci::Position>(ExpectedBytes + std::min(Headroom, ExpectedBytes / 64 + 8)));
        } catch (...) {
            // Append() reports the shortage.
        }
    }

    TextDocumentLoader::~TextDocumentLoader() { document_->Release(); }

    bool TextDocumentLoader::Append(std::string_view Utf8)
    {
        if (Utf8.empty())
            return true;
        const auto Before = document_->Length();
        return document_->AddData(Utf8.data(), static_cast<Sci_Position>(Utf8.size())) == SC_STATUS_OK
            && document_->Length() - Before == static_cast<Sci::Position>(Utf8.size());
    }

    void TextDocumentLoader::Finish()
    {
        document_->SetUndoCollection(true);
        document_->DeleteUndoHistory();
        document_->SetSavePoint();
    }

    qint64 TextDocumentLoader::Length() const { return document_->Length(); }

    qint64 TextDocumentLoader::Lines() const { return document_->LinesTotal(); }

    qintptr TextDocumentLoader::Pointer() const { return reinterpret_cast<qintptr>(document_->ConvertToDocument()); }

    std::shared_ptr<TextDocumentLoader> TextDocumentLoader::LoadParts(std::string_view Utf8, LineParts& Parts, const std::function<bool()>& Cancelled)
    {
        const auto Part = static_cast<std::size_t>(Scale::Current().longLinePart_);
        auto Loader = std::make_shared<TextDocumentLoader>(qint64(Utf8.size() + Utf8.size() / Part + 1));
        std::size_t Added = 0;
        const auto Flush = [&](std::size_t To) {
            while (Added < To) {
                const auto Size = std::min(To - Added, PartChunk);
                if ((Cancelled && Cancelled()) || !Loader->Append(Utf8.substr(Added, Size)))
                    return false;
                Added += Size;
            }
            return true;
        };
        for (std::size_t LineStart = 0; LineStart < Utf8.size();) {
            const auto Window = Utf8.substr(LineStart, Part);
            // Every line that ends in the window is short enough; go on with the one after them.
            if (const auto Break = Window.find_last_of("\r\n"); Break != std::string_view::npos) {
                LineStart += Break + 1;
            } else if (Window.size() < Part || LineStart + Part == Utf8.size()) {
                LineStart = Utf8.size();
            } else {
                auto At = LineStart + Part;
                if (Utf8[At] != '\r' && Utf8[At] != '\n') {
                    while (At > LineStart + 1 && continues(Utf8[At])) --At;
                    if (!Flush(At) || !Loader->Append("\n"))
                        return {};
                    Parts.Add(qint64(At));
                }
                LineStart = At;
            }
            if (LineStart - Added >= PartChunk && !Flush(LineStart))
                return {};
        }
        if (!Flush(Utf8.size()))
            return {};
        Loader->Finish();
        return Loader;
    }

    void StartDroppableEdits(qintptr Document) { documentAt(Document).TentativeStart(); }

    void EndDroppableEdits(qintptr Document, bool Keep)
    {
        if (Keep) {
            documentAt(Document).TentativeCommit();
            return;
        }
        // Unlike a message, this call lets the exception of a failed allocation out.
        try { documentAt(Document).TentativeUndo(); }
        catch (const std::bad_alloc&) {}
    }
}
