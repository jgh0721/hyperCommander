#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QList>
#include <QString>

#include <algorithm>
#include <optional>
#include <ranges>

namespace hc::ui {

// 미리 보기의 문서 안에 키 입력이 있을 때 기능 키 막대에 보일 문서의 키 하나.
struct DocumentKey
{
    QString id_, label_, key_;
    bool operator==( const DocumentKey& ) const = default;
};

// 저장하지 않았지만 뷰어가 보관했다가 다시 열 수 있는 문서.
struct UnsavedDocument
{
    hc::storage::Locator at_;
    QString              session_;
};

// 창을 띄우지 않고 문서를 닫아 달라고 한 것에 대한 뷰어의 답. Refused 는 그 사이에 고친 것이 있어 닫지 않았다는 뜻이다.
enum class CloseReply { Waiting, Closed, Refused };

// 저장하지 않은 내용 하나. 버려도 되는지 물을 때 한 번 읽고, 답과 함께 버리는 곳까지 이 값을 그대로 넘긴다.
// 나중에 다시 읽은 것은 이 값과 같은지 볼 때만 쓴다.
struct UnsavedItem
{
    // Document: 뷰어가 열어 둔 문서(문서 id · 편집 번호). Session: 보관해 둔 문서(세션 id). Draft: 시스템 도구에서 고치던 값(그 지문).
    enum class Kind { Document, Session, Draft };
    Kind    kind_ = Kind::Session;
    QString id_, version_;
    // 세거나 보일 때만 쓴다. 같은 내용인지는 이것으로 가리지 않는다.
    QString tab_, name_;
    bool operator==( const UnsavedItem& Other ) const { return kind_ == Other.kind_ && id_ == Other.id_ && version_ == Other.version_; }
};
using UnsavedItems = QList<UnsavedItem>;

// Now 와 같은 문서를 버려도 된다고 마지막으로 답한 내용. 그 뒤에 고쳤으면 편집 번호가 Now 와 다르다. 답하지 않았으면 비어 있다.
inline std::optional<UnsavedItem> AnswerFor( const UnsavedItems& Given, const UnsavedItem& Now )
{
    for( const auto& Item : Given | std::views::reverse ) if( Item.kind_ == Now.kind_ && Item.id_ == Now.id_ ) return Item;
    return {};
}

// Items 를 모두 버려도 된다고 답했다.
inline bool AllAnswered( const UnsavedItems& Given, const UnsavedItems& Items )
{
    return std::ranges::all_of( Items, [&]( const auto& Item ) { return Given.contains( Item ); } );
}

}
