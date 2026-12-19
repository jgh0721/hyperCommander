#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <QtitanGrid.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::ui
{
    // 열 머리글은 가운데, 셀은 Cell 정렬로 둔다. Qtitan 은 머리글과 셀이 textAlignment 하나를 같이 쓰고, 바뀌면 그 값을
    // 편집기 저장소(기본 셀 그리기)에 복사한다. 그래서 머리글 정렬을 건 뒤 셀 정렬을 저장소와 열 속성에 다시 건다.
    // setEditorType 은 저장소를 새로 만들며 열의 textAlignment 를 다시 복사하므로 그 뒤에 부른다.
    inline void SetColumnAlignment(Qtitan::GridColumnBase* Column, Qt::Alignment Cell)
    {
        if (!Column) return;
        Column->setProperty("hc.cellAlignment", int(Cell));
        Column->setTextAlignment(Qt::AlignCenter);
        if (auto* Grid = qobject_cast<Qtitan::GridColumn*>(Column); Grid && Grid->editorRepository())
            Grid->editorRepository()->setAlignment(Cell);
    }
    // 셀을 직접 그리는 대리자가 쓸 정렬. SetColumnAlignment 를 거치지 않은 열은 열 정렬 그대로다.
    inline Qt::Alignment CellAlignment(const Qtitan::GridColumnBase* Column)
    {
        if (!Column) return Qt::AlignLeft | Qt::AlignVCenter;
        const auto Stored = Column->property("hc.cellAlignment");
        return Stored.isValid() ? Qt::Alignment(Stored.toInt()) : Column->textAlignment();
    }
}
