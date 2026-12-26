#include "stdafx.h"
#include "imageOnnx.hpp"
/// 모듈
#include "imageUpscaleEngine.hpp"
#include "imageUpscaleRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/layout/productLayout.hpp"

/// 외부 라이브러리
#include <dml_provider_factory.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QCoreApplication>
#include <QDir>
#include <QMutexLocker>
#include <algorithm>
#include <thread>

namespace hc::document::onnx
{
    // Windows 도 onnxruntime.dll 과 DirectML.dll 을 가지고 있다. 받아 둔 파일을 전체 경로로 먼저 올려 섞이지 않게 한다.
    // 사용자 폴더의 파일이므로 올릴 때마다 내용을 확인하고, 다 올릴 때까지 바뀌지 않게 붙잡는다.
    // 딸린 파일도 그 폴더에서 찾지 않는다. 필요한 것은 앞에서 이미 올렸고, 나머지는 Windows 의 것이다.
    // 한 번 올린 라이브러리는 내리지 않는다. 만든 스레드가 남아 있을 수 있다. 실패는 기억하지 않는다: 곧 받을 수 있다.
    Ort::Env& Runtime()
    {
        static QMutex Mutex;
        static Ort::Env* Environment = nullptr;
        const QMutexLocker Guard(&Mutex);
        if (Environment) return *Environment;
        HMODULE Module = nullptr;
        for (const auto& File : ImageUpscaleRuntime::Files()) {
            const auto Path = QDir(ImageUpscaleRuntime::Directory()).filePath(File.name_);
            const auto Lock = ImageUpscaleRuntime::Verify(Path, File);
            Module = Lock ? LoadLibraryExW(QDir::toNativeSeparators(Path).toStdWString().c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
            if (!Module) throw ImageUpscaleError("image-upscale-engine-missing");
        }
        const auto Base = reinterpret_cast<const OrtApiBase*(ORT_API_CALL*)()>(GetProcAddress(Module, "OrtGetApiBase"));
        const auto* Api = Base ? Base()->GetApi(ORT_API_VERSION) : nullptr;
        if (!Api) throw ImageUpscaleError("image-upscale-failed");
        Ort::InitApi(Api);
        Environment = new Ort::Env(ORT_LOGGING_LEVEL_FATAL, "HyperCommander");
        return *Environment;
    }
    Ort::SessionOptions Options(int Device)
    {
        Ort::SessionOptions Options;
        Options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
        // DirectML 이 요구하는 두 가지. 프로세서에서는 스레드 수만 정한다.
        Options.DisableMemPattern();
        Options.SetExecutionMode(ORT_SEQUENTIAL);
        if (Device >= 0) {
            const OrtDmlApi* Dml = nullptr;
            Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML", ORT_API_VERSION, reinterpret_cast<const void**>(&Dml)));
            Ort::ThrowOnError(Dml->SessionOptionsAppendExecutionProvider_DML(Options, Device));
        } else Options.SetIntraOpNumThreads(std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8));
        return Options;
    }
    std::wstring ModelPath(const QString& Model)
    {
        return QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath())
            .filePath(QLatin1String(hc::layout::ImageUpscaleModels) + QLatin1Char('/') + Model)).toStdWString();
    }
    [[noreturn]] void Fail(const Ort::Exception& Error, const char* Engine)
    {
        const auto Text = QString::fromUtf8(Error.what());
        qWarning("%s: %s", Engine, Error.what());
        if (Error.GetOrtErrorCode() == ORT_NO_SUCHFILE) throw ImageUpscaleError("image-upscale-model-missing");
        throw ImageUpscaleError(Text.contains(QLatin1String("8007000E"), Qt::CaseInsensitive) || Text.contains(QLatin1String("memory"), Qt::CaseInsensitive)
            ? "image-upscale-memory" : "image-upscale-failed");
    }
}
