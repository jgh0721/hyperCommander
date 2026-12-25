#include "stdafx.h"
#include "source.hpp"
#include "render.hpp"

/// 고유 라이브러리
#include "HyperIndexer/content/extractWorker.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QScopeGuard>
#include <QSemaphore>

namespace hc::remote::peer::view
{
// Resolve and retain the original in the parent. Only a read handle and the
// fixed-size reply section are inherited by the low-integrity decoding host.
Frame Picture(const Source& File, const QCborMap& Args, quint64 Id, bool Pdf)
{
    auto Invalid = Fail(Id, "view.range", ErrorCategory::InvalidRequest);
    auto W = Args.value(3).toInteger(-1), H = Args.value(4).toInteger(-1);
    auto X = Args.value(6).toInteger(-1), Y = Args.value(7).toInteger(-1);
    auto Page = Args.value(8).toInteger(-1);
    auto DX = Args.value(9).toInteger(-1), DY = Args.value(10).toInteger(-1);
    if (W < 0 || W > 65536 || H < 0 || H > 65536 || X < 0 || Y < 0
        || Page < 0 || Page >= (Pdf ? 10000 : 1) || DX < 0 || DY < 0 || DX > Edge || DY > Edge
        || X > W - DX || Y > H - DY || (!W ? (H || DX || DY) : (!H || !DX || !DY))
        || File.size_ <= 0 || File.size_ > (96 << 20)) return Invalid;
    static QSemaphore Available(2);
    if (!Available.tryAcquire()) return Fail(Id, "limit", ErrorCategory::BudgetExceeded);
    auto Release = qScopeGuard([] { Available.release(); });
    SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle Mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes, PAGE_READWRITE, 0, sizeof(Packet), nullptr));
    if (!Mapping) return Invalid;
    auto Data = static_cast<Packet*>(MapViewOfFile(Mapping.value_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Packet)));
    if (!Data) return Invalid;
    const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
    Data->width_ = int(W);
    Data->height_ = int(H);
    Data->x_ = int(X);
    Data->y_ = int(Y);
    Data->page_ = int(Page);
    Data->cropWidth_ = int(DX);
    Data->cropHeight_ = int(DY);
    Data->pdf_ = Pdf;
    HANDLE Duplicate{};
    if (!DuplicateHandle(GetCurrentProcess(), File.file_.object_, GetCurrentProcess(), &Duplicate, 0, TRUE, DUPLICATE_SAME_ACCESS)) return Invalid;
    Handle Reader(Duplicate);
    HANDLE Inherit[]{Mapping.value_, Reader.value_};
    index::content::detail::SandboxChild Child;
    QString Reason;
    auto Command = QStringLiteral("--view-render %1 %2").arg(quintptr(Mapping.value_)).arg(quintptr(Reader.value_));
    if (!File.Active() || !index::content::detail::StartSandboxed(Command, Inherit, false, Child, Reason))
        return Fail(Id, "view.decoder", ErrorCategory::Unavailable);
    QDeadlineTimer Deadline(8000);
    while (File.Active() && !Deadline.hasExpired()) {
        auto State = WaitForSingleObject(Child.process_, 25);
        if (State == WAIT_TIMEOUT) continue;
        DWORD Code{};
        if (State != WAIT_OBJECT_0 || !GetExitCodeProcess(Child.process_, &Code) || Code) {
            qWarning() << "peer renderer exit" << QString::number(Code, 16);
            return Fail(Id, "view.decoder", ErrorCategory::Unavailable);
        }
        // Treat all worker output as untrusted. Sizes of pixel buffers come from the original request.
        if (Data->originalWidth_ < 1 || Data->originalHeight_ < 1 || Data->originalWidth_ > 32768 || Data->originalHeight_ > 32768
            || Data->pages_ <= Page || Data->pages_ > 10000 || Data->count_ < 0 || Data->count_ > MaxGlyphs) return Invalid;
        auto Pixels = QByteArray(Data->pixels_, DX * DY * 4);
        auto Letters = QByteArray(reinterpret_cast<const char*>(Data->glyphs_), qsizetype(Data->count_) * sizeof(Glyph));
        return {Kind::Response, Id, 0, 0, Encode({{1, Data->originalWidth_}, {2, Data->originalHeight_},
            {3, Data->pages_}, {6, Pixels}, {7, Letters}})};
    }
    Child.Terminate();
    return Fail(Id, "limit", ErrorCategory::BudgetExceeded);
}
}
