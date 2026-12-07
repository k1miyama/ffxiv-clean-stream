#include "fcs_controller.hpp"
#include "fcs_local_monitor.hpp"
#include <wchar.h>

namespace fcs::host {

void HostController::BindAudioControls(HWND audioStatusLabel) {
    audioStatusLabel_ = audioStatusLabel;
    UpdateAudioStatus();
}

void HostController::RefreshAudioSources() {
    const AudioAppList previous = audioSources_;
    EnumerateAudioApps(audioSources_);
    wchar_t endpoint[kAudioEndpointIdChars]{};
    audioRouteError_ = ResolveStreamAudioEndpoint(endpoint, _countof(endpoint));
    audioSetupRequired_ = audioRouteError_ == HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    for (UINT index = 0; index < audioSources_.count; ++index) {
        auto& current = audioSources_.items[index];
        current.selected = current.game && previous.count == 0;
        for (UINT old = 0; old < previous.count; ++old) {
            const auto& saved = previous.items[old];
            if ((current.game && saved.game) ||
                (!current.game && !saved.game &&
                 current.process.pid == saved.process.pid &&
                 current.process.creationTime == saved.process.creationTime)) {
                current.selected = saved.selected;
                break;
            }
        }
    }
    if (audioRequested_) RestartAudio();
    UpdateAudioStatus();
}

bool HostController::SetAudioSourceSelected(UINT index, bool selected) {
    if (index >= audioSources_.count || shuttingDown_) return false;
    if (audioSources_.items[index].selected == selected) return true;
    UINT count = 0;
    for (UINT slot = 0; slot < audioSources_.count; ++slot) {
        if (audioSources_.items[slot].selected) ++count;
    }
    if (selected && count >= kMaxAudioInputs) return false;
    audioSources_.items[index].selected = selected;
    audioConfigError_ = S_OK;
    if (audioRequested_) RestartAudio();
    UpdateAudioStatus();
    return true;
}

bool HostController::LocalPreviewMuted() const {
    return IsLocalPreviewMuted();
}

void HostController::SetLocalPreviewMuted(bool muted) {
    if (shuttingDown_) return;
    // This flag belongs to the launcher outside the captured process tree.
    // Do not restart, mute, or change the gain of the stream audio session.
    fcs::host::SetLocalPreviewMuted(muted);
    UpdateAudioStatus();
}

void HostController::OpenAudioSetup() {
    if (shuttingDown_) return;
    // Open setup from the launcher, so a newly launched browser can never
    // become part of Discord's captured preview-process tree.
    RequestStreamAudioSetup();
}

void HostController::StopAudio() {
    audioRequested_ = false;
    audioStarted_ = false;
    audio_.Stop();
    audioConfigError_ = S_OK;
    UpdateAudioStatus();
}

void HostController::RestartAudio() {
    audio_.Stop();
    audioStarted_ = true;
    audioConfigError_ = S_OK;
    if (!audioRequested_ || !HasPreviewWindow()) return;
    FcsIpcV1* ipc = session_.Data();
    if (!ipc || ipc->state != FCS_STATE_STREAMING || ipc->stopRequested) {
        audioStarted_ = false;
        return;
    }
    AudioProcess processes[kMaxAudioInputs]{};
    UINT count = 0;
    for (UINT index = 0; index < audioSources_.count; ++index) {
        const auto& source = audioSources_.items[index];
        if (!source.selected) continue;
        AudioProcess process = source.process;
        if (source.game && !ReadAudioProcessIdentity(session_.TargetPid(), process)) {
            audioConfigError_ = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            break;
        }
        bool duplicate = false;
        for (UINT previous = 0; previous < count; ++previous) {
            if (processes[previous].pid == process.pid &&
                processes[previous].creationTime == process.creationTime) duplicate = true;
        }
        if (duplicate) continue;
        if (!process.pid || !process.creationTime || count >= kMaxAudioInputs) {
            audioConfigError_ = E_INVALIDARG;
            break;
        }
        processes[count++] = process;
    }
    if (SUCCEEDED(audioConfigError_) && count) {
        wchar_t endpoint[kAudioEndpointIdChars]{};
        audioRouteError_ = ResolveStreamAudioEndpoint(endpoint, _countof(endpoint));
        audioConfigError_ = audioRouteError_;
        audioSetupRequired_ = audioRouteError_ == HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (SUCCEEDED(audioConfigError_)) {
            audioConfigError_ = audio_.Start(processes, count, endpoint);
        }
    }
}

void HostController::UpdateAudioStatus() {
    UINT selected = 0;
    for (UINT index = 0; index < audioSources_.count; ++index) {
        if (audioSources_.items[index].selected) ++selected;
    }
    const AudioSnapshot snapshot = audio_.Snapshot();
    HRESULT error = FAILED(audioConfigError_) ? audioConfigError_ :
        (snapshot.state == AudioState::Error ? snapshot.error : S_OK);
    if (selected && SUCCEEDED(error)) error = audioRouteError_;
    if (!audioRequested_) {
        if (FAILED(audioSources_.error)) error = audioSources_.error;
    }
    wchar_t text[512]{};
    audioErrorText_[0] = L'\0';
    if (!selected && SUCCEEDED(error)) {
        wcsncpy_s(text, UiText(language_, L"Audio off: no apps selected."), _TRUNCATE);
    } else if (audioSetupRequired_ && error == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
        wcsncpy_s(text, UiText(language_,
            L"One-time setup needed: click Set up stream audio, install VB-CABLE, then Refresh apps. "
            L"Keep your headphones as the Windows default."), _TRUNCATE);
    } else if (error == HRESULT_FROM_WIN32(ERROR_BAD_CONFIGURATION)) {
        wcsncpy_s(text, UiText(language_,
            L"Choose your headphones as the Windows default once. "
            L"VB-CABLE is reserved for stream audio."), _TRUNCATE);
        wcsncpy_s(audioErrorText_, text, _TRUNCATE);
    } else if (FAILED(error)) {
        _snwprintf_s(text, _countof(text), _TRUNCATE, UiText(language_,
            L"Audio error (0x%08lX). Check the selected apps and click Start / Resume to retry. "
            L"Per-app audio needs Windows build 20348 or newer."),
            static_cast<unsigned long>(error));
        wcsncpy_s(audioErrorText_, text, _TRUNCATE);
    } else if (!selected) {
        wcsncpy_s(text, UiText(language_, L"Audio off: no apps selected."), _TRUNCATE);
    } else if (!audioRequested_) {
        wcsncpy_s(text, UiText(language_,
            L"Audio selection ready. Starts with the clean preview."), _TRUNCATE);
    } else if (snapshot.state == AudioState::Streaming) {
        _snwprintf_s(text, _countof(text), _TRUNCATE, UiText(language_,
            L"Audio ready: %u apps. Mix level: %u%%. %s"),
            snapshot.activeInputs, snapshot.levelPermille / 10,
            UiText(language_, LocalPreviewMuted()
                ? L"Local preview muted; stream audio stays on."
                : (FAILED(LocalPreviewError())
                    ? L"Local preview unavailable; stream audio stays on."
                    : L"Local preview on; stream audio stays on.")));
    } else {
        wcsncpy_s(text, UiText(language_, L"Preparing selected app audio..."), _TRUNCATE);
    }
    if (audioStatusLabel_) SetWindowTextW(audioStatusLabel_, text);
    RefreshStatusText();
}

} // namespace fcs::host
