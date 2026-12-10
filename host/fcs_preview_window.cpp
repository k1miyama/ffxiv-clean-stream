#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "fcs_controller.hpp"
#include "fcs_preview_window.hpp"
#include "fcs_resources.hpp"

namespace fcs::host {
namespace {

constexpr wchar_t PREVIEW_CLASS_NAME[] = L"FcsPreviewWindow";
constexpr wchar_t PREVIEW_SURFACE_CLASS_NAME[] = L"FcsPreviewSurface";
constexpr DWORD PREVIEW_STYLE =
    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
constexpr int PREVIEW_SURFACE = 1;
constexpr UINT_PTR RESIZE_TIMER = 2;

void LayoutPreviewSurface(HWND window) {
    HWND surface = GetDlgItem(window, PREVIEW_SURFACE);
    if (!surface) return;
    RECT client{};
    GetClientRect(window, &client);
    const UINT nativeWidth = static_cast<UINT>(reinterpret_cast<UINT_PTR>(
        GetPropW(window, L"FcsNativeWidth")));
    const UINT nativeHeight = static_cast<UINT>(reinterpret_cast<UINT_PTR>(
        GetPropW(window, L"FcsNativeHeight")));
    int width = client.right;
    int height = client.bottom;
    if (nativeWidth && nativeHeight && width > 0 && height > 0) {
        if (static_cast<UINT64>(width) * nativeHeight >
            static_cast<UINT64>(height) * nativeWidth) {
            width = static_cast<int>(static_cast<UINT64>(height) * nativeWidth /
                                     nativeHeight);
        } else {
            height = static_cast<int>(static_cast<UINT64>(width) * nativeHeight /
                                      nativeWidth);
        }
    }
    SetWindowPos(surface, nullptr, (client.right - width) / 2,
                 (client.bottom - height) / 2, width > 0 ? width : 1,
                 height > 0 ? height : 1, SWP_NOACTIVATE | SWP_NOZORDER);
    InvalidateRect(window, nullptr, FALSE);
}

class ScopedPreviewDpiAwareness final {
public:
    ScopedPreviewDpiAwareness()
        : previous_(SetThreadDpiAwarenessContext(
              DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}

    ~ScopedPreviewDpiAwareness() {
        if (previous_) SetThreadDpiAwarenessContext(previous_);
    }

    ScopedPreviewDpiAwareness(const ScopedPreviewDpiAwareness&) = delete;
    ScopedPreviewDpiAwareness& operator=(
        const ScopedPreviewDpiAwareness&) = delete;

private:
    DPI_AWARENESS_CONTEXT previous_ = nullptr;
};

bool AdjustPreviewRect(RECT& rect, DWORD style, DWORD extendedStyle,
                       UINT dpi) {
    return AdjustWindowRectExForDpi(
               &rect, style, FALSE, extendedStyle, dpi) != FALSE;
}

bool ResizePreviewWindowClientAtDpi(
    HWND window, UINT width, UINT height, UINT dpi,
    const RECT* suggestedPosition) {
    if (!window || !IsWindow(window) || !dpi || !width || !height ||
        width > 16384 || height > 16384) {
        return false;
    }

    ScopedPreviewDpiAwareness dpiScope;
    const DWORD style = static_cast<DWORD>(
        GetWindowLongPtrW(window, GWL_STYLE));
    const DWORD extendedStyle = static_cast<DWORD>(
        GetWindowLongPtrW(window, GWL_EXSTYLE));
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (!AdjustPreviewRect(rect, style, extendedStyle, dpi)) return false;

    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    int x = 0;
    int y = 0;
    if (suggestedPosition) {
        x = suggestedPosition->left;
        y = suggestedPosition->top;
    } else {
        flags |= SWP_NOMOVE;
    }
    return SetWindowPos(window, nullptr, x, y, rect.right - rect.left,
                        rect.bottom - rect.top, flags) != FALSE;
}

HostController* ControllerForWindow(HWND window) {
    return reinterpret_cast<HostController*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
}

bool BindController(HWND window, LPARAM lParam) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
    auto* controller = static_cast<HostController*>(create->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(controller));
    return controller != nullptr;
}

LRESULT CALLBACK PreviewSurfaceProc(HWND window, UINT message, WPARAM wParam,
                                    LPARAM lParam) {
    if (message == WM_NCCREATE && !BindController(window, lParam)) return FALSE;
    HostController* controller = ControllerForWindow(window);
    switch (message) {
    case WM_ERASEBKGND:
        // Once D3D owns this surface, GDI must not paint over its last frame
        // during a resize or while capture is paused.
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        if (!controller || !controller->HasPreviewDevice()) {
            RECT rect{};
            GetClientRect(window, &rect);
            FillRect(dc, &rect,
                     static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(210, 210, 210));
            const HGDIOBJ previousFont =
                SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
            const UiLanguage language = controller
                ? controller->Language() : UiLanguage::English;
            DrawTextW(dc, UiText(language, L"Waiting for a clean FFXIV frame..."),
                      -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, previousFont);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
    if (message == WM_NCCREATE && !BindController(window, lParam)) {
        return FALSE;
    }

    HostController* controller = ControllerForWindow(window);
    switch (message) {
    case WM_CREATE: {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        if (!CreateWindowExW(0, PREVIEW_SURFACE_CLASS_NAME, L"", WS_CHILD | WS_VISIBLE,
                0, 0, 1, 1, window, reinterpret_cast<HMENU>(PREVIEW_SURFACE),
                create->hInstance, controller)) return -1;
        LayoutPreviewSurface(window);
        return 0;
    }
    case WM_ERASEBKGND:
        // Clear the letterbox without ever rescaling the native GPU buffers.
        {
            RECT client{};
            GetClientRect(window, &client);
            FillRect(reinterpret_cast<HDC>(wParam), &client,
                     static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        }
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        {
            RECT rect{};
            GetClientRect(window, &rect);
            FillRect(dc, &rect,
                     static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            if (!controller || !controller->HasPreviewDevice()) {
                InvalidateRect(GetDlgItem(window, PREVIEW_SURFACE), nullptr, FALSE);
            }
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_CLOSE:
        if (controller) {
            controller->EndCapture();
        } else {
            DestroyWindow(window);
        }
        return 0;
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SIZE:
        LayoutPreviewSurface(window);
        if (controller && wParam != SIZE_MINIMIZED) {
            controller->OnPreviewWindowResized(window, LOWORD(lParam), HIWORD(lParam));
        }
        return 0;
    case WM_GETMINMAXINFO: {
        // The share source may be larger than this monitor's work area.
        // Windows' default tracking limit otherwise silently clips native
        // 1440p/4K clients by the title bar and borders.
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMaxTrackSize.x = 32767;
        limits->ptMaxTrackSize.y = 32767;
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        // Windows runs its own message loop during interactive resizing.
        SetTimer(window, RESIZE_TIMER, 1, nullptr);
        return 0;
    case WM_EXITSIZEMOVE:
        KillTimer(window, RESIZE_TIMER);
        return 0;
    case WM_TIMER:
        if (controller && wParam == RESIZE_TIMER) controller->Tick();
        return 0;
    case WM_NCDESTROY:
        RemovePropW(window, L"FcsNativeWidth");
        RemovePropW(window, L"FcsNativeHeight");
        if (controller) controller->OnPreviewWindowDestroyed(window);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool RegisterPreviewWindowClass(HINSTANCE instance) {
    WNDCLASSEXW surfaceClass{};
    surfaceClass.cbSize = sizeof(surfaceClass);
    surfaceClass.lpfnWndProc = PreviewSurfaceProc;
    surfaceClass.hInstance = instance;
    surfaceClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    surfaceClass.lpszClassName = PREVIEW_SURFACE_CLASS_NAME;
    if (!RegisterClassExW(&surfaceClass) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(FCS_APP_ICON));
    windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance,
        MAKEINTRESOURCEW(FCS_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground =
        static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    windowClass.lpszClassName = PREVIEW_CLASS_NAME;
    if (RegisterClassExW(&windowClass)) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

} // namespace

HWND CreatePreviewWindow(HINSTANCE instance, HostController& controller) {
    ScopedPreviewDpiAwareness dpiScope;
    if (!RegisterPreviewWindowClass(instance)) {
        return nullptr;
    }

    RECT rect{0, 0, 1280, 720};
    if (!AdjustPreviewRect(rect, PREVIEW_STYLE, 0, GetDpiForSystem())) {
        return nullptr;
    }

    HWND window = CreateWindowExW(
        0, PREVIEW_CLASS_NAME, L"FFXIV Clean Stream", PREVIEW_STYLE,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
        rect.bottom - rect.top, nullptr, nullptr, instance, &controller);
    if (window) ResizePreviewWindowClient(window, 1280, 720);
    return window;
}

HWND PreviewSurfaceWindow(HWND window) {
    return GetDlgItem(window, PREVIEW_SURFACE);
}

void SetPreviewNativeSize(HWND window, UINT width, UINT height) {
    ScopedPreviewDpiAwareness dpiScope;
    SetPropW(window, L"FcsNativeWidth", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(width)));
    SetPropW(window, L"FcsNativeHeight", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(height)));
    LayoutPreviewSurface(window);
}

bool ResizePreviewWindowClient(HWND window, UINT width, UINT height) {
    if (!window || !IsWindow(window)) return false;
    if (IsZoomed(window)) ShowWindow(window, SW_RESTORE);
    return ResizePreviewWindowClientAtDpi(
        window, width, height, GetDpiForWindow(window), nullptr);
}

} // namespace fcs::host
