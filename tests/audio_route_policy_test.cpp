#include "../host/fcs_audio_route_policy.hpp"
#include <stdio.h>

using namespace fcs::host;

int main() {
    AudioOutputList outputs;
    wchar_t chosen[kAudioEndpointIdChars]{};
    outputs.count = 2;
    wcsncpy_s(outputs.items[0].id, L"headphones", _TRUNCATE);
    outputs.items[0].defaultOutput = true;
    wcsncpy_s(outputs.items[1].id, L"unrelated-virtual-device", _TRUNCATE);
    if (SelectStreamAudioEndpoint(outputs, chosen, _countof(chosen)) !=
            HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || chosen[0]) return 1;
    if (IsSupportedStreamComponent(L"Dubbing AI Virtual Device", L"Speakers", L"Dubbing AI Speaker") ||
        IsSupportedStreamComponent(L"NVIDIA High Definition Audio", L"CABLE Input", L"Monitor") ||
        IsSupportedStreamComponent(L"NVIDIA High Definition Audio", L"CABLE Input", L"CABLE Input (VB-Audio Virtual Cable)") ||
        IsSupportedStreamComponent(nullptr, L"Speakers", L"CABLE Input (VB-Audio Virtual Cable)") ||
        IsSupportedStreamComponent(L"VB-Audio Point", L"CABLE-A Input", L"Other cable") ||
        !IsSupportedStreamComponent(L"VB-Audio Point", L"CABLE Input", L"Renamed stream device") ||
        !IsSupportedStreamComponent(nullptr, nullptr, L"CABLE Input (VB-Audio Virtual Cable)")) return 2;
    outputs.count = 4;
    wcsncpy_s(outputs.items[2].id, L"stereo-stream", _TRUNCATE);
    outputs.items[2].streamComponent = true;
    outputs.items[2].stereoStreamComponent = true;
    wcsncpy_s(outputs.items[3].id, L"16-channel-stream", _TRUNCATE);
    outputs.items[3].streamComponent = true;
    if (FAILED(SelectStreamAudioEndpoint(outputs, chosen, _countof(chosen))) ||
        wcscmp(chosen, L"stereo-stream") != 0) return 3;
    outputs.items[2].defaultOutput = true;
    if (SelectStreamAudioEndpoint(outputs, chosen, _countof(chosen)) !=
            HRESULT_FROM_WIN32(ERROR_BAD_CONFIGURATION) || chosen[0]) return 4;
    outputs.items[2].defaultOutput = false;
    if (SelectStreamAudioEndpoint(outputs, chosen, 2) !=
            HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) || chosen[0]) return 5;
    outputs.error = E_ACCESSDENIED;
    if (SelectStreamAudioEndpoint(outputs, chosen, _countof(chosen)) != E_ACCESSDENIED) return 6;
    puts("PASS: automatic stream routing never borrows listening/unrelated outputs and keeps stereo preference after renaming");
    return 0;
}
