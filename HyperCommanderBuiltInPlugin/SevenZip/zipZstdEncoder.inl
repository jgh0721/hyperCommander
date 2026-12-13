// Loaded by the private 7-Zip bundle. ZIP method 93 is dispatched via
// kMethodId_ZipBase + 93. The SDK already supplies the decoder.
#include "../Common/RegisterCodec.h"
#include "../../Common/MyCom.h"
#include "../ICoder.h"
#include <zstd.h>
#include <memory>

namespace HcZip {
Z7_CLASS_IMP_COM_2(ZstdEncoder, ICompressCoder, ICompressSetCoderProperties)
    int level_ = 5;
};

Z7_COM7F_IMF(ZstdEncoder::SetCoderProperties(const PROPID* Ids, const PROPVARIANT* Values, UInt32 Count))
{
    for (UInt32 I = 0; I < Count; ++I) {
        if (Ids[I] != NCoderPropID::kLevel) continue;
        if (Values[I].vt != VT_UI4 || Values[I].ulVal > 9) return E_INVALIDARG;
        level_ = int(Values[I].ulVal);
    }
    return S_OK;
}

Z7_COM7F_IMF(ZstdEncoder::Code(ISequentialInStream* Input, ISequentialOutStream* Output,
    const UInt64*, const UInt64*, ICompressProgressInfo* Progress))
{
    // One frame per file. The ZIP scheduler owns the worker budget.
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> Context(ZSTD_createCCtx(), ZSTD_freeCCtx);
    constexpr UInt32 Size = 128 * 1024;
    std::unique_ptr<Byte[]> In(new (std::nothrow) Byte[Size]), Out(new (std::nothrow) Byte[Size]);
    if (!Context || !In || !Out) return E_OUTOFMEMORY;
    if (ZSTD_isError(ZSTD_CCtx_setParameter(Context.get(), ZSTD_c_compressionLevel, level_))) return E_INVALIDARG;
    UInt64 Read = 0, Written = 0;
    for (;;) {
        UInt32 N = 0;
        RINOK(Input->Read(In.get(), Size, &N))
        ZSTD_inBuffer Source{In.get(), N, 0};
        size_t Remaining;
        do {
            ZSTD_outBuffer Target{Out.get(), Size, 0};
            Remaining = ZSTD_compressStream2(Context.get(), &Target, &Source, N ? ZSTD_e_continue : ZSTD_e_end);
            if (ZSTD_isError(Remaining)) return E_FAIL;
            for (UInt32 At = 0; At < Target.pos;) {
                UInt32 Done = 0;
                RINOK(Output->Write(Out.get() + At, UInt32(Target.pos - At), &Done))
                if (!Done || Done > Target.pos - At) return E_FAIL;
                At += Done;
            }
            Written += Target.pos;
        } while (N ? Source.pos != N : Remaining != 0);
        Read += N;
        if (Progress) { RINOK(Progress->SetRatioInfo(&Read, &Written)) }
        if (!N) return S_OK;
    }
}

REGISTER_CODEC_CREATE(CreateEncoder, ZstdEncoder)
REGISTER_CODEC_2(ZipZstd, nullptr, CreateEncoder, 0x04015d, "ZipZstd")
}
