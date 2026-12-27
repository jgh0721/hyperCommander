#pragma once

/// 모듈

/// UIs
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <optional>

namespace hc::git::ui
{
    /// 고른 것 하나와 그것을 두고 읽은 답. 이력 · 커밋 열기 창 · 차이 보기가 함께 쓴다.
    /// 고른 것이 바뀌는 순간 앞의 답은 없어지므로, 새 답이 오기 전에는 이전 결과로 명령을 보낼 길이 없다.
    /// 늦게 온 답은 물었던 것이 지금 고른 것과 같을 때만 받는다.
    template< class Key, class Value >
    class Answer final
    {
    public:
        explicit Answer( QObject* Owner ) : work_( new Latest( Owner ) ) {}

        /// 고른 것을 바꾼다. 달라졌으면 앞의 조회를 취소하고 답을 버린 뒤 참을 돌려준다.
        bool                Ask( std::optional<Key> Next )
        {
            if( asked_ == Next ) return false;
            asked_ = std::move( Next ); Drop();
            return true;
        }
        /// 같은 것을 다시 읽게 답만 버린다.
        void                Drop()
        {
            work_->Cancel();
            if constexpr( requires( Value Held ) { Retire( std::move( Held ) ); } ) if( value_ ) Retire( std::move( *value_ ) );
            value_.reset();
        }
        template< class WorkFn, class DoneFn >
        void                Read( WorkFn Work, DoneFn Done )
        {
            work_->Run( std::move( Work ), [this, Key = asked_, Done = std::move( Done )]( auto Got ) mutable { if( Key == asked_ ) Done( std::move( Got ) ); } );
        }
        void                Set( Value Got ) { value_ = std::move( Got ); }
        [[nodiscard]] const std::optional<Key>& Asked() const { return asked_; }
        /// 지금 고른 것의 답. 아직 없으면 nullptr.
        [[nodiscard]] const Value* Get() const { return value_ ? &*value_ : nullptr; }
        [[nodiscard]] bool  Reading() const { return work_->Running(); }
    private:
        Latest*             work_;
        std::optional<Key>  asked_;
        std::optional<Value> value_;
    };

    /// 새로 읽지 못해 이전 목록을 남겼거나 끝까지 읽지 못했음을 알리는 띠. 목록 위에 두고 평소에는 숨긴다.
    class StaleStrip final : public QWidget
    {
        Q_OBJECT
    public:
        explicit StaleStrip( QWidget* Parent );
        void                Show( const QString& Text, bool Retry = true );
        [[nodiscard]] QString Text() const;
    signals:
        void                sigRetry();
    private:
        fm::ui::Label*      text_ = nullptr;
        fm::ui::Button*     retry_ = nullptr;
    };
}
