#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

#include "fcs_audio_buffer.hpp"

namespace fcs::host::detail {

inline constexpr uint32_t kLocalMonitorMagic = 0x314d4346u; // "FCM1"
inline constexpr uint32_t kLocalMonitorVersion = 2;
inline constexpr wchar_t kStreamHostArgument[] = L"--stream-host";

// Both processes are the same executable. The PCM ring is protected by the
// inherited mutex; flags are atomic so muting never waits for the audio worker.
struct LocalMonitorProtocol {
    static void* operator new(size_t, void* storage) noexcept { return storage; }

    uint32_t magic = kLocalMonitorMagic;
    uint32_t version = kLocalMonitorVersion;
    uint32_t bytes = sizeof(LocalMonitorProtocol);
    DWORD launcherPid = 0;
    DWORD streamHostPid = 0;
    ULONGLONG launcherCreationTime = 0;
    volatile LONG muted = TRUE;
    volatile LONG error = S_OK;
    volatile LONG closing = FALSE;
    volatile LONG setupRequested = FALSE;
    volatile LONG generation = 0;
    LONG ringGeneration = 0;
    AudioFrameRing frames;
};

inline bool IsLocalMonitorProtocolValid(const LocalMonitorProtocol& page) {
    return page.magic == kLocalMonitorMagic && page.version == kLocalMonitorVersion &&
           page.bytes == sizeof(LocalMonitorProtocol) && page.launcherPid && page.streamHostPid;
}

inline void SetLocalMonitorMutedFlag(LocalMonitorProtocol& page, bool muted) {
    InterlockedExchange(&page.muted, muted ? TRUE : FALSE);
    InterlockedIncrement(&page.generation);
}

inline void RequestLocalMonitorSetup(LocalMonitorProtocol& page) {
    InterlockedExchange(&page.setupRequested, TRUE);
}

inline bool TakeLocalMonitorSetupRequest(LocalMonitorProtocol& page) {
    return InterlockedExchange(&page.setupRequested, FALSE) != FALSE;
}

// The following three helpers require ownership of the shared mutex.
inline void SyncLocalMonitorGeneration(LocalMonitorProtocol& page) {
    const LONG generation = InterlockedCompareExchange(&page.generation, 0, 0);
    if (page.ringGeneration != generation) {
        page.frames.Reset();
        page.ringGeneration = generation;
    }
}

inline UINT QueueLocalMonitorFrames(LocalMonitorProtocol& page,
                                    const float* samples, UINT frames) {
    SyncLocalMonitorGeneration(page);
    if (page.muted || page.closing) return 0;
    return page.frames.Push(samples, frames);
}

inline UINT ReadLocalMonitorFrames(LocalMonitorProtocol& page, float* samples, UINT frames) {
    if (!samples) return 0;
    ZeroMemory(samples, static_cast<SIZE_T>(frames) * 2 * sizeof(float));
    SyncLocalMonitorGeneration(page);
    if (page.muted || page.closing) return 0;
    return page.frames.MixAdd(samples, frames);
}

} // namespace fcs::host::detail
