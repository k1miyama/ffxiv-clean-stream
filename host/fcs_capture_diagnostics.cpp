#include "fcs_capture_diagnostics.hpp"
#include "fcs_com.hpp"

#include <commdlg.h>
#include <dxgi.h>
#include <tlhelp32.h>
#include <winver.h>
#include <stdint.h>
#include <wchar.h>

namespace fcs::host {
namespace {

class ReportWriter final {
public:
    ReportWriter(UiLanguage language, wchar_t* text, size_t chars)
        : language_(language), text_(text), chars_(chars) {
        while (used_ < chars_ && text_[used_]) ++used_;
        const size_t notice = wcslen(UiText(language_, L"\r\n[Graphics runtime details truncated]\r\n"));
        limit_ = chars_ > notice + 1 ? chars_ - notice : chars_;
    }

    template <typename... Values>
    void Append(const wchar_t* pattern, Values... values) {
        if (truncated_ || used_ >= chars_) return;
        if (used_ < limit_) {
            const int written = _snwprintf_s(text_ + used_, limit_ - used_,
                _TRUNCATE, UiText(language_, pattern), values...);
            if (written >= 0) {
                used_ += static_cast<size_t>(written);
                return;
            }
            used_ = wcslen(text_);
        }
        truncated_ = true;
        wcsncpy_s(text_ + used_, chars_ - used_,
            UiText(language_, L"\r\n[Graphics runtime details truncated]\r\n"), _TRUNCATE);
    }

    const wchar_t* Label(const wchar_t* text) const { return UiText(language_, text); }

private:
    UiLanguage language_;
    wchar_t* text_;
    size_t chars_;
    size_t used_ = 0;
    size_t limit_ = 0;
    bool truncated_ = false;
};

struct VersionTranslation {
    WORD language;
    WORD codepage;
};

void WriteVersionString(ReportWriter& writer, void* data,
                         const VersionTranslation* translations, UINT count,
                         const wchar_t* property, const wchar_t* label) {
    for (UINT index = 0; index < count; ++index) {
        wchar_t query[96]{};
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%s",
            translations[index].language, translations[index].codepage, property);
        wchar_t* value = nullptr;
        UINT characters = 0;
        if (VerQueryValueW(data, query, reinterpret_cast<void**>(&value), &characters) &&
            value && characters > 1) {
            const UINT length = characters - 1 > 512 ? 512 : characters - 1;
            writer.Append(L"%s: %.*s%s\r\n", writer.Label(label),
                static_cast<int>(length), value,
                characters - 1 > length ? writer.Label(L" (truncated)") : L"");
            return;
        }
    }
    writer.Append(L"%s: unavailable\r\n", writer.Label(label));
}

void WriteFileVersion(ReportWriter& writer, const wchar_t* path) {
    DWORD unused = 0;
    const DWORD bytes = GetFileVersionInfoSizeW(path, &unused);
    if (!bytes) {
        writer.Append(L"File version information unavailable (Win32 %lu)\r\n", GetLastError());
        return;
    }
    void* data = HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!data) {
        writer.Append(L"File version information unavailable (out of memory)\r\n");
        return;
    }
    if (!GetFileVersionInfoW(path, 0, bytes, data)) {
        const DWORD error = GetLastError();
        HeapFree(GetProcessHeap(), 0, data);
        writer.Append(L"File version information unavailable (Win32 %lu)\r\n", error);
        return;
    }
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixedBytes = 0;
    if (VerQueryValueW(data, L"\\", reinterpret_cast<void**>(&fixed), &fixedBytes) &&
        fixed && fixedBytes >= sizeof(*fixed) && fixed->dwSignature == 0xFEEF04BD) {
        writer.Append(L"File version: %u.%u.%u.%u\r\n",
            static_cast<UINT>(HIWORD(fixed->dwFileVersionMS)),
            static_cast<UINT>(LOWORD(fixed->dwFileVersionMS)),
            static_cast<UINT>(HIWORD(fixed->dwFileVersionLS)),
            static_cast<UINT>(LOWORD(fixed->dwFileVersionLS)));
    } else {
        writer.Append(L"File version: unavailable\r\n");
    }
    VersionTranslation* translations = nullptr;
    UINT translationBytes = 0;
    const bool translated = VerQueryValueW(data, L"\\VarFileInfo\\Translation",
        reinterpret_cast<void**>(&translations), &translationBytes) && translations;
    const UINT count = translated ? translationBytes / sizeof(VersionTranslation) : 0;
    WriteVersionString(writer, data, translations, count, L"ProductName", L"Product");
    WriteVersionString(writer, data, translations, count, L"CompanyName", L"Company");
    WriteVersionString(writer, data, translations, count, L"FileDescription", L"Description");
    HeapFree(GetProcessHeap(), 0, data);
}

bool IsGraphicsModule(const wchar_t* name) {
    const wchar_t* names[] = {
        L"d3d11.dll", L"dxgi.dll", L"d3d11on12.dll", L"vulkan-1.dll",
        L"reshade64.dll", L"gshade64.dll",
    };
    for (const auto* candidate : names) {
        if (_wcsicmp(name, candidate) == 0) return true;
    }
    return false;
}

void WriteProcessModules(ReportWriter& writer, DWORD pid, const wchar_t* role) {
    if (!pid) {
        writer.Append(L"\r\n%s: unavailable (no active capture target)\r\n", writer.Label(role));
        return;
    }
    writer.Append(L"\r\n%s (PID %lu)\r\n", writer.Label(role), pid);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) {
        writer.Append(L"Module information unavailable (Win32 %lu)\r\n", GetLastError());
        return;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    BOOL more = Module32FirstW(snapshot, &entry);
    if (!more) {
        writer.Append(L"Module information unavailable (Win32 %lu)\r\n", GetLastError());
    } else {
        do {
            if (IsGraphicsModule(entry.szModule)) {
                found = true;
                writer.Append(L"Module: %s\r\nPath: %s\r\n", entry.szModule, entry.szExePath);
                WriteFileVersion(writer, entry.szExePath);
            }
            more = Module32NextW(snapshot, &entry);
        } while (more);
        const DWORD error = GetLastError();
        if (error != ERROR_NO_MORE_FILES) {
            writer.Append(L"Module enumeration incomplete (Win32 %lu)\r\n", error);
        } else if (!found) {
            writer.Append(L"No listed graphics modules were found.\r\n");
        }
    }
    CloseHandle(snapshot);
}

void WriteKnownLogs(ReportWriter& writer, DWORD gamePid) {
    writer.Append(L"\r\nKnown graphics logs (existence only):\r\n");
    if (!gamePid) {
        writer.Append(L"Game log location unavailable (no active capture target)\r\n");
        return;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, gamePid);
    if (!process) {
        writer.Append(L"Game log location unavailable (Win32 %lu)\r\n", GetLastError());
        return;
    }
    wchar_t path[32768]{};
    DWORD length = _countof(path);
    const BOOL queried = QueryFullProcessImageNameW(process, 0, path, &length);
    const DWORD queryError = queried ? ERROR_SUCCESS : GetLastError();
    CloseHandle(process);
    if (!queried) {
        writer.Append(L"Game log location unavailable (Win32 %lu)\r\n", queryError);
        return;
    }
    wchar_t* separator = wcsrchr(path, L'\\');
    if (!separator) {
        writer.Append(L"Game log location unavailable (invalid executable path)\r\n");
        return;
    }
    const size_t directoryChars = static_cast<size_t>(separator + 1 - path);
    const wchar_t* names[] = {
        L"ffxiv_dx11_d3d11.log", L"ffxiv_dx11_dxgi.log", L"ReShade.log", L"GShade.log",
    };
    for (const auto* name : names) {
        if (wcscpy_s(path + directoryChars, _countof(path) - directoryChars, name) != 0) {
            writer.Append(L"%s: location too long\r\n", name);
            continue;
        }
        const DWORD attributes = GetFileAttributesW(path);
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            writer.Append(L"Present: %s\r\n", path);
        } else if (attributes != INVALID_FILE_ATTRIBUTES) {
            writer.Append(L"%s: not a file\r\n", path);
        } else {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                writer.Append(L"Absent: %s\r\n", name);
            } else {
                writer.Append(L"%s: unavailable (Win32 %lu)\r\n", name, error);
            }
        }
    }
}

void WriteDisplayDrivers(ReportWriter& writer) {
    writer.Append(L"\r\nDisplay drivers:\r\n");
    IDXGIFactory1* factory = nullptr;
    const HRESULT created = CreateDXGIFactory1(__uuidof(IDXGIFactory1),
        reinterpret_cast<void**>(&factory));
    if (FAILED(created)) {
        writer.Append(L"Display-driver information unavailable (HRESULT 0x%08lX)\r\n",
            static_cast<unsigned long>(created));
        return;
    }
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        const HRESULT enumerated = factory->EnumAdapters1(index, &adapter);
        if (enumerated == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(enumerated)) {
            writer.Append(L"Adapter enumeration incomplete (HRESULT 0x%08lX)\r\n",
                static_cast<unsigned long>(enumerated));
            break;
        }
        DXGI_ADAPTER_DESC1 description{};
        const HRESULT described = adapter->GetDesc1(&description);
        if (SUCCEEDED(described)) {
            const unsigned long long luid = static_cast<uint32_t>(description.AdapterLuid.LowPart) |
                (static_cast<unsigned long long>(static_cast<uint32_t>(description.AdapterLuid.HighPart)) << 32);
            writer.Append(L"GPU: %s (vendor 0x%04X, device 0x%04X, LUID 0x%016llX)\r\n",
                description.Description, description.VendorId, description.DeviceId, luid);
        } else {
            writer.Append(L"Adapter description unavailable (HRESULT 0x%08lX)\r\n",
                static_cast<unsigned long>(described));
        }
        LARGE_INTEGER version{};
        // IDXGIDevice requests the UMD version; a D3D11 interface IID would
        // instead return unsupported from this DXGI capability query.
        const HRESULT supported = adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version);
        if (SUCCEEDED(supported)) {
            writer.Append(L"Driver version: %u.%u.%u.%u\r\n",
                static_cast<UINT>(HIWORD(version.HighPart)), static_cast<UINT>(LOWORD(version.HighPart)),
                static_cast<UINT>(HIWORD(version.LowPart)), static_cast<UINT>(LOWORD(version.LowPart)));
        } else {
            writer.Append(L"Driver version unavailable (HRESULT 0x%08lX)\r\n",
                static_cast<unsigned long>(supported));
        }
        ReleaseCom(adapter);
    }
    ReleaseCom(factory);
}

HRESULT ChooseCaptureReportPath(HWND owner, UiLanguage language,
                            wchar_t* path, size_t pathChars) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    if (_snwprintf_s(path, pathChars, _TRUNCATE,
        L"FfxivCleanStream-report-%04u%02u%02u-%02u%02u%02u.txt",
        static_cast<UINT>(now.wYear), static_cast<UINT>(now.wMonth),
        static_cast<UINT>(now.wDay), static_cast<UINT>(now.wHour),
        static_cast<UINT>(now.wMinute), static_cast<UINT>(now.wSecond)) < 0) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = UiText(language, L"Text files (*.txt)\0*.txt\0\0");
    dialog.nFilterIndex = 1;
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(pathChars);
    dialog.lpstrTitle = UiText(language, L"Save capture report");
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST |
        OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&dialog)) return S_OK;
    const DWORD error = CommDlgExtendedError();
    return error ? HRESULT_FROM_WIN32(error) : S_FALSE;
}

HRESULT WriteReportBytes(HANDLE file, const void* data, DWORD bytes) {
    const BYTE* next = static_cast<const BYTE*>(data);
    while (bytes) {
        DWORD written = 0;
        if (!WriteFile(file, next, bytes, &written, nullptr)) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (!written) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        next += written;
        bytes -= written;
    }
    return S_OK;
}

} // namespace

void AppendCaptureRuntimeDiagnostics(DWORD gamePid, UiLanguage language,
                                     wchar_t* report, size_t reportChars) {
    if (!report || !reportChars) return;
    ReportWriter writer(language, report, reportChars);
    writer.Append(L"\r\n\r\nGraphics runtime details:\r\n");
    WriteProcessModules(writer, gamePid, L"Game process");
    WriteProcessModules(writer, GetCurrentProcessId(), L"Preview process");
    WriteKnownLogs(writer, gamePid);
    WriteDisplayDrivers(writer);
}

HRESULT SaveCaptureReport(HWND owner, UiLanguage language,
                              const wchar_t* report,
                              CaptureReportPathChooser chooser) {
    if (!report) return E_INVALIDARG;
    wchar_t path[MAX_PATH]{};
    const HRESULT selected = (chooser ? chooser : ChooseCaptureReportPath)(
        owner, language, path, _countof(path));
    if (selected != S_OK) return selected;
    if (!path[0] || wcsnlen_s(path, _countof(path)) == _countof(path)) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }

    wchar_t destination[MAX_PATH]{};
    wchar_t* filename = nullptr;
    const DWORD fullLength = GetFullPathNameW(path, _countof(destination),
        destination, &filename);
    if (!fullLength) return HRESULT_FROM_WIN32(GetLastError());
    if (fullLength >= _countof(destination)) {
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }
    if (!filename || !*filename) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    wchar_t directory[MAX_PATH]{};
    wcsncpy_s(directory, destination, static_cast<size_t>(filename - destination));

    const int utf8Bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        report, -1, nullptr, 0, nullptr, nullptr);
    if (!utf8Bytes) return HRESULT_FROM_WIN32(GetLastError());
    char* utf8 = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, utf8Bytes));
    if (!utf8) return E_OUTOFMEMORY;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, report, -1,
        utf8, utf8Bytes, nullptr, nullptr)) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        HeapFree(GetProcessHeap(), 0, utf8);
        return error;
    }

    // Stage beside the destination so replacement stays on the same volume
    // and a failed write or rename cannot truncate an existing report.
    wchar_t stagedPath[MAX_PATH]{};
    if (!GetTempFileNameW(directory, L"FCS", 0, stagedPath)) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        HeapFree(GetProcessHeap(), 0, utf8);
        return error;
    }
    HANDLE file = CreateFileW(stagedPath, GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HRESULT result = S_OK;
    if (file == INVALID_HANDLE_VALUE) {
        result = HRESULT_FROM_WIN32(GetLastError());
    } else {
        const BYTE bom[] = {0xEF, 0xBB, 0xBF};
        result = WriteReportBytes(file, bom, sizeof(bom));
        if (SUCCEEDED(result)) {
            result = WriteReportBytes(file, utf8, static_cast<DWORD>(utf8Bytes - 1));
        }
        if (SUCCEEDED(result) && !FlushFileBuffers(file)) {
            result = HRESULT_FROM_WIN32(GetLastError());
        }
        if (!CloseHandle(file) && SUCCEEDED(result)) {
            result = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    HeapFree(GetProcessHeap(), 0, utf8);
    if (SUCCEEDED(result) && !MoveFileExW(stagedPath, destination,
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        result = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(result)) DeleteFileW(stagedPath);
    return result;
}

} // namespace fcs::host
