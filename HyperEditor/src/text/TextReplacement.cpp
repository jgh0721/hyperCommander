#include "stdafx.h"
#include "text/TextReplacement.h"

/// 모듈

/// UIs

/// 기타 헤더파일
#include "text/ScintillaQtDirectBackend.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <algorithm>
#include <optional>

namespace
{
    // Each change of a snapshot costs about one of its chunks, so near matches are changed together.
    constexpr qint64 GroupGap = 4096;
    constexpr qint64 GroupBytes = 1024 * 1024;

    qint64 utf16Units(std::string_view Text)
    {
        qint64 Result = 0;
        for (const unsigned char Byte : Text) Result += ((Byte & 0xc0) != 0x80) + (Byte >= 0xf0);
        return Result;
    }
}

std::shared_ptr<TextReplacement> TextReplacement::Prepare(const TextSnapshotSearch& Search, qint64 Start, qint64 End,
    const QByteArray& New, const TextSnapshotSearch::Control& Handle)
{
    auto Result = std::make_shared<TextReplacement>();
    Result->list_ = Search.ReplaceAll(Start, End, New, Handle);
    const auto& Ranges = Result->list_.ranges_;
    if (Result->list_.status_ == TextSnapshotSearch::Status::Cancelled || Ranges.empty()) return {};

    const auto& Text = Search.Text();
    Result->after_ = Text;
    // From the end, so the positions before a group stay those of the old text.
    for (std::size_t Last = Ranges.size(), First; Last; Last = First) {
        if (Handle.stop_.stop_requested()) return {};
        First = Last - 1;
        while (First && Ranges[First].start_ - Ranges[First - 1].end_ <= GroupGap && Ranges[Last - 1].end_ - Ranges[First - 1].start_ <= GroupBytes) --First;
        std::string Group;
        qint64 At = Ranges[First].start_;
        for (auto Index = First; Index < Last; ++Index) {
            const auto& Old = Ranges[Index];
            const auto Changed = Result->list_.TextAt(Index);
            Text.ForEachRange(std::size_t(At), std::size_t(Old.start_ - At), [&Group](std::string_view Part) { Group += Part; });
            Text.ForEachRange(std::size_t(Old.start_), std::size_t(Old.end_ - Old.start_), [&Result](std::string_view Part) { Result->units_ -= utf16Units(Part); });
            Group += Changed;
            Result->units_ += utf16Units(Changed);
            Result->growth_ += qint64(Changed.size()) - (Old.end_ - Old.start_);
            At = Old.end_;
        }
        const auto From = Ranges[First].start_;
        Result->after_ = Result->after_.Replace(std::size_t(From), std::size_t(At - From), std::move(Group));
    }
    return Result;
}

qint64 TextReplacement::Map(qint64 Position, bool OnRight) const
{
    // The rule of a position beside an edit, applied to the deletion and the insertion of every match from the end.
    for (auto Index = Count(); Index--;) {
        const auto& Old = list_.ranges_[Index];
        if (Position < Old.start_) continue;
        Position = std::max(Old.start_, Position - (Old.end_ - Old.start_));
        if (Position > Old.start_ || OnRight) Position += qint64(list_.TextAt(Index).size());
    }
    return Position;
}

void TextReplacement::Begin(ScintillaQtDirectBackend& Editor)
{
    editor_ = &Editor;
    length_ = Editor.documentLength();
    firstRow_ = Editor.Send(SCI_GETFIRSTVISIBLELINE);
    xOffset_ = Editor.Send(SCI_GETXOFFSET);
    selections_.resize(Editor.Send(SCI_GETSELECTIONSERIALIZED));
    Editor.Send(SCI_GETSELECTIONSERIALIZED, 0, reinterpret_cast<qintptr>(selections_.data()));
    Editor.BeginTextReplacement();
}

bool TextReplacement::Intact() const { return editor_->documentLength() == length_ && !OutOfMemory(); }

bool TextReplacement::OutOfMemory() const { return editor_->Send(SCI_GETSTATUS) == SC_STATUS_BADALLOC; }

bool TextReplacement::Step(qint64 BudgetMs)
{
    QElapsedTimer Clock;
    Clock.start();
    editor_->Send(SCI_SETREADONLY, 0);
    for (; next_ < Count() && Clock.elapsed() < BudgetMs; ++next_) {
        const auto& Old = list_.ranges_[next_];
        const auto Changed = list_.TextAt(next_);
        editor_->Send(SCI_SETTARGETRANGE, quintptr(Old.start_ + shift_), Old.end_ + shift_);
        editor_->Send(SCI_REPLACETARGET, Changed.size(), reinterpret_cast<qintptr>(Changed.data()));
        const auto Growth = qint64(Changed.size()) - (Old.end_ - Old.start_);
        shift_ += Growth;
        length_ += Growth;
    }
    editor_->Send(SCI_SETREADONLY, 1);
    return next_ == Count();
}

void TextReplacement::Finish()
{
    const auto Start = list_.ranges_.front().start_, Removed = list_.ranges_.back().end_ - Start;
    editor_->EndTextReplacement({Start, Removed, Removed + growth_}, std::move(after_), units_);
}

void TextReplacement::Cancel()
{
    const auto Start = list_.ranges_.front().start_, Removed = next_ ? list_.ranges_[next_ - 1].end_ - Start : 0;
    editor_->EndTextReplacement({Start, Removed, Removed}, std::nullopt);
    editor_->Send(SCI_SETSELECTIONSERIALIZED, 0, reinterpret_cast<qintptr>(selections_.constData()));
    editor_->Send(SCI_SETFIRSTVISIBLELINE, quintptr(firstRow_));
    editor_->Send(SCI_SETXOFFSET, quintptr(xOffset_));
}
