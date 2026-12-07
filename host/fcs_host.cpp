#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "fcs_controller.hpp"
#include "fcs_ui.hpp"

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand) {
    using fcs::host::UiText;
    const auto language = fcs::host::LoadUiLanguage();
    // A capture session has one controller/consumer. Two controller processes
    // would otherwise race over the bidirectional resource handshake and the
    // keyed-mutex ring, so exclude them before either can claim an IPC page.
    // Keep the singleton name stable across protocol revisions so an older
    // controller cannot race a newer one against the same game process.
    HANDLE singleton =
        CreateMutexW(nullptr, FALSE, L"Local\\FCS3.Controller.Singleton");
    if (!singleton) {
        MessageBoxW(
            nullptr,
            UiText(language, L"FFXIV Clean Stream could not reserve its controller session."),
            L"FFXIV Clean Stream", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, UiText(language, L"FFXIV Clean Stream is already running."),
                    L"FFXIV Clean Stream", MB_OK | MB_ICONINFORMATION);
        CloseHandle(singleton);
        return 0;
    }

    SetProcessDPIAware();
    fcs::host::HostController controller(instance);
    controller.SetLanguage(language);
    if (!fcs::host::CreateHostWindows(instance, showCommand, controller)) {
        CloseHandle(singleton);
        return 1;
    }

    MSG message{};
    bool running = true;
    while (running) {
        // Wake on the producer's frame event instead of a 16 ms polling timer.
        // All GPU and window operations remain on this UI thread.
        HANDLE frameEvent = controller.FrameEvent();
        const DWORD count = frameEvent ? 1 : 0;
        const DWORD timeout = controller.HasPendingGpuWork() ? 1 : INFINITE;
        const DWORD ready = MsgWaitForMultipleObjectsEx(
            count, count ? &frameEvent : nullptr, timeout,
            QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_FAILED) break;
        if ((count && ready == WAIT_OBJECT_0) || ready == WAIT_TIMEOUT) {
            controller.Tick();
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    const int exitCode = static_cast<int>(message.wParam);
    CloseHandle(singleton);
    return exitCode;
}
