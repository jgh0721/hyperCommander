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
#include <QString>
#include <stop_token>

namespace hc::document
{
    // 화면에만 쓰는 화질 보정. 읽기 뷰 · 일반 이미지 · 미리 보기 · 변환해서 저장이 같은 계산을 쓴다.
    struct ImageAdjustment
    {
        double brightness_, contrast_, gamma_, sharpness_, radius_, threshold_;
        bool grayscale_, invert_;

        ImageAdjustment();
        bool operator==(const ImageAdjustment&) const = default;
        // 화소를 바꾸는 값이 하나도 없다. 반경 · 경계값은 선명화가 켜졌을 때만 뜻이 있다.
        bool IsNeutral() const;
        // 처음 값에서 달라진 항목 수( 상태 표시줄의 '외 3' ).
        QStringList Changes() const;
        ImageAdjustment Bounded() const;
        QJsonObject Json() const;
        static ImageAdjustment FromJson(const QJsonObject& Object);
        // 2026-12 이전 읽기 기록: 밝기 -1~1, 대비 .1~3, 감마 .1~5, 선명화 0~2 를 같은 세기의 새 눈금으로 바꾼다.
        static ImageAdjustment FromLegacy(const QJsonObject& Entry);
        QString Key() const;
        // Scale 은 원본 한 화소가 차지하는 화면 화소 수( 또는 배율 ). 선명화가 읽는 이웃의 폭이며 MaxHalo 를 넘지 않는다.
        static constexpr int MaxHalo = 32;
        int Halo(double Scale) const;
        // Image 가 Halo 만큼 둘레를 더 가지고 있으면 조각으로 나눠 계산해도 이음매가 없다. Parallel 은 화면 스레드에서 부를 때 쓴다.
        // Stop 이 걸리면 덜 고친 채로 돌아온다. 메모리가 모자라면 Image 가 비어 있다.
        void Apply(QImage& Image, double Scale, bool Parallel = false, std::stop_token Stop = {}) const;
    };
    struct ImageAdjustmentPreset
    {
        QString name_;
        ImageAdjustment value_;
        bool builtIn_ = false;
    };
    QList<ImageAdjustmentPreset> ImageAdjustmentPresets();
    // 설정 파일이 바뀌었을 때 다음에 물으면 다시 읽게 한다.
    void ReloadImageAdjustmentPresets();
    // 사용자 모음만 저장한다. 같은 이름은 바꾼다.
    void SaveImageAdjustmentPreset(const QString& Name, const ImageAdjustment& Value);
    void SetUserImageAdjustmentPresets(const QList<ImageAdjustmentPreset>& Presets);
    // 값과 같은 모음의 이름. 보정이 없으면 빈 글, 모음에 없으면 '직접 조절'.
    QString ImageAdjustmentName(const ImageAdjustment& Value);
    // 상태 표시줄: '보정 없음' · '보정: 웹툰 또렷하게' · '보정: 대비 +24 외 3'.
    QString ImageAdjustmentStatus(const ImageAdjustment& Value);
}
