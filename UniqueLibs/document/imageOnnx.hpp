#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QString>
#include <string>

namespace hc::document::onnx
{
    Ort::Env& Runtime();
    Ort::SessionOptions Options(int Device);
    std::wstring ModelPath(const QString& Model);
    [[noreturn]] void Fail(const Ort::Exception& Error, const char* Engine);
}
