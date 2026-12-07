#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace fcs::host {

inline constexpr UINT kMaxAudioInputs = 16;
inline constexpr UINT kMaxAudioApps = 64;
inline constexpr UINT kMaxAudioOutputs = 32;
inline constexpr UINT kAudioEndpointIdChars = 512;

struct AudioProcess {
    DWORD pid = 0;
    ULONGLONG creationTime = 0;
};

struct AudioAppSource {
    AudioProcess process{};
    wchar_t name[160]{};
    wchar_t imagePath[MAX_PATH]{};
    bool game = false;
    bool selected = false;
};

struct AudioAppList {
    AudioAppSource items[kMaxAudioApps]{};
    UINT count = 0;
    HRESULT error = S_OK;
};

struct AudioOutput {
    wchar_t id[kAudioEndpointIdChars]{};
    wchar_t name[160]{};
    bool defaultOutput = false;
    bool streamComponent = false;
    bool stereoStreamComponent = false;
};

struct AudioOutputList {
    AudioOutput items[kMaxAudioOutputs]{};
    UINT count = 0;
    HRESULT error = S_OK;
};

bool ReadAudioProcessIdentity(DWORD pid, AudioProcess& process);
HRESULT EnumerateAudioApps(AudioAppList& apps);
HRESULT EnumerateAudioOutputs(AudioOutputList& outputs);
// Find the supported stream-only component automatically. Never borrow a
// speaker/headset or another application's virtual audio device as a fallback.
HRESULT ResolveStreamAudioEndpoint(wchar_t* id, UINT idChars);
bool IsStreamAudioEndpoint(const wchar_t* id);

enum class AudioState : LONG { Stopped, Starting, Streaming, Error };

struct AudioSnapshot {
    AudioState state = AudioState::Stopped;
    HRESULT error = S_OK;
    UINT activeInputs = 0;
    UINT levelPermille = 0;
    ULONGLONG framesMixed = 0;
    ULONGLONG framesDropped = 0;
};

// Only selected application process trees are captured. PCM is relayed from
// this process to the automatically resolved stream render endpoint, where
// Discord can capture it as the preview application's sound.
class AudioMixer final {
public:
    AudioMixer() = default;
    ~AudioMixer();
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    HRESULT Start(const AudioProcess* processes, UINT count,
                  const wchar_t* outputEndpointId);
    void Stop();
    AudioSnapshot Snapshot() const;

private:
    struct State;
    static DWORD WINAPI Run(void* context);
    State* state_ = nullptr;
};

} // namespace fcs::host
