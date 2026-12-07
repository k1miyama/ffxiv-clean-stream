#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace fcs::host {

// The launcher owns optional local playback; the child owns the shareable
// preview and stream audio. Discord's process-tree capture must never include
// local monitoring, otherwise enabling it would double the stream audio.
// Returns true for a child launch handled by this bridge. The default launch
// runs the child and local monitor, returns false, and fills exitCode.
bool EnterStreamHostOrRunLauncher(HINSTANCE instance, int showCommand,
                                 int& exitCode);
void CloseLocalMonitorBridge();
HANDLE LocalMonitorLauncherProcess();

bool IsLocalPreviewMuted();
void SetLocalPreviewMuted(bool muted);
HRESULT LocalPreviewError();
void PublishLocalPreview(const float* stereoSamples, UINT frames);
void RequestStreamAudioSetup();

} // namespace fcs::host
