#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#ifdef _MSC_VER
#pragma comment(lib, "bcrypt.lib")
#endif

namespace hc::crypto
{
    struct CngSha256Api
    {
        decltype(&BCryptCreateHash) create_ = BCryptCreateHash;
        decltype(&BCryptHashData) add_ = BCryptHashData;
        decltype(&BCryptFinishHash) finish_ = BCryptFinishHash;
        decltype(&BCryptDestroyHash) destroy_ = BCryptDestroyHash;
    };

    class CngSha256 final
    {
    public:
        using Digest = std::array<unsigned char, 32>;

        CngSha256() = default;
        explicit CngSha256(const CngSha256Api& Api) : api_(Api) {}
        CngSha256(const CngSha256&) = delete;
        CngSha256& operator=(const CngSha256&) = delete;
        ~CngSha256() { Close(); }

        bool Start()
        {
            static const Provider Shared;
            return Shared.handle_ && Start(Shared.handle_, nullptr, 0);
        }

        bool Start(BCRYPT_ALG_HANDLE Provider, PUCHAR Object, ULONG ObjectBytes)
        {
            if (!Close()) return false;
            failed_ = api_.create_(Provider, &handle_, Object, ObjectBytes, nullptr, 0, 0) < 0;
            return !failed_;
        }

        bool Close()
        {
            failed_ = false;
            return !handle_ || api_.destroy_(std::exchange(handle_, nullptr)) >= 0;
        }

        bool Add(const void* Data, size_t Size)
        {
            if (failed_ || (!handle_ && !Start())) return false;
            auto* Bytes = static_cast<const unsigned char*>(Data);
            while (Size) {
                const auto Count = static_cast<ULONG>((std::min)(Size, size_t((std::numeric_limits<ULONG>::max)())));
                if (api_.add_(handle_, const_cast<PUCHAR>(Bytes), Count, 0) < 0) {
                    failed_ = true;
                    return false;
                }
                Bytes += Count;
                Size -= Count;
            }
            return true;
        }

        bool Finalize(Digest& Output)
        {
            if (failed_ || (!handle_ && !Start())) return false;
            return api_.finish_(handle_, Output.data(), ULONG(Output.size()), 0) >= 0;
        }

        bool Finish(Digest& Output)
        {
            const bool Ok = Finalize(Output);
            return Close() && Ok;
        }

        // Keep the live stream available for subsequent updates.
        bool Snapshot(Digest& Output) const
        {
            if (failed_) return false;
            CngSha256 Copy(api_);
            if (handle_ && BCryptDuplicateHash(handle_, &Copy.handle_, nullptr, 0, 0) < 0) return false;
            return Copy.Finish(Output);
        }

        static bool Hash(const void* Data, size_t Size, Digest& Output)
        {
            CngSha256 Stream;
            return Stream.Add(Data, Size) && Stream.Finish(Output);
        }

    private:
        struct Provider
        {
            BCRYPT_ALG_HANDLE handle_ = nullptr;
            Provider() { BCryptOpenAlgorithmProvider(&handle_, BCRYPT_SHA256_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0); }
            ~Provider() { if (handle_) BCryptCloseAlgorithmProvider(handle_, 0); }
        };
        CngSha256Api api_;
        BCRYPT_HASH_HANDLE handle_ = nullptr;
        bool failed_ = false;
    };
}
