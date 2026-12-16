#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HC_TAG_ABI_VERSION 1
#define HC_TAG_OK 0
#define HC_TAG_ERROR (-1)
#define HC_TAG_BAD_VERSION (-2)
#define HC_TAG_CANCELLED (-3)
#define HC_TAG_LIMIT (-4)
#define HC_TAG_UNSUPPORTED (-5)

/* x64 native alignment, cdecl. All spans are length-delimited UTF-8 JSON,
   no trailing NUL required. Inputs and callbacks borrowed until return.
   Never propagate exceptions through this interface. */
typedef struct HcTagInput {
    const char* data;
    uint64_t size;
} HcTagInput;
typedef struct HcTagBuffer {
    char* data;
    uint64_t size;
} HcTagBuffer;

/* Reject unknown versions and undersized tables before invoking callbacks.
   readAt returns bytes (short reads allowed), zero at EOF, -1 on failure.
   Check cancellation/deadline and charge the cumulative budget on every read. */
typedef struct HcTagSource {
    uint32_t size, version;
    void* context;
    int64_t (*length)(void*);
    int64_t (*readAt)(void*, int64_t offset, char* destination, int64_t count);
    int32_t (*lastError)(void*);
    int32_t (*cancelled)(void*);
} HcTagSource;

/* Optional tail, detected by source.size. The host owns the already
   approved library and copies any returned artwork before returning. */
typedef struct HcTagMediaSource {
    HcTagSource source;
    uintptr_t heifModule;
    int32_t (*picture)(void*, HcTagInput mime, HcTagInput bytes);
} HcTagMediaSource;

#ifdef HC_TAG_METRICS
/* Validation-only extension. Existing callers still pass the two shorter layouts. */
typedef struct HcTagMeasuredSource {
    HcTagMediaSource media;
    void (*observe)(void*, const char* provider, int64_t bytes, int32_t reads, int64_t micros, int32_t io, const char* reason);
} HcTagMeasuredSource;
#endif

typedef struct HcTagApi {
    uint32_t size, version;
    int32_t (*probe)(const HcTagSource*, HcTagInput, HcTagBuffer*);
    int32_t (*read)(const HcTagSource*, HcTagInput, HcTagBuffer*);
    /* Only a caller-owned copy handle, never the original path or handle. */
    int32_t (*writeCopy)(uintptr_t copyHandle, HcTagInput, HcTagBuffer*);
    int32_t (*describe)(HcTagBuffer*);
    /* Caller zero-initializes outputs. Release each non-null output exactly
       once through the same table, including error replies, before unload. */
    void (*free)(HcTagBuffer);
} HcTagApi;

/* Returns NULL on unsupported version. Table valid until module unload. */
#ifdef HC_TAG_EXPORTS
__declspec(dllexport)
#endif
const HcTagApi* HcTagGetApi(int RequestedVersion);

#ifdef __cplusplus
}
#endif
