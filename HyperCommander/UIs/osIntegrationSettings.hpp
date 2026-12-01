#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
class QWidget;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui {
QWidget* CreateOsIntegrationSettings(QWidget* Parent);
}
