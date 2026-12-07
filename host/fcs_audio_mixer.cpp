#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <avrt.h>
#include <objidlbase.h>
#include <tlhelp32.h>
#include <stddef.h>
#include <wchar.h>

#include "fcs_audio.hpp"
#include "fcs_audio_buffer.hpp"
#include "fcs_com.hpp"
#include "fcs_local_monitor.hpp"

namespace fcs::host {
namespace {

constexpr DWORD kAudioRate = 48000;
constexpr WORD kAudioChannels = 2;
constexpr DWORD kActivationTimeoutMilliseconds = 10000;

// Zig's bundled mingw headers expose ActivateAudioInterfaceAsync, but do not
// include audioclientactivationparams.h. This is the documented SDK ABI for
// AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK with INCLUDE_TARGET_PROCESS_TREE.
struct ProcessLoopbackActivation {
    int activationType;
    DWORD processId;
    int processLoopbackMode;
};
static_assert(sizeof(ProcessLoopbackActivation) == 12);

struct AudioConfiguration {
    AudioProcess processes[kMaxAudioInputs]{};
    UINT count = 0;
    wchar_t outputEndpointId[kAudioEndpointIdChars]{};
};

struct AtomicAudioStats {
    volatile LONG sequence = 0;
    volatile LONG state = static_cast<LONG>(AudioState::Stopped);
    volatile LONG error = S_OK;
    volatile LONG activeInputs = 0;
    volatile LONG levelPermille = 0;
    alignas(8) volatile LONG64 framesMixed = 0;
    alignas(8) volatile LONG64 framesDropped = 0;
};

void PublishStats(AtomicAudioStats& target, AudioState state, HRESULT error,
                  UINT inputs, UINT level, ULONGLONG mixed, ULONGLONG dropped) {
    InterlockedIncrement(&target.sequence);
    InterlockedExchange(&target.state, static_cast<LONG>(state));
    InterlockedExchange(&target.error, error);
    InterlockedExchange(&target.activeInputs, static_cast<LONG>(inputs));
    InterlockedExchange(&target.levelPermille, static_cast<LONG>(level));
    InterlockedExchange64(&target.framesMixed, static_cast<LONG64>(mixed));
    InterlockedExchange64(&target.framesDropped, static_cast<LONG64>(dropped));
    InterlockedIncrement(&target.sequence);
}

WAVEFORMATEX MixerFormat() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = kAudioChannels;
    format.nSamplesPerSec = kAudioRate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = kAudioChannels * sizeof(float);
    format.nAvgBytesPerSec = kAudioRate * format.nBlockAlign;
    return format;
}

bool ProcessMatches(const AudioProcess& expected) {
    AudioProcess current{};
    return expected.pid > 4 && expected.pid != GetCurrentProcessId() &&
           expected.creationTime && ReadAudioProcessIdentity(expected.pid, current) &&
           current.creationTime == expected.creationTime;
}

DWORD ParentProcessId(HANDLE snapshot, DWORD pid) {
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot, &entry)) return 0;
    do {
        if (entry.th32ProcessID == pid) return entry.th32ParentProcessID;
    } while (Process32NextW(snapshot, &entry));
    return 0;
}

HRESULT ValidateSelection(const AudioConfiguration& configuration) {
    if (!configuration.count || configuration.count > kMaxAudioInputs ||
        !configuration.outputEndpointId[0]) return E_INVALIDARG;
    for (UINT index = 0; index < configuration.count; ++index) {
        if (!ProcessMatches(configuration.processes[index])) {
            return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
        }
        for (UINT prior = 0; prior < index; ++prior) {
            if (configuration.processes[prior].pid == configuration.processes[index].pid) {
                return E_INVALIDARG;
            }
        }
    }
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    HRESULT result = S_OK;
    // Check every selected tree and our own ancestry. A selection containing
    // this renderer would feed its relayed audio back into the capture mix.
    for (UINT index = 0; index <= configuration.count && SUCCEEDED(result); ++index) {
        AudioProcess child{};
        if (index == configuration.count) {
            if (!ReadAudioProcessIdentity(GetCurrentProcessId(), child)) {
                result = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
                break;
            }
        } else {
            child = configuration.processes[index];
        }
        for (UINT depth = 0; depth < 128; ++depth) {
            const DWORD parentId = ParentProcessId(snapshot, child.pid);
            if (!parentId || parentId == child.pid) break;
            AudioProcess parent{};
            if (!ReadAudioProcessIdentity(parentId, parent) ||
                parent.creationTime > child.creationTime) break;
            for (UINT other = 0; other < configuration.count; ++other) {
                if (configuration.processes[other].pid == parent.pid &&
                    configuration.processes[other].creationTime == parent.creationTime) {
                    result = E_INVALIDARG;
                    break;
                }
            }
            if (FAILED(result)) break;
            child = parent;
        }
    }
    CloseHandle(snapshot);
    return result;
}

bool SupportsProcessLoopback() {
    using VersionFunction = LONG(WINAPI*)(OSVERSIONINFOW*);
    HMODULE module = GetModuleHandleW(L"ntdll.dll");
    const auto version = module ? reinterpret_cast<VersionFunction>(
        GetProcAddress(module, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    // If the version query is unavailable, let the actual activation report
    // support. Never replace unsupported per-process capture with system audio.
    return !version || version(&info) != 0 ||
           info.dwMajorVersion > 10 ||
           (info.dwMajorVersion == 10 && info.dwBuildNumber >= 20348);
}

class ActivationResult final : public IActivateAudioInterfaceCompletionHandler,
                               public IAgileObject {
public:
    static void* operator new(size_t bytes) noexcept {
        return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    }
    static void operator delete(void* memory) noexcept {
        if (memory) HeapFree(GetProcessHeap(), 0, memory);
    }
    ActivationResult() : completed(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~ActivationResult() {
        ReleaseCom(client);
        if (completed) CloseHandle(completed);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** output) override {
        if (!output) return E_POINTER;
        *output = nullptr;
        if (IsEqualIID(iid, __uuidof(IUnknown)) ||
            IsEqualIID(iid, __uuidof(IActivateAudioInterfaceCompletionHandler))) {
            *output = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
        } else if (IsEqualIID(iid, __uuidof(IAgileObject))) {
            *output = static_cast<IAgileObject*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG remaining = InterlockedDecrement(&references_);
        if (!remaining) delete this;
        return static_cast<ULONG>(remaining);
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        IUnknown* activated = nullptr;
        HRESULT activationResult = E_UNEXPECTED;
        result = operation->GetActivateResult(&activationResult, &activated);
        if (SUCCEEDED(result)) result = activationResult;
        if (SUCCEEDED(result) && !activated) result = E_UNEXPECTED;
        if (SUCCEEDED(result)) result = activated->QueryInterface(
            __uuidof(IAudioClient), reinterpret_cast<void**>(&client));
        ReleaseCom(activated);
        SetEvent(completed);
        return S_OK;
    }

    HANDLE completed = nullptr;
    HRESULT result = E_PENDING;
    IAudioClient* client = nullptr;
    ProcessLoopbackActivation parameters{};
    PROPVARIANT activation{};

private:
    volatile LONG references_ = 1;
};

HRESULT ActivateProcessCapture(DWORD pid, HANDLE stopEvent, IAudioClient** client) {
    *client = nullptr;
    auto* completion = new ActivationResult;
    if (!completion) return E_OUTOFMEMORY;
    if (!completion->completed) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        completion->Release();
        return error;
    }
    completion->parameters = ProcessLoopbackActivation{1, pid, 0};
    completion->activation.vt = VT_BLOB;
    completion->activation.blob.cbSize = sizeof(completion->parameters);
    completion->activation.blob.pBlobData = reinterpret_cast<BYTE*>(&completion->parameters);
    IActivateAudioInterfaceAsyncOperation* operation = nullptr;
    HRESULT result = ActivateAudioInterfaceAsync(L"VAD\\Process_Loopback",
        __uuidof(IAudioClient), &completion->activation, completion, &operation);
    if (SUCCEEDED(result)) {
        const HANDLE waits[]{stopEvent, completion->completed};
        const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, kActivationTimeoutMilliseconds);
        if (wait == WAIT_OBJECT_0) {
            result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        } else if (wait == WAIT_OBJECT_0 + 1) {
            result = completion->result;
            if (SUCCEEDED(result)) {
                *client = completion->client;
                (*client)->AddRef();
            }
        } else {
            result = HRESULT_FROM_WIN32(wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError());
        }
    }
    // Windows retains the completion object until its callback has run. It
    // owns the event and result independently of the mixer, including when a
    // Stop/timeout releases our references before the callback arrives.
    ReleaseCom(operation);
    completion->Release();
    return result;
}

struct InputStream {
    HANDLE process = nullptr;
    HANDLE ready = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    AudioFrameRing frames;
    bool started = false;

    ~InputStream() {
        if (started && client) client->Stop();
        ReleaseCom(capture);
        ReleaseCom(client);
        if (ready) CloseHandle(ready);
        if (process) CloseHandle(process);
    }

    HRESULT Initialize(const AudioProcess& source, HANDLE stopEvent) {
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, source.pid);
        if (!process) return HRESULT_FROM_WIN32(GetLastError());
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        const ULONGLONG creation = static_cast<ULONGLONG>(created.dwLowDateTime) |
            (static_cast<ULONGLONG>(created.dwHighDateTime) << 32);
        if (creation != source.creationTime || WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
            return HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
        }
        HRESULT result = ActivateProcessCapture(source.pid, stopEvent, &client);
        if (FAILED(result)) return result;
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ready) return HRESULT_FROM_WIN32(GetLastError());
        WAVEFORMATEX format = MixerFormat();
        result = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            0, 0, &format, nullptr);
        if (SUCCEEDED(result)) result = client->SetEventHandle(ready);
        if (SUCCEEDED(result)) result = client->GetService(__uuidof(IAudioCaptureClient),
            reinterpret_cast<void**>(&capture));
        return result;
    }

    HRESULT Drain(HANDLE stopEvent, ULONGLONG& dropped) {
        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
            return HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
        }
        // Every available packet is drained so one quiet/busy source cannot
        // accumulate unbounded latency while the other selected apps continue.
        for (;;) {
            if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) {
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            UINT available = 0;
            HRESULT result = capture->GetNextPacketSize(&available);
            if (FAILED(result) || !available) return result;
            BYTE* data = nullptr;
            UINT packetFrames = 0;
            DWORD flags = 0;
            result = capture->GetBuffer(&data, &packetFrames, &flags, nullptr, nullptr);
            if (FAILED(result)) return result;
            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                dropped += frames.Size();
                frames.Reset();
            }
            dropped += frames.Push(reinterpret_cast<const float*>(data), packetFrames,
                                   (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
            result = capture->ReleaseBuffer(packetFrames);
            if (FAILED(result)) return result;
        }
    }
};

struct OutputStream {
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    HANDLE ready = nullptr;
    UINT bufferFrames = 0;
    bool started = false;

    ~OutputStream() {
        if (started && client) client->Stop();
        ReleaseCom(render);
        ReleaseCom(client);
        ReleaseCom(device);
        ReleaseCom(enumerator);
        if (ready) CloseHandle(ready);
    }

    HRESULT Initialize(const wchar_t* endpointId) {
        HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
        if (SUCCEEDED(result)) result = enumerator->GetDevice(endpointId, &device);
        DWORD state = 0;
        if (SUCCEEDED(result)) result = device->GetState(&state);
        if (SUCCEEDED(result) && !(state & DEVICE_STATE_ACTIVE)) result = AUDCLNT_E_DEVICE_INVALIDATED;
        IMMEndpoint* endpoint = nullptr;
        if (SUCCEEDED(result)) result = device->QueryInterface(__uuidof(IMMEndpoint),
            reinterpret_cast<void**>(&endpoint));
        EDataFlow flow = eAll;
        if (SUCCEEDED(result)) result = endpoint->GetDataFlow(&flow);
        ReleaseCom(endpoint);
        if (SUCCEEDED(result) && flow != eRender) result = E_INVALIDARG;
        if (SUCCEEDED(result)) result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL,
            nullptr, reinterpret_cast<void**>(&client));
        if (FAILED(result)) return result;
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ready) return HRESULT_FROM_WIN32(GetLastError());
        WAVEFORMATEX format = MixerFormat();
        GUID session{};
        result = CoCreateGuid(&session);
        if (SUCCEEDED(result)) result = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST,
            500000, 0, &format, &session);
        if (SUCCEEDED(result)) result = client->SetEventHandle(ready);
        if (SUCCEEDED(result)) result = client->GetBufferSize(&bufferFrames);
        if (SUCCEEDED(result)) result = client->GetService(__uuidof(IAudioRenderClient),
            reinterpret_cast<void**>(&render));
        if (FAILED(result)) return result;
        BYTE* silence = nullptr;
        result = render->GetBuffer(bufferFrames, &silence);
        if (SUCCEEDED(result)) result = render->ReleaseBuffer(bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
        return result;
    }

    HRESULT Mix(InputStream* inputs, UINT count, ULONGLONG& mixed, UINT& peak) {
        UINT padding = 0;
        HRESULT result = client->GetCurrentPadding(&padding);
        if (FAILED(result)) return result;
        if (padding > bufferFrames) return E_UNEXPECTED;
        const UINT available = bufferFrames - padding;
        if (!available) return S_OK;
        BYTE* data = nullptr;
        result = render->GetBuffer(available, &data);
        if (FAILED(result)) return result;
        auto* samples = reinterpret_cast<float*>(data);
        ZeroMemory(samples, static_cast<SIZE_T>(available) * kAudioChannels * sizeof(float));
        for (UINT index = 0; index < count; ++index) inputs[index].frames.MixAdd(samples, available);
        peak = ClampAudioMix(samples, available);
        PublishLocalPreview(samples, available);
        // A low meter reading may still contain quiet valid samples. Always
        // submit the actual mixed float buffer rather than rounding to silence.
        result = render->ReleaseBuffer(available, 0);
        if (SUCCEEDED(result)) mixed += available;
        return result;
    }
};

struct WorkerResources {
    static void* operator new(size_t bytes) noexcept {
        return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    }
    static void operator delete(void* memory) noexcept {
        if (memory) HeapFree(GetProcessHeap(), 0, memory);
    }
    // Large PCM rings stay off the UI and worker thread stacks.
    InputStream inputs[kMaxAudioInputs];
    OutputStream output;
};

HRESULT RunWorker(const AudioConfiguration& configuration, HANDLE stopEvent,
                   AtomicAudioStats& stats, ULONGLONG& mixed, ULONGLONG& dropped) {
    if (!SupportsProcessLoopback()) return HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION);
    HRESULT result = ValidateSelection(configuration);
    if (FAILED(result)) return result;
    auto* resources = new WorkerResources;
    if (!resources) return E_OUTOFMEMORY;
    do {
        result = resources->output.Initialize(configuration.outputEndpointId);
        if (FAILED(result)) break;
        for (UINT index = 0; index < configuration.count; ++index) {
            result = resources->inputs[index].Initialize(configuration.processes[index], stopEvent);
            if (FAILED(result)) break;
        }
        if (FAILED(result) || WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) break;
        for (UINT index = 0; index < configuration.count; ++index) {
            if (WaitForSingleObject(resources->inputs[index].process, 0) != WAIT_TIMEOUT) {
                result = HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
                break;
            }
            result = resources->inputs[index].client->Start();
            if (FAILED(result)) break;
            resources->inputs[index].started = true;
        }
        if (FAILED(result)) break;
        result = resources->output.client->Start();
        if (FAILED(result)) break;
        resources->output.started = true;
        PublishStats(stats, AudioState::Streaming, S_OK, configuration.count, 0, 0, 0);
        HANDLE waits[kMaxAudioInputs + 2]{stopEvent, resources->output.ready};
        for (UINT index = 0; index < configuration.count; ++index) waits[index + 2] = resources->inputs[index].ready;
        UINT peak = 0;
        while (WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
            const DWORD wait = WaitForMultipleObjects(configuration.count + 2, waits, FALSE, 200);
            if (wait == WAIT_OBJECT_0) break;
            if (wait == WAIT_FAILED) {
                result = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            for (UINT index = 0; index < configuration.count; ++index) {
                result = resources->inputs[index].Drain(stopEvent, dropped);
                if (FAILED(result)) break;
            }
            if (FAILED(result)) break;
            result = resources->output.Mix(resources->inputs, configuration.count, mixed, peak);
            if (FAILED(result)) break;
            PublishStats(stats, AudioState::Streaming, S_OK, configuration.count, peak, mixed, dropped);
        }
    } while (false);
    delete resources;
    return result;
}

void StopWorker(HANDLE& thread, HANDLE& stopEvent) {
    if (stopEvent) SetEvent(stopEvent);
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        thread = nullptr;
    }
    if (stopEvent) {
        CloseHandle(stopEvent);
        stopEvent = nullptr;
    }
}

} // namespace

struct AudioMixer::State {
    static void* operator new(size_t bytes) noexcept {
        return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    }
    static void operator delete(void* memory) noexcept {
        if (memory) HeapFree(GetProcessHeap(), 0, memory);
    }
    SRWLOCK lifecycleLock = SRWLOCK_INIT;
    HANDLE thread = nullptr;
    HANDLE stopEvent = nullptr;
    AudioConfiguration configuration;
    AtomicAudioStats stats;
};

AudioMixer::~AudioMixer() {
    Stop();
    auto* state = static_cast<State*>(InterlockedExchangePointer(
        reinterpret_cast<PVOID volatile*>(&state_), nullptr));
    delete state;
}

HRESULT AudioMixer::Start(const AudioProcess* processes, UINT count,
                          const wchar_t* outputEndpointId) {
    if (!count) {
        Stop();
        return S_OK;
    }
    auto* state = static_cast<State*>(InterlockedCompareExchangePointer(
        reinterpret_cast<PVOID volatile*>(&state_), nullptr, nullptr));
    if (!state) {
        auto* created = new State;
        if (!created) return E_OUTOFMEMORY;
        state = static_cast<State*>(InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID volatile*>(&state_), created, nullptr));
        if (state) delete created;
        else state = created;
    }
    AcquireSRWLockExclusive(&state->lifecycleLock);
    StopWorker(state->thread, state->stopEvent);
    SetLocalPreviewMuted(IsLocalPreviewMuted());
    HRESULT result = S_OK;
    size_t endpointLength = 0;
    if (outputEndpointId) {
        while (endpointLength < kAudioEndpointIdChars && outputEndpointId[endpointLength]) ++endpointLength;
    }
    if (!processes || count > kMaxAudioInputs || !endpointLength || endpointLength >= kAudioEndpointIdChars) {
        result = E_INVALIDARG;
    } else {
        state->configuration = {};
        state->configuration.count = count;
        for (UINT index = 0; index < count; ++index) state->configuration.processes[index] = processes[index];
        wcsncpy_s(state->configuration.outputEndpointId, outputEndpointId, _TRUNCATE);
        result = ValidateSelection(state->configuration);
    }
    if (SUCCEEDED(result)) {
        state->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!state->stopEvent) result = HRESULT_FROM_WIN32(GetLastError());
    }
    if (SUCCEEDED(result)) {
        PublishStats(state->stats, AudioState::Starting, S_OK, 0, 0, 0, 0);
        state->thread = CreateThread(nullptr, 0, &AudioMixer::Run, state, 0, nullptr);
        if (!state->thread) result = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(result)) {
        StopWorker(state->thread, state->stopEvent);
        PublishStats(state->stats, AudioState::Error, result, 0, 0, 0, 0);
    }
    ReleaseSRWLockExclusive(&state->lifecycleLock);
    return result;
}

void AudioMixer::Stop() {
    auto* state = static_cast<State*>(InterlockedCompareExchangePointer(
        reinterpret_cast<PVOID volatile*>(&state_), nullptr, nullptr));
    if (!state) return;
    AcquireSRWLockExclusive(&state->lifecycleLock);
    StopWorker(state->thread, state->stopEvent);
    SetLocalPreviewMuted(IsLocalPreviewMuted());
    PublishStats(state->stats, AudioState::Stopped, S_OK, 0, 0, 0, 0);
    ReleaseSRWLockExclusive(&state->lifecycleLock);
}

AudioSnapshot AudioMixer::Snapshot() const {
    auto* state = static_cast<State*>(InterlockedCompareExchangePointer(
        reinterpret_cast<PVOID volatile*>(const_cast<State**>(&state_)), nullptr, nullptr));
    AudioSnapshot result;
    if (!state) return result;
    for (;;) {
        const LONG before = InterlockedCompareExchange(&state->stats.sequence, 0, 0);
        if (before & 1) continue;
        result.state = static_cast<AudioState>(InterlockedCompareExchange(&state->stats.state, 0, 0));
        result.error = InterlockedCompareExchange(&state->stats.error, 0, 0);
        result.activeInputs = static_cast<UINT>(InterlockedCompareExchange(&state->stats.activeInputs, 0, 0));
        result.levelPermille = static_cast<UINT>(InterlockedCompareExchange(&state->stats.levelPermille, 0, 0));
        result.framesMixed = static_cast<ULONGLONG>(InterlockedCompareExchange64(&state->stats.framesMixed, 0, 0));
        result.framesDropped = static_cast<ULONGLONG>(InterlockedCompareExchange64(&state->stats.framesDropped, 0, 0));
        if (before == InterlockedCompareExchange(&state->stats.sequence, 0, 0)) return result;
    }
}

DWORD WINAPI AudioMixer::Run(void* context) {
    auto* state = static_cast<State*>(context);
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT result = initialized;
    ULONGLONG mixed = 0;
    ULONGLONG dropped = 0;
    if (SUCCEEDED(initialized)) {
        DWORD taskIndex = 0;
        HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Audio", &taskIndex);
        result = RunWorker(state->configuration, state->stopEvent, state->stats, mixed, dropped);
        if (scheduling) AvRevertMmThreadCharacteristics(scheduling);
        CoUninitialize();
    }
    const bool stopped = WaitForSingleObject(state->stopEvent, 0) == WAIT_OBJECT_0;
    PublishStats(state->stats, stopped ? AudioState::Stopped : AudioState::Error,
                  stopped ? S_OK : (FAILED(result) ? result : E_UNEXPECTED),
                  0, 0, mixed, dropped);
    return 0;
}

} // namespace fcs::host
