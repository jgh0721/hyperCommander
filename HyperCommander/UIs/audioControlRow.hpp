#pragma once

/// 플랫폼/프레임워크 헤더파일들( Windows, Boost, Qt, ... )
#include <QHBoxLayout>

// 포커스 링과 이동 손잡이는 본문 여백을 쓰고 트랙의 끝을 구분선에 맞춘다.
namespace hc::ui
{
    class AudioControlRow final : public QHBoxLayout
    {
    public:
        AudioControlRow( int Left, int Right ) : left_( Left ), right_( Right ) {}

        void setGeometry( const QRect& Rect ) override
        {
            QHBoxLayout::setGeometry( Rect.adjusted( -left_, 0, right_, 0 ) );
        }

    private:
        int left_, right_;
    };
}
