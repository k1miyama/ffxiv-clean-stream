// Exercise real WASAPI process-loopback routing with test-owned, silent
// processes only. Neither source creates an audio stream or generates a tone.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../host/fcs_audio.hpp"

namespace {

using fcs::host::AudioMixer;
using fcs::host::AudioProcess;
using fcs::host::AudioSnapshot;
using fcs::host::AudioState;
using fcs::host::ReadAudioProcessIdentity;
constexpr DWORD kWaitMilliseconds = 5000;

bool Expect(bool condition, const char* message) {
    if (!condition) printf("FAIL: %s\n", message);
    return condition;
}

bool LaunchSelf(const wchar_t* arguments, PROCESS_INFORMATION& child, bool forwardOutput) {
    wchar_t executable[MAX_PATH]{};
    wchar_t command[1400]{};
    if (!GetModuleFileNameW(nullptr, executable, _countof(executable)) ||
        _snwprintf_s(command, _countof(command), _TRUNCATE,
                     L"\"%s\" %s", executable, arguments) < 0) return false;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    if (forwardOutput) {
        startup.dwFlags |= STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    }
    if (!CreateProcessW(executable, command, nullptr, nullptr, forwardOutput,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child)) return false;
    CloseHandle(child.hThread);
    child.hThread = nullptr;
    return true;
}

struct SilentSource {
    PROCESS_INFORMATION child{};
    HANDLE stop = nullptr;
    HANDLE ready = nullptr;
    AudioProcess identity{};

    ~SilentSource() {
        Stop();
        if (child.hProcess) CloseHandle(child.hProcess);
        if (stop) CloseHandle(stop);
        if (ready) CloseHandle(ready);
    }

    bool Start(UINT index) {
        AudioProcess parent{};
        if (!ReadAudioProcessIdentity(GetCurrentProcessId(), parent)) return false;
        wchar_t stopName[128]{};
        wchar_t readyName[128]{};
        _snwprintf_s(stopName, _countof(stopName), _TRUNCATE,
            L"Local\\FCS.AudioLifecycle.Stop.%lu.%llu.%u",
            parent.pid, GetTickCount64(), index);
        _snwprintf_s(readyName, _countof(readyName), _TRUNCATE,
            L"Local\\FCS.AudioLifecycle.Ready.%lu.%llu.%u",
            parent.pid, GetTickCount64(), index);
        stop = CreateEventW(nullptr, TRUE, FALSE, stopName);
        ready = CreateEventW(nullptr, TRUE, FALSE, readyName);
        if (!stop || !ready) return false;
        wchar_t arguments[512]{};
        _snwprintf_s(arguments, _countof(arguments), _TRUNCATE,
            L"--silent-source %lu %llu %s %s", parent.pid, parent.creationTime,
            stopName, readyName);
        if (!LaunchSelf(arguments, child, false)) return false;
        const HANDLE waits[]{ready, child.hProcess};
        return WaitForMultipleObjects(2, waits, FALSE, kWaitMilliseconds) == WAIT_OBJECT_0 &&
            ReadAudioProcessIdentity(child.dwProcessId, identity);
    }

    bool Stop() {
        if (!child.hProcess) return true;
        if (stop) SetEvent(stop);
        if (WaitForSingleObject(child.hProcess, kWaitMilliseconds) != WAIT_OBJECT_0) {
            // This handle refers exclusively to the child created above.
            TerminateProcess(child.hProcess, 90);
            WaitForSingleObject(child.hProcess, 1000);
            return false;
        }
        DWORD code = 0;
        return GetExitCodeProcess(child.hProcess, &code) && code == 0;
    }
};

int SilentSourceMain(int argc, char** argv) {
    if (argc != 6) return 80;
    const DWORD parentId = static_cast<DWORD>(strtoul(argv[2], nullptr, 10));
    const ULONGLONG parentCreation = strtoull(argv[3], nullptr, 10);
    AudioProcess parent{};
    if (!ReadAudioProcessIdentity(parentId, parent) ||
        parent.creationTime != parentCreation) return 81;
    HANDLE parentHandle = OpenProcess(SYNCHRONIZE, FALSE, parentId);
    HANDLE stop = OpenEventA(SYNCHRONIZE, FALSE, argv[4]);
    HANDLE ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, argv[5]);
    if (!parentHandle || !stop || !ready) {
        if (ready) CloseHandle(ready);
        if (stop) CloseHandle(stop);
        if (parentHandle) CloseHandle(parentHandle);
        return 82;
    }
    SetEvent(ready);
    const HANDLE waits[]{parentHandle, stop};
    const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    CloseHandle(ready);
    CloseHandle(stop);
    CloseHandle(parentHandle);
    return wait == WAIT_OBJECT_0 || wait == WAIT_OBJECT_0 + 1 ? 0 : 83;
}

bool ExpectRejected(AudioMixer& mixer, const AudioProcess* processes,
                     UINT count, const wchar_t* endpoint, const char* reason) {
    const HRESULT result = mixer.Start(processes, count, endpoint);
    const AudioSnapshot snapshot = mixer.Snapshot();
    const bool rejected = FAILED(result) && snapshot.state == AudioState::Error &&
        FAILED(snapshot.error) && snapshot.activeInputs == 0 &&
        snapshot.framesMixed == 0 && snapshot.levelPermille == 0;
    if (!Expect(rejected, reason)) return false;
    mixer.Stop();
    const AudioSnapshot stopped = mixer.Snapshot();
    return Expect(stopped.state == AudioState::Stopped && stopped.activeInputs == 0 &&
                  stopped.framesMixed == 0, "Stop clears a rejected configuration");
}

bool IsUnsupported(HRESULT error) {
    return error == HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION) || error == E_NOTIMPL ||
        error == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

enum class WaitResult { Ready, Unsupported, Failed };

WaitResult WaitForSilentStreaming(AudioMixer& mixer, UINT expectedInputs,
                                  AudioSnapshot& ready) {
    const ULONGLONG deadline = GetTickCount64() + kWaitMilliseconds;
    do {
        const AudioSnapshot current = mixer.Snapshot();
        if (current.state == AudioState::Error) {
            if (IsUnsupported(current.error)) {
                printf("SKIP: process-loopback API is unavailable (0x%08lx); "
                       "configuration rejection tests passed\n",
                       static_cast<unsigned long>(current.error));
                return WaitResult::Unsupported;
            }
            printf("FAIL: silent mixer startup returned 0x%08lx\n",
                   static_cast<unsigned long>(current.error));
            return WaitResult::Failed;
        }
        if (current.state == AudioState::Streaming) {
            if (!Expect(current.activeInputs == expectedInputs && current.levelPermille == 0,
                        "only silent test-owned inputs are active")) return WaitResult::Failed;
            if (current.framesMixed) {
                ready = current;
                return WaitResult::Ready;
            }
        }
        Sleep(10);
    } while (GetTickCount64() < deadline);
    printf("FAIL: silent mixer did not mix frames within five seconds\n");
    return WaitResult::Failed;
}

bool WaitForError(AudioMixer& mixer, HRESULT expected = S_OK) {
    const ULONGLONG deadline = GetTickCount64() + kWaitMilliseconds;
    do {
        const AudioSnapshot current = mixer.Snapshot();
        if (current.state == AudioState::Error) {
            return Expect(FAILED(current.error) && current.activeInputs == 0 &&
                          current.levelPermille == 0 &&
                          (expected == S_OK || current.error == expected),
                          "a failed or exited source stops the entire relay");
        }
        Sleep(10);
    } while (GetTickCount64() < deadline);
    printf("FAIL: mixer did not fail closed within five seconds\n");
    return false;
}

int RunTests(DWORD ancestorId, ULONGLONG ancestorCreation) {
    SilentSource first;
    SilentSource second;
    AudioMixer mixer;
    if (!Expect(first.Start(1) && second.Start(2), "silent test-owned children start")) return 1;
    const AudioProcess pair[]{first.identity, second.identity};
    AudioProcess self{};
    if (!Expect(ReadAudioProcessIdentity(GetCurrentProcessId(), self),
                "test renderer identity can be read")) return 1;
    const AudioProcess ancestor{ancestorId, ancestorCreation};
    AudioProcess mismatched = first.identity;
    ++mismatched.creationTime;
    const AudioProcess duplicate[]{first.identity, first.identity};
    if (!ExpectRejected(mixer, pair, 2, nullptr, "no output endpoint cannot start capture") ||
        !ExpectRejected(mixer, &self, 1, L"not-an-endpoint", "self capture is rejected before activation") ||
        !ExpectRejected(mixer, &ancestor, 1, L"not-an-endpoint", "capturing a test-owned ancestor is rejected") ||
        !ExpectRejected(mixer, &mismatched, 1, L"not-an-endpoint", "PID identity reuse is rejected") ||
        !ExpectRejected(mixer, duplicate, 2, L"not-an-endpoint", "duplicate input trees are rejected")) return 1;
    if (!Expect(SUCCEEDED(mixer.Start(nullptr, 0, nullptr)) &&
                mixer.Snapshot().state == AudioState::Stopped,
                "selecting no audio leaves the relay stopped")) return 1;

    fcs::host::AudioOutputList outputs;
    const HRESULT enumeration = fcs::host::EnumerateAudioOutputs(outputs);
    if (FAILED(enumeration)) {
        if (enumeration == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            printf("SKIP: Windows audio service is unavailable; configuration rejection tests passed\n");
            return 0;
        }
        printf("FAIL: output discovery returned 0x%08lx\n", static_cast<unsigned long>(enumeration));
        return 1;
    }
    if (!outputs.count) {
        printf("SKIP: no active render endpoint; configuration rejection tests passed\n");
        return 0;
    }
    UINT endpoint = 0;
    for (UINT index = 0; index < outputs.count; ++index) {
        if (outputs.items[index].defaultOutput) endpoint = index;
    }
    if (!Expect(SUCCEEDED(mixer.Start(pair, 2, outputs.items[endpoint].id)),
                "two silent inputs start asynchronously")) return 1;
    AudioSnapshot initial{};
    const WaitResult firstWait = WaitForSilentStreaming(mixer, 2, initial);
    if (firstWait == WaitResult::Unsupported) { mixer.Stop(); return 0; }
    if (firstWait != WaitResult::Ready) return 1;
    const ULONGLONG observeUntil = GetTickCount64() + 250;
    while (GetTickCount64() < observeUntil) {
        const AudioSnapshot current = mixer.Snapshot();
        if (!Expect(current.state == AudioState::Streaming && current.activeInputs == 2 &&
                    current.levelPermille == 0,
                    "silent sources cannot pick up other applications while streaming")) return 1;
        Sleep(10);
    }
    if (!Expect(mixer.Snapshot().framesMixed > initial.framesMixed,
                "real WASAPI output keeps consuming silent frames")) return 1;
    ULONGLONG beforeStop = GetTickCount64();
    mixer.Stop();
    if (!Expect(GetTickCount64() - beforeStop < 2000 &&
                mixer.Snapshot().state == AudioState::Stopped &&
                mixer.Snapshot().activeInputs == 0 && mixer.Snapshot().framesMixed == 0,
                "Stop promptly joins the worker and clears its snapshot")) return 1;
    if (!Expect(SUCCEEDED(mixer.Start(&second.identity, 1, outputs.items[endpoint].id)),
                "relay restarts with only the newly selected source")) return 1;
    AudioSnapshot restarted{};
    if (WaitForSilentStreaming(mixer, 1, restarted) != WaitResult::Ready) return 1;
    if (!Expect(second.Stop(), "selected silent source exits normally") ||
        !WaitForError(mixer, HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED))) return 1;
    mixer.Stop();
    if (!ExpectRejected(mixer, &second.identity, 1, outputs.items[endpoint].id,
                        "an exited source identity cannot restart capture")) return 1;
    if (!Expect(SUCCEEDED(mixer.Start(&first.identity, 1, L"FCS.AudioLifecycle.Nonexistent.Endpoint")),
                "an invalid named endpoint is checked by the worker") || !WaitForError(mixer)) return 1;
    mixer.Stop();
    if (!Expect(first.Stop(), "remaining silent source exits normally")) return 1;
    printf("PASS: real silent WASAPI relay mixes two test-owned processes, restarts with one, "
           "stops promptly and rejects unsafe identities/endpoints\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "--silent-source") == 0) return SilentSourceMain(argc, argv);
    if (argc == 4 && strcmp(argv[1], "--run-tests") == 0) {
        return RunTests(static_cast<DWORD>(strtoul(argv[2], nullptr, 10)),
                        strtoull(argv[3], nullptr, 10));
    }
    if (argc != 1) return 2;
    // The supervising test process is a real, test-owned ancestor of the
    // worker. Its identity can be rejected without targeting any user app.
    AudioProcess supervisor{};
    if (!ReadAudioProcessIdentity(GetCurrentProcessId(), supervisor)) return 1;
    wchar_t arguments[160]{};
    _snwprintf_s(arguments, _countof(arguments), _TRUNCATE,
        L"--run-tests %lu %llu", supervisor.pid, supervisor.creationTime);
    PROCESS_INFORMATION worker{};
    if (!LaunchSelf(arguments, worker, true)) return 1;
    if (WaitForSingleObject(worker.hProcess, 30000) != WAIT_OBJECT_0) {
        TerminateProcess(worker.hProcess, 91);
        WaitForSingleObject(worker.hProcess, 1000);
        CloseHandle(worker.hProcess);
        printf("FAIL: bounded silent audio lifecycle worker timed out\n");
        return 1;
    }
    DWORD code = 1;
    GetExitCodeProcess(worker.hProcess, &code);
    CloseHandle(worker.hProcess);
    return static_cast<int>(code);
}
