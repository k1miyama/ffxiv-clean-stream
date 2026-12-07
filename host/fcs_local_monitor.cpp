#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <avrt.h>
#include <shellapi.h>
#include <wchar.h>

#include "fcs_audio.hpp"
#include "fcs_com.hpp"
#include "fcs_local_monitor.hpp"
#include "fcs_local_monitor_protocol.hpp"

namespace fcs::host {
namespace {

using detail::LocalMonitorProtocol;

struct Bridge {
    HANDLE mapping = nullptr;
    HANDLE dataReady = nullptr;
    HANDLE controlChanged = nullptr;
    HANDLE mutex = nullptr;
    HANDLE launcherProcess = nullptr;
    LocalMonitorProtocol* page = nullptr;
};

SRWLOCK g_bridgeLock = SRWLOCK_INIT;
Bridge g_child;
volatile LONG g_fallbackMuted = TRUE;
volatile LONG g_fallbackError = S_OK;

void CloseBridge(Bridge& bridge) {
    if (bridge.page) UnmapViewOfFile(bridge.page);
    if (bridge.mapping) CloseHandle(bridge.mapping);
    if (bridge.dataReady) CloseHandle(bridge.dataReady);
    if (bridge.controlChanged) CloseHandle(bridge.controlChanged);
    if (bridge.mutex) CloseHandle(bridge.mutex);
    if (bridge.launcherProcess) CloseHandle(bridge.launcherProcess);
    bridge = {};
}

ULONGLONG CreationTime(HANDLE process) {
    FILETIME created{}, ended{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &ended, &kernel, &user)) return 0;
    return static_cast<ULONGLONG>(created.dwLowDateTime) |
           (static_cast<ULONGLONG>(created.dwHighDateTime) << 32);
}

const wchar_t* Arguments() {
    const wchar_t* cursor = GetCommandLineW();
    if (*cursor == L'"') {
        ++cursor;
        while (*cursor && *cursor != L'"') ++cursor;
        if (*cursor) ++cursor;
    } else {
        while (*cursor && *cursor != L' ' && *cursor != L'\t') ++cursor;
    }
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    return cursor;
}

bool ReadHandle(const wchar_t*& cursor, HANDLE& handle) {
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    if (*cursor < L'0' || *cursor > L'9') return false;
    UINT_PTR value = 0;
    do {
        const UINT_PTR digit = static_cast<UINT_PTR>(*cursor - L'0');
        if (value > (UINTPTR_MAX - digit) / 10) return false;
        value = value * 10 + digit;
        ++cursor;
    } while (*cursor >= L'0' && *cursor <= L'9');
    if (*cursor && *cursor != L' ' && *cursor != L'\t') return false;
    handle = reinterpret_cast<HANDLE>(value);
    DWORD flags = 0;
    return handle && handle != INVALID_HANDLE_VALUE && GetHandleInformation(handle, &flags);
}

HRESULT AttachChild(const wchar_t* arguments) {
    HANDLE handles[5]{};
    for (UINT index = 0; index < _countof(handles); ++index) {
        if (!ReadHandle(arguments, handles[index])) return E_INVALIDARG;
        for (UINT prior = 0; prior < index; ++prior) {
            if (handles[index] == handles[prior]) return E_INVALIDARG;
        }
    }
    while (*arguments == L' ' || *arguments == L'\t') ++arguments;
    if (*arguments) return E_INVALIDARG;
    Bridge child;
    child.mapping = handles[0];
    child.dataReady = handles[1];
    child.controlChanged = handles[2];
    child.mutex = handles[3];
    child.launcherProcess = handles[4];
    child.page = static_cast<LocalMonitorProtocol*>(MapViewOfFile(
        child.mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LocalMonitorProtocol)));
    if (!child.page || !detail::IsLocalMonitorProtocolValid(*child.page) ||
        child.page->streamHostPid != GetCurrentProcessId() ||
        GetProcessId(child.launcherProcess) != child.page->launcherPid ||
        !child.page->launcherCreationTime ||
        CreationTime(child.launcherProcess) != child.page->launcherCreationTime ||
        WaitForSingleObject(child.launcherProcess, 0) != WAIT_TIMEOUT) {
        CloseBridge(child);
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    AcquireSRWLockExclusive(&g_bridgeLock);
    if (g_child.page) {
        ReleaseSRWLockExclusive(&g_bridgeLock);
        CloseBridge(child);
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    }
    g_child = child;
    ReleaseSRWLockExclusive(&g_bridgeLock);
    return S_OK;
}

HRESULT CreateBridge(Bridge& bridge) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    bridge.mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &inherit,
        PAGE_READWRITE, 0, sizeof(LocalMonitorProtocol), nullptr);
    bridge.dataReady = CreateEventW(&inherit, FALSE, FALSE, nullptr);
    bridge.controlChanged = CreateEventW(&inherit, FALSE, FALSE, nullptr);
    bridge.mutex = CreateMutexW(&inherit, FALSE, nullptr);
    bridge.launcherProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
        TRUE, GetCurrentProcessId());
    if (!bridge.mapping || !bridge.dataReady || !bridge.controlChanged ||
        !bridge.mutex || !bridge.launcherProcess) return HRESULT_FROM_WIN32(GetLastError());
    void* storage = MapViewOfFile(bridge.mapping, FILE_MAP_ALL_ACCESS,
                                  0, 0, sizeof(LocalMonitorProtocol));
    if (!storage) return HRESULT_FROM_WIN32(GetLastError());
    bridge.page = new (storage) LocalMonitorProtocol;
    bridge.page->launcherPid = GetCurrentProcessId();
    bridge.page->launcherCreationTime = CreationTime(bridge.launcherProcess);
    return bridge.page->launcherCreationTime ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

HRESULT LaunchStreamHost(Bridge& bridge, int showCommand, PROCESS_INFORMATION& child) {
    wchar_t executable[32768]{};
    const DWORD chars = GetModuleFileNameW(nullptr, executable, _countof(executable));
    if (!chars || chars >= _countof(executable) || chars > 32000) {
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }
    wchar_t command[32768]{};
    if (_snwprintf_s(command, _countof(command), _TRUNCATE,
            L"\"%s\" %s %llu %llu %llu %llu %llu", executable,
            detail::kStreamHostArgument,
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(bridge.mapping)),
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(bridge.dataReady)),
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(bridge.controlChanged)),
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(bridge.mutex)),
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(bridge.launcherProcess))) < 0) {
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    auto* attributes = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        HeapAlloc(GetProcessHeap(), 0, bytes));
    if (!attributes) return E_OUTOFMEMORY;
    HRESULT result = S_OK;
    const bool initialized = InitializeProcThreadAttributeList(attributes, 1, 0, &bytes) != FALSE;
    if (!initialized) result = HRESULT_FROM_WIN32(GetLastError());
    HANDLE handles[]{bridge.mapping, bridge.dataReady, bridge.controlChanged,
                     bridge.mutex, bridge.launcherProcess};
    if (SUCCEEDED(result) && !UpdateProcThreadAttribute(attributes, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr)) {
        result = HRESULT_FROM_WIN32(GetLastError());
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
    startup.StartupInfo.wShowWindow = static_cast<WORD>(showCommand);
    startup.lpAttributeList = attributes;
    if (SUCCEEDED(result) && !CreateProcessW(executable, command, nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
            nullptr, nullptr, &startup.StartupInfo, &child)) {
        result = HRESULT_FROM_WIN32(GetLastError());
    }
    // Inheritance is needed only for the one restricted stream-host launch.
    // A later user-requested browser must not inherit the PCM bridge handles.
    for (HANDLE handle : handles) SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
    if (initialized) DeleteProcThreadAttributeList(attributes);
    HeapFree(GetProcessHeap(), 0, attributes);
    if (FAILED(result)) return result;
    bridge.page->streamHostPid = child.dwProcessId;
    MemoryBarrier();
    if (ResumeThread(child.hThread) == static_cast<DWORD>(-1)) {
        result = HRESULT_FROM_WIN32(GetLastError());
        TerminateProcess(child.hProcess, 1);
        WaitForSingleObject(child.hProcess, 1000);
    }
    CloseHandle(child.hThread);
    child.hThread = nullptr;
    return result;
}

struct MonitorOutput {
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    HANDLE ready = nullptr;
    UINT capacity = 0;
    bool started = false;

    ~MonitorOutput() { Reset(); }

    void Reset() {
        if (started && client) client->Stop();
        ReleaseCom(render);
        ReleaseCom(client);
        ReleaseCom(device);
        if (ready) CloseHandle(ready);
        ready = nullptr;
        capacity = 0;
        started = false;
    }

    HRESULT Initialize(IMMDevice* selected) {
        Reset();
        device = selected;
        device->AddRef();
        HRESULT result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL,
            nullptr, reinterpret_cast<void**>(&client));
        if (FAILED(result)) return result;
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ready) return HRESULT_FROM_WIN32(GetLastError());
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 2;
        format.nSamplesPerSec = 48000;
        format.wBitsPerSample = 32;
        format.nBlockAlign = 8;
        format.nAvgBytesPerSec = 384000;
        GUID session{};
        result = CoCreateGuid(&session);
        if (SUCCEEDED(result)) result = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST,
            300000, 0, &format, &session);
        if (SUCCEEDED(result)) result = client->SetEventHandle(ready);
        if (SUCCEEDED(result)) result = client->GetBufferSize(&capacity);
        if (SUCCEEDED(result)) result = client->GetService(__uuidof(IAudioRenderClient),
            reinterpret_cast<void**>(&render));
        BYTE* silence = nullptr;
        if (SUCCEEDED(result)) result = render->GetBuffer(capacity, &silence);
        if (SUCCEEDED(result)) result = render->ReleaseBuffer(capacity, AUDCLNT_BUFFERFLAGS_SILENT);
        if (SUCCEEDED(result)) result = client->Start();
        if (SUCCEEDED(result)) started = true;
        return result;
    }

    HRESULT Play(Bridge& bridge, LONG generation) {
        UINT padding = 0;
        HRESULT result = client->GetCurrentPadding(&padding);
        if (FAILED(result)) return result;
        if (padding > capacity) return E_UNEXPECTED;
        const UINT count = capacity - padding;
        if (!count) return S_OK;
        BYTE* data = nullptr;
        result = render->GetBuffer(count, &data);
        if (FAILED(result)) return result;
        ZeroMemory(data, static_cast<SIZE_T>(count) * 2 * sizeof(float));
        const DWORD acquired = WaitForSingleObject(bridge.mutex, 0);
        if (acquired == WAIT_OBJECT_0) {
            detail::ReadLocalMonitorFrames(*bridge.page, reinterpret_cast<float*>(data), count);
            ReleaseMutex(bridge.mutex);
        } else if (acquired == WAIT_ABANDONED) {
            bridge.page->frames.Reset();
            bridge.page->ringGeneration = bridge.page->generation;
            ReleaseMutex(bridge.mutex);
            render->ReleaseBuffer(count, AUDCLNT_BUFFERFLAGS_SILENT);
            return HRESULT_FROM_WIN32(ERROR_ABANDONED_WAIT_0);
        } else if (acquired != WAIT_TIMEOUT) {
            render->ReleaseBuffer(count, AUDCLNT_BUFFERFLAGS_SILENT);
            return HRESULT_FROM_WIN32(GetLastError());
        }
        const bool muted = bridge.page->muted || bridge.page->closing ||
            generation != bridge.page->generation;
        return render->ReleaseBuffer(count, muted ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
    }
};

HRESULT DefaultEndpoint(IMMDeviceEnumerator* enumerator, IMMDevice** device,
                         wchar_t (&id)[kAudioEndpointIdChars]) {
    *device = nullptr;
    HRESULT result = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device);
    wchar_t* actual = nullptr;
    if (SUCCEEDED(result)) result = (*device)->GetId(&actual);
    if (SUCCEEDED(result) && (!actual || wcslen(actual) >= _countof(id))) {
        result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    if (SUCCEEDED(result)) wcsncpy_s(id, actual, _TRUNCATE);
    CoTaskMemFree(actual);
    return result;
}

HRESULT ValidateMonitorEndpoint(const wchar_t* id) {
    AudioOutputList outputs;
    const HRESULT result = EnumerateAudioOutputs(outputs);
    if (FAILED(result)) return result;
    for (UINT index = 0; index < outputs.count; ++index) {
        if (_wcsicmp(outputs.items[index].id, id) == 0) {
            return outputs.items[index].streamComponent
                ? HRESULT_FROM_WIN32(ERROR_INVALID_STATE) : S_OK;
        }
    }
    // Failure to classify the default must never turn into permission to feed
    // the local monitor back into the virtual stream endpoint.
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

DWORD WINAPI OpenStreamAudioSetup(void*) {
    // Browser activation must originate outside the stream host's process
    // tree, and Shell/DDE activation belongs on its own STA thread.
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(initialized)) {
        ShellExecuteW(nullptr, L"open", L"https://vb-audio.com/Cable/",
                      nullptr, nullptr, SW_SHOWNORMAL);
        CoUninitialize();
    }
    return 0;
}

void RunMonitor(Bridge& bridge, HANDLE childProcess) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    MonitorOutput output;
    LONG generation = -1;
    bool attempted = false;
    wchar_t endpointId[kAudioEndpointIdChars]{};
    ULONGLONG lastDeviceCheck = 0;
    DWORD task = 0;
    HANDLE scheduling = nullptr;
    HANDLE setupThread = nullptr;
    while (WaitForSingleObject(childProcess, 0) == WAIT_TIMEOUT) {
        if (setupThread && WaitForSingleObject(setupThread, 0) == WAIT_OBJECT_0) {
            CloseHandle(setupThread);
            setupThread = nullptr;
        }
        if (detail::TakeLocalMonitorSetupRequest(*bridge.page) && !setupThread &&
            !bridge.page->closing) {
            // Coalesce repeated clicks while the same browser activation is
            // still running. No URL is accepted from the sharing process.
            setupThread = CreateThread(nullptr, 0, &OpenStreamAudioSetup, nullptr, 0, nullptr);
        }
        const bool muted = bridge.page->muted || bridge.page->closing;
        const LONG currentGeneration = InterlockedCompareExchange(&bridge.page->generation, 0, 0);
        if (muted || currentGeneration != generation) {
            output.Reset();
            attempted = false;
            lastDeviceCheck = 0;
            endpointId[0] = L'\0';
            generation = currentGeneration;
            const DWORD acquired = WaitForSingleObject(bridge.mutex, 0);
            if (acquired == WAIT_OBJECT_0 || acquired == WAIT_ABANDONED) {
                detail::SyncLocalMonitorGeneration(*bridge.page);
                if (muted || acquired == WAIT_ABANDONED) bridge.page->frames.Reset();
                ReleaseMutex(bridge.mutex);
            }
        }
        if (!muted) {
            const ULONGLONG now = GetTickCount64();
            if (!attempted || now - lastDeviceCheck >= 500) {
                HRESULT result = com;
                if (SUCCEEDED(result) && !enumerator) result = CoCreateInstance(
                    __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                    __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
                IMMDevice* selected = nullptr;
                wchar_t nextId[kAudioEndpointIdChars]{};
                if (SUCCEEDED(result)) result = DefaultEndpoint(enumerator, &selected, nextId);
                const bool changed = _wcsicmp(endpointId, nextId) != 0;
                if (SUCCEEDED(result)) {
                    // Feeding the monitoring copy back into the virtual stream
                    // endpoint could duplicate the stream or create feedback.
                    result = ValidateMonitorEndpoint(nextId);
                }
                if (FAILED(result)) {
                    output.Reset();
                    InterlockedExchange(&bridge.page->error, result);
                } else if (!attempted || changed || !output.client) {
                    result = output.Initialize(selected);
                    if (FAILED(result)) output.Reset();
                    InterlockedExchange(&bridge.page->error, result);
                }
                if (nextId[0]) wcsncpy_s(endpointId, nextId, _TRUNCATE);
                ReleaseCom(selected);
                attempted = true;
                lastDeviceCheck = now;
            }
            if (output.client) {
                if (!scheduling) scheduling = AvSetMmThreadCharacteristicsW(L"Audio", &task);
                const HRESULT result = output.Play(bridge, generation);
                if (FAILED(result)) {
                    output.Reset();
                    InterlockedExchange(&bridge.page->error, result);
                }
            }
        }
        HANDLE waits[5]{childProcess, bridge.controlChanged, bridge.dataReady};
        DWORD count = 3;
        if (output.ready) waits[count++] = output.ready;
        if (setupThread) waits[count++] = setupThread;
        const DWORD wait = WaitForMultipleObjects(count, waits, FALSE, muted ? INFINITE : 100);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) break;
    }
    output.Reset();
    // The callback uses no bridge state. Closing the handle here must not
    // delay shutdown if the shell is still waiting on a browser or DDE.
    if (setupThread) CloseHandle(setupThread);
    ReleaseCom(enumerator);
    if (scheduling) AvRevertMmThreadCharacteristics(scheduling);
    if (SUCCEEDED(com)) CoUninitialize();
}

} // namespace

bool EnterStreamHostOrRunLauncher(HINSTANCE instance, int showCommand, int& exitCode) {
    (void)instance;
    exitCode = 1;
    const wchar_t* arguments = Arguments();
    const size_t flagChars = _countof(detail::kStreamHostArgument) - 1;
    if (wcsncmp(arguments, detail::kStreamHostArgument, flagChars) == 0 &&
        (!arguments[flagChars] || arguments[flagChars] == L' ' || arguments[flagChars] == L'\t')) {
        const HRESULT attached = AttachChild(arguments + flagChars);
        InterlockedExchange(&g_fallbackError, attached);
        return SUCCEEDED(attached);
    }
    // Command-line options are intentionally not forwarded to a shell or to
    // another executable. The stream host is always this same binary.
    Bridge bridge;
    HRESULT result = CreateBridge(bridge);
    PROCESS_INFORMATION child{};
    if (SUCCEEDED(result)) result = LaunchStreamHost(bridge, showCommand, child);
    if (SUCCEEDED(result)) {
        RunMonitor(bridge, child.hProcess);
        InterlockedExchange(&bridge.page->closing, TRUE);
        detail::SetLocalMonitorMutedFlag(*bridge.page, true);
        // Normally RunMonitor ended because this handle is signaled. On a
        // monitor wait failure, closing the launcher still wakes the child's
        // lifetime wait so it can stop capture and exit safely.
        DWORD childExit = 1;
        if (GetExitCodeProcess(child.hProcess, &childExit) && childExit != STILL_ACTIVE) {
            exitCode = static_cast<int>(childExit);
        }
    } else {
        InterlockedExchange(&g_fallbackError, result);
    }
    if (child.hThread) CloseHandle(child.hThread);
    if (child.hProcess) CloseHandle(child.hProcess);
    CloseBridge(bridge);
    return false;
}

void CloseLocalMonitorBridge() {
    AcquireSRWLockExclusive(&g_bridgeLock);
    if (g_child.page) {
        InterlockedExchange(&g_child.page->closing, TRUE);
        detail::SetLocalMonitorMutedFlag(*g_child.page, true);
        SetEvent(g_child.controlChanged);
    }
    CloseBridge(g_child);
    InterlockedExchange(&g_fallbackMuted, TRUE);
    InterlockedExchange(&g_fallbackError, S_OK);
    ReleaseSRWLockExclusive(&g_bridgeLock);
}

HANDLE LocalMonitorLauncherProcess() {
    AcquireSRWLockShared(&g_bridgeLock);
    HANDLE result = g_child.launcherProcess;
    ReleaseSRWLockShared(&g_bridgeLock);
    return result;
}

bool IsLocalPreviewMuted() {
    AcquireSRWLockShared(&g_bridgeLock);
    const bool muted = g_child.page
        ? InterlockedCompareExchange(&g_child.page->muted, 0, 0) != FALSE
        : InterlockedCompareExchange(&g_fallbackMuted, 0, 0) != FALSE;
    ReleaseSRWLockShared(&g_bridgeLock);
    return muted;
}

void SetLocalPreviewMuted(bool muted) {
    InterlockedExchange(&g_fallbackMuted, muted ? TRUE : FALSE);
    AcquireSRWLockShared(&g_bridgeLock);
    if (g_child.page) {
        detail::SetLocalMonitorMutedFlag(*g_child.page, muted);
        InterlockedExchange(&g_child.page->error, S_OK);
        SetEvent(g_child.controlChanged);
    }
    ReleaseSRWLockShared(&g_bridgeLock);
}

HRESULT LocalPreviewError() {
    AcquireSRWLockShared(&g_bridgeLock);
    const HRESULT result = g_child.page
        ? InterlockedCompareExchange(&g_child.page->error, 0, 0)
        : InterlockedCompareExchange(&g_fallbackError, 0, 0);
    ReleaseSRWLockShared(&g_bridgeLock);
    return result;
}

void RequestStreamAudioSetup() {
    AcquireSRWLockShared(&g_bridgeLock);
    if (g_child.page && !g_child.page->closing &&
        WaitForSingleObject(g_child.launcherProcess, 0) == WAIT_TIMEOUT) {
        detail::RequestLocalMonitorSetup(*g_child.page);
        SetEvent(g_child.controlChanged);
    }
    ReleaseSRWLockShared(&g_bridgeLock);
}

void PublishLocalPreview(const float* stereoSamples, UINT frames) {
    if (!stereoSamples || !frames || !TryAcquireSRWLockShared(&g_bridgeLock)) return;
    if (g_child.page && !g_child.page->muted && !g_child.page->closing &&
        WaitForSingleObject(g_child.launcherProcess, 0) == WAIT_TIMEOUT) {
        const DWORD acquired = WaitForSingleObject(g_child.mutex, 0);
        if (acquired == WAIT_OBJECT_0) {
            detail::QueueLocalMonitorFrames(*g_child.page, stereoSamples, frames);
            ReleaseMutex(g_child.mutex);
            SetEvent(g_child.dataReady);
        } else if (acquired == WAIT_ABANDONED) {
            g_child.page->frames.Reset();
            g_child.page->ringGeneration = g_child.page->generation;
            ReleaseMutex(g_child.mutex);
        }
    }
    ReleaseSRWLockShared(&g_bridgeLock);
}

} // namespace fcs::host
