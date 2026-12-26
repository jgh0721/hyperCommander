#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QString>
#include <optional>
#include <stop_token>

namespace hc::document::watermark
{
    // 다른 책이나 축소한 장에서도 같은 자리로 돌아가도록 배운 장의 원본 화소로 기억한다.
    struct Mark
    {
        enum class Kind { Translucent, Opaque, Margin };
        QString id_;
        Kind kind_ = Kind::Translucent;
        int anchor_ = 0;  // 왼쪽 위 · 위 · 오른쪽 위 · 가운데 · 왼쪽 아래 · 아래 · 오른쪽 아래
        int scaling_ = 0; // 화소 그대로 · 너비에 맞춤 · 높이에 맞춤
        QSize page_;
        QPointF center_;
        QImage pattern_; // 색을 역산할 때 반올림 오차가 커지지 않도록 곱하지 않은 RGBA8888
        QImage mask_, hole_; // 실루엣과 그림자까지 포함한 채움 영역은 각각 같은 크기의 Grayscale8
        double strength_ = 1;
        int pages_ = 0, samples_ = 0;
        bool printed_ = false;
        bool solid_ = false; // 풀어도 획이 남는 불투명한 표식. 되살리지 않고 자리를 통째로 채운다.
        QJsonObject Encode() const;
        static std::optional<Mark> Decode(const QJsonObject& Value);
    };
    struct MarkSample { int page_ = -1; QImage image_; QSize original_; };

    QList<Mark> LearnMarks(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop);
    QList<Mark> RecognizeMarks(const MarkSample& Page, const QList<Mark>& Known, std::stop_token Stop);

    struct MarkHole { QRect area_; QImage mask_; };
    struct MarkRepair
    {
        enum class State { Absent, Restored, Partial, Covered, Text };
        struct Item { QString mark_; State state_; QRect area_; double residual_; };
        QImage image_; // 바뀐 화소가 없으면 원본을 공유할 수 있도록 비워 둔다.
        QList<MarkHole> holes_;
        QList<Item> items_;
    };
    MarkRepair RepairMarks(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop);
}
