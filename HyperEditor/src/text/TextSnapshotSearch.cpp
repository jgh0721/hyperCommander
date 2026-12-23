#include "stdafx.h"
#include "text/TextSnapshotSearch.h"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <forward_list>
#include <map>
#include <memory>
#include <optional>
#include "ScintillaTypes.h"
#include "ILoader.h"
#include "ILexer.h"
#include "Debugging.h"
#include "CharacterCategoryMap.h"
#include "Position.h"
#include "SplitVector.h"
#include "Partitioning.h"
#include "RunStyles.h"
#include "CellBuffer.h"
#include "PerLine.h"
#include "CharClassify.h"
#include "Decoration.h"
#include "CaseConvert.h"
#include "CaseFolder.h"
#include "Document.h"
#include "UniConversion.h"

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <compare>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <iterator>
#include <mutex>
#include <regex>
#include <thread>
#include <utility>

namespace
{
    namespace Sci_ = Scintilla::Internal;
    using hc::document::TextSnapshot;
    using Status = TextSnapshotSearch::Status;
    using Range = TextSnapshotSearch::Range;

    // Enough bytes around a position to tell the characters beside it, broken UTF-8 included.
    constexpr qint64 ContextBytes = 8;
    // A worker that has found this much waits until everything before it was handed over.
    constexpr std::size_t BatchHits = 64 * 1024;
    constexpr std::size_t BatchText = 2 * 1024 * 1024;

    struct Cancelled {};

    // Match starts [first_, last_) of one work item. index_ is its rank in search order.
    struct Window
    {
        qint64 index_ = 0, first_ = 0, last_ = 0;
    };

    struct Hit
    {
        qint64 start_ = 0, end_ = 0;
        int line_ = 0;
        std::size_t textEnd_ = 0; // end of its replacement in Batch::text_
    };

    struct Batch
    {
        std::vector<Hit> hits_;
        std::string text_;
        void Clear() { hits_.clear(); text_.clear(); }
    };

    class Progress
    {
    public:
        explicit Progress(std::atomic<qint64>* Done) : done_(Done) {}
        void Begin(const Window& Part) { reached_ = Part.first_; last_ = Part.last_; }
        void Reach(qint64 Position)
        {
            Position = std::min(Position, last_);
            if (Position <= reached_) return;
            if (done_) done_->fetch_add(Position - reached_, std::memory_order_relaxed);
            reached_ = Position;
        }
        void Finish() { Reach(last_); }

    private:
        std::atomic<qint64>* done_;
        qint64 reached_ = 0, last_ = 0;
    };

    // Random access to the snapshot that keeps the last piece at hand. Reading throws Cancelled after a stop request,
    // which also ends a regular expression in the middle of its work.
    class Reader
    {
    public:
        Reader(const TextSnapshot& Text, std::stop_token Stop, Progress* Report = nullptr)
            : text_(Text), stop_(std::move(Stop)), report_(Report), total_(qint64(Text.Size()))
        {
        }

        qint64 Size() const { return total_; }
        // 0 outside the text, as in Scintilla.
        unsigned char At(qint64 Position)
        {
            return hold(Position) ? static_cast<unsigned char>(bytes_[std::size_t(Position - begin_)]) : 0;
        }
        // Document::ExtractCharacter
        Sci_::CharacterExtracted Character(qint64 Position)
        {
            if (--ticks_ <= 0) pause(Position);
            const unsigned char Lead = At(Position);
            if (Sci_::UTF8IsAscii(Lead)) return {Lead, 1};
            const int Width = Sci_::UTF8BytesOfLead[Lead];
            unsigned char Bytes[Sci_::UTF8MaxBytes]{Lead};
            for (int Index = 1; Index < Width; ++Index) Bytes[Index] = At(Position + Index);
            return {Bytes, std::size_t(Width)};
        }
        // Position, or the start of the character around it. A stray byte is a character of its own.
        // Document::MovePositionOutsideChar and InGoodUTF8
        qint64 CharacterStart(qint64 Position)
        {
            if (Position <= 0) return 0;
            if (Position >= total_) return total_;
            if (!Sci_::UTF8IsTrailByte(At(Position))) return Position;
            qint64 Start = Position;
            while (Start > 0 && Position - Start < Sci_::UTF8MaxBytes && Sci_::UTF8IsTrailByte(At(Start - 1))) --Start;
            if (Start > 0) --Start;
            unsigned char Bytes[Sci_::UTF8MaxBytes]{At(Start)};
            const int Width = Sci_::UTF8BytesOfLead[Bytes[0]];
            if (Width == 1 || Position - Start > Width - 1) return Position;
            for (int Index = 1; Index < Width; ++Index) Bytes[Index] = At(Start + Index);
            return Sci_::UTF8Classify(Bytes, std::size_t(Width)) & Sci_::UTF8MaskInvalid ? Position : Start;
        }
        // UTF-16 units of [Start, End), a stray byte being one.
        std::ptrdiff_t Units(qint64 Start, qint64 End)
        {
            std::ptrdiff_t Result = 0;
            while (Start < End && hold(Start)) {
                const char* Bytes = bytes_.data();
                const auto First = Start - begin_, Last = std::min(End - begin_, qint64(bytes_.size()));
                auto Index = First;
                for (quint64 Word; Index + 8 <= Last; Index += 8) {
                    std::memcpy(&Word, Bytes + Index, sizeof(Word));
                    if (Word & 0x8080808080808080ULL) break;
                }
                while (Index < Last && Sci_::UTF8IsAscii(Bytes[Index])) ++Index;
                Result += Index - First;
                Start += Index - First;
                if (Index == Last) continue;
                const auto Value = Character(Start);
                Result += Value.character > 0xffff ? 2 : 1;
                Start += Value.widthBytes;
            }
            return Result;
        }
        // First CR or LF at or after Position, or the end of the text.
        qint64 LineEnd(qint64 Position)
        {
            if (!hold(Position)) return total_;
            const char* First = bytes_.data() + (Position - begin_);
            std::size_t Rest = bytes_.size() - std::size_t(Position - begin_);
            const auto* Feed = static_cast<const char*>(std::memchr(First, '\n', Rest));
            if (Feed) Rest = std::size_t(Feed - First);
            if (const auto* Return = static_cast<const char*>(std::memchr(First, '\r', Rest))) return Position + (Return - First);
            if (Feed) return Position + (Feed - First);
            return qint64(text_.FindLineBreak(std::size_t(begin_) + bytes_.size()));
        }
        // Start of the line behind the line end End.
        qint64 NextLine(qint64 End)
        {
            if (End >= total_) return total_;
            return End + (At(End) == '\r' && At(End + 1) == '\n' ? 2 : 1);
        }
        qint64 LineStart(qint64 Position)
        {
            unsigned char Next = At(Position);
            for (qint64 Index = Position - 1; Index >= 0; --Index) {
                const unsigned char Byte = At(Index);
                if (Byte == '\n' || (Byte == '\r' && Next != '\n')) return Index + 1;
                Next = Byte;
                if (Index != begin_) continue;
                const auto Break = text_.FindLineBreakBefore(std::size_t(Index));
                if (Break == std::string_view::npos) return 0;
                if (qint64(Break) + 1 < Index) {
                    Index = qint64(Break) + 1;
                    Next = 0;
                }
            }
            return 0;
        }

    private:
        bool hold(qint64 Position) { return quint64(Position - begin_) < bytes_.size() || load(Position); }
        bool load(qint64 Position)
        {
            if (Position < 0 || Position >= total_) return false;
            if (stop_.stop_requested()) throw Cancelled{};
            const auto Piece = text_.PieceAt(std::size_t(Position));
            begin_ = qint64(Piece.start_);
            bytes_ = Piece.bytes_;
            return true;
        }
        void pause(qint64 Position)
        {
            ticks_ = 4096;
            if (stop_.stop_requested()) throw Cancelled{};
            if (report_) report_->Reach(Position);
        }

        const TextSnapshot& text_;
        std::stop_token stop_;
        Progress* report_;
        qint64 total_, begin_ = 0;
        std::string_view bytes_;
        int ticks_ = 4096;
    };

    // UTF8Iterator of Scintilla's Document.cxx over the snapshot: UTF-16 units, a stray byte being U+FFFD.
    // index_ counts units, so the distance of two iterators is a subtraction. std::regex measures the rest of the line
    // before every search, which with a walk makes the matches of one long line quadratic.
    class TextIterator
    {
    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = wchar_t;
        using difference_type = std::ptrdiff_t;
        using pointer = const wchar_t*;
        using reference = wchar_t;

        TextIterator() noexcept = default;
        TextIterator(Reader* Text, qint64 Position, std::ptrdiff_t Index) : reader_(Text), position_(Position), index_(Index) { read(); }

        wchar_t operator*() const noexcept { return units_[unit_]; }
        wchar_t operator[](std::ptrdiff_t Offset) const { return *(*this + Offset); }
        TextIterator& operator++()
        {
            ++index_;
            if (unit_ + 1 < count_) {
                ++unit_;
            } else {
                position_ += width_;
                read();
                unit_ = 0;
            }
            return *this;
        }
        TextIterator operator++(int) { auto Old = *this; ++*this; return Old; }
        TextIterator& operator--()
        {
            --index_;
            if (unit_) {
                --unit_;
            } else {
                position_ = reader_->CharacterStart(position_ - 1);
                read();
                unit_ = quint8(count_ - 1);
            }
            return *this;
        }
        TextIterator operator--(int) { auto Old = *this; --*this; return Old; }
        TextIterator& operator+=(std::ptrdiff_t Offset)
        {
            for (; Offset > 0; --Offset) ++*this;
            for (; Offset < 0; ++Offset) --*this;
            return *this;
        }
        TextIterator& operator-=(std::ptrdiff_t Offset) { return *this += -Offset; }
        friend TextIterator operator+(TextIterator Value, std::ptrdiff_t Offset) { return Value += Offset; }
        friend TextIterator operator+(std::ptrdiff_t Offset, TextIterator Value) { return Value += Offset; }
        friend TextIterator operator-(TextIterator Value, std::ptrdiff_t Offset) { return Value -= Offset; }
        friend std::ptrdiff_t operator-(const TextIterator& Left, const TextIterator& Right) noexcept { return Left.index_ - Right.index_; }
        friend bool operator==(const TextIterator& Left, const TextIterator& Right) noexcept
        {
            return Left.position_ == Right.position_ && Left.unit_ == Right.unit_;
        }
        friend std::strong_ordering operator<=>(const TextIterator& Left, const TextIterator& Right) noexcept
        {
            return Left.index_ <=> Right.index_;
        }

        qint64 Position() const noexcept { return position_; }
        // The end of a match inside a surrogate pair is the end of the character.
        qint64 PositionRoundUp() const noexcept { return unit_ ? position_ + width_ : position_; }
        std::ptrdiff_t Index() const noexcept { return index_; }
        bool InsideCharacter() const noexcept { return unit_ != 0; }

    private:
        void read()
        {
            const auto Value = reader_->Character(position_);
            width_ = quint8(Value.widthBytes);
            count_ = quint8(Sci_::UTF16FromUTF32Character(Value.character, units_));
        }

        Reader* reader_ = nullptr;
        qint64 position_ = 0;
        std::ptrdiff_t index_ = 0;
        wchar_t units_[2]{};
        quint8 unit_ = 0, count_ = 0, width_ = 0;
        [[maybe_unused]] quint64 padding_[2]{};
    };
    // std::regex derives its limit of saved states, and so the lines on which an expression fails, from this size.
    static_assert(sizeof(TextIterator) == 48, "must have the size of UTF8Iterator in Scintilla's Document.cxx");

    // A piece of the text in a Scintilla document. Positions are those of the whole text.
    class WindowText
    {
    public:
        WindowText() : document_(Scintilla::DocumentOption::StylesNone)
        {
            document_.SetUndoCollection(false);
            document_.SetCaseFolder(std::make_unique<Sci_::CaseFolderUnicode>());
        }
        // [Start, End) and the characters beside it.
        void Load(const TextSnapshot& Text, qint64 Start, qint64 End)
        {
            base_ = std::max<qint64>(0, Start - ContextBytes);
            End = std::min(End + ContextBytes, qint64(Text.Size()));
            document_.DeleteChars(0, document_.Length());
            Text.ForEachRange(std::size_t(base_), std::size_t(End - base_),
                [this](std::string_view Part) { document_.InsertString(document_.Length(), Part); });
        }
        qint64 Base() const { return base_; }
        // Document::FindText: backward when From is behind To. -1 when there is no match.
        qint64 Find(qint64 From, qint64 To, const QByteArray& Needle, int Flags, qint64& MatchEnd)
        {
            Sci::Position Length = Needle.size();
            const auto Found = document_.FindText(From - base_, To - base_, Needle.constData(), static_cast<Scintilla::FindOption>(Flags), &Length);
            if (Found < 0) return -1;
            MatchEnd = base_ + Found + Length;
            return base_ + Found;
        }
        int Line(qint64 Position) const { return int(document_.SciLineFromPosition(Position - base_)); }
        qint64 OutsideCharacter(qint64 Position, int Direction, bool LineEnds) const
        {
            return base_ + document_.MovePositionOutsideChar(Position - base_, Direction, LineEnds);
        }
        bool WordEndAt(qint64 Position) const { return document_.IsWordEndAt(Position - base_); }

    private:
        Sci_::Document document_;
        qint64 base_ = 0;
    };

    // What all workers of a search share. from_ lies behind to_ when the search runs backward.
    struct Context
    {
        const TextSnapshot& text_;
        const TextSnapshotSearch::Query& query_;
        qint64 from_ = 0, to_ = 0;
        qint64 longest_ = 0;       // bytes that one match of a plain text can cover
        std::wregex expression_;
    };

    class Scanner
    {
    public:
        virtual ~Scanner() = default;
        virtual void Open(const Window& Part) = 0;
        // First match of the window at or after At.
        virtual bool Next(qint64 At, Hit& Found) = 0;
        // Last match of the window that ends at or before Limit.
        virtual bool Previous(qint64 Limit, Hit& Found) = 0;
        // Appends the replacement of the match that Next found last.
        virtual void Substitute(std::string_view Template, std::string& Out) = 0;
    };

    class LiteralScanner final : public Scanner
    {
    public:
        explicit LiteralScanner(const Context& Shared) : shared_(Shared) {}

        void Open(const Window& Part) override
        {
            part_ = Part;
            window_.Load(shared_.text_, Part.first_, Part.last_ + shared_.longest_);
            line_ = int(shared_.text_.LineAt(std::size_t(window_.Base())));
        }
        bool Next(qint64 At, Hit& Found) override
        {
            At = std::max(At, part_.first_);
            const qint64 To = std::min(shared_.to_, part_.last_ + shared_.longest_);
            if (At >= part_.last_ || At >= To) return false;
            Found.start_ = window_.Find(At, To, shared_.query_.text_, shared_.query_.flags_, Found.end_);
            if (Found.start_ < 0 || Found.start_ >= part_.last_ || Found.end_ > shared_.to_) return false;
            Found.line_ = line_ + window_.Line(Found.start_);
            return true;
        }
        bool Previous(qint64 Limit, Hit& Found) override
        {
            Limit = std::min(Limit, part_.last_ + shared_.longest_);
            while (Limit > part_.first_) {
                Found.start_ = window_.Find(Limit, part_.first_, shared_.query_.text_, shared_.query_.flags_, Found.end_);
                if (Found.start_ < 0) return false;
                if (Found.start_ < part_.last_) {
                    Found.line_ = line_ + window_.Line(Found.start_);
                    return true;
                }
                Limit = Found.end_ - 1; // belongs to the window behind this one
            }
            return false;
        }
        void Substitute(std::string_view, std::string&) override {}

    private:
        const Context& shared_;
        WindowText window_;
        Window part_;
        int line_ = 0;
    };

    // MatchOnLines of Scintilla's Document.cxx.
    class RegexScanner final : public Scanner
    {
    public:
        RegexScanner(const Context& Shared, std::stop_token Stop, Progress* Report) : shared_(Shared), reader_(Shared.text_, std::move(Stop), Report) {}

        void Open(const Window& Part) override
        {
            part_ = Part;
            open_ = false;
        }
        bool Next(qint64 At, Hit& Found) override
        {
            At = std::max(At, part_.first_);
            if (At >= part_.last_) return false;
            if (!open_ || At != at_) {
                lineStart_ = reader_.LineStart(At);
                line_ = int(shared_.text_.LineAt(std::size_t(At)));
                openLine(At);
                open_ = true;
            }
            for (;;) {
                if (at_ < end_ && std::regex_search(iterator(at_, index_), iterator(end_, endIndex_), match_, shared_.expression_, flags(at_, end_))) {
                    const auto& Whole = match_[0];
                    Found.start_ = Whole.first.Position();
                    Found.end_ = Whole.second.PositionRoundUp();
                    Found.line_ = line_;
                    const bool Empty = Found.end_ == Found.start_;
                    if (!Empty || Found.start_ < end_) {
                        auto Resume = Empty ? Whole.first : Whole.second;
                        if (Empty || Resume.InsideCharacter()) ++Resume;
                        while (Resume.InsideCharacter()) ++Resume;
                        at_ = Resume.Position();
                        index_ = Resume.Index();
                        if (!Empty) return true;
                        continue;
                    }
                }
                if (lineEnd_ >= shared_.to_) break;
                const qint64 Start = reader_.NextLine(lineEnd_);
                if (Start >= part_.last_) break;
                lineStart_ = Start;
                ++line_;
                openLine(Start);
            }
            open_ = false;
            return false;
        }
        bool Previous(qint64 Limit, Hit& Found) override
        {
            if (!open_) {
                if (part_.last_ == shared_.from_) {
                    lineStart_ = reader_.LineStart(part_.last_);
                    lineEnd_ = reader_.LineEnd(part_.last_);
                } else {
                    lineBefore(part_.last_);
                }
                open_ = true;
            }
            for (;;) {
                const qint64 First = std::max(lineStart_, shared_.to_), Last = std::min(lineEnd_, Limit);
                if (First < Last && lastOnLine(First, Last, Found)) return true;
                if (lineStart_ <= part_.first_) return false;
                lineBefore(lineStart_);
            }
        }
        // BuiltinRegex::SubstituteByPosition
        void Substitute(std::string_view Template, std::string& Out) override
        {
            for (std::size_t Index = 0; Index < Template.size(); ++Index) {
                if (Template[Index] != '\\') {
                    Out.push_back(Template[Index]);
                    continue;
                }
                const char Code = Index + 1 < Template.size() ? Template[Index + 1] : '\0';
                if (Code >= '0' && Code <= '9') {
                    const auto& Group = match_[std::size_t(Code - '0')];
                    const qint64 Start = Group.first.Position(), Length = Group.second.PositionRoundUp() - Start;
                    if (Length > 0)
                        shared_.text_.ForEachRange(std::size_t(Start), std::size_t(Length), [&Out](std::string_view Part) { Out.append(Part); });
                    ++Index;
                    continue;
                }
                static constexpr std::string_view Codes = "abfnrtv\\", Values = "\a\b\f\n\r\t\v\\";
                const auto Known = Code ? Codes.find(Code) : std::string_view::npos;
                Out.push_back(Known == std::string_view::npos ? '\\' : Values[Known]);
                if (Known != std::string_view::npos) ++Index;
            }
        }

    private:
        TextIterator iterator(qint64 Position, std::ptrdiff_t Index) { return {&reader_, Position, Index}; }
        void openLine(qint64 At)
        {
            lineEnd_ = reader_.LineEnd(At);
            end_ = std::min(lineEnd_, shared_.to_);
            at_ = At;
            index_ = 0;
            endIndex_ = reader_.Units(at_, end_);
        }
        // The line that ends right before the line start Start.
        void lineBefore(qint64 Start)
        {
            lineEnd_ = Start - (reader_.At(Start - 1) == '\n' && reader_.At(Start - 2) == '\r' ? 2 : 1);
            lineStart_ = reader_.LineStart(lineEnd_);
        }
        // MatchFlags
        std::regex_constants::match_flag_type flags(qint64 First, qint64 Last)
        {
            auto Result = std::regex_constants::match_default;
            if (First != lineStart_) Result |= std::regex_constants::match_prev_avail;
            if (Last != lineEnd_) {
                Result |= std::regex_constants::match_not_eol;
                if (!wordEndAt(Last)) Result |= std::regex_constants::match_not_eow;
            }
            return Result;
        }
        bool wordEndAt(qint64 Position)
        {
            if (Position != probed_) {
                if (!probe_) probe_ = std::make_unique<WindowText>();
                probe_->Load(shared_.text_, Position, Position);
                wordEnd_ = probe_->WordEndAt(Position);
                probed_ = Position;
            }
            return wordEnd_;
        }
        bool lastOnLine(qint64 First, qint64 Last, Hit& Found)
        {
            bool Any = false;
            const std::regex_iterator<TextIterator> None;
            for (std::regex_iterator<TextIterator> It(iterator(First, 0), iterator(Last, reader_.Units(First, Last)), shared_.expression_, flags(First, Last)); It != None; ++It) {
                const auto& Whole = (*It)[0];
                if (Whole.second.PositionRoundUp() == Whole.first.Position()) continue;
                Found.start_ = Whole.first.Position();
                Found.end_ = Whole.second.PositionRoundUp();
                Any = true;
            }
            if (Any) Found.line_ = int(shared_.text_.LineAt(std::size_t(Found.start_)));
            return Any;
        }

        const Context& shared_;
        Reader reader_;
        Window part_;
        bool open_ = false;
        qint64 lineStart_ = 0, lineEnd_ = 0; // the current line without its line end
        int line_ = 0;
        qint64 at_ = 0, end_ = 0;            // what is left of it to search
        std::ptrdiff_t index_ = 0, endIndex_ = 0;
        std::match_results<TextIterator> match_;
        std::unique_ptr<WindowText> probe_;
        qint64 probed_ = -1;
        bool wordEnd_ = false;
    };

    // One search. The caller and up to three helpers take windows in search order and hand their matches over in that
    // order, one worker at a time.
    //
    // The search goes on behind a match, so where a window begins depends on the last match before it. A worker does not
    // wait for that: it assumes that no match reaches into its window, and searches again when its turn shows otherwise.
    class Job
    {
    public:
        struct Setup
        {
            const TextSnapshot& text_;
            const TextSnapshotSearch::Query& query_;
            const std::vector<Range>& excluded_;
            const TextSnapshotSearch::Control& control_;
            qint64 window_;
            int threads_;
        };
        using Consumer = std::function<bool(const Batch&)>;

        // Template receives the replacements of a regular expression.
        Job(const Setup& Values, qint64 From, qint64 To, bool Forward, bool Single, const QByteArray* Template = nullptr)
            : setup_(Values), shared_{Values.text_, Values.query_}, forward_(Forward), single_(Single), template_(Template)
            , planner_(Values.text_, halt_.get_token())
        {
            const auto& Query = Values.query_;
            const auto Size = qint64(Values.text_.Size());
            regex_ = Query.flags_ & SCFIND_REGEXP;
            WindowText Probe;
            const auto Outside = [&](qint64 Position) {
                Position = std::clamp<qint64>(Position, 0, Size);
                Probe.Load(Values.text_, Position, Position);
                return Probe.OutsideCharacter(Position, regex_ || Forward ? 1 : -1, regex_);
            };
            shared_.from_ = chain_ = cursor_ = Outside(From);
            shared_.to_ = Outside(To);
            if (Query.text_.isEmpty()) {
                shared_.to_ = shared_.from_;
            } else if (regex_) {
                auto Syntax = std::regex_constants::ECMAScript;
                if (!(Query.flags_ & SCFIND_MATCHCASE)) Syntax |= std::regex_constants::icase;
                try {
                    shared_.expression_.assign(Sci_::WStringFromUTF8(Query.text_.constData()), Syntax);
                } catch (const std::regex_error&) {
                    outcome_ = Status::Failed;
                }
            } else if (Query.flags_ & SCFIND_MATCHCASE) {
                shared_.longest_ = Query.text_.size();
            } else {
                // Every character folds to at least one byte.
                std::vector<char> Folded(std::size_t(Query.text_.size() + 1) * Sci_::UTF8MaxBytes * 4 + 1);
                shared_.longest_ = qint64(Sci_::CaseFolderUnicode().Fold(Folded.data(), Folded.size(), Query.text_.constData(),
                    std::size_t(Query.text_.size()))) * Sci_::UTF8MaxBytes;
            }
        }

        Status Run(const Consumer& Deliver)
        {
            if (!outcome_ && (forward_ ? shared_.from_ < shared_.to_ : shared_.from_ > shared_.to_)) {
                const std::stop_callback Link(setup_.control_.stop_, [this] { halt_.request_stop(); });
                deliver_ = &Deliver;
                work(true);
                helpers_.clear();
                if (error_ && !outcome_) std::rethrow_exception(error_);
                if (!outcome_ && setup_.control_.stop_.stop_requested()) return Status::Cancelled;
            }
            return outcome_.value_or(Status::Complete);
        }

    private:
        bool claim(Window& Part)
        {
            const std::scoped_lock Lock(planMutex_);
            if (halt_.stop_requested() || cursor_ == shared_.to_) return false;
            // The next match is usually near: the first two windows are 1/16 and 1/4 of the full size.
            const qint64 Bytes = std::max<qint64>(16, setup_.window_ >> (single_ && planned_ < 2 ? 4 - 2 * planned_ : 0));
            const qint64 To = shared_.to_, Old = cursor_;
            Part.index_ = planned_++;
            if (forward_) {
                const qint64 Cut = Old + Bytes;
                cursor_ = Cut >= To ? To : regex_ ? std::min(To, planner_.NextLine(planner_.LineEnd(Cut))) : planner_.CharacterStart(Cut);
            } else {
                const qint64 Cut = Old - Bytes;
                cursor_ = Cut <= To ? To : regex_ ? std::max(To, planner_.LineStart(Cut)) : planner_.CharacterStart(Cut);
            }
            Part.first_ = std::min(Old, cursor_);
            Part.last_ = std::max(Old, cursor_);
            return true;
        }

        void work(bool Caller)
        {
            try {
                Progress Report(setup_.control_.done_);
                std::unique_ptr<Scanner> Scan;
                if (regex_) Scan = std::make_unique<RegexScanner>(shared_, halt_.get_token(), &Report);
                else Scan = std::make_unique<LiteralScanner>(shared_);
                Batch Out;
                Window Part;
                while (claim(Part)) {
                    // Nearby matches and small texts are not worth a thread.
                    if (Caller && helpers_.empty() && Part.index_ >= (single_ ? 2 : 0)
                        && (forward_ ? Part.last_ < shared_.to_ : Part.first_ > shared_.to_))
                        for (int Count = std::min(setup_.threads_, int(std::thread::hardware_concurrency())); Count > 1; --Count)
                            helpers_.emplace_back([this] { work(false); });
                    if (!process(*Scan, Part, Out, Report)) return;
                }
            } catch (const Cancelled&) {
            } catch (...) {
                // Out of memory or threads. Windows after this one can not be handed over.
                {
                    const std::scoped_lock Lock(turnMutex_);
                    if (!error_) error_ = std::current_exception();
                }
                halt_.request_stop();
            }
        }

        bool process(Scanner& Scan, const Window& Part, Batch& Out, Progress& Report)
        {
            Report.Begin(Part);
            Scan.Open(Part);
            const std::size_t Limit = single_ ? 1 : BatchHits;
            qint64 At = forward_ ? Part.first_ : shared_.from_;
            for (bool Owner = false, Failed = false, Full = true; Full;) {
                Out.Clear();
                Full = false;
                std::optional<qint64> First;
                try {
                    Hit Found;
                    while (!Full && (forward_ ? Scan.Next(At, Found) : Scan.Previous(At, Found))) {
                        if (halt_.stop_requested()) return false;
                        if (!First) First = forward_ ? Found.start_ : Found.end_;
                        At = forward_ ? Found.end_ : Found.start_;
                        if (excluded(Found)) continue;
                        if (template_) {
                            Scan.Substitute(std::string_view(template_->constData(), std::size_t(template_->size())), Out.text_);
                            Found.textEnd_ = Out.text_.size();
                        }
                        Out.hits_.push_back(Found);
                        Full = Out.hits_.size() >= Limit || Out.text_.size() >= BatchText;
                    }
                } catch (const std::regex_error&) {
                    Failed = true;
                }
                if (!Full) Report.Finish();
                if (!Owner) {
                    if (!waitTurn(Part.index_)) return false;
                    Owner = true;
                    if (First && (forward_ ? *First < chain_ : *First > chain_)) {
                        At = chain_;
                        Failed = false;
                        Full = true;
                        continue;
                    }
                }
                if (!Out.hits_.empty() && !(*deliver_)(Out)) {
                    finish(Status::Complete);
                    return false;
                }
                if (Failed) {
                    finish(Status::Failed);
                    return false;
                }
            }
            {
                const std::scoped_lock Lock(turnMutex_);
                chain_ = forward_ ? std::max(chain_, At) : std::min(chain_, At);
                ++turn_;
            }
            turnChanged_.notify_all();
            return true;
        }

        bool waitTurn(qint64 Index)
        {
            std::unique_lock Lock(turnMutex_);
            return turnChanged_.wait(Lock, halt_.get_token(), [&] { return turn_ == Index; }) && !halt_.stop_requested();
        }
        void finish(Status Result)
        {
            {
                const std::scoped_lock Lock(turnMutex_);
                if (!outcome_) outcome_ = Result;
            }
            halt_.request_stop();
        }
        bool excluded(const Hit& Found) const
        {
            const Range Key{Found.start_, Found.end_};
            const auto& All = setup_.excluded_;
            const auto It = std::lower_bound(All.begin(), All.end(), Key, [](const Range& Left, const Range& Right) {
                return std::pair(Left.start_, Left.end_) < std::pair(Right.start_, Right.end_);
            });
            return It != All.end() && *It == Key;
        }

        const Setup setup_;
        Context shared_;
        bool forward_, single_, regex_ = false;
        const QByteArray* template_;
        const Consumer* deliver_ = nullptr;
        std::stop_source halt_; // stop request of the caller, or nothing left to do

        std::mutex planMutex_;
        Reader planner_;
        qint64 cursor_ = 0, planned_ = 0;

        std::mutex turnMutex_;
        std::condition_variable_any turnChanged_;
        qint64 turn_ = 0;  // index of the window that may hand over
        qint64 chain_ = 0; // where the search stands after the windows before it
        std::optional<Status> outcome_;
        std::exception_ptr error_;

        std::vector<std::jthread> helpers_;
    };
}

std::string_view TextSnapshotSearch::Replacements::TextAt(std::size_t Index) const
{
    if (textEnds_.empty()) return text_;
    const auto Start = std::size_t(Index ? textEnds_[Index - 1] : 0);
    return std::string_view(text_).substr(Start, std::size_t(textEnds_[Index]) - Start);
}

TextSnapshotSearch::TextSnapshotSearch(TextSnapshot Text, Query Search, std::vector<Range> Excluded)
    : text_(std::move(Text)), query_(std::move(Search)), excluded_(std::move(Excluded))
{
    // Scintilla fills this table on first use and without a lock.
    Sci_::ConverterFor(Sci_::CaseConversion::fold);
    std::sort(excluded_.begin(), excluded_.end(), [](const Range& Left, const Range& Right) {
        return std::pair(Left.start_, Left.end_) < std::pair(Right.start_, Right.end_);
    });
}

void TextSnapshotSearch::SetLimits(qint64 WindowBytes, int Threads)
{
    window_ = std::max<qint64>(16, WindowBytes);
    threads_ = std::max(1, Threads);
}

TextSnapshotSearch::FindResult TextSnapshotSearch::Next(qint64 From, qint64 To, const Control& Handle) const
{
    FindResult Result;
    Job Search({text_, query_, excluded_, Handle, window_, threads_}, From, To, true, true);
    Result.status_ = Search.Run([&Result](const Batch& Found) {
        const auto& First = Found.hits_.front();
        Result.match_ = {First.start_, First.end_, First.line_};
        return false;
    });
    return Result;
}

TextSnapshotSearch::FindResult TextSnapshotSearch::Previous(qint64 From, qint64 To, const Control& Handle) const
{
    FindResult Result;
    Job Search({text_, query_, excluded_, Handle, window_, threads_}, From, To, false, true);
    Result.status_ = Search.Run([&Result](const Batch& Found) {
        const auto& First = Found.hits_.front();
        Result.match_ = {First.start_, First.end_, First.line_};
        return false;
    });
    return Result;
}

TextSnapshotSearch::CountResult TextSnapshotSearch::Count(qint64 Start, qint64 End, const Control& Handle) const
{
    CountResult Result;
    Job Search({text_, query_, excluded_, Handle, window_, threads_}, Start, End, true, false);
    Result.status_ = Search.Run([&Result](const Batch& Found) {
        Result.count_ += qint64(Found.hits_.size());
        return true;
    });
    return Result;
}

TextSnapshotSearch::Status TextSnapshotSearch::ForEach(qint64 Start, qint64 End, const std::function<bool(const Match&)>& Visit, const Control& Handle) const
{
    Job Search({text_, query_, excluded_, Handle, window_, threads_}, Start, End, true, false);
    return Search.Run([&Visit](const Batch& Found) {
        return std::all_of(Found.hits_.begin(), Found.hits_.end(), [&Visit](const Hit& Item) { return Visit({Item.start_, Item.end_, Item.line_}); });
    });
}

TextSnapshotSearch::Replacements TextSnapshotSearch::ReplaceAll(qint64 Start, qint64 End, const QByteArray& Text, const Control& Handle) const
{
    Replacements Result;
    const bool Patterns = query_.flags_ & SCFIND_REGEXP;
    if (!Patterns) Result.text_.assign(Text.constData(), std::size_t(Text.size()));
    Job Search({text_, query_, excluded_, Handle, window_, threads_}, Start, End, true, false, Patterns ? &Text : nullptr);
    Result.status_ = Search.Run([&Result, Patterns](const Batch& Found) {
        const auto Before = qint64(Result.text_.size());
        for (const auto& Item : Found.hits_) {
            Result.ranges_.push_back({Item.start_, Item.end_});
            if (Patterns) Result.textEnds_.push_back(Before + qint64(Item.textEnd_));
        }
        Result.text_ += Found.text_;
        return true;
    });
    return Result;
}
