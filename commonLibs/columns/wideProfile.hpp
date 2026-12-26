#pragma once
#include "builtInColumns.hpp"
#include "columnProfileStorage.hpp"
#include <algorithm>
#include <optional>

// 넓은 목록: 단독 모드에서 폭이 넓어진 만큼 열을 더 보인다.
// 저장된 열 세트는 바꾸지 않는다. 화면에 묶는 순간에만 덧씌우고, 양쪽 보기로 돌아가면 원래 세트를 다시 묶는다.
namespace hc::columns
{
    // 왼쪽부터의 자리. 새로 보이는 열은 자기보다 앞선 열 바로 뒤에 들어간다.
    inline int WideRank(const QString& FieldId)
    {
        static const QStringList Order{"file.name", "file.extension", "file.size", "file.modified", "file.created", "file.attributes"};
        return int(Order.indexOf(FieldId));
    }
    // 휴지통 · 다른 컴퓨터처럼 그 위치를 위해 정한 세트는 그대로 쓴다.
    inline bool CanWiden(const ColumnProfile& Profile)
    {
        return std::none_of(Profile.columns_.begin(), Profile.columns_.end(), [](const auto& Column) {
            return Column.fieldId_.startsWith("file.recycle.") || Column.fieldId_.startsWith("file.remote.");
        });
    }
    // 2줄 배치는 종류 · 크기 · 수정 날짜 · 속성을 이름 뒤로 모은다(QtitanColumnAdapter::Apply). 사용자가 고른 순서가 아니므로
    // 그대로 넓히면 만든 날짜가 속성 뒤로 밀린다. 기본 세트가 이 순서로 저장돼 있으면 기본 순서로 되돌려 넓힌다.
    inline void UndoTwoLineOrder(ColumnProfile& Profile)
    {
        const auto Defaults = DefaultProfile().columns_;
        const QStringList Forced{"file.name", "file.type", "file.size", "file.modified", "file.attributes"};
        if (Profile.columns_.size() != Defaults.size()) return;
        for (int Index = 0; Index < Forced.size(); ++Index) if (Profile.columns_[Index].fieldId_ != Forced[Index]) return;
        const auto Place = [&](const QUuid& Id) {
            return std::find_if(Defaults.begin(), Defaults.end(), [&](const auto& Item) { return Item.id_ == Id; }) - Defaults.begin();
        };
        std::stable_sort(Profile.columns_.begin(), Profile.columns_.end(), [&](const auto& Left, const auto& Right) { return Place(Left.id_) < Place(Right.id_); });
    }
    // 1줄 배치의 폭과 순서만 달라진다. 2줄 배치의 값, 정렬, 그룹은 받은 그대로다.
    inline ColumnProfile WideProfile(const ColumnProfile& Profile, int ExtensionWidth)
    {
        auto Result = Profile;
        UndoTwoLineOrder(Result);
        const auto Defaults = DefaultProfile().columns_;
        for (const auto* Field : {"file.extension", "file.modified", "file.created", "file.attributes"}) {
            auto Found = std::find_if(Result.columns_.begin(), Result.columns_.end(), [&](const auto& Column) {
                return Column.fieldId_ == Field && Column.template_.isEmpty();
            });
            if (Found != Result.columns_.end() && !Found->widths_[0].hidden_) continue;
            ColumnDefinition Column;
            if (Found != Result.columns_.end()) { Column = *Found; Result.columns_.erase(Found); }
            else {
                const auto Default = std::find_if(Defaults.begin(), Defaults.end(), [&](const auto& Item) { return Item.fieldId_ == Field; });
                if (Default == Defaults.end() || std::any_of(Result.columns_.begin(), Result.columns_.end(),
                    [&](const auto& Item) { return Item.id_ == Default->id_; })) continue;
                Column = *Default;
                Column.widths_[1].hidden_ = Column.widths_[2].hidden_ = true;
                // 날짜는 이미 보이는 날짜 열과 같은 형식으로 쓴다.
                for (const auto& Item : Result.columns_)
                    if (Item.fieldId_ == "file.modified" && Column.fieldId_ == "file.created") { Column.format_ = Item.format_; Column.alignment_ = Item.alignment_; }
            }
            auto& Width = Column.widths_[0];
            // 날짜와 속성은 내용에 맞는 폭을 쓰므로 비율만 두면 된다. 확장자는 내용을 재지 않아 폭을 준다.
            if (Column.fieldId_ == "file.extension") {
                Width = {hc::view::WidthUnit::Pixels, hc::view::WidthMode::Flexible, double(ExtensionWidth)};
                Column.alignment_ = Qt::AlignCenter;
            }
            else if (Width.value_ <= 0) Width = {hc::view::WidthUnit::Percent, hc::view::WidthMode::Flexible, 10};
            Width.hidden_ = false;
            const int Rank = WideRank(Column.fieldId_);
            int At = 0;
            for (int Index = 0; Index < Result.columns_.size(); ++Index) {
                const auto& Item = Result.columns_[Index];
                if (Item.widths_[0].hidden_) continue;
                const int Other = Item.id_ == Result.primaryNameId_ ? 0 : WideRank(Item.fieldId_);
                if (Other >= 0 && Other < Rank) At = Index + 1;
            }
            Result.columns_.insert(At, Column);
        }
        return IsSupportedProfile(Result) ? Result : Profile;
    }
}
