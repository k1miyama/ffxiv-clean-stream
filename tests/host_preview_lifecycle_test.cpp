// Hidden-window regression for the controller-owned clean preview. The target
// discovery and injection functions are stubbed below, so this executable can
// never attach to FFXIV or another process.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <d3d11.h>
#include <winver.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "../host/fcs_controller.hpp"
#include "../host/fcs_com.hpp"
#include "../host/fcs_preview_window.hpp"
#include "../host/fcs_local_monitor.hpp"
#include "../host/fcs_target.hpp"
#include "../host/fcs_ui.hpp"

namespace {

LONG g_findTargetCalls = 0;
LONG g_injectCalls = 0;
LONG g_clipboardWrites = 0;
bool g_clipboardSucceeds = true;
HWND g_dummyTarget = nullptr;
HWND g_clipboardOwner = nullptr;
wchar_t g_clipboardText[32768]{};
LONG g_reportChooserCalls = 0;
HRESULT g_reportChooserResult = S_FALSE;
HWND g_reportChooserOwner = nullptr;
fcs::host::UiLanguage g_reportChooserLanguage = fcs::host::UiLanguage::English;
wchar_t g_reportDirectory[MAX_PATH]{};
wchar_t g_reportPath[MAX_PATH]{};
FcsIpcV1* g_reportAdvanceIpc = nullptr;
LARGE_INTEGER g_reportChooserExitQpc{};
constexpr DWORD kSpotifyPid = 424242;
constexpr DWORD kBrowserPid = 434343;
LONG g_audioStarts = 0;
LONG g_audioStops = 0;
LONG g_setupRequests = 0;
bool g_audioRunning = false;
HRESULT g_audioStartError = S_OK;
bool g_audioSetupAvailable = true;
HRESULT g_audioResolveError = S_OK;
bool g_gameAudioIdentityAvailable = true;
bool g_localPreviewMuted = true;
fcs::host::AudioProcess g_audioProcesses[fcs::host::kMaxAudioInputs]{};
UINT g_audioProcessCount = 0;
wchar_t g_audioOutput[512]{};

// Language changes exercise real persistence without reading or writing the
// user's preferences. Delete only the files/directories created by this test.
struct TemporaryLanguageSettings {
    wchar_t previous[32768]{};
    wchar_t directory[MAX_PATH]{};
    bool active = false;
    bool hadPrevious = false;

    bool Initialize() {
        hadPrevious = GetEnvironmentVariableW(L"LOCALAPPDATA", previous,
                                               _countof(previous)) != 0;
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(_countof(temp), temp);
        if (!length || length >= _countof(temp)) return false;
        if (swprintf_s(directory, L"%sFcsLanguageTest-%lu-%llu", temp,
                       GetCurrentProcessId(), GetTickCount64()) < 0 ||
            !CreateDirectoryW(directory, nullptr)) return false;
        active = SetEnvironmentVariableW(L"LOCALAPPDATA", directory) != FALSE;
        if (!active) RemoveDirectoryW(directory);
        return active;
    }

    ~TemporaryLanguageSettings() {
        if (!active) return;
        SetEnvironmentVariableW(L"LOCALAPPDATA", hadPrevious ? previous : nullptr);
        // This unique fixture directory also owns saved reports and any
        // sibling staging files created by the production file exporter.
        wchar_t pattern[MAX_PATH]{};
        swprintf_s(pattern, L"%s\\*", directory);
        WIN32_FIND_DATAW entry{};
        HANDLE files = FindFirstFileW(pattern, &entry);
        if (files != INVALID_HANDLE_VALUE) {
            do {
                if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                wchar_t report[MAX_PATH]{};
                swprintf_s(report, L"%s\\%s", directory, entry.cFileName);
                DeleteFileW(report);
            } while (FindNextFileW(files, &entry));
            FindClose(files);
        }
        wchar_t path[MAX_PATH]{};
        swprintf_s(path, L"%s\\FfxivCleanStream\\settings.ini", directory);
        DeleteFileW(path);
        swprintf_s(path, L"%s\\FfxivCleanStream", directory);
        RemoveDirectoryW(path);
        RemoveDirectoryW(directory);
    }
};

bool VerifyLocalization() {
    using namespace fcs::host;
    if (LanguageForWindowsUi(0x0804) != UiLanguage::SimplifiedChinese ||
        LanguageForWindowsUi(0x1004) != UiLanguage::SimplifiedChinese ||
        LanguageForWindowsUi(0x0004) != UiLanguage::SimplifiedChinese ||
        LanguageForWindowsUi(0x0404) != UiLanguage::English ||
        LanguageForWindowsUi(0x0c04) != UiLanguage::English ||
        LanguageForWindowsUi(0x0409) != UiLanguage::English ||
        LanguageForWindowsUi(0x0411) != UiLanguage::English ||
        LoadUiLanguage() != LanguageForWindowsUi(GetUserDefaultUILanguage()) ||
        !SaveUiLanguage(UiLanguage::SimplifiedChinese) ||
        LoadUiLanguage() != UiLanguage::SimplifiedChinese ||
        !SaveUiLanguage(UiLanguage::English) ||
        LoadUiLanguage() != UiLanguage::English) {
        wprintf(L"FAIL: UI language defaults or persistence\n");
        return false;
    }
    const struct { const wchar_t* english; const wchar_t* chinese; } messages[] = {
        {L"Could not get FFXIV's Direct3D 11 device.",
         L"无法读取游戏画面，请重新启动游戏后重试。"},
        {L"Cannot connect to FFXIV. Right-click this app and choose 'Run as administrator', then try again.",
         L"无法连接 FFXIV。请右键点击本应用，选择“以管理员身份运行”，然后重试。"},
        {L"All GPU-sharing paths failed. Game NT 0x80070001; game legacy 0x80070002; "
         L"host NT name 0x80070003; host NT handle 0x80070004; host legacy 0x80070005; "
         L"plain legacy 0x80070006.",
         L"所有 GPU 共享方式均失败。游戏 NT 0x80070001；游戏传统共享 0x80070002；"
         L"控制器 NT 名称 0x80070003；控制器 NT 句柄 0x80070004；"
         L"控制器传统共享 0x80070005；普通传统共享 0x80070006。"},
        {L"Shared capture setup failed at format selection (0x887A0004). "
         L"Source format 28 -> transport 87, 1920x1080, samples 4, bind flags 0x28.",
         L"共享捕获在格式选择阶段设置失败（0x887A0004）。源格式 28 → 传输格式 87，"
         L"1920×1080，采样数 4，绑定标志 0x28。"},
        {L"Unknown GPU error Ω.\r\n诊断信息。", L"Unknown GPU error Ω.\r\n诊断信息。"},
        {L"All GPU-sharing paths failed. Incomplete diagnostic.",
         L"All GPU-sharing paths failed. Incomplete diagnostic."},
    };
    for (const auto& message : messages) {
        wchar_t text[512]{};
        LocalizeDiagnostic(UiLanguage::SimplifiedChinese, message.english,
                           text, _countof(text));
        if (wcscmp(text, message.chinese) != 0) {
            wprintf(L"FAIL: translated diagnostic: %ls\n", text);
            return false;
        }
        LocalizeDiagnostic(UiLanguage::English, message.english, text, _countof(text));
        if (wcscmp(text, message.english) != 0) return false;
    }
    return true;
}

bool CaptureClipboardText(HWND owner, const wchar_t* text) {
    ++g_clipboardWrites;
    g_clipboardOwner = owner;
    wcsncpy_s(g_clipboardText,
              sizeof(g_clipboardText) / sizeof(g_clipboardText[0]),
              text ? text : L"", _TRUNCATE);
    return g_clipboardSucceeds && text && text[0];
}

HRESULT ChooseTestErrorReportPath(HWND owner, fcs::host::UiLanguage language,
                                 wchar_t* path, size_t pathChars) {
    ++g_reportChooserCalls;
    g_reportChooserOwner = owner;
    g_reportChooserLanguage = language;
    if (g_reportAdvanceIpc) {
        // A producer may keep publishing while the Save dialog runs its
        // nested message loop. The selected report must retain its snapshot.
        InterlockedAdd64(&g_reportAdvanceIpc->copiesSubmitted, 1000);
        InterlockedAdd64(&g_reportAdvanceIpc->presentCount, 1000);
        g_reportAdvanceIpc = nullptr;
    }
    const HRESULT result = g_reportChooserResult == S_OK
        ? (wcsncpy_s(path, pathChars, g_reportPath, _TRUNCATE) == 0 ? S_OK : E_INVALIDARG)
        : g_reportChooserResult;
    QueryPerformanceCounter(&g_reportChooserExitQpc);
    return result;
}

bool ReadUtf8Report(const wchar_t* path, wchar_t (&output)[32768]) {
    output[0] = L'\0';
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    BYTE* bytes = nullptr;
    bool valid = false;
    do {
        if (!GetFileSizeEx(file, &size) || size.QuadPart < 3 ||
            size.QuadPart > static_cast<LONGLONG>(sizeof(output) * 2 + 3)) break;
        bytes = static_cast<BYTE*>(HeapAlloc(GetProcessHeap(), 0,
                                             static_cast<SIZE_T>(size.QuadPart)));
        if (!bytes) break;
        DWORD read = 0;
        if (!ReadFile(file, bytes, static_cast<DWORD>(size.QuadPart), &read, nullptr) ||
            read != static_cast<DWORD>(size.QuadPart) || bytes[0] != 0xEF ||
            bytes[1] != 0xBB || bytes[2] != 0xBF) break;
        const int characters = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            reinterpret_cast<const char*>(bytes + 3), static_cast<int>(read - 3),
            output, static_cast<int>(_countof(output) - 1));
        if (characters <= 0) break;
        output[characters] = L'\0';
        valid = true;
    } while (false);
    if (bytes) HeapFree(GetProcessHeap(), 0, bytes);
    CloseHandle(file);
    return valid;
}

struct RuntimeModuleExpectation {
    HMODULE ownedModule = nullptr;
    wchar_t path[MAX_PATH]{};
    wchar_t version[64]{};
    wchar_t product[256]{};
    wchar_t company[256]{};
    wchar_t description[256]{};

    ~RuntimeModuleExpectation() {
        if (ownedModule) FreeLibrary(ownedModule);
    }

    bool Initialize(const wchar_t* name, bool loadFromSystem = false) {
        HMODULE module = GetModuleHandleW(name);
        if (loadFromSystem) {
            ownedModule = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            module = ownedModule;
        }
        if (!module) return false;
        const DWORD length = GetModuleFileNameW(module, path, _countof(path));
        if (!length || length >= _countof(path)) return false;
        DWORD ignored = 0;
        const DWORD bytes = GetFileVersionInfoSizeW(path, &ignored);
        void* data = bytes ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes) : nullptr;
        if (!data) return false;
        bool available = GetFileVersionInfoW(path, 0, bytes, data) != FALSE;
        VS_FIXEDFILEINFO* fixed = nullptr;
        UINT fixedBytes = 0;
        if (available) {
            available = VerQueryValueW(data, L"\\", reinterpret_cast<void**>(&fixed), &fixedBytes) &&
                fixed && fixedBytes >= sizeof(*fixed);
        }
        if (available) {
            swprintf_s(version, L"%u.%u.%u.%u", HIWORD(fixed->dwFileVersionMS),
                LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS),
                LOWORD(fixed->dwFileVersionLS));
            struct Translation { WORD language; WORD codepage; };
            Translation* translation = nullptr;
            UINT translationBytes = 0;
            available = VerQueryValueW(data, L"\\VarFileInfo\\Translation",
                reinterpret_cast<void**>(&translation), &translationBytes) &&
                translation && translationBytes >= sizeof(*translation);
            const struct { const wchar_t* key; wchar_t* output; size_t capacity; } fields[] = {
                {L"ProductName", product, _countof(product)},
                {L"CompanyName", company, _countof(company)},
                {L"FileDescription", description, _countof(description)},
            };
            for (const auto& field : fields) {
                if (!available) break;
                wchar_t query[96]{};
                swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%s",
                    translation->language, translation->codepage, field.key);
                wchar_t* value = nullptr;
                UINT characters = 0;
                available = VerQueryValueW(data, query, reinterpret_cast<void**>(&value),
                    &characters) && value && characters > 1;
                if (available) wcsncpy_s(field.output, field.capacity, value, _TRUNCATE);
            }
        }
        HeapFree(GetProcessHeap(), 0, data);
        return available;
    }
};

bool ExpectRuntimeDiagnostic(const wchar_t* errorPrefix,
                             fcs::host::UiLanguage language,
                             const RuntimeModuleExpectation* additional = nullptr,
                             bool gameAvailable = true,
                             const wchar_t* diagnostic = g_clipboardText) {
    using fcs::host::UiLanguage;
    if (wcsncmp(diagnostic, errorPrefix, wcslen(errorPrefix)) != 0) {
        wprintf(L"FAIL: runtime collection replaced or truncated the original diagnostic\n");
        return false;
    }
    const wchar_t* required[] = {
        language == UiLanguage::English ? L"Graphics runtime details:" : L"图形运行环境：",
        language == UiLanguage::English ? L"Game process" : L"游戏进程",
        language == UiLanguage::English ? L"Preview process" : L"预览进程",
        language == UiLanguage::English ? L"Display drivers:" : L"显卡驱动：",
    };
    for (const wchar_t* token : required) {
        if (!wcsstr(diagnostic, token)) {
            wprintf(L"FAIL: copied runtime diagnostic omitted %ls\n", token);
            return false;
        }
    }
    RuntimeModuleExpectation d3d11, dxgi;
    if (!d3d11.Initialize(L"d3d11.dll") || !dxgi.Initialize(L"dxgi.dll")) {
        wprintf(L"FAIL: could not independently inspect loaded Windows graphics modules\n");
        return false;
    }
    const RuntimeModuleExpectation* modules[] = {&d3d11, &dxgi, additional};
    for (const auto* module : modules) {
        if (!module) continue;
        const wchar_t* fields[] = {
            module->path, module->version, module->product, module->company, module->description,
        };
        for (const wchar_t* field : fields) {
            if (!wcsstr(diagnostic, field)) {
                wprintf(L"FAIL: actual graphics-module metadata was missing or truncated: %ls\n", field);
                return false;
            }
        }
    }
    if (gameAvailable) {
        const wchar_t* logs[]{L"ffxiv_dx11_d3d11.log", L"ffxiv_dx11_dxgi.log",
                              L"ReShade.log", L"GShade.log"};
        for (const wchar_t* log : logs) {
            if (!wcsstr(diagnostic, log)) {
                wprintf(L"FAIL: known graphics-log existence details were omitted: %ls\n", log);
                return false;
            }
        }
    } else if (!wcsstr(diagnostic, L"Game process: unavailable")) {
        wprintf(L"FAIL: missing game runtime was not reported explicitly\n");
        return false;
    }
    wprintf(L"Copied runtime diagnostic retained %zu characters and real graphics-module metadata\n",
        wcslen(diagnostic));
    return true;
}

LRESULT CALLBACK DummyTargetWindowProc(HWND window, UINT message,
                                       WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateHiddenDummyTarget(HINSTANCE instance) {
    constexpr wchar_t className[] = L"FcsHostPreviewLifecycleDummyTarget";
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DummyTargetWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = className;
    if (!RegisterClassExW(&windowClass) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }
    return CreateWindowExW(
        WS_EX_TOOLWINDOW, className, L"FCS hidden lifecycle target",
        WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
}

struct ThreadWindowSearch {
    const wchar_t* className;
    HWND window;
    UINT matches;
};

BOOL CALLBACK FindThreadWindowByClass(HWND window, LPARAM lParam) {
    auto* search = reinterpret_cast<ThreadWindowSearch*>(lParam);
    wchar_t className[64]{};
    if (!GetClassNameW(window, className,
                       static_cast<int>(sizeof(className) /
                                        sizeof(className[0]))) ||
        lstrcmpW(className, search->className) != 0) {
        return TRUE;
    }
    if (!search->window) search->window = window;
    ++search->matches;
    return TRUE;
}

HWND FindUniqueCurrentThreadWindow(const wchar_t* className) {
    ThreadWindowSearch search{className, nullptr, 0};
    EnumThreadWindows(GetCurrentThreadId(), FindThreadWindowByClass,
                      reinterpret_cast<LPARAM>(&search));
    return search.matches == 1 ? search.window : nullptr;
}

HWND FindChildByText(HWND parent, const wchar_t* className,
                     const wchar_t* text) {
    HWND child = nullptr;
    while ((child = FindWindowExW(parent, child, className, nullptr)) !=
           nullptr) {
        wchar_t childText[256]{};
        GetWindowTextW(child, childText,
                       static_cast<int>(sizeof(childText) /
                                        sizeof(childText[0])));
        if (lstrcmpW(childText, text) == 0) return child;
    }
    return nullptr;
}

bool ExpectText(HWND window, const wchar_t* expected) {
    wchar_t text[2048]{};
    return window && GetWindowTextW(window, text, _countof(text)) &&
           wcscmp(text, expected) == 0;
}

bool VerifyTextFits(HWND control) {
    RECT controlClient{};
    if (!GetClientRect(control, &controlClient)) return false;
    for (HWND child = GetWindow(control, GW_CHILD); child;
         child = GetWindow(child, GW_HWNDNEXT)) {
        if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT bounds{};
        if (!GetWindowRect(child, &bounds)) return false;
        MapWindowPoints(HWND_DESKTOP, control,
                        reinterpret_cast<POINT*>(&bounds), 2);
        if (bounds.left < 0 || bounds.top < 0 ||
            bounds.right > controlClient.right ||
            bounds.bottom > controlClient.bottom) {
            wprintf(L"FAIL: UI child %d is outside the control window\n", GetDlgCtrlID(child));
            return false;
        }
        wchar_t className[32]{}, text[2048]{};
        GetClassNameW(child, className, _countof(className));
        const bool button = _wcsicmp(className, L"Button") == 0;
        const bool combo = _wcsicmp(className, L"ComboBox") == 0;
        if (!button && !combo && _wcsicmp(className, L"Static") != 0) continue;
        GetWindowTextW(child, text, _countof(text));
        RECT client{};
        GetClientRect(child, &client);
        RECT measured{0, 0, client.right - (button ? 16 : 0), 0};
        HDC dc = GetDC(child);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(
            SendMessageW(child, WM_GETFONT, 0, 0)));
        if (combo) {
            bool fits = true;
            const LRESULT count = SendMessageW(child, CB_GETCOUNT, 0, 0);
            for (LRESULT index = 0; index < count; ++index) {
                SendMessageW(child, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text));
                SIZE size{};
                GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
                if (size.cx > client.right - GetSystemMetrics(SM_CXVSCROLL) - 8) {
                    wprintf(L"FAIL: combo text is clipped: %ls\n", text);
                    fits = false;
                }
            }
            SelectObject(dc, old);
            ReleaseDC(child, dc);
            if (!fits) return false;
            continue;
        }
        DrawTextW(dc, text, -1, &measured,
                  DT_CALCRECT | DT_NOPREFIX | (button ? DT_SINGLELINE : DT_WORDBREAK));
        SelectObject(dc, old);
        ReleaseDC(child, dc);
        if (measured.right > client.right - (button ? 16 : 0) ||
            measured.bottom > client.bottom) {
            wprintf(L"FAIL: UI text is clipped: %ls\n", text);
            return false;
        }
    }
    const HWND status = GetDlgItem(control, 1004);
    RECT statusBounds{}, informationBounds{}, audioListBounds{};
    if (!status || !GetWindowRect(status, &statusBounds) ||
        !GetWindowRect(GetDlgItem(control, 1019), &informationBounds) ||
        !GetWindowRect(GetDlgItem(control, 1014), &audioListBounds)) return false;
    MapWindowPoints(HWND_DESKTOP, control, reinterpret_cast<POINT*>(&statusBounds), 2);
    MapWindowPoints(HWND_DESKTOP, control, reinterpret_cast<POINT*>(&informationBounds), 2);
    MapWindowPoints(HWND_DESKTOP, control, reinterpret_cast<POINT*>(&audioListBounds), 2);
    if (statusBounds.bottom - statusBounds.top < 48 ||
        statusBounds.top < informationBounds.bottom + 8 ||
        statusBounds.bottom > controlClient.bottom - 8 ||
        audioListBounds.bottom - audioListBounds.top < 90 ||
        !(GetWindowLongPtrW(status, GWL_STYLE) & ES_MULTILINE) ||
        !(GetWindowLongPtrW(status, GWL_STYLE) & ES_READONLY)) {
        wprintf(L"FAIL: status area is not usable (%ldx%ld at y=%ld, client=%ldx%ld)\n",
                statusBounds.right - statusBounds.left,
                statusBounds.bottom - statusBounds.top, statusBounds.top,
                controlClient.right, controlClient.bottom);
        return false;
    }
    return true;
}

bool DispatchControlNotification(HWND control, HWND child,
                                 WORD notification) {
    if (!control || !child) return false;
    const int identifier = GetDlgCtrlID(child);
    if (identifier <= 0) return false;
    SendMessageW(control, WM_COMMAND,
                 MAKEWPARAM(static_cast<WORD>(identifier), notification),
                 reinterpret_cast<LPARAM>(child));
    return true;
}

bool SelectWindowSize(HWND control, int index) {
    HWND combo = GetDlgItem(control, 1012);
    return combo && SendMessageW(combo, CB_GETCOUNT, 0, 0) == 4 &&
           SendMessageW(combo, CB_SETCURSEL, index, 0) == index &&
           DispatchControlNotification(control, combo, CBN_SELCHANGE) &&
           SendMessageW(combo, CB_GETCURSEL, 0, 0) == index;
}

bool ExpectWindowSizeOptions(HWND control, fcs::host::UiLanguage language,
                             LRESULT selected) {
    const wchar_t* labels[] = {
        L"Window: Match game", L"Window: 1920 × 1080",
        L"Window: 1280 × 720", L"Window: Custom",
    };
    HWND combo = GetDlgItem(control, 1012);
    if (!combo || SendMessageW(combo, CB_GETCOUNT, 0, 0) !=
            static_cast<LRESULT>(_countof(labels)) ||
        SendMessageW(combo, CB_GETCURSEL, 0, 0) != selected) return false;
    for (UINT index = 0; index < _countof(labels); ++index) {
        wchar_t actual[128]{};
        if (SendMessageW(combo, CB_GETLBTEXT, index,
                reinterpret_cast<LPARAM>(actual)) == CB_ERR ||
            wcscmp(actual, fcs::host::UiText(language, labels[index])) != 0) return false;
    }
    return true;
}

bool SwitchLanguage(HWND control, fcs::host::HostController& controller,
                     fcs::host::UiLanguage language) {
    using namespace fcs::host;
    SendMessageW(control, WM_TIMER, 1, 0);
    HWND combo = GetDlgItem(control, 1008);
    const HWND preview = controller.PreviewWindow();
    RECT before{}, after{};
    if (preview) GetClientRect(preview, &before);
    const LONG finds = g_findTargetCalls, injections = g_injectCalls;
    const LRESULT windowSize = SendDlgItemMessageW(control, 1012, CB_GETCURSEL, 0, 0);
    const int index = language == UiLanguage::SimplifiedChinese ? 1 : 0;
    if (!combo || SendMessageW(combo, CB_GETCOUNT, 0, 0) != 2 ||
        SendMessageW(combo, CB_SETCURSEL, index, 0) != index ||
        !DispatchControlNotification(control, combo, CBN_SELCHANGE) ||
        controller.Language() != language || LoadUiLanguage() != language ||
        !ExpectText(GetDlgItem(control, 1001), UiText(language, L"Start / Resume")) ||
        !ExpectText(GetDlgItem(control, 1002), UiText(language, L"Pause capture")) ||
        !ExpectText(GetDlgItem(control, 1005), UiText(language, L"End stream")) ||
        !ExpectWindowSizeOptions(control, language, windowSize) ||
        !ExpectText(GetDlgItem(control, 1020), UiText(language, L"Mute local preview")) ||
        !ExpectText(GetDlgItem(control, 1021), UiText(language, L"Set up stream audio")) ||
        !ExpectText(GetDlgItem(control, 1022), language == UiLanguage::English
            ? L"Save report" : L"保存报告") ||
        !ExpectText(control, UiText(language, kControlTitle)) ||
        controller.PreviewWindow() != preview ||
        GetDlgItem(control, 1003) || GetDlgItem(control, 1006) ||
        g_findTargetCalls != finds || g_injectCalls != injections ||
        !VerifyTextFits(control)) {
        wprintf(L"FAIL: live language switch changed capture/settings or UI text\n");
        return false;
    }
    if (preview) GetClientRect(preview, &after);
    return EqualRect(&before, &after) &&
           (!preview || ExpectText(preview, L"FFXIV Clean Stream"));
}

bool OpenCaptureIpc(HANDLE& mapping, FcsIpcV1*& ipc) {
    mapping = nullptr;
    ipc = nullptr;
    wchar_t name[96]{};
    FcsMappingName(name, GetCurrentProcessId());
    HANDLE openedMapping =
        OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!openedMapping) return false;
    FcsIpcV1* openedIpc = static_cast<FcsIpcV1*>(MapViewOfFile(
        openedMapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(FcsIpcV1)));
    if (!openedIpc || openedIpc->magic != FCS_MAGIC ||
        openedIpc->version != FCS_VERSION ||
        openedIpc->bytes != sizeof(FcsIpcV1) ||
        openedIpc->controllerPid != GetCurrentProcessId() ||
        openedIpc->targetHwnd !=
            reinterpret_cast<uint64_t>(g_dummyTarget)) {
        if (openedIpc) UnmapViewOfFile(openedIpc);
        CloseHandle(openedMapping);
        return false;
    }
    mapping = openedMapping;
    ipc = openedIpc;
    return true;
}

bool ExpectCaptureControl(FcsIpcV1* ipc, LONG expectedStop,
                          bool expectRecreate, const wchar_t* stage) {
    const bool recreate = ipc &&
        (ipc->command & FCS_COMMAND_RECREATE_RESOURCES) != 0;
    if (!ipc || ipc->controllerPid != GetCurrentProcessId() ||
        ipc->targetHwnd != reinterpret_cast<uint64_t>(g_dummyTarget) ||
        ipc->stopRequested != expectedStop || recreate != expectRecreate) {
        wprintf(L"FAIL: %ls IPC state mismatch (stop=%ld, recreate=%u)\n",
                stage, ipc ? ipc->stopRequested : -1L,
                static_cast<unsigned int>(recreate));
        return false;
    }
    return true;
}

bool ExpectHidden(HWND window, const wchar_t* stage) {
    if (window && IsWindow(window) && !IsWindowVisible(window)) return true;
    wprintf(L"FAIL: %ls is missing or visible\n", stage);
    return false;
}

bool ExpectPerMonitorV2(HWND window, const wchar_t* stage) {
    if (window && IsWindow(window) &&
        AreDpiAwarenessContextsEqual(
            GetWindowDpiAwarenessContext(window),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return true;
    }
    wprintf(L"FAIL: %ls is not per-monitor-v2 DPI aware\n", stage);
    return false;
}

bool ExpectClientSize(HWND window, uint32_t expectedWidth,
                      uint32_t expectedHeight, const wchar_t* stage) {
    if (!window || !IsWindow(window)) {
        wprintf(L"FAIL: %ls has no live preview window\n", stage);
        return false;
    }

    const DPI_AWARENESS_CONTEXT windowContext =
        GetWindowDpiAwarenessContext(window);
    const DPI_AWARENESS_CONTEXT previousContext = windowContext
        ? SetThreadDpiAwarenessContext(windowContext)
        : nullptr;
    RECT client{};
    const BOOL readClient = GetClientRect(window, &client);
    if (previousContext) SetThreadDpiAwarenessContext(previousContext);
    if (!windowContext || !previousContext || !readClient) {
        wprintf(L"FAIL: %ls has no live preview window\n", stage);
        return false;
    }

    const LONG width = client.right - client.left;
    const LONG height = client.bottom - client.top;
    if (width != static_cast<LONG>(expectedWidth) ||
        height != static_cast<LONG>(expectedHeight)) {
        wprintf(L"FAIL: %ls client area is %ldx%ld, expected %ux%u\n",
                stage, width, height, expectedWidth, expectedHeight);
        return false;
    }
    return true;
}

void PublishNativeMetadata(FcsIpcV1* ipc, UINT width, UINT height) {
    if (!ipc) return;
    InterlockedIncrement64(&ipc->generation);
    MemoryBarrier();
    ipc->width = width;
    ipc->height = height;
    ipc->format = DXGI_FORMAT_R8G8B8A8_UNORM;
    ipc->sampleCount = 1;
    ipc->sharingMode = FCS_SHARING_NT_NAME;
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        // The injected state prevents viewer creation. These names only make
        // metadata valid for the controller's sizing and Match game size path.
        swprintf_s(ipc->sharedNames[slot], L"Local\\FcsHiddenLifecycle.%lu.%u",
                   GetCurrentProcessId(), slot);
    }
    MemoryBarrier();
    InterlockedIncrement64(&ipc->generation);
}

bool ExpectResizable(HWND window, const wchar_t* stage) {
    const LONG_PTR style = window ? GetWindowLongPtrW(window, GWL_STYLE) : 0;
    if ((style & WS_THICKFRAME) && (style & WS_MAXIMIZEBOX)) return true;
    wprintf(L"FAIL: %ls does not allow resizing and maximizing\n", stage);
    return false;
}

bool VerifyControlLayoutSizes(HWND control, fcs::host::HostController& controller) {
    const struct { UINT width; UINT height; } sizes[] = {
        {480, 580}, {680, 680}, {960, 640}, {1440, 900},
    };
    const fcs::host::UiLanguage languages[] = {
        fcs::host::UiLanguage::English, fcs::host::UiLanguage::SimplifiedChinese,
    };
    for (const auto& size : sizes) {
        if (!fcs::host::ResizePreviewWindowClient(control, size.width, size.height) ||
            !ExpectClientSize(control, size.width, size.height, L"control layout size")) {
            return false;
        }
        for (const auto language : languages) {
            if (!SwitchLanguage(control, controller, language) ||
                !ExpectHidden(control, L"control layout regression")) {
                wprintf(L"FAIL: %ux%u controls layout in language %u\n",
                        size.width, size.height, static_cast<unsigned int>(language));
                return false;
            }
        }
    }
    return fcs::host::ResizePreviewWindowClient(control, 680, 680) &&
           SwitchLanguage(control, controller, fcs::host::UiLanguage::English);
}

bool SetAudioCheck(HWND control, fcs::host::HostController& controller,
                    UINT index, bool checked) {
    HWND list = GetDlgItem(control, 1014);
    if (!list || index >= controller.AudioSources().count) return false;
    ListView_SetCheckState(list, static_cast<int>(index), checked);
    return controller.AudioSources().items[index].selected == checked &&
           (ListView_GetCheckState(list, static_cast<int>(index)) != FALSE) == checked;
}

bool SetLocalMute(HWND control, fcs::host::HostController& controller, bool muted) {
    HWND checkbox = GetDlgItem(control, 1020);
    if (!checkbox) return false;
    SendMessageW(checkbox, BM_SETCHECK, muted ? BST_CHECKED : BST_UNCHECKED, 0);
    return DispatchControlNotification(control, checkbox, BN_CLICKED) &&
        controller.LocalPreviewMuted() == muted && g_localPreviewMuted == muted &&
        SendMessageW(checkbox, BM_GETCHECK, 0, 0) == (muted ? BST_CHECKED : BST_UNCHECKED);
}

bool ExpectAudioConfigurationError(HWND control, fcs::host::HostController& controller,
                                   const wchar_t* token, bool copy) {
    wchar_t error[512]{};
    GetWindowTextW(GetDlgItem(control, 1019), error, _countof(error));
    if (controller.AudioSetupRequired() ||
        (GetWindowLongPtrW(GetDlgItem(control, 1021), GWL_STYLE) & WS_VISIBLE) ||
        !IsWindowEnabled(GetDlgItem(control, 1007)) || !wcsstr(error, token) ||
        wcsstr(error, L"install VB-CABLE")) {
        wprintf(L"FAIL: audio configuration error incorrectly requested component setup: %ls\n", error);
        return false;
    }
    if (copy) {
        const LONG writesBefore = g_clipboardWrites;
        if (!DispatchControlNotification(control, GetDlgItem(control, 1007), BN_CLICKED) ||
            g_clipboardWrites != writesBefore + 1 || wcscmp(g_clipboardText, error) != 0) {
            wprintf(L"FAIL: audio configuration error was not copied in full\n");
            return false;
        }
    }
    return true;
}

bool ExpectAudioInputs(bool game, bool spotify, const wchar_t* stage) {
    const UINT expectedCount = static_cast<UINT>(game) + static_cast<UINT>(spotify);
    bool foundGame = false, foundSpotify = false;
    for (UINT index = 0; index < g_audioProcessCount; ++index) {
        foundGame |= g_audioProcesses[index].pid == GetCurrentProcessId();
        foundSpotify |= g_audioProcesses[index].pid == kSpotifyPid;
    }
    if (g_audioRunning && g_audioProcessCount == expectedCount &&
        foundGame == game && foundSpotify == spotify &&
        wcscmp(g_audioOutput, L"test-stream-endpoint") == 0) return true;
    wprintf(L"FAIL: %ls audio relay inputs (running=%u, count=%u, game=%u, Spotify=%u)\n",
            stage, g_audioRunning, g_audioProcessCount, foundGame, foundSpotify);
    return false;
}

struct RetiredPreviewRing {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIAdapter* adapter = nullptr;
    ID3D11Texture2D* textures[FCS_SLOT_COUNT]{};
    uint64_t handles[FCS_SLOT_COUNT]{};
    uint64_t adapterLuid = 0;
    DXGI_ADAPTER_DESC adapterDescription{};
    wchar_t observedDriverVersion[64]{};
    HRESULT observedFailure = S_OK;

    ~RetiredPreviewRing() {
        for (auto*& texture : textures) fcs::host::ReleaseCom(texture);
        fcs::host::ReleaseCom(context);
        fcs::host::ReleaseCom(device);
        fcs::host::ReleaseCom(adapter);
    }

    bool Initialize() {
        using fcs::host::ReleaseCom;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &device, nullptr, &context);
        if (FAILED(hr)) return false;
        IDXGIDevice* dxgiDevice = nullptr;
        hr = device->QueryInterface(__uuidof(IDXGIDevice),
                                   reinterpret_cast<void**>(&dxgiDevice));
        if (SUCCEEDED(hr)) hr = dxgiDevice->GetAdapter(&adapter);
        ReleaseCom(dxgiDevice);
        if (SUCCEEDED(hr)) hr = adapter->GetDesc(&adapterDescription);
        if (FAILED(hr) || !adapterDescription.Description[0]) return false;
        LARGE_INTEGER driverVersion{};
        if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driverVersion))) {
            swprintf_s(observedDriverVersion, L"%u.%u.%u.%u",
                HIWORD(driverVersion.HighPart), LOWORD(driverVersion.HighPart),
                HIWORD(driverVersion.LowPart), LOWORD(driverVersion.LowPart));
        }
        adapterLuid = static_cast<uint32_t>(adapterDescription.AdapterLuid.LowPart) |
            (static_cast<uint64_t>(static_cast<uint32_t>(adapterDescription.AdapterLuid.HighPart)) << 32);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 320;
        desc.Height = 180;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
            hr = device->CreateTexture2D(&desc, nullptr, &textures[slot]);
            IDXGIResource* resource = nullptr;
            if (SUCCEEDED(hr)) hr = textures[slot]->QueryInterface(
                __uuidof(IDXGIResource), reinterpret_cast<void**>(&resource));
            HANDLE handle = nullptr;
            if (SUCCEEDED(hr)) hr = resource->GetSharedHandle(&handle);
            ReleaseCom(resource);
            if (FAILED(hr) || !handle) return false;
            handles[slot] = reinterpret_cast<uint64_t>(handle);
        }
        // Legacy shared handles belong to the textures, not CloseHandle.
        // Retire the real producer before the consumer sees its last metadata,
        // as can happen when a producer replaces its ring during reconnect.
        for (auto*& texture : textures) ReleaseCom(texture);
        ReleaseCom(context);
        ReleaseCom(device);
        hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &device, nullptr, &context);
        if (FAILED(hr)) return false;
        ID3D11Texture2D* opened = nullptr;
        observedFailure = device->OpenSharedResource(
            reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handles[0])),
            __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&opened));
        ReleaseCom(opened);
        return FAILED(observedFailure);
    }
};

bool VerifySaveErrorLifecycle(HWND control, fcs::host::UiLanguage language,
                              const wchar_t* displayed, bool gameAvailable = true,
                              const wchar_t* observedDriver = nullptr) {
    using fcs::host::UiLanguage;
    const HWND save = GetDlgItem(control, 1022);
    const HWND status = GetDlgItem(control, 1004);
    const wchar_t* base = language == UiLanguage::English ? L"Save report" : L"保存报告";
    const wchar_t* success = language == UiLanguage::English ? L"Saved!" : L"已保存！";
    const wchar_t* failure = language == UiLanguage::English ? L"Save failed" : L"保存失败";
    const LONG copies = g_clipboardWrites;
    wchar_t original[32768]{}, after[32768]{}, savedPath[MAX_PATH]{}, cancelledPath[MAX_PATH]{};
    swprintf_s(savedPath, L"%s\\诊断.txt", g_reportDirectory);
    swprintf_s(cancelledPath, L"%s\\取消.txt", g_reportDirectory);
    wcsncpy_s(g_reportPath, savedPath, _TRUNCATE);
    g_reportChooserResult = S_OK;
    LONG choices = g_reportChooserCalls;
    if (!save || !IsWindowEnabled(save) || !ExpectText(save, base) ||
        !DispatchControlNotification(control, save, BN_CLICKED) ||
        g_reportChooserCalls != choices + 1 || g_reportChooserOwner != control ||
        g_reportChooserLanguage != language || !ExpectText(save, success) ||
        !IsWindowEnabled(save) || !ExpectText(status, displayed) ||
        !ReadUtf8Report(savedPath, original) ||
        !ExpectRuntimeDiagnostic(displayed, language, nullptr, gameAvailable, original) ||
        (observedDriver && observedDriver[0] && !wcsstr(original, observedDriver))) {
        wprintf(L"FAIL: saved UTF-8 report lost video diagnostic/runtime details\n");
        return false;
    }
    g_reportChooserResult = S_FALSE;
    wcsncpy_s(g_reportPath, cancelledPath, _TRUNCATE);
    choices = g_reportChooserCalls;
    if (!DispatchControlNotification(control, save, BN_CLICKED) ||
        g_reportChooserCalls != choices + 1 || !ExpectText(save, base) ||
        GetFileAttributesW(cancelledPath) != INVALID_FILE_ATTRIBUTES ||
        !ExpectText(status, displayed) || !ReadUtf8Report(savedPath, after) ||
        wcscmp(original, after) != 0) {
        wprintf(L"FAIL: cancelling Save error changed the report or capture status\n");
        return false;
    }
    // Deny replacement of an existing report through a real filesystem lock.
    // A failed overwrite must retain the previous complete report for the user.
    HANDLE locked = CreateFileW(savedPath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (locked == INVALID_HANDLE_VALUE) return false;
    g_reportChooserResult = S_OK;
    wcsncpy_s(g_reportPath, savedPath, _TRUNCATE);
    choices = g_reportChooserCalls;
    const bool dispatched = DispatchControlNotification(control, save, BN_CLICKED);
    CloseHandle(locked);
    if (!dispatched || g_reportChooserCalls != choices + 1 ||
        !ExpectText(save, failure) || !IsWindowEnabled(save) ||
        !ExpectText(status, displayed) || !ReadUtf8Report(savedPath, after) ||
        wcscmp(original, after) != 0) {
        wprintf(L"FAIL: failed report replacement damaged the previous file or status\n");
        return false;
    }
    choices = g_reportChooserCalls;
    if (!DispatchControlNotification(control, save, BN_CLICKED) ||
        g_reportChooserCalls != choices + 1 || !ExpectText(save, success) ||
        !ReadUtf8Report(savedPath, after) || !ExpectText(status, displayed) ||
        !ExpectRuntimeDiagnostic(displayed, language, nullptr, gameAvailable, after) ||
        g_clipboardWrites != copies) {
        wprintf(L"FAIL: Save error could not retry after a real write failure\n");
        return false;
    }
    wprintf(L"Saved UTF-8 BOM report: %ls (%zu characters)\n", savedPath, wcslen(after));
    return true;
}

bool ReadReportNumber(const wchar_t* report, const wchar_t* label, LONG64& value) {
    const wchar_t* field = wcsstr(report, label);
    if (!field) return false;
    field += wcslen(label);
    wchar_t* end = nullptr;
    value = _wcstoi64(field, &end, 10);
    return end && end != field;
}

bool VerifyActiveCaptureReports(HWND control, fcs::host::HostController& controller,
                                 FcsIpcV1* ipc) {
    if (!ipc) return false;
    const HWND save = GetDlgItem(control, 1022);
    const HWND copy = GetDlgItem(control, 1007);
    if (!save || !IsWindowEnabled(save) || !ExpectText(save, L"Save report") ||
        IsWindowEnabled(copy)) {
        wprintf(L"FAIL: a live informational capture cannot export a report\n");
        return false;
    }
    const LONG64 savedPresents = ipc->presentCount;
    const LONG64 savedCopies = ipc->copiesSubmitted;
    const LONG64 savedDrops = ipc->busyDropped;
    const LONG64 savedFrame = ipc->frameId;
    const LONG choices = g_reportChooserCalls;
    const LONG clipboardWrites = g_clipboardWrites;
    wchar_t reports[2][32768]{};
    LONG64 snapshots[2]{}, frequencies[2]{}, chooserExits[2]{}, dispatchReturns[2]{};
    bool passed = true;
    for (UINT index = 0; index < 2; ++index) {
        const LONG64 presents = index ? 1631 : 101;
        const LONG64 copies = index ? 1619 : 99;
        const LONG64 drops = index ? 12 : 2;
        InterlockedExchange64(&ipc->presentCount, presents);
        InterlockedExchange64(&ipc->copiesSubmitted, copies);
        InterlockedExchange64(&ipc->busyDropped, drops);
        InterlockedExchange64(&ipc->frameId, copies - 1);
        swprintf_s(g_reportPath, L"%s\\active-%u.txt", g_reportDirectory, index);
        g_reportChooserResult = S_OK;
        g_reportAdvanceIpc = ipc;
        const bool dispatched = DispatchControlNotification(control, save, BN_CLICKED);
        LARGE_INTEGER returned{};
        QueryPerformanceCounter(&returned);
        dispatchReturns[index] = returned.QuadPart;
        chooserExits[index] = g_reportChooserExitQpc.QuadPart;
        LONG64 reportedPresents = 0, reportedCopies = 0, reportedDrops = 0, reportedFrame = 0;
        if (!dispatched ||
            !ReadUtf8Report(g_reportPath, reports[index]) ||
            !ReadReportNumber(reports[index], L"Snapshot QPC: ", snapshots[index]) ||
            !ReadReportNumber(reports[index], L"QPC frequency: ", frequencies[index]) ||
            !ReadReportNumber(reports[index], L"Producer Presents: ", reportedPresents) ||
            !ReadReportNumber(reports[index], L"Capture submissions: ", reportedCopies) ||
            !ReadReportNumber(reports[index], L"Producer busy drops: ", reportedDrops) ||
            !ReadReportNumber(reports[index], L"Published frame ID: ", reportedFrame) ||
            reportedPresents != presents || reportedCopies != copies ||
            reportedDrops != drops || reportedFrame != copies - 1 ||
            snapshots[index] <= 0 || frequencies[index] <= 0 ||
            !wcsstr(reports[index], L"Report snapshot UTC:") ||
            !wcsstr(reports[index], L"Preview statistics epoch QPC:") ||
            !wcsstr(reports[index], L"Accepted preview Presents (S_OK):") ||
            !wcsstr(reports[index], L"Busy preview Present retries:") ||
            !wcsstr(reports[index], L"Capture metadata: unavailable") ||
            !wcsstr(reports[index], L"Graphics runtime details:") ||
            wcsstr(reports[index], L"Synthetic GPU error") ||
            g_reportChooserCalls != choices + static_cast<LONG>(index) + 1 ||
            g_clipboardWrites != clipboardWrites || IsWindowEnabled(copy)) {
            wprintf(L"FAIL: active report lost its pre-dialog counters, timing, or video context\n");
            wprintf(L"Active report sample %u: presents=%lld/%lld copies=%lld/%lld drops=%lld/%lld frame=%lld/%lld QPC=%lld frequency=%lld chooser=%ld/%ld clipboard=%ld/%ld\n%ls\n",
                index, reportedPresents, presents, reportedCopies, copies, reportedDrops, drops,
                reportedFrame, copies - 1, snapshots[index], frequencies[index], g_reportChooserCalls,
                choices + static_cast<LONG>(index) + 1, g_clipboardWrites, clipboardWrites, reports[index]);
            passed = false;
            break;
        }
        if (!index) Sleep(2100);
    }
    g_reportAdvanceIpc = nullptr;
    InterlockedExchange64(&ipc->presentCount, savedPresents);
    InterlockedExchange64(&ipc->copiesSubmitted, savedCopies);
    InterlockedExchange64(&ipc->busyDropped, savedDrops);
    InterlockedExchange64(&ipc->frameId, savedFrame);
    if (passed && (frequencies[0] != frequencies[1] ||
        snapshots[1] - snapshots[0] < frequencies[0] * 2)) {
        wprintf(L"FAIL: spaced reports did not preserve comparable monotonic timestamps\n");
        passed = false;
    }
    LONG64 completionQpc = 0, completionTarget = 0, completionPresents = 0, completionCopies = 0;
    if (passed &&
        (!ReadReportNumber(reports[1], L"Previous report completion QPC: ", completionQpc) ||
         !ReadReportNumber(reports[1], L"Previous completion target PID: ", completionTarget) ||
         !ReadReportNumber(reports[1], L"Previous completion Producer Presents: ", completionPresents) ||
         !ReadReportNumber(reports[1], L"Previous completion capture submissions: ", completionCopies) ||
         completionQpc < chooserExits[0] || completionQpc > dispatchReturns[0] ||
         completionQpc >= snapshots[1] || completionTarget != GetCurrentProcessId() ||
         completionPresents != 1101 || completionCopies != 1099 ||
         !wcsstr(reports[1], L"Previous completion preview epoch QPC:") ||
         !wcsstr(reports[1], L"Comparison interval: previous report completion to current snapshot"))) {
        wprintf(L"FAIL: paired report interval included the earlier Save dialog or lost post-dialog producer progress (completion=%lld chooser=%lld return=%lld current=%lld presents=%lld copies=%lld)\n",
            completionQpc, chooserExits[0], dispatchReturns[0], snapshots[1], completionPresents, completionCopies);
        passed = false;
    }
    controller.SetLanguage(fcs::host::UiLanguage::English);
    return passed;
}

bool VerifyPreviewSetupDiagnostic(HWND control, fcs::host::HostController& controller) {
    using namespace fcs::host;
    RetiredPreviewRing producer;
    HANDLE mapping = nullptr;
    FcsIpcV1* ipc = nullptr;
    bool passed = false;
    const HWND start = GetDlgItem(control, 1001);
    const HWND copy = GetDlgItem(control, 1007);
    const HWND status = GetDlgItem(control, 1004);
    do {
        if (!producer.Initialize()) {
            wprintf(L"FAIL: could not reproduce a retired shared texture on the real GPU\n");
            break;
        }
        // This is a fresh fixture session after the earlier lifecycle assertions.
        g_injectCalls = 0;
        for (UINT index = 0; index < controller.AudioSources().count; ++index) {
            if (!controller.SetAudioSourceSelected(index, false)) return false;
        }
        if (!DispatchControlNotification(control, start, BN_CLICKED) ||
            !OpenCaptureIpc(mapping, ipc)) break;
        for (LONG64 attempt = 1; attempt <= 3; ++attempt) {
            InterlockedExchange64(&ipc->generation, attempt * 2 - 1);
            ipc->adapterLuid = producer.adapterLuid;
            ipc->width = 320;
            ipc->height = 180;
            ipc->format = DXGI_FORMAT_R8G8B8A8_UNORM;
            ipc->sampleCount = 1;
            ipc->sharingMode = FCS_SHARING_LEGACY_HANDLE;
            for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
                ipc->sharedHandles[slot] = producer.handles[slot];
            }
            InterlockedAnd(&ipc->command, ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
            InterlockedExchange64(&ipc->generation, attempt * 2);
            InterlockedExchange(&ipc->state, FCS_STATE_STREAMING);
            // Cross the documented 500 ms status refresh interval so the
            // terminal summary, rather than only transient setup text, is read.
            Sleep(510);
            controller.Tick();
        }
        wchar_t expectedCode[16]{};
        swprintf_s(expectedCode, L"0x%08lX", static_cast<unsigned long>(producer.observedFailure));
        wprintf(L"Observed retired texture failure: ID3D11Device::OpenSharedResource %ls\n", expectedCode);
        bool preserved = true;
        const UiLanguage languages[]{UiLanguage::English, UiLanguage::SimplifiedChinese};
        for (const UiLanguage language : languages) {
            if (!SwitchLanguage(control, controller, language)) {
                preserved = false;
                break;
            }
            Sleep(510);
            controller.Tick();
            wchar_t displayed[2048]{};
            GetWindowTextW(status, displayed, _countof(displayed));
            const LONG writes = g_clipboardWrites;
            if (!IsWindowEnabled(copy) ||
                !DispatchControlNotification(control, copy, BN_CLICKED) ||
                g_clipboardWrites != writes + 1 ||
                !wcsstr(g_clipboardText, L"ID3D11Device::OpenSharedResource") ||
                !wcsstr(g_clipboardText, expectedCode) ||
                !wcsstr(g_clipboardText, language == UiLanguage::English
                    ? L"Failed step:" : L"失败步骤：") ||
                !wcsstr(displayed, L"ID3D11Device::OpenSharedResource") ||
                !wcsstr(displayed, expectedCode)) {
                wprintf(L"FAIL: terminal preview failure lost its actual step/HRESULT in %ls\n",
                        language == UiLanguage::English ? L"English" : L"Simplified Chinese");
                preserved = false;
                break;
            }
            const wchar_t* context[] = {
                language == UiLanguage::English ? L"Sharing mode: 2" : L"共享方式：2",
                language == UiLanguage::English ? L"Frame: 320x180" : L"画面：320x180",
                language == UiLanguage::English ? L"Format: 28" : L"格式：28",
                language == UiLanguage::English ? L"Sharing attempts:" : L"共享尝试：",
                producer.adapterDescription.Description,
            };
            for (const wchar_t* token : context) {
                if (!wcsstr(g_clipboardText, token) || !wcsstr(displayed, token)) {
                    wprintf(L"FAIL: terminal preview diagnostic lost context '%ls' in %ls\n",
                        token, language == UiLanguage::English ? L"English" : L"Simplified Chinese");
                    preserved = false;
                    break;
                }
            }
            if (!preserved) break;
            if (!ExpectRuntimeDiagnostic(displayed, language) ||
                (producer.observedDriverVersion[0] &&
                 !wcsstr(g_clipboardText, producer.observedDriverVersion)) ||
                !VerifySaveErrorLifecycle(control, language, displayed, true,
                    producer.observedDriverVersion)) {
                wprintf(L"FAIL: preview error omitted actual graphics runtime or driver details\n");
                preserved = false;
                break;
            }
            wprintf(L"Copied preview diagnostic (%ls):\n%ls\n",
                language == UiLanguage::English ? L"English" : L"Simplified Chinese",
                g_clipboardText);
        }
        if (!preserved) break;
        InterlockedExchange(&ipc->state, FCS_STATE_INJECTED);
        if (!DispatchControlNotification(control, start, BN_CLICKED)) break;
        Sleep(510);
        controller.Tick();
        const LONG writes = g_clipboardWrites;
        const LONG choices = g_reportChooserCalls;
        DispatchControlNotification(control, copy, BN_CLICKED);
        DispatchControlNotification(control, GetDlgItem(control, 1022), BN_CLICKED);
        if (IsWindowEnabled(copy) || g_clipboardWrites != writes ||
            !IsWindowEnabled(GetDlgItem(control, 1022)) || g_reportChooserCalls != choices + 1) {
            wprintf(L"FAIL: a new preview retry exposed stale failure details\n");
            break;
        }
        passed = ExpectHidden(controller.PreviewWindow(), L"diagnostic preview");
    } while (false);
    controller.EndCapture();
    if (ipc) UnmapViewOfFile(ipc);
    if (mapping) CloseHandle(mapping);
    return passed;
}

bool VerifyMissingGameRuntimeDiagnostic(HINSTANCE instance) {
    using namespace fcs::host;
    HostController controller(instance, &CaptureClipboardText, &ChooseTestErrorReportPath);
    controller.SetLanguage(UiLanguage::English);
    if (!CreateHostWindows(instance, SW_HIDE, controller)) return false;
    HWND control = FindUniqueCurrentThreadWindow(L"FcsControlWindow");
    const HWND start = control ? GetDlgItem(control, 1001) : nullptr;
    const HWND copy = control ? GetDlgItem(control, 1007) : nullptr;
    wchar_t displayed[2048]{};
    bool passed = control && !g_dummyTarget &&
        DispatchControlNotification(control, start, BN_CLICKED);
    if (control) GetWindowTextW(GetDlgItem(control, 1004), displayed, _countof(displayed));
    passed = passed && displayed[0] && IsWindowEnabled(copy) &&
        DispatchControlNotification(control, copy, BN_CLICKED) &&
        ExpectRuntimeDiagnostic(displayed, UiLanguage::English, nullptr, false) &&
        VerifySaveErrorLifecycle(control, UiLanguage::English, displayed, false);
    if (!passed) wprintf(L"FAIL: missing-game video error lost its original or preview-runtime diagnostic\n");
    if (control) DestroyWindow(control);
    controller.Shutdown();
    return passed;
}

} // namespace

namespace fcs::host {

bool ReadAudioProcessIdentity(DWORD pid, AudioProcess& process) {
    if (pid == GetCurrentProcessId() && !g_gameAudioIdentityAvailable) return false;
    if (pid != GetCurrentProcessId() && pid != kSpotifyPid && pid != kBrowserPid) return false;
    process = AudioProcess{pid, pid == GetCurrentProcessId() ? 111u :
        (pid == kSpotifyPid ? 222u : 333u)};
    return true;
}

HRESULT EnumerateAudioApps(AudioAppList& apps) {
    apps = AudioAppList{};
    apps.count = 3;
    apps.items[0].game = true;
    apps.items[0].selected = true;
    wcsncpy_s(apps.items[0].name, L"FFXIV (game)", _TRUNCATE);
    apps.items[1].process = AudioProcess{kSpotifyPid, 222};
    wcsncpy_s(apps.items[1].name, L"Spotify", _TRUNCATE);
    wcsncpy_s(apps.items[1].imagePath, L"C:\\FcsTest\\Spotify.exe", _TRUNCATE);
    apps.items[2].process = AudioProcess{kBrowserPid, 333};
    wcsncpy_s(apps.items[2].name, L"Browser", _TRUNCATE);
    wcsncpy_s(apps.items[2].imagePath, L"C:\\FcsTest\\Browser.exe", _TRUNCATE);
    return S_OK;
}

HRESULT ResolveStreamAudioEndpoint(wchar_t* id, UINT idChars) {
    if (!id || idChars < _countof(L"test-stream-endpoint")) return E_INVALIDARG;
    id[0] = L'\0';
    if (FAILED(g_audioResolveError)) return g_audioResolveError;
    if (!g_audioSetupAvailable) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    wcscpy_s(id, idChars, L"test-stream-endpoint");
    return S_OK;
}

bool IsStreamAudioEndpoint(const wchar_t* id) {
    return g_audioSetupAvailable && id && wcscmp(id, L"test-stream-endpoint") == 0;
}

bool IsLocalPreviewMuted() { return g_localPreviewMuted; }
void SetLocalPreviewMuted(bool muted) { g_localPreviewMuted = muted; }
HRESULT LocalPreviewError() { return S_OK; }
void PublishLocalPreview(const float*, UINT) {}
void RequestStreamAudioSetup() { ++g_setupRequests; }

AudioMixer::~AudioMixer() { Stop(); }

HRESULT AudioMixer::Start(const AudioProcess* processes, UINT count,
                          const wchar_t* endpoint) {
    if (!processes || !count || count > kMaxAudioInputs || !endpoint || !endpoint[0]) {
        return E_INVALIDARG;
    }
    ++g_audioStarts;
    if (FAILED(g_audioStartError)) return g_audioStartError;
    g_audioRunning = true;
    g_audioProcessCount = count;
    for (UINT index = 0; index < count; ++index) g_audioProcesses[index] = processes[index];
    wcsncpy_s(g_audioOutput, endpoint, _TRUNCATE);
    return S_OK;
}

void AudioMixer::Stop() {
    if (g_audioRunning) ++g_audioStops;
    g_audioRunning = false;
}

AudioSnapshot AudioMixer::Snapshot() const {
    AudioSnapshot result{};
    result.state = g_audioRunning ? AudioState::Streaming : AudioState::Stopped;
    result.activeInputs = g_audioRunning ? g_audioProcessCount : 0;
    return result;
}

bool FindFfxiv(TargetInfo& result) {
    ++g_findTargetCalls;
    if (!g_dummyTarget || !IsWindow(g_dummyTarget)) {
        result = {};
        return false;
    }
    result.pid = GetCurrentProcessId();
    result.window = g_dummyTarget;
    return true;
}

bool InjectHook(DWORD pid, wchar_t*, size_t) {
    ++g_injectCalls;
    return pid == GetCurrentProcessId() && g_injectCalls == 1;
}

} // namespace fcs::host

int main() {
    using fcs::host::HostController;
    using fcs::host::UiLanguage;

    TemporaryLanguageSettings settings;
    if (!settings.Initialize() || !VerifyLocalization()) return 1;
    wcsncpy_s(g_reportDirectory, settings.directory, _TRUNCATE);

    // Match the production process before any HWND is created. All preview
    // windows remain hidden throughout this test.
    SetProcessDPIAware();

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!instance) {
        wprintf(L"FAIL: could not identify the test module\n");
        return 1;
    }

    g_dummyTarget = CreateHiddenDummyTarget(instance);
    if (!g_dummyTarget || IsWindowVisible(g_dummyTarget)) {
        wprintf(L"FAIL: could not create a hidden in-process target\n");
        if (g_dummyTarget) DestroyWindow(g_dummyTarget);
        g_dummyTarget = nullptr;
        return 1;
    }

    HostController controller(instance, &CaptureClipboardText, &ChooseTestErrorReportPath);
    if (!fcs::host::CreateHostWindows(instance, SW_HIDE, controller)) {
        wprintf(L"FAIL: could not create the hidden host windows\n");
        DestroyWindow(g_dummyTarget);
        g_dummyTarget = nullptr;
        return 1;
    }

    HWND control = FindUniqueCurrentThreadWindow(L"FcsControlWindow");
    HWND preview = controller.PreviewWindow();
    HWND startButton = control
        ? FindChildByText(control, L"BUTTON", L"Start / Resume")
        : nullptr;
    HWND endButton = control
        ? FindChildByText(control, L"BUTTON", L"End stream")
        : nullptr;
    HWND copyErrorButton = control
        ? FindChildByText(control, L"BUTTON", L"Copy error")
        : nullptr;
    HWND saveErrorButton = control ? GetDlgItem(control, 1022) : nullptr;
    HWND windowSizeCombo = control ? GetDlgItem(control, 1012) : nullptr;
    HWND statusLabel = control ? GetDlgItem(control, 1004) : nullptr;
    HANDLE captureMapping = nullptr;
    FcsIpcV1* captureIpc = nullptr;
    bool passed = true;

    if (!ExpectHidden(control, L"control window") ||
        !ExpectHidden(preview, L"initial preview") ||
        !ExpectHidden(g_dummyTarget, L"dummy target") || !startButton ||
        !endButton || !copyErrorButton || !saveErrorButton ||
        !ExpectText(saveErrorButton, L"Save report") || !windowSizeCombo || !statusLabel ||
        !ExpectWindowSizeOptions(control, UiLanguage::English, 0) ||
        GetDlgItem(control, 1003) || GetDlgItem(control, 1006) ||
        !(GetWindowLongPtrW(statusLabel, GWL_STYLE) & ES_READONLY) ||
        !ExpectResizable(control, L"control window") ||
        !ExpectResizable(preview, L"preview window") ||
        !GetClassLongPtrW(control, GCLP_HICON) ||
        !GetClassLongPtrW(control, GCLP_HICONSM) ||
        !GetClassLongPtrW(preview, GCLP_HICON) ||
        !GetClassLongPtrW(preview, GCLP_HICONSM) ||
        !ExpectPerMonitorV2(preview, L"initial preview")) {
        wprintf(L"FAIL: hidden UI controls were not created as expected\n");
        passed = false;
    }
    if (!controller.HasPreviewWindow() ||
        controller.PreviewWindow() != preview ||
        !ExpectClientSize(preview, 1280, 720, L"initial placeholder size") ||
        (copyErrorButton && IsWindowEnabled(copyErrorButton)) ||
        (saveErrorButton && IsWindowEnabled(saveErrorButton))) {
        passed = false;
    }
    HWND audioApps = GetDlgItem(control, 1014);
    HWND localMute = GetDlgItem(control, 1020);
    HWND audioSetup = GetDlgItem(control, 1021);
    HWND audioRefresh = GetDlgItem(control, 1015);
    if (!audioApps || !localMute || !audioSetup || !audioRefresh ||
        ListView_GetItemCount(audioApps) != 3 ||
        !(ListView_GetExtendedListViewStyle(audioApps) & LVS_EX_CHECKBOXES) ||
        !ListView_GetCheckState(audioApps, 0) || ListView_GetCheckState(audioApps, 1) ||
        GetDlgItem(control, 1017) || GetDlgItem(control, 1018) ||
        SendMessageW(localMute, BM_GETCHECK, 0, 0) != BST_CHECKED ||
        !controller.LocalPreviewMuted() || controller.AudioSetupRequired() ||
        (GetWindowLongPtrW(audioSetup, GWL_STYLE) & WS_VISIBLE) ||
        g_audioRunning || g_audioStarts) {
        wprintf(L"FAIL: audio UI did not default to checked FFXIV and muted local preview\n");
        passed = false;
    }
    g_audioSetupAvailable = false;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        !controller.AudioSetupRequired() ||
        !(GetWindowLongPtrW(audioSetup, GWL_STYLE) & WS_VISIBLE) || g_audioRunning ||
        !VerifyControlLayoutSizes(control, controller) ||
        !DispatchControlNotification(control, audioSetup, BN_CLICKED) ||
        g_setupRequests != 1) {
        wprintf(L"FAIL: missing audio component did not expose one-time setup\n");
        passed = false;
    }
    g_audioSetupAvailable = true;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        controller.AudioSetupRequired() ||
        (GetWindowLongPtrW(audioSetup, GWL_STYLE) & WS_VISIBLE)) {
        wprintf(L"FAIL: installed audio component was not detected automatically\n");
        passed = false;
    }
    // These resolver failures mean repair/retry, rather than reinstalling an
    // already detected component. They must be copyable before Start too.
    const struct { HRESULT result; const wchar_t* text; } routeErrors[] = {
        {HRESULT_FROM_WIN32(ERROR_BAD_CONFIGURATION), L"Windows default"},
        {E_ACCESSDENIED, L"80070005"},
    };
    for (const auto& routeError : routeErrors) {
        g_audioResolveError = routeError.result;
        if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
            !ExpectAudioConfigurationError(control, controller, routeError.text, false) ||
            g_audioStarts || g_audioRunning) {
            wprintf(L"FAIL: audio route diagnosis before Start\n");
            passed = false;
        }
    }
    g_audioResolveError = S_OK;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        IsWindowEnabled(copyErrorButton)) passed = false;
    if (copyErrorButton) {
        DispatchControlNotification(control, copyErrorButton, BN_CLICKED);
    }
    if (g_clipboardWrites != 0) {
        wprintf(L"FAIL: disabled Copy error exposed stale status text\n");
        passed = false;
    }
    const LONG initialChoices = g_reportChooserCalls;
    if (saveErrorButton) DispatchControlNotification(control, saveErrorButton, BN_CLICKED);
    if (IsWindowEnabled(saveErrorButton) || g_reportChooserCalls != initialChoices) {
        wprintf(L"FAIL: disabled Save error opened a dialog without a video error\n");
        passed = false;
    }

    // An arbitrary, non-16:9 client size must survive language and DPI updates.
    if (!fcs::host::ResizePreviewWindowClient(preview, 913, 577) ||
        !ExpectClientSize(preview, 913, 577, L"arbitrary preview size") ||
        !ExpectHidden(preview, L"resized preview")) {
        wprintf(L"FAIL: arbitrary preview resize failed\n");
        passed = false;
    }
    if (!VerifyControlLayoutSizes(control, controller)) {
        wprintf(L"FAIL: control window did not relayout after resizing\n");
        passed = false;
    }

    if (!SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        !ExpectText(statusLabel, L"点击“开始 / 继续”，即可打开共享画面。") ||
        !SwitchLanguage(control, controller, UiLanguage::English)) {
        passed = false;
    }
    // Change independent checkboxes through the real ListView notifications.
    // Sources and the stream component below are deterministic stubs; no user's audio
    // sessions, devices, mixer, microphone, or clipboard are accessed.
    if (!SetAudioCheck(control, controller, 1, true) ||
        !SetAudioCheck(control, controller, 0, false) ||
        !DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        controller.AudioSources().items[0].selected ||
        !controller.AudioSources().items[1].selected ||
        !SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        controller.AudioSources().items[0].selected ||
        !controller.AudioSources().items[1].selected ||
        !SwitchLanguage(control, controller, UiLanguage::English) ||
        !SetAudioCheck(control, controller, 0, true) ||
        !SetAudioCheck(control, controller, 1, false) ||
        !SetLocalMute(control, controller, false) ||
        !SetLocalMute(control, controller, true) || g_audioRunning || g_audioStarts) {
        wprintf(L"FAIL: audio checkbox/refresh/language selection or local preview mute\n");
        passed = false;
    }

    RECT dpiSuggested{};
    const UINT previewDpi = preview ? GetDpiForWindow(preview) : 0;
    if (!preview || !previewDpi || !GetWindowRect(preview, &dpiSuggested) ||
        SendMessageW(preview, WM_DPICHANGED,
                     MAKEWPARAM(static_cast<WORD>(previewDpi),
                                static_cast<WORD>(previewDpi)),
                     reinterpret_cast<LPARAM>(&dpiSuggested)) != 0 ||
        !ExpectClientSize(preview, 913, 577,
                          L"same-DPI arbitrary preview size") ||
        !ExpectHidden(preview, L"DPI-adjusted preview")) {
        wprintf(L"FAIL: DPI dispatch did not preserve the client size\n");
        passed = false;
    }

    // Establish a real CaptureSession against this test process and its
    // private dummy HWND. Injection is stubbed to succeed without loading a
    // module or touching another process.
    if (!SelectWindowSize(control, 1) ||
        !ExpectClientSize(preview, 1920, 1080, L"preset selected before capture") ||
        !ExpectHidden(preview, L"preset before capture") ||
        g_findTargetCalls || g_injectCalls) {
        wprintf(L"FAIL: selecting a display preset attached to the game\n");
        passed = false;
    }
    if (!DispatchControlNotification(control, startButton, BN_CLICKED) ||
        g_findTargetCalls != 1 || g_injectCalls != 1 ||
        !OpenCaptureIpc(captureMapping, captureIpc) ||
        !ExpectCaptureControl(captureIpc, 0, true, L"initial Start") ||
        (copyErrorButton && IsWindowEnabled(copyErrorButton))) {
        wprintf(L"FAIL: Start button did not establish the safe test session "
                L"(find=%ld, inject=%ld)\n",
                g_findTargetCalls, g_injectCalls);
        passed = false;
    }
    if (captureIpc) {
        InterlockedAnd(
            &captureIpc->command,
            ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
        InterlockedExchange(&captureIpc->state, FCS_STATE_INJECTED);
    }

    // Native metadata changes size the first preview and follow a game
    // resolution change. Resizing the preview afterward must stay independent
    // until the user chooses Match game size or the game changes resolution.
    // With explicit window-size selection, only Match game mode follows later
    // metadata; preset and Custom display dimensions remain independent.
    PublishNativeMetadata(captureIpc, 2560, 1440);
    controller.Tick();
    if (!ExpectClientSize(preview, 1920, 1080, L"preset survives first native metadata") ||
        !SelectWindowSize(control, 2) ||
        !ExpectClientSize(preview, 1280, 720, L"720p display with native capture") ||
        !captureIpc || captureIpc->width != 2560 || captureIpc->height != 1440 ||
        !ExpectCaptureControl(captureIpc, 0, false, L"display preset selection") ||
        !SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        !SwitchLanguage(control, controller, UiLanguage::English) ||
        !ExpectWindowSizeOptions(control, UiLanguage::English, 2)) {
        wprintf(L"FAIL: display preset changed native capture or language state\n");
        passed = false;
    }
    PublishNativeMetadata(captureIpc, 2048, 1536);
    controller.Tick();
    RECT fourThreeSurface{};
    if (!ExpectClientSize(preview, 1280, 720, L"preset survives changed game resolution") ||
        !GetClientRect(fcs::host::PreviewSurfaceWindow(preview), &fourThreeSurface) ||
        fourThreeSurface.right != 960 || fourThreeSurface.bottom != 720 ||
        !SelectWindowSize(control, 0)) passed = false;
    PublishNativeMetadata(captureIpc, 1920, 1080);
    controller.Tick();
    if (!ExpectClientSize(preview, 1920, 1080, L"first native game size") ||
        !ExpectHidden(preview, L"first native preview") ||
        controller.HasPreviewDevice()) {
        passed = false;
    }
    if (!fcs::host::ResizePreviewWindowClient(preview, 913, 577)) passed = false;
    controller.Tick();
    SendMessageW(control, WM_TIMER, 1, 0);
    if (!ExpectClientSize(preview, 913, 577, L"user resize with stable native metadata")) {
        passed = false;
    }
    PublishNativeMetadata(captureIpc, 2560, 1440);
    controller.Tick();
    if (!ExpectClientSize(preview, 913, 577, L"Custom survives game resolution change") ||
        !ExpectWindowSizeOptions(control, UiLanguage::English, 3) ||
        !fcs::host::ResizePreviewWindowClient(preview, 1000, 1000) ||
        !ExpectClientSize(preview, 1000, 1000, L"square preview resize")) {
        passed = false;
    }
    const HWND surface = fcs::host::PreviewSurfaceWindow(preview);
    RECT surfaceClient{};
    if (!surface || !GetClientRect(surface, &surfaceClient) ||
        surfaceClient.right > 1000 || surfaceClient.bottom > 1000 ||
        surfaceClient.right <= 0 || surfaceClient.bottom <= 0 ||
        surfaceClient.right * 9 - surfaceClient.bottom * 16 > 16 ||
        surfaceClient.bottom * 16 - surfaceClient.right * 9 > 16) {
        wprintf(L"FAIL: resized preview surface did not preserve native aspect ratio\n");
        passed = false;
    }
    if (!SelectWindowSize(control, 0) ||
        !ExpectClientSize(preview, 2560, 1440, L"Match game size selection") ||
        !ExpectHidden(preview, L"matched native preview") ||
        g_findTargetCalls != 1 || g_injectCalls != 1 ||
        !ExpectCaptureControl(captureIpc, 0, false, L"native preview sizing")) {
        wprintf(L"FAIL: native preview sizing changed capture lifecycle\n");
        passed = false;
    }
    if (captureIpc) {
        // Keep the following status tests GPU-free: they deliberately switch
        // state to STREAMING while testing statistics rather than transport.
        InterlockedIncrement64(&captureIpc->generation);
        captureIpc->sharingMode = FCS_SHARING_NONE;
        InterlockedIncrement64(&captureIpc->generation);
    }

    // Statistics and helper messages use the same snapshot in both languages.
    if (captureIpc) {
        captureIpc->copiesSubmitted = 12345;
        captureIpc->busyDropped = 9;
        captureIpc->qpcFrequency = 1000000;
        captureIpc->hookCpuTicksMax = 25;
        wcsncpy_s(captureIpc->message,
                  L"Clean frames are reaching the standalone preview.", _TRUNCATE);
        InterlockedExchange(&captureIpc->state, FCS_STATE_STREAMING);
    }
    Sleep(510);
    controller.Tick();
    if (!ExpectAudioInputs(true, false, L"FFXIV only") ||
        !SetAudioCheck(control, controller, 1, true) ||
        !ExpectAudioInputs(true, true, L"FFXIV and Spotify") ||
        !SetAudioCheck(control, controller, 0, false) ||
        !ExpectAudioInputs(false, true, L"Spotify only") ||
        !DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        !ExpectAudioInputs(false, true, L"refresh while streaming") ||
        !SetAudioCheck(control, controller, 0, true) ||
        !SetAudioCheck(control, controller, 0, false) ||
        !SetAudioCheck(control, controller, 1, false) || g_audioRunning ||
        !SetAudioCheck(control, controller, 0, true) ||
        !SetAudioCheck(control, controller, 1, true) ||
        !ExpectAudioInputs(true, true, L"audio reenabled")) {
        wprintf(L"FAIL: independent app audio selection and live relay changes\n");
        passed = false;
    }
    const LONG startsBeforeMissingComponent = g_audioStarts;
    g_audioSetupAvailable = false;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        g_audioRunning || !controller.AudioSetupRequired() ||
        g_audioStarts != startsBeforeMissingComponent ||
        !(GetWindowLongPtrW(audioSetup, GWL_STYLE) & WS_VISIBLE)) {
        wprintf(L"FAIL: missing component fell back to an arbitrary audio output\n");
        passed = false;
    }
    g_audioSetupAvailable = true;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        !ExpectAudioInputs(true, true, L"component restored while streaming") ||
        controller.AudioSetupRequired() ||
        (GetWindowLongPtrW(audioSetup, GWL_STYLE) & WS_VISIBLE)) {
        passed = false;
    }
    const LONG startsBeforeMute = g_audioStarts, stopsBeforeMute = g_audioStops;
    if (!SetLocalMute(control, controller, false) ||
        !ExpectAudioInputs(true, true, L"local preview enabled") ||
        !SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        controller.LocalPreviewMuted() ||
        !SwitchLanguage(control, controller, UiLanguage::English) ||
        !SetLocalMute(control, controller, true) ||
        !ExpectAudioInputs(true, true, L"local preview muted") ||
        g_audioStarts != startsBeforeMute || g_audioStops != stopsBeforeMute) {
        wprintf(L"FAIL: local preview mute altered or restarted stream audio\n");
        passed = false;
    }
    if (!VerifyActiveCaptureReports(control, controller, captureIpc)) passed = false;
    if (!SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        !ExpectText(GetDlgItem(control, 1019),
            L"正在共享 2 个应用的声音。音量：0%。本地预览已静音，观众仍能听到声音。") ||
        !ExpectText(statusLabel,
            L"已就绪。请共享或录制“FFXIV Clean Stream”窗口。\r\n\r\n"
            L"已获取画面：12345 帧    忙碌时跳过：9 帧\r\n"
            L"画面处理最长耗时：25.0 微秒\r\n\r\n"
            L"游戏画面已连接。") ||
        !ExpectCaptureControl(captureIpc, 0, false, L"language switch while streaming") ||
        !DispatchControlNotification(control, GetDlgItem(control, 1002), BN_CLICKED) ||
        g_audioRunning ||
        !ExpectText(statusLabel, L"画面已暂停。点击“开始 / 继续”恢复。") ||
        !SwitchLanguage(control, controller, UiLanguage::English) ||
        !ExpectText(statusLabel, L"GPU frame copies are paused. Click Start / Resume to resume.") ||
        !ExpectCaptureControl(captureIpc, 1, false, L"language switch while paused")) {
        wprintf(L"FAIL: streaming statistics or paused language switch\n");
        passed = false;
    }
    wchar_t pausedReport[32768]{};
    swprintf_s(g_reportPath, L"%s\\paused.txt", g_reportDirectory);
    g_reportChooserResult = S_OK;
    if (!IsWindowEnabled(saveErrorButton) ||
        !DispatchControlNotification(control, saveErrorButton, BN_CLICKED) ||
        !ReadUtf8Report(g_reportPath, pausedReport) ||
        !wcsstr(pausedReport, L"Capture state: 3; stopped: 1") ||
        !wcsstr(pausedReport, L"GPU frame copies are paused.") ||
        IsWindowEnabled(copyErrorButton)) {
        wprintf(L"FAIL: paused live session could not export its current video state\n");
        passed = false;
    }
    controller.StartCapture();
    if (captureIpc) {
        InterlockedAnd(&captureIpc->command,
                       ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
    }

    // Publish a distinctive multiline Unicode error through the real IPC
    // status path. The injected writer captures it in memory and never opens
    // or changes the user's clipboard.
    constexpr wchar_t rawError[] =
        L"Synthetic GPU error Ω.\r\nSecond diagnostic line.";
    constexpr wchar_t displayedErrorExpected[] =
        L"Capture error (-4242):\r\nSynthetic GPU error Ω.\r\n"
        L"Second diagnostic line.";
    wchar_t displayedError[256]{};
    wchar_t copyButtonText[64]{};
    if (captureIpc) {
        captureIpc->lastError = -4242;
        wcsncpy_s(captureIpc->message,
                  sizeof(captureIpc->message) /
                      sizeof(captureIpc->message[0]),
                  rawError, _TRUNCATE);
        InterlockedExchange(&captureIpc->state, FCS_STATE_ERROR);
    }
    Sleep(510);
    controller.Tick();
    if (statusLabel) {
        GetWindowTextW(statusLabel, displayedError,
                       static_cast<int>(sizeof(displayedError) /
                                        sizeof(displayedError[0])));
    }
    // Load another real graphics runtime only after the error was displayed.
    // Copy must see current modules without waiting for another status Tick.
    RuntimeModuleExpectation lateRuntime;
    if (!lateRuntime.Initialize(L"d3d11on12.dll", true)) {
        wprintf(L"FAIL: could not independently load the System32 D3D11-on-12 runtime\n");
        passed = false;
    }
    g_clipboardSucceeds = false;
    if (!copyErrorButton || !IsWindowEnabled(copyErrorButton) ||
        lstrcmpW(displayedError, displayedErrorExpected) != 0 ||
        !DispatchControlNotification(control, copyErrorButton, BN_CLICKED)) {
        wprintf(L"FAIL: Copy error was not enabled for an IPC error\n");
        passed = false;
    }
    if (copyErrorButton) {
        GetWindowTextW(copyErrorButton, copyButtonText,
                       static_cast<int>(sizeof(copyButtonText) /
                                        sizeof(copyButtonText[0])));
    }
    if (statusLabel) {
        GetWindowTextW(statusLabel, displayedError,
                       static_cast<int>(sizeof(displayedError) /
                                        sizeof(displayedError[0])));
    }
    if (g_clipboardWrites != 1 || g_clipboardOwner != control ||
        !ExpectRuntimeDiagnostic(displayedErrorExpected, UiLanguage::English, &lateRuntime) ||
        lstrcmpW(copyButtonText, L"Copy failed") != 0 ||
        !IsWindowEnabled(copyErrorButton) ||
        lstrcmpW(displayedError, displayedErrorExpected) != 0) {
        wprintf(L"FAIL: failed clipboard write lost the diagnostic or retry\n");
        passed = false;
    }
    g_clipboardSucceeds = true;
    if (!DispatchControlNotification(control, copyErrorButton, BN_CLICKED)) {
        wprintf(L"FAIL: Copy error retry dispatch failed\n");
        passed = false;
    }
    if (copyErrorButton) {
        GetWindowTextW(copyErrorButton, copyButtonText,
                       static_cast<int>(sizeof(copyButtonText) /
                                        sizeof(copyButtonText[0])));
    }
    if (g_clipboardWrites != 2 ||
        !ExpectRuntimeDiagnostic(displayedErrorExpected, UiLanguage::English, &lateRuntime) ||
        lstrcmpW(copyButtonText, L"Copied!") != 0) {
        wprintf(L"FAIL: Copy error did not copy the complete diagnostic\n");
        passed = false;
    }

    // Re-render the retained error immediately, without a Tick or a capture
    // restart. Copy error must follow the visible language and preserve Unicode.
    constexpr wchar_t chineseError[] =
        L"捕获错误（-4242）：\r\nSynthetic GPU error Ω.\r\nSecond diagnostic line.";
    if (!SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        !ExpectText(statusLabel, chineseError) || !IsWindowEnabled(copyErrorButton) ||
        !DispatchControlNotification(control, copyErrorButton, BN_CLICKED) ||
        g_clipboardWrites != 3 ||
        !ExpectRuntimeDiagnostic(chineseError, UiLanguage::SimplifiedChinese, &lateRuntime) ||
        !ExpectText(copyErrorButton, L"已复制！") ||
        !SwitchLanguage(control, controller, UiLanguage::English) ||
        !ExpectText(statusLabel, displayedErrorExpected) ||
        !ExpectCaptureControl(captureIpc, 0, false, L"language switch during error")) {
        wprintf(L"FAIL: language switch lost the current copyable diagnostic\n");
        passed = false;
    }

    // Any informational update must clear the copyable diagnostic and
    // disable the button, including against a forged WM_COMMAND.
    if (!DispatchControlNotification(control, startButton, BN_CLICKED) ||
        g_findTargetCalls != 1 || g_injectCalls != 1 ||
        !ExpectCaptureControl(captureIpc, 0, true,
                              L"resume after copied error") ||
        (copyErrorButton && IsWindowEnabled(copyErrorButton))) {
        wprintf(L"FAIL: informational resume retained the copyable error\n");
        passed = false;
    }
    if (copyErrorButton) {
        DispatchControlNotification(control, copyErrorButton, BN_CLICKED);
        GetWindowTextW(copyErrorButton, copyButtonText,
                       static_cast<int>(sizeof(copyButtonText) /
                                        sizeof(copyButtonText[0])));
    }
    if (g_clipboardWrites != 3 ||
        lstrcmpW(copyButtonText, L"Copy error") != 0) {
        wprintf(L"FAIL: disabled Copy error copied a stale diagnostic\n");
        passed = false;
    }
    const LONG clearedChoices = g_reportChooserCalls;
    DispatchControlNotification(control, saveErrorButton, BN_CLICKED);
    wchar_t resumedReport[32768]{};
    if (!IsWindowEnabled(saveErrorButton) || g_reportChooserCalls != clearedChoices + 1 ||
        !ReadUtf8Report(g_reportPath, resumedReport) ||
        wcsstr(resumedReport, rawError) || !wcsstr(resumedReport, L"Resuming clean capture...")) {
        wprintf(L"FAIL: cleared Save error reused an earlier video diagnostic\n");
        passed = false;
    }
    if (captureIpc) {
        InterlockedExchange(&captureIpc->state, FCS_STATE_STREAMING);
        InterlockedAnd(
            &captureIpc->command,
            ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
    }

    // End through the real button dispatch. Tick must remain inert with no
    // preview and leave the retained session stopped.
    controller.Tick();
    if (!ExpectAudioInputs(true, true, L"audio before End")) passed = false;
    // An audio-only failure must be copyable even while video is informational.
    // The injected mixer error cannot affect a real endpoint or process.
    g_audioStartError = E_ACCESSDENIED;
    wchar_t audioError[512]{};
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) || g_audioRunning ||
        !IsWindowEnabled(copyErrorButton) ||
        !SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese)) {
        passed = false;
    }
    GetWindowTextW(GetDlgItem(control, 1019), audioError, _countof(audioError));
    if (!wcsstr(audioError, L"音频错误") || !wcsstr(audioError, L"80070005") ||
        !DispatchControlNotification(control, copyErrorButton, BN_CLICKED) ||
        g_clipboardWrites != 4 || wcscmp(g_clipboardText, audioError) != 0) {
        wprintf(L"FAIL: audio-only error was not localized and copied with its HRESULT\n");
        passed = false;
    }
    const LONG audioChoices = g_reportChooserCalls;
    DispatchControlNotification(control, saveErrorButton, BN_CLICKED);
    wchar_t videoReportWithAudioError[32768]{};
    if (!IsWindowEnabled(saveErrorButton) || g_reportChooserCalls != audioChoices + 1 ||
        !ReadUtf8Report(g_reportPath, videoReportWithAudioError) ||
        wcsstr(videoReportWithAudioError, audioError) ||
        g_clipboardWrites != 4 || wcscmp(g_clipboardText, audioError) != 0) {
        wprintf(L"FAIL: audio-only error enabled video report export or changed Copy error\n");
        passed = false;
    }
    g_audioStartError = S_OK;
    if (!SwitchLanguage(control, controller, UiLanguage::English) ||
        !DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        !ExpectAudioInputs(true, true, L"audio-only error retry") ||
        IsWindowEnabled(copyErrorButton)) {
        wprintf(L"FAIL: audio retry did not clear the copyable audio error\n");
        passed = false;
    }
    for (const auto& routeError : routeErrors) {
        g_audioResolveError = routeError.result;
        if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
            g_audioRunning ||
            !ExpectAudioConfigurationError(control, controller, routeError.text, true)) {
            wprintf(L"FAIL: active audio route error diagnosis\n");
            passed = false;
        }
        g_audioResolveError = S_OK;
        if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
            !ExpectAudioInputs(true, true, L"route error recovery") ||
            IsWindowEnabled(copyErrorButton)) passed = false;
    }
    // A disappearing game/process uses ERROR_NOT_FOUND too. With a healthy
    // route that is an application error, not a request to install VB-CABLE.
    g_gameAudioIdentityAvailable = false;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        g_audioRunning ||
        !ExpectAudioConfigurationError(control, controller, L"80070490", true)) {
        wprintf(L"FAIL: missing game audio identity was diagnosed as missing component\n");
        passed = false;
    }
    g_gameAudioIdentityAvailable = true;
    if (!DispatchControlNotification(control, audioRefresh, BN_CLICKED) ||
        !ExpectAudioInputs(true, true, L"game identity recovery") ||
        IsWindowEnabled(copyErrorButton)) passed = false;
    const HWND buttonEndedPreview = controller.PreviewWindow();
    if (!DispatchControlNotification(control, endButton, BN_CLICKED) ||
        controller.HasPreviewWindow() || controller.PreviewWindow() ||
        (buttonEndedPreview && IsWindow(buttonEndedPreview)) ||
        g_audioRunning || IsWindowEnabled(saveErrorButton) ||
        !ExpectCaptureControl(captureIpc, 1, false, L"End button")) {
        wprintf(L"FAIL: End button left the hidden preview or capture active\n");
        passed = false;
    }
    for (UINT tick = 0; tick < 64; ++tick) controller.Tick();
    if (controller.HasPreviewWindow() ||
        !ExpectCaptureControl(captureIpc, 1, false, L"Tick after End")) {
        passed = false;
    }

    // Resume the retained session at the last native game size. Discovery and
    // injection must not run a second time.
    // An ended stream can now retain a selected display preset instead of its
    // native size without recreating the window until Start is requested.
    if (!SelectWindowSize(control, 1) || controller.HasPreviewWindow() ||
        !ExpectCaptureControl(captureIpc, 1, false, L"preset selected after End")) {
        wprintf(L"FAIL: selecting an ended display preset restarted capture\n");
        passed = false;
    }
    if (!DispatchControlNotification(control, startButton, BN_CLICKED)) {
        wprintf(L"FAIL: retained-session Start dispatch failed\n");
        passed = false;
    }
    HWND resumedPreview = controller.PreviewWindow();
    if (!controller.HasPreviewWindow() || !resumedPreview ||
         !ExpectClientSize(resumedPreview, 1920, 1080,
                           L"resumed display preset") ||
         !ExpectHidden(resumedPreview, L"resumed preview") ||
         !ExpectPerMonitorV2(resumedPreview, L"resumed preview") ||
        g_findTargetCalls != 1 || g_injectCalls != 1 ||
        !ExpectCaptureControl(captureIpc, 0, true, L"Start resume")) {
        wprintf(L"FAIL: retained Start repeated discovery/injection or did "
                L"not restore the preview (find=%ld, inject=%ld)\n",
                g_findTargetCalls, g_injectCalls);
        passed = false;
    }
    if (captureIpc) {
        InterlockedAnd(
            &captureIpc->command,
            ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
    }
    controller.Tick();
    if (!ExpectAudioInputs(true, true, L"audio before preview X")) passed = false;
    if (!fcs::host::ResizePreviewWindowClient(resumedPreview, 913, 577)) passed = false;

    // A synchronous WM_CLOSE is the preview title-bar X path. It must route
    // through EndCapture without destroying the hidden controls window.
    if (!resumedPreview ||
        SendMessageW(resumedPreview, WM_CLOSE, 0, 0) != 0 ||
        controller.HasPreviewWindow() || controller.PreviewWindow() ||
        IsWindow(resumedPreview) || !ExpectHidden(control, L"control after X") ||
        g_audioRunning ||
        !ExpectCaptureControl(captureIpc, 1, false, L"preview X") ||
        g_findTargetCalls != 1 || g_injectCalls != 1) {
        wprintf(L"FAIL: preview X did not end the retained stream safely\n");
        passed = false;
    }

    // Cover the defensive NC-destroy path separately from the normal X. A
    // direct destruction must also stop the retained capture because no
    // consumer window remains.
    if (!DispatchControlNotification(control, startButton, BN_CLICKED)) {
        wprintf(L"FAIL: Start dispatch after preview X failed\n");
        passed = false;
    }
    HWND unexpectedlyDestroyedPreview = controller.PreviewWindow();
    if (!ExpectHidden(unexpectedlyDestroyedPreview,
                      L"preview before direct destruction") ||
        !ExpectClientSize(unexpectedlyDestroyedPreview, 913, 577,
                          L"Custom size retained after preview X") ||
        !ExpectCaptureControl(captureIpc, 0, true,
                              L"resume after preview X")) {
        passed = false;
    }
    if (captureIpc) {
        InterlockedAnd(
            &captureIpc->command,
            ~static_cast<LONG>(FCS_COMMAND_RECREATE_RESOURCES));
    }
    controller.Tick();
    if (!ExpectAudioInputs(true, true, L"audio before direct preview destruction")) passed = false;
    if (!unexpectedlyDestroyedPreview ||
        !DestroyWindow(unexpectedlyDestroyedPreview) ||
        controller.HasPreviewWindow() || controller.PreviewWindow() ||
        IsWindow(unexpectedlyDestroyedPreview) ||
        g_audioRunning ||
        !ExpectCaptureControl(captureIpc, 1, false,
                              L"unexpected preview destruction") ||
        g_findTargetCalls != 1 || g_injectCalls != 1) {
        wprintf(L"FAIL: direct preview destruction left capture active\n");
        passed = false;
    }
    wchar_t endedStatus[256]{};
    wchar_t statusAfterTick[256]{};
    if (statusLabel) {
        GetWindowTextW(statusLabel, endedStatus,
                       static_cast<int>(sizeof(endedStatus) /
                                        sizeof(endedStatus[0])));
    }
    // Cross the controller's periodic status-update boundary. A single Tick
    // would not prove that the no-preview guard keeps the ended text stable.
    Sleep(510);
    controller.Tick();
    if (statusLabel) {
        GetWindowTextW(statusLabel, statusAfterTick,
                       static_cast<int>(sizeof(statusAfterTick) /
                                        sizeof(statusAfterTick[0])));
    }
    if (!endedStatus[0] || !wcsstr(endedStatus, L"Stream ended.") ||
        lstrcmpW(endedStatus, statusAfterTick) != 0) {
        wprintf(L"FAIL: Tick overwrote the direct-destroy ended status\n");
        passed = false;
    }

    if (!SwitchLanguage(control, controller, UiLanguage::SimplifiedChinese) ||
        !ExpectText(statusLabel,
            L"共享画面已关闭。点击“开始 / 继续”重新打开。") ||
        IsWindowEnabled(copyErrorButton) ||
        !ExpectCaptureControl(captureIpc, 1, false, L"language switch after End")) {
        wprintf(L"FAIL: ended status did not switch language immediately\n");
        passed = false;
    }

    if (control && IsWindow(control)) DestroyWindow(control);
    controller.Shutdown();
    const LONG findCallsBeforeShutdownStart = g_findTargetCalls;
    const LONG injectCallsBeforeShutdownStart = g_injectCalls;
    controller.StartCapture();
    if (controller.HasPreviewWindow() ||
        FindUniqueCurrentThreadWindow(L"FcsControlWindow") ||
        g_findTargetCalls != findCallsBeforeShutdownStart ||
        g_injectCalls != injectCallsBeforeShutdownStart) {
        wprintf(L"FAIL: shutdown allowed the host to restart or left a "
                L"window alive\n");
        passed = false;
    }
    if (captureIpc) UnmapViewOfFile(captureIpc);
    if (captureMapping) CloseHandle(captureMapping);

    // A fresh controller uses the saved language before constructing controls.
    HostController reopened(instance, &CaptureClipboardText, &ChooseTestErrorReportPath);
    reopened.SetLanguage(fcs::host::LoadUiLanguage());
    if (!fcs::host::CreateHostWindows(instance, SW_HIDE, reopened)) {
        passed = false;
    }
    HWND reopenedControl = FindUniqueCurrentThreadWindow(L"FcsControlWindow");
    if (!reopenedControl || reopened.Language() != UiLanguage::SimplifiedChinese ||
        !ExpectText(GetDlgItem(reopenedControl, 1001), L"开始 / 继续") ||
        !VerifyTextFits(reopenedControl)) {
        wprintf(L"FAIL: saved Simplified Chinese startup\n");
        passed = false;
    }
    if (reopenedControl && !VerifyPreviewSetupDiagnostic(reopenedControl, reopened)) passed = false;
    if (reopenedControl) DestroyWindow(reopenedControl);
    reopened.Shutdown();
    DestroyWindow(g_dummyTarget);
    g_dummyTarget = nullptr;
    if (!VerifyMissingGameRuntimeDiagnostic(instance)) passed = false;

    if (!passed) return 1;
    wprintf(L"PASS: hidden UI dispatch, English/Simplified Chinese switching, "
            L"language persistence, diagnostics, text layout, Copy error, preview X, "
            L"retained resume, DPI, independent display presets, native resizing, and multiselect app audio lifecycle\n");
    return 0;
}
