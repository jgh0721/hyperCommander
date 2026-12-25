#include "stdafx.h"
#include "source.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QRegularExpression>
#include <mutex>

namespace hc::remote::peer
{
namespace
{
using namespace view;
using namespace document;
constexpr qint64 Window = 128 * 1024;
constexpr qint64 Stride = 8 * 1024 * 1024;

// Cache only counts for one immutable revision per slot. Never retain text between calls.
struct Counts
{
    std::mutex mutex_;
    QHash<QByteArray, QMap<qint64, qint64>> slots_;

    qint64 Before(const Source& File, const QByteArray& Key, qint64 End, int Width, bool Big)
    {
        qint64 Pos = 0, Lines = 0;
        {
            std::lock_guard Lock(mutex_);
            auto Markers = slots_.value(Key);
            auto I = Markers.upperBound(End);
            if (I != Markers.begin()) {
                --I;
                Pos = I.key();
                Lines = I.value();
            }
        }
        QByteArray Block;
        while (Pos < End) {
            Block.resize(std::min<qint64>(End - Pos, 1 << 20));
            if (!File.Read(Pos, Block)) return -1;
            if (Width == 1) Lines += Block.count('\n');
            else for (qsizetype I = 0; I < Block.size(); I += 2)
                Lines += Block[I + Big] == '\n' && Block[I + !Big] == 0;
            Pos += Block.size();
            if (!(Pos % Stride)) {
                std::lock_guard Lock(mutex_);
                if (slots_.size() >= 16 && !slots_.contains(Key)) slots_.erase(slots_.begin());
                auto& Marks = slots_[Key];
                if (Marks.size() >= 4096) Marks.erase(Marks.begin());
                Marks[Pos] = Lines;
            }
        }
        return Lines;
    }
};

// Decode with the product codec. A chunk may start/end inside a character.
struct Chunk
{
    qint64 start_;
    QByteArray raw_;
    DecodedText decoded_;

    bool Load(const Source& File, qint64 Start, const QString& Encoding, int Width)
    {
        raw_.resize(std::min(Window, File.size_ - Start));
        if (!File.Read(Start, raw_)) return false;
        for (int Head = 0; Head <= (Start ? 3 : 0); Head += Width) {
            for (int Tail = 0; Tail <= (Start + raw_.size() < File.size_ ? 3 : 0); Tail += Width) {
                if (Head + Tail >= raw_.size()) break;
                auto Part = raw_.sliced(Head, raw_.size() - Head - Tail);
                auto Text = DecodeDocumentText(Part, Encoding);
                if (!Text.HasValue()) continue;
                start_ = Start + Head;
                raw_ = std::move(Part);
                decoded_ = std::move(Text.Value());
                return true;
            }
        }
        return false;
    }
};

Frame Text(const Source& File, const QCborMap& Args, quint64 Id, Counts& Index)
{
    const auto Invalid = Fail(Id, "file.range", ErrorCategory::InvalidRequest);
    auto At = Args.value(3).toInteger(-1);
    auto Pattern = Args.value(6).toString();
    if (At < 0 || At > File.size_ || Pattern.size() > 1024 || !File.size_) return Invalid;
    auto Encoding = Args.value(4).toString();
    if (Encoding.isEmpty()) {
        QByteArray Sample(std::min(File.size_, Window), Qt::Uninitialized);
        if (!File.Read(0, Sample)) return Changed(Id);
        if (Sample.startsWith("\xff\xfe")) Encoding = "UTF-16LE";
        else if (Sample.startsWith("\xfe\xff")) Encoding = "UTF-16BE";
        else if (Sample.startsWith("\xef\xbb\xbf")) Encoding = "UTF-8";
        else {
            Encoding = "CP949";
            for (int I = 0; I <= (Sample.size() < File.size_ ? 3 : 0); ++I)
                if (QByteArrayView(Sample).chopped(I).isValidUtf8()) { Encoding = "UTF-8"; break; }
        }
    } else if (CanonicalEncodingName(Encoding) != Encoding) return Invalid;
    const int Width = Encoding.startsWith("UTF-16") ? 2 : 1;
    const bool Big = Encoding == "UTF-16BE";
    qint64 MatchSize = 0;
    if (!Pattern.isEmpty()) {
        QRegularExpression Regex("(*LIMIT_MATCH=100000)(*LIMIT_DEPTH=128)" + Pattern,
            Args.value(7).toBool() ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
        if (!Regex.isValid()) return Invalid;
        const auto Limit = At + std::min(File.size_ - At, Stride);
        for (;;) {
            Chunk Data;
            if (!Data.Load(File, std::max(0LL, At - 8) / Width * Width, Encoding, Width)) return Invalid;
            const auto& Text = Data.decoded_.text_;
            auto Prefix = DecodeDocumentText(Data.raw_.left(At - Data.start_), Encoding);
            auto Hit = Regex.match(Text, Prefix.HasValue() ? Prefix.Value().text_.size() : 0);
            if (!Hit.isValid()) return Invalid;
            if (Hit.hasMatch()) {
                auto Before = EncodeDocumentText(Text.first(Hit.capturedStart()), Encoding, Data.decoded_.bom_);
                if (!Before.HasValue()) return Invalid;
                At = Data.start_ + Before.Value().size();
                MatchSize = Hit.captured().toUtf8().size();
                break;
            }
            const qint64 End = Data.start_ + Data.raw_.size();
            if (End == File.size_ || End >= Limit) {
                auto Next = End == File.size_ ? End : End - 4096;
                return {Kind::Response, Id, 0, 0, Encode({{7, Next}})};
            }
            At = End - 4096;
        }
    }
    Chunk Data;
    if (!Data.Load(File, std::max(0LL, At - Window / 2) / Width * Width, Encoding, Width)) return Invalid;
    // Keep up to three screens on either side. Cut only after LF so CRLF stays together.
    auto& Raw = Data.raw_;
    const auto Pivot = (At - Data.start_) / Width * Width;
    qsizetype Begin = 0, End = Raw.size();
    auto Break = [&](qsizetype I) {
        return Raw[I + Big] == '\n' && (Width == 1 || Raw[I + !Big] == 0);
    };
    int N = 0;
    for (auto I = Pivot - Width; I >= 0; I -= Width) {
        if (Break(I) && ++N >= 192) { Begin = I + Width; break; }
    }
    if (!Begin && Data.start_) {
        for (qsizetype I = 0; I < Pivot; I += Width)
            if (Break(I)) { Begin = I + Width; break; }
    }
    N = 0;
    for (auto I = Pivot; I < Raw.size(); I += Width) {
        if (!Break(I)) continue;
        if (Data.start_ + Raw.size() < File.size_ || N >= 191) End = I + Width;
        if (++N == 192) break;
    }
    if (Begin >= End) Begin = 0;
    auto Start = Data.start_ + Begin;
    auto Line = Index.Before(File, Args.value(5).toByteArray() + Encoding.toLatin1(), Start, Width, Big);
    if (Line < 0) return Changed(Id);
    return {Kind::Response, Id, 0, 0, Encode({{1, Start}, {2, Raw.sliced(Begin, End - Begin)}, {3, Encoding},
        {4, Line}, {5, At}, {6, MatchSize}})};
}
}

void EnableView(Options& Config, ViewAuthority Find)
{
    Config.features_ << "view.lines" << "view.tile" << "view.pdf";
    Config.execute_ = [Index = std::make_shared<Counts>(), Find = std::move(Find), Previous = Config.execute_](
        const Principal& Who, const QString& Channel, const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        const auto Id = F.request_;
        if (!R || (R->op_ != "view.lines" && R->op_ != "view.tile" && R->op_ != "view.pdf"))
            return Previous ? Previous(Who, Channel, F, Stop, Emit) : Fail(Id);
        auto Auth = Find(Who);
        if (!Auth || !Auth->Allows(Who, policy::Right::Read) || Stop.stop_requested()) return Fail(Id);
        auto At = Locate(R->args_.value(1).toString(), Auth->Locations(Who));
        if (!At) return Fail(Id);
        auto Item = Auth->Resolve(Who, *At, policy::Intent::Read);
        if (!Item || Item->directory_) return Fail(Id);
        if (crypto::Sha256::Hash(Item->Expected()).toHex() != R->args_.value(5).toByteArray()) return Changed(Id);
        LARGE_INTEGER Size{};
        if (!GetFileSizeEx(Item->object_, &Size)) return Fail(Id);
        Source File{*Item, Stop, Size.QuadPart};
        auto Reply = R->op_ == "view.lines" ? Text(File, R->args_, Id, *Index)
            : Picture(File, R->args_, Id, R->op_ == "view.pdf");
        if (!File.Active()) return Fail(Id);
        return File.Current() ? Reply : Changed(Id);
    };
}
}
