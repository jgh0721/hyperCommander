#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QMenu>
#include <functional>
#include "imageQuality.hpp"

namespace hc::document
{
    // 보기 메뉴 · 도구 모음 · 상태 표시줄 · 오른쪽 단추 메뉴가 같은 항목을 쓴다. 메뉴는 열 때마다 새로 채운다.
    // 뷰가 스스로 할 수 없는 일은 Command 로 창에 부탁한다:
    // image.qualityPanel · image.qualityCompare · image.adjustmentSave · image.adjustmentManage · image.export · image.upscaleSettings
    using ImageQualityCommand = std::function<void(const QString& Id)>;
    void FillImageFilterMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command);
    void FillImageUpscaleMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command, const QJsonObject& Bindings);
    void FillImageAdjustmentMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command);
    // 보기 품질 ▸ · AI 업스케일 ▸ · 화질 보정 ▸ · 변환해서 저장…
    void AddImageQualityMenus(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command, const QJsonObject& Bindings);
    // 자동 · 선명하게 · 부드럽게 · 픽셀 그대로. 나머지는 '고급 필터' 에 둔다.
    QStringList CommonImageFilters();
    QString ImageFilterDescription(const QString& Id);
}
