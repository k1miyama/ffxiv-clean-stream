#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace fcs::host {

class HostController;

HWND CreatePreviewWindow(HINSTANCE instance, HostController& controller);
HWND PreviewSurfaceWindow(HWND window);
void SetPreviewNativeSize(HWND window, UINT width, UINT height);
bool ResizePreviewWindowClient(HWND window, UINT width, UINT height);

} // namespace fcs::host
