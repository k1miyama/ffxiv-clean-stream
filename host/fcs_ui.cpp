#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <wchar.h>

#include "fcs_controller.hpp"
#include "fcs_preview_window.hpp"
#include "fcs_ui.hpp"
#include "fcs_resources.hpp"

namespace fcs::host {
namespace {

constexpr int IDC_START = 1001;
constexpr int IDC_PAUSE = 1002;
constexpr int IDC_STATUS = 1004;
constexpr int IDC_END = 1005;
constexpr int IDC_COPY_ERROR = 1007;
constexpr int IDC_LANGUAGE = 1008;
constexpr int IDC_INTRO = 1009;
constexpr int IDC_AUTOMATIC_CAPTURE = 1010;
constexpr int IDC_WINDOW_SIZE = 1012;
constexpr int IDC_AUDIO_HEADING = 1013;
constexpr int IDC_AUDIO_APPS = 1014;
constexpr int IDC_AUDIO_REFRESH = 1015;
constexpr int IDC_AUDIO_HINT = 1016;
constexpr int IDC_AUDIO_STATUS = 1019;
constexpr int IDC_MUTE_LOCAL_PREVIEW = 1020;
constexpr int IDC_AUDIO_SETUP = 1021;
constexpr int IDC_SAVE_ERROR = 1022;
constexpr UINT_PTR STATUS_TIMER = 1;

HostController* ControllerForWindow(HWND window);

void UpdateWindowSizeOption(HWND window, HostController& controller) {
    HWND combo = GetDlgItem(window, IDC_WINDOW_SIZE);
    if (!SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) {
        SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(controller.WindowSize()), 0);
    }
}

void PopulateWindowSizes(HWND window, HostController& controller) {
    const wchar_t* labels[] = {
        L"Window: Match game", L"Window: 1920 × 1080",
        L"Window: 1280 × 720", L"Window: Custom",
    };
    HWND combo = GetDlgItem(window, IDC_WINDOW_SIZE);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const wchar_t* label : labels) {
        SendMessageW(combo, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(UiText(controller.Language(), label)));
    }
    UpdateWindowSizeOption(window, controller);
}

void UpdateAudioOptions(HWND window, HostController& controller) {
    SendDlgItemMessageW(window, IDC_MUTE_LOCAL_PREVIEW, BM_SETCHECK,
                        controller.LocalPreviewMuted() ? BST_CHECKED : BST_UNCHECKED, 0);
    ShowWindow(GetDlgItem(window, IDC_AUDIO_SETUP),
                controller.AudioSetupRequired() ? SW_SHOWNA : SW_HIDE);
}

void PopulateAudioControls(HWND window, HostController& controller) {
    SetPropW(window, L"FcsAudioPopulating", reinterpret_cast<HANDLE>(1));
    const UiLanguage language = controller.Language();
    HWND list = GetDlgItem(window, IDC_AUDIO_APPS);
    ListView_DeleteAllItems(list);
    const AudioAppList& apps = controller.AudioSources();
    for (UINT index = 0; index < apps.count; ++index) {
        const AudioAppSource& source = apps.items[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<wchar_t*>(source.game
            ? UiText(language, L"FFXIV (game)") : source.name);
        item.lParam = static_cast<LPARAM>(index);
        const int inserted = ListView_InsertItem(list, &item);
        if (inserted >= 0) ListView_SetCheckState(list, inserted, source.selected);
    }
    UpdateAudioOptions(window, controller);
    RemovePropW(window, L"FcsAudioPopulating");
}

void MoveControl(HWND window, int id, int x, int y, int width, int height) {
    SetWindowPos(GetDlgItem(window, id), nullptr, x, y, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

int WrappedTextHeight(HWND window, int id, int width) {
    HWND control = GetDlgItem(window, id);
    wchar_t text[1024]{};
    GetWindowTextW(control, text, _countof(text));
    HDC dc = GetDC(control);
    if (!dc) return 72;
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
    RECT bounds{0, 0, width, 0};
    DrawTextW(dc, text, -1, &bounds, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (previous) SelectObject(dc, previous);
    ReleaseDC(control, dc);
    return bounds.bottom - bounds.top;
}

void LayoutControls(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    constexpr int margin = 18;
    constexpr int gap = 12;
    const int width = client.right > 2 * margin ? client.right - 2 * margin : 1;
    const bool compact = client.bottom < 650;
    ShowWindow(GetDlgItem(window, IDC_INTRO), compact ? SW_HIDE : SW_SHOWNA);
    const int introHeight = WrappedTextHeight(window, IDC_INTRO, width);
    MoveControl(window, IDC_INTRO, margin, 58, width, introHeight);
    int y = compact ? 58 : 58 + introHeight + 12;
    const int columns = width >= 420 ? 3 : 2;
    const int buttonWidth = (width - (columns - 1) * gap) / columns;
    const int primaryButtons[] = {IDC_START, IDC_PAUSE, IDC_END};
    for (int index = 0; index < 3; ++index) {
        MoveControl(window, primaryButtons[index],
                    margin + (index % columns) * (buttonWidth + gap),
                    y + (index / columns) * 46, buttonWidth, 34);
    }
    y += ((3 + columns - 1) / columns) * 46;
    const int utilityWidth = (width - gap) / 2;
    const int reportButtonsWidth = utilityWidth + 12;
    const int errorButtonWidth = (reportButtonsWidth - gap) / 2;
    MoveControl(window, IDC_COPY_ERROR, margin, y, errorButtonWidth, 34);
    MoveControl(window, IDC_SAVE_ERROR, margin + errorButtonWidth + gap, y,
                reportButtonsWidth - errorButtonWidth - gap, 34);
    MoveControl(window, IDC_WINDOW_SIZE, margin + reportButtonsWidth + gap, y,
                width - reportButtonsWidth - gap, 170);
    y += 46 + 8;
    HostController* controller = ControllerForWindow(window);
    const UiLanguage language = controller ? controller->Language() : UiLanguage::English;
    SetDlgItemTextW(window, IDC_AUTOMATIC_CAPTURE, UiText(language,
        compact ? kAutomaticCaptureCompactText : kAutomaticCaptureText));
    const int automaticHeight = WrappedTextHeight(window, IDC_AUTOMATIC_CAPTURE, width);
    MoveControl(window, IDC_AUTOMATIC_CAPTURE, margin, y, width, automaticHeight);
    y += automaticHeight + 12;
    MoveControl(window, IDC_AUDIO_HEADING, margin, y + 4, width - 152, 24);
    MoveControl(window, IDC_AUDIO_REFRESH, margin + width - 140, y, 140, 30);
    y += 38;
    int audioListHeight = compact ? 96 : 112;
    if (client.bottom > 900) audioListHeight += (client.bottom - 900) / 3;
    if (audioListHeight > 200) audioListHeight = 200;
    MoveControl(window, IDC_AUDIO_APPS, margin, y, width, audioListHeight);
    ListView_SetColumnWidth(GetDlgItem(window, IDC_AUDIO_APPS), 0,
                            width - GetSystemMetrics(SM_CXVSCROLL) - 8);
    y += audioListHeight + 8;
    MoveControl(window, IDC_MUTE_LOCAL_PREVIEW, margin, y, utilityWidth, 30);
    MoveControl(window, IDC_AUDIO_SETUP, margin + utilityWidth + gap, y,
                utilityWidth, 30);
    y += 38;
    const int hintHeight = WrappedTextHeight(window, IDC_AUDIO_HINT, width);
    MoveControl(window, IDC_AUDIO_HINT, margin, y, width, hintHeight);
    y += hintHeight + 8;
    MoveControl(window, IDC_AUDIO_STATUS, margin, y, width, 48);
    y += 56;
    const int statusHeight = client.bottom - y - margin;
    MoveControl(window, IDC_STATUS, margin, y, width,
                statusHeight > 1 ? statusHeight : 1);
    InvalidateRect(window, nullptr, TRUE);
}

void ApplyLanguage(HWND window, HostController& controller) {
    const UiLanguage language = controller.Language();
    SetWindowTextW(window, UiText(language, kControlTitle));
    const struct { int id; const wchar_t* text; } labels[] = {
        {IDC_INTRO, kIntroText}, {IDC_START, L"Start / Resume"},
        {IDC_PAUSE, L"Pause capture"}, {IDC_END, L"End stream"},
        {IDC_AUTOMATIC_CAPTURE, kAutomaticCaptureText},
        {IDC_AUDIO_HEADING, L"Apps to share"},
        {IDC_AUDIO_REFRESH, L"Refresh apps"},
        {IDC_MUTE_LOCAL_PREVIEW, L"Mute local preview"},
        {IDC_AUDIO_SETUP, L"Set up stream audio"},
        {IDC_AUDIO_HINT, kAudioSelectionHint},
    };
    for (const auto& label : labels) {
        SetDlgItemTextW(window, label.id, UiText(language, label.text));
    }
    SendDlgItemMessageW(window, IDC_LANGUAGE, CB_SETCURSEL,
                        language == UiLanguage::SimplifiedChinese ? 1 : 0, 0);
    PopulateAudioControls(window, controller);
    PopulateWindowSizes(window, controller);
    LayoutControls(window);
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

LRESULT CALLBACK ControlWindowProc(HWND window, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
    if (message == WM_NCCREATE) {
        if (!BindController(window, lParam)) return FALSE;
    }
    HostController* controller = ControllerForWindow(window);
    switch (message) {
    case WM_CREATE: {
        const auto* create =
            reinterpret_cast<const CREATESTRUCTW*>(lParam);
        const HINSTANCE instance =
            static_cast<HINSTANCE>(create->hInstance);
        // YaHei UI includes Simplified Chinese glyphs and readable Latin text.
        // Windows supplies a fallback if that optional font is unavailable.
        HFONT font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH, L"Microsoft YaHei UI");
        if (font) SetPropW(window, L"FcsUiFont", font);
        else font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HWND languageLabel = CreateWindowExW(
            0, L"STATIC", L"Language / 语言", WS_CHILD | WS_VISIBLE,
            18, 20, 125, 24, window, nullptr, instance, nullptr);
        SendMessageW(languageLabel, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND languageCombo = CreateWindowExW(
            0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            148, 16, 190, 100, window, reinterpret_cast<HMENU>(IDC_LANGUAGE),
            instance, nullptr);
        SendMessageW(languageCombo, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SendMessageW(languageCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
        SendMessageW(languageCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"简体中文"));
        HWND intro = CreateWindowExW(
            0, L"STATIC", kIntroText,
            WS_CHILD | WS_VISIBLE, 18, 58, 644, 72, window, reinterpret_cast<HMENU>(IDC_INTRO),
            instance, nullptr);
        SendMessageW(intro, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND start = CreateWindowExW(
            0, L"BUTTON", L"Start / Resume",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 18, 140, 150, 34,
            window, reinterpret_cast<HMENU>(IDC_START), instance, nullptr);
        SendMessageW(start, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND pause = CreateWindowExW(
            0, L"BUTTON", L"Pause capture", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 180, 140,
            130, 34, window, reinterpret_cast<HMENU>(IDC_PAUSE), instance,
            nullptr);
        SendMessageW(pause, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND end = CreateWindowExW(
            0, L"BUTTON", L"End stream", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 322, 140,
            130, 34, window, reinterpret_cast<HMENU>(IDC_END), instance,
            nullptr);
        SendMessageW(end, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND copyError = CreateWindowExW(
            0, L"BUTTON", L"Copy error",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED, 464, 140, 198, 34, window,
            reinterpret_cast<HMENU>(IDC_COPY_ERROR), instance, nullptr);
        SendMessageW(copyError, WM_SETFONT,
                     reinterpret_cast<WPARAM>(font), TRUE);
        HWND saveError = CreateWindowExW(
            0, L"BUTTON", L"Save report",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED, 464, 140, 198, 34, window,
            reinterpret_cast<HMENU>(IDC_SAVE_ERROR), instance, nullptr);
        SendMessageW(saveError, WM_SETFONT,
                     reinterpret_cast<WPARAM>(font), TRUE);
        HWND windowSize = CreateWindowExW(
            0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            18, 184, 198, 170, window,
            reinterpret_cast<HMENU>(IDC_WINDOW_SIZE), instance, nullptr);
        SendMessageW(windowSize, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND automaticCapture = CreateWindowExW(
            0, L"STATIC", kAutomaticCaptureText, WS_CHILD | WS_VISIBLE,
            18, 196, 644, 48, window,
            reinterpret_cast<HMENU>(IDC_AUTOMATIC_CAPTURE), instance, nullptr);
        SendMessageW(automaticCapture, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        const struct { int id; const wchar_t* text; } audioLabels[] = {
            {IDC_AUDIO_HEADING, L"Apps to share"},
            {IDC_AUDIO_HINT, kAudioSelectionHint},
        };
        for (const auto& label : audioLabels) {
            HWND child = CreateWindowExW(0, L"STATIC", label.text,
                WS_CHILD | WS_VISIBLE, 18, 250, 644, 24, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(label.id)), instance, nullptr);
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        HWND audioRefresh = CreateWindowExW(0, L"BUTTON", L"Refresh apps",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 520, 310, 140, 30, window,
            reinterpret_cast<HMENU>(IDC_AUDIO_REFRESH), instance, nullptr);
        SendMessageW(audioRefresh, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND audioApps = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER |
                LVS_SHOWSELALWAYS,
            18, 350, 644, 112, window, reinterpret_cast<HMENU>(IDC_AUDIO_APPS),
            instance, nullptr);
        SendMessageW(audioApps, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        ListView_SetExtendedListViewStyle(audioApps,
            LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW column{};
        column.mask = LVCF_WIDTH;
        column.cx = 620;
        ListView_InsertColumn(audioApps, 0, &column);
        HWND localMute = CreateWindowExW(0, L"BUTTON", L"Mute local preview",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            18, 470, 310, 30, window, reinterpret_cast<HMENU>(IDC_MUTE_LOCAL_PREVIEW),
            instance, nullptr);
        SendMessageW(localMute, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND audioSetup = CreateWindowExW(0, L"BUTTON", L"Set up stream audio",
            WS_CHILD | WS_TABSTOP, 340, 470, 310, 30, window,
            reinterpret_cast<HMENU>(IDC_AUDIO_SETUP), instance, nullptr);
        SendMessageW(audioSetup, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND audioStatus = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            18, 490, 644, 48, window, reinterpret_cast<HMENU>(IDC_AUDIO_STATUS),
            instance, nullptr);
        SendMessageW(audioStatus, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        HWND statusLabel = CreateWindowExW(
            0, L"EDIT",
            kInitialStatus,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            18, 258, 644, 214, window,
            reinterpret_cast<HMENU>(IDC_STATUS), instance, nullptr);
        SendMessageW(statusLabel, WM_SETFONT,
                     reinterpret_cast<WPARAM>(font), TRUE);
        if (controller) {
            controller->BindControls(statusLabel, copyError, saveError);
            controller->BindAudioControls(audioStatus);
            controller->RefreshAudioSources();
            ApplyLanguage(window, *controller);
        }
        SetTimer(window, STATUS_TIMER, 100, nullptr);
        return 0;
    }
    case WM_COMMAND:
        if (!controller) return 0;
        if (LOWORD(wParam) == IDC_LANGUAGE &&
            HIWORD(wParam) == CBN_SELCHANGE) {
            const LRESULT selection = SendDlgItemMessageW(
                window, IDC_LANGUAGE, CB_GETCURSEL, 0, 0);
            if (selection == 0 || selection == 1) {
                controller->SetLanguage(selection == 1
                    ? UiLanguage::SimplifiedChinese : UiLanguage::English);
                ApplyLanguage(window, *controller);
                SaveUiLanguage(controller->Language());
            }
        }
        if (LOWORD(wParam) == IDC_START) {
            controller->StartCapture();
            PopulateAudioControls(window, *controller);
        }
        if (LOWORD(wParam) == IDC_PAUSE) {
            controller->PauseCapture();
        }
        if (LOWORD(wParam) == IDC_END) {
            controller->EndCapture();
        }
        if (LOWORD(wParam) == IDC_WINDOW_SIZE && HIWORD(wParam) == CBN_SELCHANGE) {
            const LRESULT selection = SendDlgItemMessageW(
                window, IDC_WINDOW_SIZE, CB_GETCURSEL, 0, 0);
            if (selection >= 0 && selection <= static_cast<LRESULT>(PreviewWindowSize::Custom)) {
                controller->SetWindowSize(static_cast<PreviewWindowSize>(selection));
            }
            UpdateWindowSizeOption(window, *controller);
        }
        if (LOWORD(wParam) == IDC_COPY_ERROR &&
            HIWORD(wParam) == BN_CLICKED) {
            controller->CopyErrorToClipboard();
        }
        if (LOWORD(wParam) == IDC_SAVE_ERROR && HIWORD(wParam) == BN_CLICKED) {
            controller->SaveReportToFile();
        }
        if (LOWORD(wParam) == IDC_AUDIO_REFRESH && HIWORD(wParam) == BN_CLICKED) {
            controller->RefreshAudioSources();
            PopulateAudioControls(window, *controller);
        }
        if (LOWORD(wParam) == IDC_MUTE_LOCAL_PREVIEW && HIWORD(wParam) == BN_CLICKED) {
            controller->SetLocalPreviewMuted(SendDlgItemMessageW(
                window, IDC_MUTE_LOCAL_PREVIEW, BM_GETCHECK, 0, 0) == BST_CHECKED);
            UpdateAudioOptions(window, *controller);
        }
        if (LOWORD(wParam) == IDC_AUDIO_SETUP && HIWORD(wParam) == BN_CLICKED) {
            controller->OpenAudioSetup();
        }
        return 0;
    case WM_NOTIFY: {
        const auto* notification = reinterpret_cast<const NMHDR*>(lParam);
        if (!controller || !notification || notification->idFrom != IDC_AUDIO_APPS ||
            notification->code != LVN_ITEMCHANGED ||
            GetPropW(window, L"FcsAudioPopulating")) return 0;
        const auto* changed = reinterpret_cast<const NMLISTVIEW*>(lParam);
        if (changed->iItem < 0 || !(changed->uChanged & LVIF_STATE) ||
            !((changed->uOldState ^ changed->uNewState) & LVIS_STATEIMAGEMASK)) return 0;
        LVITEMW item{};
        item.mask = LVIF_PARAM;
        item.iItem = changed->iItem;
        if (!ListView_GetItem(notification->hwndFrom, &item)) return 0;
        const UINT index = static_cast<UINT>(item.lParam);
        const bool selected = ((changed->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
        if (!controller->SetAudioSourceSelected(index, selected)) {
            const AudioAppList& apps = controller->AudioSources();
            SetPropW(window, L"FcsAudioPopulating", reinterpret_cast<HANDLE>(1));
            if (index < apps.count) {
                ListView_SetCheckState(notification->hwndFrom, changed->iItem,
                                       apps.items[index].selected);
            }
            RemovePropW(window, L"FcsAudioPopulating");
        }
        return 0;
    }
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) LayoutControls(window);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT minimum{0, 0, 480, 580};
        AdjustWindowRectEx(&minimum,
            static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
            static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
        limits->ptMinTrackSize.x = minimum.right - minimum.left;
        limits->ptMinTrackSize.y = minimum.bottom - minimum.top;
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        // Interactive resizing runs a nested Windows message loop, outside
        // the frame-event wait in WinMain. Keep the preview moving there too.
        SetTimer(window, STATUS_TIMER, 1, nullptr);
        return 0;
    case WM_EXITSIZEMOVE:
        SetTimer(window, STATUS_TIMER, 100, nullptr);
        return 0;
    case WM_TIMER:
        if (controller && wParam == STATUS_TIMER) {
            controller->Tick();
            UpdateWindowSizeOption(window, *controller);
            UpdateAudioOptions(window, *controller);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(window, STATUS_TIMER);
        if (controller) controller->Shutdown();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (HANDLE font = RemovePropW(window, L"FcsUiFont")) DeleteObject(font);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

bool CreateHostWindows(HINSTANCE instance, int showCommand,
                       HostController& controller) {
    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_LISTVIEW_CLASSES;
    if (!InitCommonControlsEx(&commonControls)) return false;
    WNDCLASSEXW controlClass{};
    controlClass.cbSize = sizeof(controlClass);
    controlClass.lpfnWndProc = ControlWindowProc;
    controlClass.hInstance = instance;
    controlClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(FCS_APP_ICON));
    controlClass.hIconSm = static_cast<HICON>(LoadImageW(instance,
        MAKEINTRESOURCEW(FCS_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    controlClass.hCursor =
        LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    controlClass.hbrBackground =
        reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    controlClass.lpszClassName = L"FcsControlWindow";
    RegisterClassExW(&controlClass);

    HWND previewWindow = CreatePreviewWindow(instance, controller);
    controller.BindPreviewWindow(previewWindow);
    constexpr DWORD controlStyle =
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT bounds{0, 0, 680, 680};
    AdjustWindowRectEx(&bounds, controlStyle, FALSE, 0);
    RECT workArea{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        RECT minimum{0, 0, 480, 580};
        AdjustWindowRectEx(&minimum, controlStyle, FALSE, 0);
        const LONG availableWidth = workArea.right - workArea.left - 32;
        const LONG availableHeight = workArea.bottom - workArea.top - 32;
        const LONG minimumWidth = minimum.right - minimum.left;
        const LONG minimumHeight = minimum.bottom - minimum.top;
        const LONG initialWidth = bounds.right - bounds.left;
        const LONG initialHeight = bounds.bottom - bounds.top;
        if (initialWidth > availableWidth) {
            bounds.right = bounds.left +
                (availableWidth > minimumWidth ? availableWidth : minimumWidth);
        }
        if (initialHeight > availableHeight) {
            bounds.bottom = bounds.top +
                (availableHeight > minimumHeight ? availableHeight : minimumHeight);
        }
    }
    HWND controlWindow = CreateWindowExW(
        0, L"FcsControlWindow",
        UiText(controller.Language(), kControlTitle), controlStyle,
        CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left,
        bounds.bottom - bounds.top, nullptr, nullptr, instance,
        &controller);
    if (!previewWindow || !controlWindow) {
        if (controlWindow) DestroyWindow(controlWindow);
        if (previewWindow) DestroyWindow(previewWindow);
        return false;
    }
    ShowWindow(controlWindow, showCommand);
    UpdateWindow(controlWindow);
    return true;
}

} // namespace fcs::host
