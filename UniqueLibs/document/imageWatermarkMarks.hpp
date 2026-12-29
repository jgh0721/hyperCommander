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
#include <QHash>
#include <QPointF>
#include <QString>
#include <optional>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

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
        // 한 장에서 알아본 표식만 갖는 값이라 저장하지 않는다. 줄이거나 자르기 전의 견본과, 그 견본 전체가 놓이는 자리다.
        // 자리는 pattern_ 의 왼쪽 위에서 잰다. 견본을 여러 번 줄이면 획이 흐려져 지운 자리에 옅은 테두리가 남는다.
        std::shared_ptr<const Mark> source_;
        QRectF frame_;
        bool exact_ = false; // 크기가 같은 여러 장에서 배워 화소까지 맞는다.
        QRectF fitted_;      // 이 장에서 이미 맞춘 견본 전체의 자리(장 화소). 비어 있으면 되살릴 때 맞춘다.
        double sharp_ = 0;   // fitted_ 와 함께 맞춘 또렷함
        QJsonObject Encode() const;
        static std::optional<Mark> Decode(const QJsonObject& Value);
    };
    struct MarkSample { int page_ = -1; QImage image_; QSize original_; };

    QList<Mark> LearnMarks(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop);
    QList<Mark> RecognizeMarks(const MarkSample& Page, const QList<Mark>& Known, std::stop_token Stop);

    // 여러 작품에서 되풀이된 사이트 로고를 이 장에서 찾아, 찍힌 크기와 자리에 맞춘 표식으로 돌려준다.
    // Certain 이면 이 한 장만 보고도 믿을 만한 것만 돌려준다.
    QList<Mark> SeekSites(const QImage& Page, QSize Original, bool Certain, std::stop_token Stop);

    // 일부 장에만 찍힌 표식을 찾도록 장마다 남기는 작은 지문. 칸 번호와 그 칸의 윤곽을 줄인 값이다.
    struct MarkTrace
    {
        static constexpr int Code = 64;
        int page_ = -1;
        QSize size_;
        std::vector<quint16> cells_;
        std::vector<qint8> codes_;
        // 표식 밑이 어두운 장을 고르는 데 쓰는 작은 밝기 그림
        static constexpr int ToneW = 64, ToneH = 96;
        std::vector<uchar> tone_;
    };
    MarkTrace TracePage(const MarkSample& Page, std::stop_token Stop);
    // 몇 장에 한 번만 찍힌 표식까지 배운다. Read 는 준 장 가운데 고르게 뽑아 읽는다.
    // 아는 표식 대신 써야 하는 것은 그 이름을 이어받아 돌려준다.
    using MarkReader = std::function<QList<MarkSample>(const QList<int>& Pages, int Most)>;
    QList<Mark> LearnRare(const QList<MarkTrace>& Traces, const QList<Mark>& Known, const MarkReader& Read, std::stop_token Stop);
    // 여러 화를 묶은 책은 화마다 다른 판이 찍혀 있어 책 전체의 표본으로는 어느 것도 다수가 되지 못한다. 한 화의 장만으로 배운다.
    // 화마다 숫자만 다른 판은 아는 표식의 이름을 이어받지 않는다. 앞 화의 표식을 덮어쓰지 않고, 이어질 선택만 origins_ 에 남긴다.
    struct ChapterMarks
    {
        QList<Mark> marks_;
        QHash<QString, QString> origins_; // 새 이름 → 같은 자리에 있던 표식의 이름
    };
    ChapterMarks LearnChapter(const QList<int>& Pages, const QList<Mark>& Known, const MarkReader& Read, std::stop_token Stop);

    // 같은 로고를 화마다 크기만 바꿔 찍는 책이 있다. 앞 화에서 배운 표식을 내장 로고 Site 가 놓인 자리에 맞춰 늘려 보고,
    // 지웠을 때 윤곽이 더 적게 남는 쪽을 이 장에 맞춘 표식으로 돌려준다.
    Mark BorrowMark(const QImage& Page, QSize Original, const QList<Mark>& Learned, const Mark& Site, std::stop_token Stop);
    // 배운 표식이 보이지 않은 장을 한 번 더 살핀다. 복잡한 그림에 묻혀 놓친 것을 제자리에서 찾고, 없으면 다른 자리로 옮겨 찍혔는지
    // 장 전체를 훑는다. 짙기와 크기를 풀어 두고 맞춰도 그 표식 그대로인 것만 돌려준다.
    QList<Mark> RoamMarks(const QImage& Page, QSize Original, const QList<Mark>& Learned, std::stop_token Stop);

    struct MarkHole
    {
        QRect area_;
        QImage mask_;
        QImage kept_{}; // ImageFillHole 의 것과 같다. 채우는 모형에게만 가리고 결과에는 원화를 남긴다.
    };
    struct MarkRepair
    {
        enum class State { Absent, Restored, Partial, Covered, Text };
        struct Item { QString mark_; State state_; QRect area_; double residual_; };
        QImage image_; // 바뀐 화소가 없으면 원본을 공유할 수 있도록 비워 둔다.
        QList<MarkHole> holes_;
        QList<MarkHole> painted_; // 바탕색으로 이미 메워 더 손대지 않을 자리
        QList<Item> items_;
    };
    MarkRepair RepairMarks(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop);
    // 표지에는 본문에 옅게 찍은 색 그림을 다른 자리에 크기를 바꿔 불투명하게 붙이기도 한다. 되풀이되지 않아 따로 배울 수
    // 없지만 배운 잉크의 색이 그대로 보이므로, 표식 안은 맞고 바로 밖은 맞지 않는 자리를 찾아 덮을 곳을 돌려준다.
    std::optional<MarkHole> FindPasted(const QImage& Page, QSize Original, const Mark& M, std::stop_token Stop);
    // 사이트는 화의 첫 장과 끝 장에만 짙은 색 로고를 붙인다. 한두 장뿐이라 책에서는 배울 수 없어 색 점과 덮을 모양을 내장한다.
    // 뒤에 깔린 옅은 원 밑은 되살리고 불투명한 곳은 채울 구멍으로 돌려준다. 찾은 것은 items_ 에 "logo:이름" 으로 남는다.
    MarkRepair RepairLogos(const QImage& Page, std::stop_token Stop);
    // 색 로고가 붙은 장에도 그 책의 옅은 표식은 제자리에 찍혀 있다. 로고에 가려 알아보지 못하므로 정해진 자리에서 로고 밖에 비치는
    // 만큼 맞는지 보고, 맞으면 구멍 밖을 되살려 그 자리를 돌려준다.
    std::optional<QRect> RepairBeneath(QImage& Page, QSize Original, const Mark& M, const QList<MarkHole>& Holes, std::stop_token Stop);
    // 어떤 사이트는 쪽마다 같은 그림을 너비의 일정한 비율로 구석에 옅게 얹는다. 그림과 얹은 양을 알면 밑의 만화를 계산으로
    // 되돌릴 수 있으므로, 배우기 전인 첫 쪽이나 색이 다른 표지에서도 흔적 없이 지운다. items_ 의 이름은 위와 같다.
    MarkRepair RepairPlates(const QImage& Page, std::stop_token Stop);
}
