// The real monitor receives zero samples only. Nonzero PCM fidelity is tested
// against the production in-memory protocol without opening an audio endpoint.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../host/fcs_local_monitor.hpp"
#include "../host/fcs_local_monitor_protocol.hpp"

namespace {

using namespace fcs::host;
using namespace fcs::host::detail;
constexpr wchar_t kTelemetryEnvironment[] = L"FCS_LOCAL_MONITOR_TEST_MAP";
constexpr wchar_t kCanaryEnvironment[] = L"FCS_LOCAL_MONITOR_TEST_CANARY";
constexpr wchar_t kCanaryNameEnvironment[] = L"FCS_LOCAL_MONITOR_TEST_CANARY_NAME";
constexpr DWORD kTimeout = 5000;

enum class Scenario : LONG { Normal, ParentDeath, ChildDeath };

struct alignas(64) Telemetry {
    DWORD launcherPid;
    DWORD childPid;
    ULONGLONG childCreationTime;
    volatile LONG ready;
    volatile LONG childResult;
    volatile LONG defaultMuted;
    volatile LONG unexpectedHandle;
    volatile LONG ancestryCorrect;
    volatile LONG toggled;
    volatile LONG monitorError;
    volatile LONG scenario;
};

bool Expect(bool condition, const char* message) {
    if (!condition) printf("FAIL: %s\n", message);
    return condition;
}

ULONGLONG CreationTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    return static_cast<ULONGLONG>(created.dwLowDateTime) |
        (static_cast<ULONGLONG>(created.dwHighDateTime) << 32);
}

DWORD ParentId(DWORD pid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD parent = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == pid) { parent = entry.th32ParentProcessID; break; }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return parent;
}

bool IsAncestor(DWORD ancestor, DWORD process) {
    for (UINT depth = 0; depth < 128; ++depth) {
        const DWORD parent = ParentId(process);
        if (!parent || parent == process) return false;
        if (parent == ancestor) return true;
        process = parent;
    }
    return false;
}

bool ProtocolFidelity() {
    LocalMonitorProtocol page;
    page.launcherPid = 1;
    page.streamHostPid = 2;
    if (!Expect(!TakeLocalMonitorSetupRequest(page), "setup is never requested automatically")) return false;
    RequestLocalMonitorSetup(page);
    RequestLocalMonitorSetup(page);
    if (!Expect(TakeLocalMonitorSetupRequest(page) && !TakeLocalMonitorSetupRequest(page),
                "setup requests are delegated and coalesced without opening a browser in the stream process")) return false;
    const float streamPcm[]{0.125f, -0.25f, 0.75f, -0.875f, 0.5f, 0.25f};
    float original[_countof(streamPcm)]{};
    memcpy(original, streamPcm, sizeof(streamPcm));
    float local[10]{};
    if (!Expect(IsLocalMonitorProtocolValid(page) && page.muted &&
                QueueLocalMonitorFrames(page, streamPcm, 3) == 0 && page.frames.Size() == 0 &&
                ReadLocalMonitorFrames(page, local, 5) == 0,
                "local playback defaults muted and cannot queue PCM")) return false;
    SetLocalMonitorMutedFlag(page, false);
    QueueLocalMonitorFrames(page, streamPcm, 3);
    if (!Expect(ReadLocalMonitorFrames(page, local, 5) == 3 &&
                memcmp(local, streamPcm, sizeof(streamPcm)) == 0 &&
                local[6] == 0 && local[7] == 0 && local[8] == 0 && local[9] == 0,
                "monitor transport preserves stereo PCM and fills an underflow with silence")) return false;
    QueueLocalMonitorFrames(page, streamPcm, 3);
    SetLocalMonitorMutedFlag(page, true);
    memset(local, 0x7f, sizeof(local));
    if (!Expect(ReadLocalMonitorFrames(page, local, 5) == 0 && page.frames.Size() == 0,
                "muting discards all queued local playback")) return false;
    for (float sample : local) {
        if (!Expect(sample == 0.0f, "muting produces exact local silence")) return false;
    }
    SetLocalMonitorMutedFlag(page, false);
    if (!Expect(ReadLocalMonitorFrames(page, local, 5) == 0,
                "unmuting cannot replay stale pre-mute audio")) return false;
    QueueLocalMonitorFrames(page, streamPcm, 3);
    if (!Expect(ReadLocalMonitorFrames(page, local, 5) == 3 &&
                memcmp(local, streamPcm, sizeof(streamPcm)) == 0 &&
                memcmp(original, streamPcm, sizeof(streamPcm)) == 0,
                "local mute toggles never modify caller-owned stream PCM")) return false;
    InterlockedExchange(&page.closing, TRUE);
    QueueLocalMonitorFrames(page, streamPcm, 3);
    if (!Expect(ReadLocalMonitorFrames(page, local, 5) == 0,
                "a closing bridge cannot play more audio")) return false;
    ++page.version;
    return Expect(!IsLocalMonitorProtocolValid(page), "incompatible shared protocols are rejected");
}

Telemetry* OpenTelemetry(HANDLE& mapping) {
    wchar_t name[128]{};
    if (!GetEnvironmentVariableW(kTelemetryEnvironment, name, _countof(name))) return nullptr;
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    return mapping ? static_cast<Telemetry*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS,
        0, 0, sizeof(Telemetry))) : nullptr;
}

bool HasInheritedCanary() {
    wchar_t value[64]{}, name[128]{};
    if (!GetEnvironmentVariableW(kCanaryEnvironment, value, _countof(value)) ||
        !GetEnvironmentVariableW(kCanaryNameEnvironment, name, _countof(name))) return true;
    const auto candidate = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(wcstoull(value, nullptr, 10)));
    DWORD flags = 0;
    // Check before opening a comparison handle, which could otherwise reuse
    // the numeric value of an absent inherited handle.
    if (!GetHandleInformation(candidate, &flags)) return false;
    HANDLE comparison = OpenEventW(SYNCHRONIZE, FALSE, name);
    using CompareHandles = BOOL(WINAPI*)(HANDLE, HANDLE);
    const HMODULE kernel = GetModuleHandleW(L"kernelbase.dll");
    const auto compare = kernel ? reinterpret_cast<CompareHandles>(
        GetProcAddress(kernel, "CompareObjectHandles")) : nullptr;
    const bool same = !compare || !comparison || compare(candidate, comparison);
    if (comparison) CloseHandle(comparison);
    return same;
}

int StreamHostBody(Telemetry& telemetry) {
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    telemetry.childPid = GetCurrentProcessId();
    telemetry.childCreationTime = CreationTime(GetCurrentProcess());
    telemetry.defaultMuted = IsLocalPreviewMuted() ? TRUE : FALSE;
    telemetry.unexpectedHandle = HasInheritedCanary() ? TRUE : FALSE;
    telemetry.ancestryCorrect = ParentId(GetCurrentProcessId()) == telemetry.launcherPid &&
        !IsAncestor(GetCurrentProcessId(), telemetry.launcherPid);
    MemoryBarrier();
    InterlockedExchange(&telemetry.ready, TRUE);
    if (telemetry.scenario == static_cast<LONG>(Scenario::Normal)) {
        if (!telemetry.defaultMuted || telemetry.unexpectedHandle || !telemetry.ancestryCorrect) return 1;
        float silence[480 * 2]{};
        PublishLocalPreview(silence, 480);
        SetLocalPreviewMuted(false);
        if (IsLocalPreviewMuted()) return 2;
        for (UINT packet = 0; packet < 20; ++packet) {
            PublishLocalPreview(silence, 480);
            Sleep(10);
        }
        telemetry.monitorError = LocalPreviewError();
        SetLocalPreviewMuted(true);
        telemetry.toggled = IsLocalPreviewMuted() ? TRUE : FALSE;
        PublishLocalPreview(silence, 480);
        telemetry.childResult = telemetry.toggled ? 0 : 3;
        CloseLocalMonitorBridge();
        return telemetry.childResult;
    }
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (GetTickCount64() < deadline) {
        const HANDLE launcher = LocalMonitorLauncherProcess();
        if (launcher && WaitForSingleObject(launcher, 0) == WAIT_OBJECT_0) {
            CloseLocalMonitorBridge();
            return 0;
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) { CloseLocalMonitorBridge(); return 0; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);
    }
    CloseLocalMonitorBridge();
    return 4;
}

struct Watcher {
    Telemetry* telemetry;
    HANDLE stop;
};

DWORD WINAPI WatchLauncher(void* context) {
    auto* watcher = static_cast<Watcher*>(context);
    while (WaitForSingleObject(watcher->stop, 5) == WAIT_TIMEOUT) {
        if (!InterlockedCompareExchange(&watcher->telemetry->ready, 0, 0)) continue;
        const auto scenario = static_cast<Scenario>(watcher->telemetry->scenario);
        if (scenario == Scenario::ParentDeath) ExitProcess(44);
        if (scenario == Scenario::ChildDeath) {
            HANDLE child = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
                                        FALSE, watcher->telemetry->childPid);
            if (child && CreationTime(child) == watcher->telemetry->childCreationTime) {
                TerminateProcess(child, 83);
            }
            if (child) CloseHandle(child);
        }
        return 0;
    }
    return 0;
}

int RunCase() {
    HANDLE mapping = nullptr;
    Telemetry* telemetry = OpenTelemetry(mapping);
    if (!telemetry) return 5;
    const bool streamHost = wcsstr(GetCommandLineW(), kStreamHostArgument) != nullptr;
    HANDLE canary = nullptr;
    HANDLE stopWatcher = nullptr;
    HANDLE watcherThread = nullptr;
    Watcher watcher{telemetry, nullptr};
    if (!streamHost) {
        telemetry->launcherPid = GetCurrentProcessId();
        wchar_t canaryName[128]{}, handleText[64]{};
        _snwprintf_s(canaryName, _countof(canaryName), _TRUNCATE,
                     L"Local\\FCS.LocalMonitor.Canary.%lu.%llu", GetCurrentProcessId(), GetTickCount64());
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        canary = CreateEventW(&security, TRUE, FALSE, canaryName);
        _snwprintf_s(handleText, _countof(handleText), _TRUNCATE,
                     L"%llu", static_cast<ULONGLONG>(reinterpret_cast<uintptr_t>(canary)));
        SetEnvironmentVariableW(kCanaryEnvironment, handleText);
        SetEnvironmentVariableW(kCanaryNameEnvironment, canaryName);
        stopWatcher = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        watcher.stop = stopWatcher;
        watcherThread = stopWatcher ? CreateThread(nullptr, 0, &WatchLauncher, &watcher, 0, nullptr) : nullptr;
        if (!canary || !watcherThread) return 6;
    }
    int result = 0;
    if (EnterStreamHostOrRunLauncher(GetModuleHandleW(nullptr), SW_HIDE, result)) {
        result = StreamHostBody(*telemetry);
    }
    if (stopWatcher) SetEvent(stopWatcher);
    if (watcherThread) { WaitForSingleObject(watcherThread, kTimeout); CloseHandle(watcherThread); }
    if (stopWatcher) CloseHandle(stopWatcher);
    if (canary) CloseHandle(canary);
    UnmapViewOfFile(telemetry);
    CloseHandle(mapping);
    return result;
}

bool RunIsolatedCase(Scenario scenario, UINT number) {
    wchar_t name[128]{}, executable[MAX_PATH]{}, command[MAX_PATH + 64]{};
    _snwprintf_s(name, _countof(name), _TRUNCATE,
                 L"Local\\FCS.LocalMonitor.Test.%lu.%llu.%u", GetCurrentProcessId(), GetTickCount64(), number);
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                        0, sizeof(Telemetry), name);
    auto* telemetry = mapping ? static_cast<Telemetry*>(MapViewOfFile(mapping,
        FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Telemetry))) : nullptr;
    if (!telemetry) { if (mapping) CloseHandle(mapping); return false; }
    ZeroMemory(telemetry, sizeof(*telemetry));
    telemetry->scenario = static_cast<LONG>(scenario);
    SetEnvironmentVariableW(kTelemetryEnvironment, name);
    GetModuleFileNameW(nullptr, executable, _countof(executable));
    _snwprintf_s(command, _countof(command), _TRUNCATE, L"\"%s\" --case", executable);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION launcher{};
    bool passed = CreateProcessW(executable, command, nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &launcher) != FALSE;
    SetEnvironmentVariableW(kTelemetryEnvironment, nullptr);
    HANDLE streamHost = nullptr;
    if (passed) {
        CloseHandle(launcher.hThread);
        const ULONGLONG deadline = GetTickCount64() + 12000;
        while (GetTickCount64() < deadline) {
            if (!streamHost && telemetry->ready) {
                streamHost = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION |
                    PROCESS_TERMINATE, FALSE, telemetry->childPid);
                if (streamHost && CreationTime(streamHost) != telemetry->childCreationTime) {
                    CloseHandle(streamHost);
                    streamHost = nullptr;
                }
            }
            if (WaitForSingleObject(launcher.hProcess, 10) == WAIT_OBJECT_0) break;
        }
        DWORD exitCode = STILL_ACTIVE;
        GetExitCodeProcess(launcher.hProcess, &exitCode);
        const DWORD expected = scenario == Scenario::Normal ? 0 :
            (scenario == Scenario::ParentDeath ? 44 : 83);
        passed = Expect(exitCode == expected && telemetry->ready && telemetry->defaultMuted &&
                        !telemetry->unexpectedHandle && telemetry->ancestryCorrect,
                        "launcher/child lifetime, ancestry and restricted handle inheritance");
        if (scenario == Scenario::Normal) {
            passed = Expect(telemetry->toggled && telemetry->childResult == 0,
                            "real local-monitor mute toggles with zero PCM") && passed;
            const HRESULT monitorError = static_cast<HRESULT>(telemetry->monitorError);
            if (FAILED(monitorError)) {
                const bool unavailable = monitorError == AUDCLNT_E_DEVICE_INVALIDATED ||
                    monitorError == AUDCLNT_E_SERVICE_NOT_RUNNING ||
                    monitorError == AUDCLNT_E_DEVICE_IN_USE ||
                    monitorError == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ||
                    monitorError == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
                if (unavailable) {
                    printf("SKIP: physical zero-PCM monitor unavailable (0x%08lx); bridge transport/lifetime checks ran\n",
                           static_cast<unsigned long>(monitorError));
                } else {
                    printf("FAIL: zero-only physical monitor returned 0x%08lx\n",
                           static_cast<unsigned long>(monitorError));
                    passed = false;
                }
            }
        }
        if (exitCode == STILL_ACTIVE) TerminateProcess(launcher.hProcess, 90);
        if (streamHost && WaitForSingleObject(streamHost, kTimeout) != WAIT_OBJECT_0) {
            passed = Expect(false, "stream child exits when its launcher dies");
            TerminateProcess(streamHost, 91);
            WaitForSingleObject(streamHost, 1000);
        }
        if (streamHost) CloseHandle(streamHost);
        CloseHandle(launcher.hProcess);
    }
    UnmapViewOfFile(telemetry);
    CloseHandle(mapping);
    return passed;
}

} // namespace

int main(int argc, char**) {
    if (argc > 1) return RunCase();
    if (!ProtocolFidelity() || !RunIsolatedCase(Scenario::Normal, 1) ||
        !RunIsolatedCase(Scenario::ParentDeath, 2) || !RunIsolatedCase(Scenario::ChildDeath, 3)) return 1;
    printf("PASS: local monitor preserves stream PCM, defaults muted, isolates playback ancestry, "
           "restricts inherited handles and cleans up parent/child death\n");
    return 0;
}
