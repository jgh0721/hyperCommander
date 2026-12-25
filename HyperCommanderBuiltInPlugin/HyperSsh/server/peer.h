#pragma once
#include <stdint.h>

// ABI 1. Buffers are borrowed for the call. Only the owner thread uses a session.
enum HcPeerEvent
{
    HcPairStart = 1, HcPairProof, HcSigned, HcOpen, HcSubsystem, HcBytes, HcTick, HcClosed,
    HcClientStart, HcClientConfirm, HcValidate, HcWake, HcPull
};
typedef int (*HcPeerCallback)(void* context, int event, int channel, const char* sessionId, int sessionSize,
    const char* subject, const char* data, int size, char* output, int capacity);
enum HcPeerFailure { HcOffline, HcKeyChanged, HcRevoked, HcVersion };
struct HcPeerApi
{
    uint32_t version, size;
    // Both entry points consume a connected socket.
    int (*serve)(uintptr_t socket, const char* hostPrivate, HcPeerCallback callback, void* context);
    void* (*connect)(uintptr_t socket, const char* pinnedHost, const char* user, const char* privateKey,
        HcPeerCallback pairing, void* context);
    int (*open)(void* session, const char* subsystem);
    int (*send)(void* session, int channel, const char* bytes, int size);
    int (*receive)(void* session, int channel, char* bytes, int capacity, int timeoutMs);
    void (*release)(void* session);
    uint64_t (*traffic)(void* session);
    int (*connectError)(); // last connect on this thread
    // Generate one independent Ed25519 key in the broker. Buffers are
    // zero-initialized and owned by the caller.
    int (*generate)(char* secret, int secretSize, char* publicKey, int publicSize);
};
typedef const HcPeerApi* (*HcPeerEntry)(uint32_t version, uint32_t size);
