#pragma once

#include "fcs_audio.hpp"
#include <wchar.h>

namespace fcs::host {

inline bool IsSupportedStreamComponent(const wchar_t* vendor,
                                        const wchar_t* description,
                                        const wchar_t* friendlyName) {
    const bool correctVendor = vendor &&
        (_wcsicmp(vendor, L"VB-Audio Virtual Cable") == 0 ||
         _wcsicmp(vendor, L"VB-Audio Point") == 0);
    const bool correctPin = description &&
        (_wcsicmp(description, L"CABLE Input") == 0 ||
         _wcsicmp(description, L"CABLE In 16 Ch") == 0);
    if ((vendor && vendor[0] && !correctVendor) ||
        (description && description[0] && !correctPin)) return false;
    return (correctVendor && correctPin) || (friendlyName &&
        _wcsicmp(friendlyName, L"CABLE Input (VB-Audio Virtual Cable)") == 0);
}

inline HRESULT SelectStreamAudioEndpoint(const AudioOutputList& outputs,
                                          wchar_t* id, UINT idChars) {
    if (!id || !idChars) return E_INVALIDARG;
    id[0] = L'\0';
    if (FAILED(outputs.error)) return outputs.error;
    int chosen = -1;
    for (UINT index = 0; index < outputs.count; ++index) {
        const auto& output = outputs.items[index];
        if (!output.streamComponent) continue;
        if (output.defaultOutput) return HRESULT_FROM_WIN32(ERROR_BAD_CONFIGURATION);
        if (chosen < 0 || output.stereoStreamComponent) chosen = static_cast<int>(index);
    }
    if (chosen < 0) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (wcslen(outputs.items[chosen].id) >= idChars) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    wcsncpy_s(id, idChars, outputs.items[chosen].id, _TRUNCATE);
    return S_OK;
}

} // namespace fcs::host
