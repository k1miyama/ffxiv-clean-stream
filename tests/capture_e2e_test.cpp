#include "capture_e2e_support.hpp"
#include "capture_scene_pattern.hpp"
#include "../host/fcs_preview.hpp"

// Own the keyed-path end-to-end scenario; reusable mechanics live in the
// focused process, IPC, and GPU support translation units.
#include <stdio.h>
#include <string.h>

using namespace fcs_test;

namespace fcs::host {

struct PreviewRendererTestAccess {
    static ID3D11Texture2D* Buffer(PreviewRenderer& renderer) { return renderer.previewBuffer_; }
    static ID3D11Device* Device(PreviewRenderer& renderer) { return renderer.device_; }
    static ID3D11DeviceContext* Context(PreviewRenderer& renderer) { return renderer.context_; }
    static IDXGISwapChain*& Swap(PreviewRenderer& renderer) { return renderer.previewSwap_; }
};

} // namespace fcs::host

namespace {

enum class TestPath { HostNtName, HostNtHandle, HostLegacy };

// Capture the renderer's actual buffer before the real Present discards it.
class ViewerSnapshotSwap final : public IDXGISwapChain {
public:
    ViewerSnapshotSwap(IDXGISwapChain* real, ID3D11DeviceContext* context,
                       ID3D11Texture2D* buffer, ID3D11Texture2D* snapshot)
        : real_(real), context_(context), buffer_(buffer), snapshot_(snapshot) {
        context_->AddRef();
        buffer_->AddRef();
        snapshot_->AddRef();
    }
    ~ViewerSnapshotSwap() {
        ReleaseCom(snapshot_);
        ReleaseCom(buffer_);
        ReleaseCom(context_);
        ReleaseCom(real_);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** output) override {
        if (!output) return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IDXGIObject)) ||
            IsEqualIID(iid, __uuidof(IDXGIDeviceSubObject)) || IsEqualIID(iid, __uuidof(IDXGISwapChain))) {
            *output = static_cast<IDXGISwapChain*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(iid, output);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = InterlockedDecrement(&references_);
        if (!count) delete this;
        return static_cast<ULONG>(count);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override {
        return real_->SetPrivateData(name, size, data);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* object) override {
        return real_->SetPrivateDataInterface(name, object);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override {
        return real_->GetPrivateData(name, size, data);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** output) override { return real_->GetParent(iid, output); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** output) override { return real_->GetDevice(iid, output); }
    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        if (captureSnapshots) context_->CopyResource(snapshot_, buffer_);
        const HRESULT result = real_->Present(interval, flags);
        if (SUCCEEDED(result)) ++presented;
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID iid, void** output) override { return real_->GetBuffer(index, iid, output); }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL enabled, IDXGIOutput* target) override { return real_->SetFullscreenState(enabled, target); }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* enabled, IDXGIOutput** output) override { return real_->GetFullscreenState(enabled, output); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* output) override { return real_->GetDesc(output); }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override {
        return real_->ResizeBuffers(count, width, height, format, flags);
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* target) override { return real_->ResizeTarget(target); }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override { return real_->GetContainingOutput(output); }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* output) override { return real_->GetFrameStatistics(output); }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* output) override { return real_->GetLastPresentCount(output); }

    UINT presented = 0;
    bool captureSnapshots = true;

private:
    volatile LONG references_ = 1;
    IDXGISwapChain* real_;
    ID3D11DeviceContext* context_;
    ID3D11Texture2D* buffer_;
    ID3D11Texture2D* snapshot_;
};

struct ViewerSnapshot {
    ID3D11DeviceContext* context = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ViewerSnapshotSwap* probe = nullptr;
    LONG64 generation = -1;

    ~ViewerSnapshot() { Reset(); }

    void Reset() {
        ReleaseCom(context);
        ReleaseCom(texture);
        probe = nullptr;
        generation = -1;
    }

    bool Bind(fcs::host::PreviewRenderer& renderer, LONG64 currentGeneration) {
        using fcs::host::PreviewRendererTestAccess;
        if (probe == PreviewRendererTestAccess::Swap(renderer) &&
            generation == currentGeneration) return true;
        Reset();
        ID3D11Texture2D* buffer = PreviewRendererTestAccess::Buffer(renderer);
        if (!buffer) return false;
        D3D11_TEXTURE2D_DESC desc{};
        buffer->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.MiscFlags = 0;
        if (FAILED(PreviewRendererTestAccess::Device(renderer)->CreateTexture2D(
                &desc, nullptr, &texture))) return false;
        context = PreviewRendererTestAccess::Context(renderer);
        context->AddRef();
        probe = new ViewerSnapshotSwap(PreviewRendererTestAccess::Swap(renderer),
            context, buffer, texture);
        PreviewRendererTestAccess::Swap(renderer) = probe;
        generation = currentGeneration;
        return true;
    }

    bool Verify(UINT width, UINT height, const wchar_t* phase) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width != width || desc.Height != height ||
            desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return false;
        context->Flush(); // Readback instrumentation belongs only to the test.
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT result = context->Map(texture, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(result)) return false;
        bool matches = true;
        for (UINT y = 0; y < height && matches; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(
                static_cast<const uint8_t*>(mapped.pData) +
                static_cast<SIZE_T>(y) * mapped.RowPitch);
            for (UINT x = 0; x < width; ++x) {
                if (row[x] != FcsTestCleanPixel(x, y, width, height)) {
                    wprintf(L"FAIL: %ls preview pixel %u,%u expected=0x%08x actual=0x%08x\n",
                        phase, x, y, FcsTestCleanPixel(x, y, width, height), row[x]);
                    matches = false;
                    break;
                }
            }
        }
        context->Unmap(texture, 0);
        return matches;
    }
};

void ReportViewerStatus(void*, const wchar_t* text, fcs::host::StatusSeverity) {
    wprintf(L"Viewer: %ls\n", text);
}

bool PumpViewerMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) return false;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return true;
}

bool WaitForViewerFrame(fcs::host::CaptureSession& session,
                       fcs::host::PreviewRenderer& renderer,
                       ViewerSnapshot& snapshot, FcsTestGameIpc* game,
                       UINT width, UINT height, LONG64 previousFrame,
                       bool requireNt, const wchar_t* phase,
                       bool rejectProducerLegacy = false,
                       FcsSharingMode requiredMode = FCS_SHARING_NONE) {
    FcsIpcV1* capture = session.Data();
    const fcs::host::StatusSink status{nullptr, &ReportViewerStatus};
    const ULONGLONG deadline = GetTickCount64() + 12000;
    while (GetTickCount64() < deadline) {
        if (!PumpViewerMessages()) return false;
        renderer.ServiceHostResourceRequest(session, status);
        renderer.ConsumeFrames(session, status);
        if (capture->state == FCS_STATE_ERROR || game->state == FCS_TEST_GAME_ERROR) break;
        fcs::host::StableMetadata metadata{};
        if (renderer.HasDevice() && session.ReadStableMetadata(metadata) &&
            metadata.width == width && metadata.height == height &&
            capture->frameId > previousFrame && game->overlayRuns > 0 &&
            (requiredMode != FCS_SHARING_NONE ? metadata.sharingMode == requiredMode
             : requireNt ? metadata.sharingMode == FCS_SHARING_NT_NAME
                       : ((metadata.sharingMode == FCS_SHARING_LEGACY_HANDLE &&
                           !rejectProducerLegacy) ||
                          metadata.sharingMode == FCS_SHARING_HOST_NT_NAME ||
                          metadata.sharingMode == FCS_SHARING_HOST_LEGACY_HANDLE ||
                          metadata.sharingMode == FCS_SHARING_LEGACY_PLAIN_HANDLE))) {
            if (!snapshot.Bind(renderer, metadata.generation)) return false;
            if (snapshot.probe->presented > 0) {
                if (!snapshot.Verify(width, height, phase)) return false;
                wprintf(L"PASS: %ls real preview pixels %ux%u, sharing mode %u, frame %lld\n",
                    phase, width, height, static_cast<UINT>(metadata.sharingMode),
                    capture->frameId);
                return true;
            }
        }
        WaitForSingleObject(session.FrameEvent(), 10);
    }
    const auto& failure = renderer.LastFailure();
    wprintf(L"Viewer timeout detail: wanted=%ux%u; capture=%ux%u generation=%lld request=%lld; "
        L"game frames=%lld state=%ld resized=%ldx%ld count=%ld; "
        L"device=%u copies=%lld drops=%lld command=0x%08lX\n",
        width, height, capture->width, capture->height, capture->generation,
        capture->resourceRequestId, game->gameFrames, game->state,
        game->resizedWidth, game->resizedHeight, game->resizeCompleted,
        renderer.HasDevice() ? 1u : 0u, capture->copiesSubmitted, capture->busyDropped,
        static_cast<unsigned long>(capture->command));
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        wprintf(L"Slot %u: sequence=%lld ACK=%lld ACK ring=%lld\n", slot,
            capture->slotSequence[slot], capture->slotAckSequence[slot], capture->slotAckRingId[slot]);
    }
    wprintf(L"FAIL: %ls preview did not recover (mode=%u state=%ld frame=%lld, failures=%ld, step=%ls, HRESULT=0x%08lX)\n",
        phase, capture->sharingMode, capture->state, capture->frameId,
        renderer.FailureCount(), failure.step ? failure.step : L"none",
        static_cast<unsigned long>(failure.error));
    return false;
}

int RunViewerNtFallback(bool rejectLegacy) {
    PROCESS_INFORMATION child{};
    HANDLE telemetryMapping = nullptr;
    HANDLE telemetryReady = nullptr;
    FcsTestGameIpc* game = nullptr;
    HWND window = nullptr;
    fcs::host::CaptureSession session;
    fcs::host::PreviewRenderer renderer;
    ViewerSnapshot snapshot;
    bool passed = false;
    do {
        if (!LaunchHiddenSyntheticGame(child) ||
            !OpenSyntheticTelemetry(child.dwProcessId, telemetryMapping, telemetryReady, game)) break;
        const HWND target = reinterpret_cast<HWND>(static_cast<uintptr_t>(game->targetHwnd));
        window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"FCS test preview",
            WS_POPUP, -20000, -20000, 320, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window || !session.Create(child.dwProcessId, target)) break;
        renderer.SetOutputWindow(window);
        wchar_t hookPath[MAX_PATH]{};
        if (!BuildSiblingPath(hookPath, MAX_PATH, L"FfxivCleanStreamHook64.dll") ||
            !InjectHook(child.dwProcessId, hookPath)) break;
        if (!WaitForViewerFrame(session, renderer, snapshot, game,
                96, 64, 0, true, L"NT baseline")) break;
        if (FAILED(static_cast<HRESULT>(session.Data()->producerNtError))) {
            wprintf(L"FAIL: fixture did not establish successful producer NT creation\n");
            break;
        }

        // Substitute only the client's persistent name-open driver rejection.
        // Producer creation, IPC feedback, fallback rings and preview pixels stay real.
        // The legacy case also rejects producer-owned keyed handles; host-owned
        // rings and the final plain fallback remain available for real recovery.
        const LONG viewerFaults = FCS_COMMAND_TEST_REJECT_VIEWER_NT_NAME |
            (rejectLegacy ? FCS_COMMAND_TEST_REJECT_VIEWER_LEGACY : 0);
        InterlockedOr(&session.Data()->command, viewerFaults);
        const LONG64 initialFrame = session.Data()->frameId;
        renderer.Reset();
        snapshot.Reset();
        session.RequestResourceRecreate();
        if (!WaitForViewerFrame(session, renderer, snapshot, game,
                96, 64, initialFrame, false,
                rejectLegacy ? L"Rejected viewer NT and producer legacy"
                             : L"Rejected viewer NT name",
                rejectLegacy)) break;

        const LONG64 beforeSmallResize = session.Data()->frameId;
        InterlockedExchange(&game->resizeRequested, 1);
        if (!WaitForViewerFrame(session, renderer, snapshot, game,
                128, 80, beforeSmallResize, false, L"Compatibility resize",
                rejectLegacy)) break;
        const LONG64 beforeNativeResize = session.Data()->frameId;
        InterlockedExchange(&game->resizeRequested, 2);
        if (!WaitForViewerFrame(session, renderer, snapshot, game,
                2560, 1440, beforeNativeResize, false, L"Compatibility native 1440p",
                rejectLegacy)) break;

        InterlockedAnd(&session.Data()->command,
            ~viewerFaults);
        const LONG64 beforeRetry = session.Data()->frameId;
        renderer.Reset();
        renderer.ResetFailureCount();
        snapshot.Reset();
        session.Resume();
        if (!WaitForViewerFrame(session, renderer, snapshot, game,
                2560, 1440, beforeRetry, true, L"Fresh manual retry")) break;
        passed = true;
    } while (false);

    session.RequestStop();
    renderer.Reset();
    snapshot.Reset();
    session.Close();
    if (window) DestroyWindow(window);
    if (game) InterlockedExchange(&game->stopRequested, 1);
    if (child.hProcess && WaitForSingleObject(child.hProcess, 3000) != WAIT_OBJECT_0) {
        // Only the synthetic child created by this fixture may be terminated.
        TerminateProcess(child.hProcess, 2);
        WaitForSingleObject(child.hProcess, 1000);
    }
    if (game) UnmapViewOfFile(game);
    if (telemetryReady) CloseHandle(telemetryReady);
    if (telemetryMapping) CloseHandle(telemetryMapping);
    if (child.hThread) CloseHandle(child.hThread);
    if (child.hProcess) CloseHandle(child.hProcess);
    return passed ? 0 : 1;
}

constexpr LONG kReadbackViewerFaults = FCS_COMMAND_TEST_REJECT_VIEWER_NT_NAME |
    FCS_COMMAND_TEST_REJECT_VIEWER_LEGACY | FCS_COMMAND_TEST_REJECT_VIEWER_PLAIN |
    FCS_COMMAND_TEST_REJECT_HOST_NT | FCS_COMMAND_TEST_REJECT_HOST_LEGACY;

bool LaunchLongReadbackFixture(PROCESS_INFORMATION& child) {
    wchar_t previous[32]{};
    const DWORD length = GetEnvironmentVariableW(L"FCS_TEST_LONG_RUN", previous, _countof(previous));
    if (length >= _countof(previous) || !SetEnvironmentVariableW(L"FCS_TEST_LONG_RUN", L"1")) return false;
    const bool launched = LaunchHiddenSyntheticGame(child);
    SetEnvironmentVariableW(L"FCS_TEST_LONG_RUN", length ? previous : nullptr);
    return launched;
}

bool WaitForReadback(fcs::host::CaptureSession& session,
                     fcs::host::PreviewRenderer& renderer,
                     ViewerSnapshot& snapshot, FcsTestGameIpc* game,
                     UINT width, UINT height, LONG64 previousFrame,
                     const wchar_t* phase,
                     FcsSharingMode expectedMode = FCS_SHARING_READBACK_MEMORY) {
    return WaitForViewerFrame(session, renderer, snapshot, game, width, height,
        previousFrame, false, phase, true, expectedMode);
}

bool PauseReadback(fcs::host::CaptureSession& session,
                   fcs::host::PreviewRenderer& renderer, ViewerSnapshot& snapshot) {
    if (!session.Pause()) return false;
    renderer.Reset();
    snapshot.Reset();
    const ULONGLONG deadline = GetTickCount64() + 2000;
    while (GetTickCount64() < deadline) {
        if (!PumpViewerMessages()) return false;
        if (session.Data()->state == FCS_STATE_PAUSED) return true;
        Sleep(5);
    }
    wprintf(L"FAIL: readback capture did not pause\n");
    return false;
}

bool ResumeReadback(fcs::host::CaptureSession& session,
                    fcs::host::PreviewRenderer& renderer,
                    ViewerSnapshot& snapshot, FcsTestGameIpc* game,
                    bool realDxvk, const wchar_t* phase,
                    FcsSharingMode expectedMode = FCS_SHARING_READBACK_MEMORY) {
    const LONG64 previous = session.Data()->frameId;
    if (!realDxvk) InterlockedOr(&session.Data()->command, kReadbackViewerFaults);
    renderer.ResetFailureCount();
    session.Resume();
    return WaitForReadback(session, renderer, snapshot, game,
        2560, 1361, previous, phase, expectedMode);
}

bool MeasureReadbackPerformance(fcs::host::CaptureSession& session,
                                fcs::host::PreviewRenderer& renderer,
                                ViewerSnapshot& snapshot, FcsTestGameIpc* game,
                                bool realDxvk,
                                FcsSharingMode expectedMode = FCS_SHARING_READBACK_MEMORY) {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const fcs::host::StatusSink status{nullptr, &ReportViewerStatus};
    for (UINT repetition = 0; repetition < 3; ++repetition) {
        if (!PauseReadback(session, renderer, snapshot)) return false;
        Sleep(200); // Warm the same full-resolution game scene before timing.
        LARGE_INTEGER started{}, finished{};
        QueryPerformanceCounter(&started);
        LONG64 beforeGame = game->gameFrames;
        for (;;) {
            if (!PumpViewerMessages()) return false;
            Sleep(5);
            QueryPerformanceCounter(&finished);
            if (finished.QuadPart - started.QuadPart >= frequency.QuadPart) break;
        }
        const LONG64 baselineFrames = game->gameFrames - beforeGame;
        const double baselineSeconds = static_cast<double>(finished.QuadPart - started.QuadPart) /
            static_cast<double>(frequency.QuadPart);
        if (!ResumeReadback(session, renderer, snapshot, game, realDxvk,
                L"Readback performance resume", expectedMode)) return false;
        // The snapshot wrapper remains in the public Present path, but its
        // additional staging copy is disabled throughout the timed workload.
        snapshot.probe->captureSnapshots = false;
        const ULONGLONG warmDeadline = GetTickCount64() + 200;
        while (GetTickCount64() < warmDeadline) {
            if (!PumpViewerMessages()) return false;
            renderer.ServiceHostResourceRequest(session, status);
            renderer.ConsumeFrames(session, status);
            WaitForSingleObject(session.FrameEvent(), 1);
        }
        beforeGame = game->gameFrames;
        const LONG64 beforeCopies = session.Data()->copiesSubmitted;
        const LONG64 beforeDrops = session.Data()->busyDropped;
        LONG64 lastFrame = session.Data()->frameId;
        QueryPerformanceCounter(&started);
        for (;;) {
            if (!PumpViewerMessages()) return false;
            renderer.ServiceHostResourceRequest(session, status);
            renderer.ConsumeFrames(session, status);
            const LONG64 frame = session.Data()->frameId;
            if (frame < lastFrame || session.Data()->state == FCS_STATE_ERROR ||
                game->state == FCS_TEST_GAME_ERROR) return false;
            lastFrame = frame;
            QueryPerformanceCounter(&finished);
            if (finished.QuadPart - started.QuadPart >= frequency.QuadPart) break;
            WaitForSingleObject(session.FrameEvent(), 1);
        }
        const LONG64 capturedFrames = game->gameFrames - beforeGame;
        const LONG64 copies = session.Data()->copiesSubmitted - beforeCopies;
        const LONG64 drops = session.Data()->busyDropped - beforeDrops;
        const double capturedSeconds = static_cast<double>(finished.QuadPart - started.QuadPart) /
            static_cast<double>(frequency.QuadPart);
        snapshot.probe->captureSnapshots = true;
        const double hookMicros = session.Data()->qpcFrequency > 0
            ? static_cast<double>(session.Data()->hookCpuTicksMax) * 1000000.0 /
                static_cast<double>(session.Data()->qpcFrequency) : 0.0;
        wprintf(L"Readback performance %u/3 (%ls; fixed2560x1361 scene, Sleep(2) game pacing): "
            L"paused game %.1f FPS; captured game %.1f FPS; submitted %.1f FPS; "
            L"busy drops %lld; session worst hook %.1f us\n", repetition + 1,
            realDxvk ? L"actual DXVK2.4.1" : L"native forced fallback",
            static_cast<double>(baselineFrames) / baselineSeconds,
            static_cast<double>(capturedFrames) / capturedSeconds,
            static_cast<double>(copies) / capturedSeconds, drops, hookMicros);
        if (baselineFrames <= 0 || capturedFrames <= 0 || copies <= 0 ||
            session.Data()->sharingMode != expectedMode ||
            !WaitForReadback(session, renderer, snapshot, game, 2560, 1361,
                lastFrame, L"Post-measurement complete pixels", expectedMode)) return false;
    }
    return true;
}

bool WaitForVulkanBackpressure(fcs::host::CaptureSession& session, FcsTestGameIpc* game) {
    FcsIpcV1* capture = session.Data();
    const LONG64 generation = capture->generation;
    const LONG64 ring = capture->resourceRequestId;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    bool sawFullRing = false;
    LONG64 beforeGame = 0, beforeDrops = 0;
    while (GetTickCount64() < deadline) {
        if (!PumpViewerMessages()) return false;
        if (capture->state == FCS_STATE_ERROR || game->state == FCS_TEST_GAME_ERROR ||
            capture->generation != generation || capture->resourceRequestId != ring ||
            (generation & 1)) break;
        if (!sawFullRing) {
            bool full = true;
            for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
                const LONG64 sequence = capture->slotSequence[slot];
                if (sequence <= 0 || (capture->slotAckSequence[slot] == sequence &&
                        capture->slotAckRingId[slot] == ring)) full = false;
            }
            MemoryBarrier();
            if (full && capture->generation == generation &&
                capture->resourceRequestId == ring) {
                sawFullRing = true;
                beforeGame = game->gameFrames;
                beforeDrops = capture->busyDropped;
            }
        } else if (game->gameFrames > beforeGame && capture->busyDropped > beforeDrops) {
            wprintf(L"PASS: full Vulkan ring drops capture work while the game progresses\n");
            return true;
        }
        Sleep(5);
    }
    wprintf(L"FAIL: Vulkan backpressure (full=%u, generation=%lld/%lld, ring=%lld/%lld, "
        L"game=%lld/%lld, drops=%lld/%lld, state=%ld, game state=%ld)\n",
        sawFullRing ? 1u : 0u, capture->generation, generation,
        capture->resourceRequestId, ring, game->gameFrames, beforeGame,
        capture->busyDropped, beforeDrops, capture->state, game->state);
    return false;
}

bool WaitForVulkanHostAllocation(fcs::host::CaptureSession& session,
                                 fcs::host::PreviewRenderer& renderer,
                                 FcsTestGameIpc* game) {
    const fcs::host::StatusSink status{nullptr, &ReportViewerStatus};
    const ULONGLONG deadline = GetTickCount64() + 12000;
    while (GetTickCount64() < deadline) {
        if (!PumpViewerMessages()) return false;
        renderer.ServiceHostResourceRequest(session, status);
        renderer.ConsumeFrames(session, status);
        const FcsIpcV1* capture = session.Data();
        if (capture->state == FCS_STATE_ERROR || game->state == FCS_TEST_GAME_ERROR) break;
        if (capture->hostGeneration > 0 && !(capture->hostGeneration & 1) &&
            capture->hostRequestId > 0 && capture->hostControllerPid == GetCurrentProcessId() &&
            capture->hostResponseSharingMode == FCS_SHARING_HOST_VULKAN_NT &&
            capture->hostResourceError == S_OK) {
            wprintf(L"PASS: native host allocated Vulkan NT resources before import fallback\n");
            return true;
        }
        WaitForSingleObject(session.FrameEvent(), 10);
    }
    wprintf(L"FAIL: Vulkan import fallback did not reach successful mode8 host allocation "
        L"(response=%u, request=%lld, HRESULT=0x%08lX)\n",
        session.Data()->hostResponseSharingMode, session.Data()->hostRequestId,
        static_cast<unsigned long>(session.Data()->hostResourceError));
    return false;
}

int RunReadbackFallback(bool realDxvk,
                        FcsSharingMode expectedMode = FCS_SHARING_READBACK_MEMORY,
                        bool rejectVulkanImport = false) {
    PROCESS_INFORMATION child{};
    HANDLE telemetryMapping = nullptr, telemetryReady = nullptr;
    FcsTestGameIpc* game = nullptr;
    HWND window = nullptr;
    fcs::host::CaptureSession session;
    fcs::host::PreviewRenderer renderer;
    ViewerSnapshot snapshot;
    bool passed = false;
    do {
        if (!LaunchLongReadbackFixture(child) ||
            !OpenSyntheticTelemetry(child.dwProcessId, telemetryMapping, telemetryReady, game)) break;
        window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"FCS readback preview",
            WS_POPUP, -20000, -20000, 320, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window || !session.Create(child.dwProcessId,
                reinterpret_cast<HWND>(static_cast<uintptr_t>(game->targetHwnd)))) break;
        renderer.SetOutputWindow(window);
        if (realDxvk && expectedMode == FCS_SHARING_READBACK_MEMORY) {
            // Keep this scenario on CPU fallback even when Vulkan sharing is available.
            // The import-failure scenario must reach the allocator before rejecting the import.
            InterlockedOr(&session.Data()->command, rejectVulkanImport
                ? FCS_COMMAND_TEST_REJECT_VULKAN_IMPORT : FCS_COMMAND_TEST_REJECT_VULKAN);
        }
        wchar_t hookPath[MAX_PATH]{};
        if (!BuildSiblingPath(hookPath, MAX_PATH, L"FfxivCleanStreamHook64.dll") ||
            !InjectHook(child.dwProcessId, hookPath)) break;
        if (!realDxvk) {
            if (!WaitForViewerFrame(session, renderer, snapshot, game,
                    96, 64, 0, true, L"Readback native NT baseline")) break;
            InterlockedOr(&session.Data()->command, kReadbackViewerFaults);
            renderer.Reset();
            renderer.ResetFailureCount();
            snapshot.Reset();
            session.RequestResourceRecreate();
        }
        if (rejectVulkanImport && !WaitForVulkanHostAllocation(session, renderer, game)) break;
        if (!WaitForReadback(session, renderer, snapshot, game,
                96, 64, 0, L"Automatic readback after sharing exhaustion", expectedMode)) break;
        LONG64 before = session.Data()->frameId;
        InterlockedExchange(&game->resizeRequested, 1);
        if (!WaitForReadback(session, renderer, snapshot, game,
                128, 80, before, L"Readback small resize", expectedMode)) break;
        const LONG64 retiredRing = session.Data()->resourceRequestId;
        const UINT retiredSlot = static_cast<UINT>(session.Data()->latestSlot);
        const LONG64 retiredSequence = retiredSlot < FCS_SLOT_COUNT
            ? session.Data()->slotSequence[retiredSlot] : 0;
        before = session.Data()->frameId;
        InterlockedExchange(&game->resizeRequested, 3);
        if (!WaitForReadback(session, renderer, snapshot, game,
                2560, 1361, before, L"Readback native odd-height resize", expectedMode)) break;
        if (session.Data()->resourceRequestId == retiredRing || retiredSlot >= FCS_SLOT_COUNT ||
            session.PublishPlainAck(retiredSlot, retiredSequence, retiredRing)) {
            wprintf(L"FAIL: retired readback acknowledgement was accepted after resize\n");
            break;
        }
        const LONG64 generation = session.Data()->generation;
        const LONG64 gameBeforeStall = game->gameFrames;
        const LONG64 dropsBeforeStall = session.Data()->busyDropped;
        renderer.Reset();
        snapshot.Reset();
        if (expectedMode == FCS_SHARING_HOST_VULKAN_NT) {
            // Observe full publication before measuring progress; driver completion has no fixed deadline.
            if (!WaitForVulkanBackpressure(session, game)) break;
        } else {
            Sleep(250); // Deliberately stop consuming until all three slots are full.
            if (game->gameFrames <= gameBeforeStall || session.Data()->busyDropped <= dropsBeforeStall ||
                session.Data()->generation != generation) {
                wprintf(L"FAIL: full readback ring stalled game progress or changed resources\n");
                break;
            }
        }
        before = session.Data()->frameId;
        if (!WaitForReadback(session, renderer, snapshot, game,
                2560, 1361, before, L"Rebound readback viewer after backpressure", expectedMode)) break;
        if (!MeasureReadbackPerformance(session, renderer, snapshot, game, realDxvk, expectedMode)) break;
        if (!PauseReadback(session, renderer, snapshot)) break;
        InterlockedAnd(&session.Data()->command, ~kReadbackViewerFaults);
        before = session.Data()->frameId;
        renderer.ResetFailureCount();
        session.Resume();
        if (realDxvk) {
            if (!WaitForReadback(session, renderer, snapshot, game,
                    2560, 1361, before, L"DXVK explicit Resume recovers readback", expectedMode)) break;
        } else if (!WaitForViewerFrame(session, renderer, snapshot, game,
                2560, 1361, before, true, L"Explicit Resume returns to native NT sharing")) break;
        passed = true;
    } while (false);

    session.RequestStop();
    renderer.Reset();
    snapshot.Reset();
    session.Close();
    if (window) DestroyWindow(window);
    if (game) InterlockedExchange(&game->stopRequested, 1);
    if (child.hProcess && WaitForSingleObject(child.hProcess, 3000) != WAIT_OBJECT_0) {
        // Only the synthetic child created by this fixture may be terminated.
        TerminateProcess(child.hProcess, 2);
        WaitForSingleObject(child.hProcess, 1000);
    }
    if (game) UnmapViewOfFile(game);
    if (telemetryReady) CloseHandle(telemetryReady);
    if (telemetryMapping) CloseHandle(telemetryMapping);
    if (child.hThread) CloseHandle(child.hThread);
    if (child.hProcess) CloseHandle(child.hProcess);
    wprintf(passed ? L"PASS: readback capture, native-size clean pixels, lifecycle and measured game progress\n"
                   : L"FAIL: readback capture scenario\n");
    return passed ? 0 : 1;
}

bool RequestNativeResizeAndWaitForNewFrame(
    FcsTestGameIpc* game, FcsIpcV1* capture, HANDLE frameEvent,
    LONG64 oldGeneration, LONG64 oldFrameId) {
    const LONG64 oldOverlayRuns = game->overlayRuns;
    // Request 2 selects 2560x1440 in the hidden synthetic fixture. Request 1
    // remains the existing 128x80 lifecycle resize used by the other tests.
    InterlockedExchange(&game->resizeRequested, 2);
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (GetTickCount64() < deadline) {
        // This also services the forced controller-owned resource handshake.
        if (!WaitForCleanFrame(capture, frameEvent)) return false;
        if (game->state == FCS_TEST_GAME_ERROR) {
            wprintf(L"FAIL: native-resolution fixture: %ls\n", game->message);
            return false;
        }
        if (game->resizeCompleted == 2 && game->resizedWidth == 2560 &&
            game->resizedHeight == 1440 && capture->generation > oldGeneration &&
            !(capture->generation & 1) && capture->frameId > oldFrameId &&
            capture->width == 2560 && capture->height == 1440 &&
            game->overlayRuns > oldOverlayRuns) return true;
        Sleep(10);
    }
    wprintf(L"FAIL: no native 2560x1440 frame after ResizeBuffers "
            L"(capture=%ux%u, game=%ldx%ld, resize=%ld)\n",
            capture->width, capture->height, game->resizedWidth,
            game->resizedHeight, game->resizeCompleted);
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && strcmp(argv[1], "--readback-fallback") == 0) {
        return RunReadbackFallback(false);
    }
    if (argc == 2 && strcmp(argv[1], "--dxvk-readback") == 0) {
        return RunReadbackFallback(true);
    }
    if (argc == 2 && strcmp(argv[1], "--dxvk-gpu") == 0) {
        return RunReadbackFallback(true, FCS_SHARING_HOST_VULKAN_NT);
    }
    if (argc == 2 && strcmp(argv[1], "--dxvk-gpu-unavailable") == 0) {
        return RunReadbackFallback(true, FCS_SHARING_READBACK_MEMORY, true);
    }
    if (argc == 2 && strcmp(argv[1], "--viewer-nt-fallback") == 0) {
        return RunViewerNtFallback(false);
    }
    if (argc == 2 && strcmp(argv[1], "--viewer-producer-fallback") == 0) {
        return RunViewerNtFallback(true);
    }
    TestPath testPath = TestPath::HostNtName;
    if (argc == 2 && strcmp(argv[1], "--host-nt-handle") == 0) {
        testPath = TestPath::HostNtHandle;
    } else if (argc == 2 && strcmp(argv[1], "--host-legacy") == 0) {
        testPath = TestPath::HostLegacy;
    } else if (argc != 1) {
        printf("Usage: CaptureE2ETest.exe "
               "[--host-nt-handle|--host-legacy|--viewer-nt-fallback|--viewer-producer-fallback|--readback-fallback|--dxvk-readback|--dxvk-gpu|--dxvk-gpu-unavailable]\n");
        return 2;
    }
    const FcsSharingMode expectedHostMode = testPath == TestPath::HostLegacy
        ? FCS_SHARING_HOST_LEGACY_HANDLE
        : FCS_SHARING_HOST_NT_NAME;

    PROCESS_INFORMATION child{};
    HANDLE testMapping = nullptr;
    HANDLE testReadyEvent = nullptr;
    FcsTestGameIpc* testIpc = nullptr;
    HANDLE captureMapping = nullptr;
    HANDLE captureReadyEvent = nullptr;
    HANDLE captureFrameEvent = nullptr;
    FcsIpcV1* captureIpc = nullptr;
    bool passed = false;
    uint32_t redPixelCount = 0;

    do {
        if (!LaunchHiddenSyntheticGame(child)) {
            wprintf(L"FAIL: could not launch hidden synthetic game (%lu)\n",
                    GetLastError());
            break;
        }
        if (!OpenSyntheticTelemetry(child.dwProcessId, testMapping,
                                    testReadyEvent, testIpc)) {
            if (testIpc && testIpc->state == FCS_TEST_GAME_ERROR) {
                wprintf(L"FAIL: synthetic game: %ls\n", testIpc->message);
            } else {
                wprintf(L"FAIL: synthetic game did not become ready\n");
            }
            break;
        }

        const HWND target = reinterpret_cast<HWND>(
            static_cast<uintptr_t>(testIpc->targetHwnd));
        if (!CreateCaptureSession(child.dwProcessId, target, captureMapping,
                                  captureReadyEvent, captureFrameEvent,
                                  captureIpc)) {
            wprintf(L"FAIL: could not create production IPC objects\n");
            break;
        }
        InterlockedOr(&captureIpc->command, FCS_COMMAND_FORCE_HOST_RESOURCES);
        if (testPath == TestPath::HostNtHandle) {
            InterlockedOr(&captureIpc->command,
                          FCS_COMMAND_TEST_REJECT_HOST_NT_NAME);
        } else if (testPath == TestPath::HostLegacy) {
            InterlockedOr(&captureIpc->command, FCS_COMMAND_TEST_REJECT_HOST_NT);
        }

        wchar_t hookPath[MAX_PATH]{};
        if (!BuildSiblingPath(hookPath, MAX_PATH,
                              L"FfxivCleanStreamHook64.dll") ||
            GetFileAttributesW(hookPath) == INVALID_FILE_ATTRIBUTES) {
            wprintf(L"FAIL: FfxivCleanStreamHook64.dll is missing beside "
                    L"this test\n");
            break;
        }
        if (!InjectHook(child.dwProcessId, hookPath)) break;
        if (!WaitForCleanFrame(captureIpc, captureFrameEvent)) break;

        StableMetadata metadata{};
        if (!ReadStableMetadata(captureIpc, metadata)) {
            wprintf(L"FAIL: capture metadata never became stable\n");
            break;
        }
        if (metadata.sharingMode != expectedHostMode) {
            wprintf(L"FAIL: E2E reached the wrong host-owned sharing path "
                    L"(mode=%u)\n",
                    static_cast<unsigned int>(metadata.sharingMode));
            break;
        }
        const UINT expectedInitialRequests =
            testPath == TestPath::HostLegacy ? 2u : 1u;
        if (!SawHostNtRequest() ||
            ForcedHostRequestCount() != expectedInitialRequests ||
            (testPath == TestPath::HostLegacy && !SawHostLegacyRequest()) ||
            (testPath != TestPath::HostLegacy && SawHostLegacyRequest())) {
            wprintf(L"FAIL: unexpected host request sequence "
                    L"(count=%u, nt=%u, legacy=%u)\n",
                    ForcedHostRequestCount(), SawHostNtRequest(),
                    SawHostLegacyRequest());
            break;
        }
        if (testPath == TestPath::HostNtHandle &&
            (!FAILED(static_cast<HRESULT>(
                 captureIpc->hostNtNamePathError)) ||
             FAILED(static_cast<HRESULT>(
                 captureIpc->hostNtHandlePathError)))) {
            wprintf(L"FAIL: duplicated NT-handle fallback diagnostics were "
                    L"not recorded\n");
            break;
        }
        if (testPath == TestPath::HostLegacy &&
            (!FAILED(static_cast<HRESULT>(
                 captureIpc->hostNtNamePathError)) ||
             !FAILED(static_cast<HRESULT>(
                 captureIpc->hostNtHandlePathError)) ||
             FAILED(static_cast<HRESULT>(
                 captureIpc->hostLegacyPathError)))) {
            wprintf(L"FAIL: host legacy fallback diagnostics were not "
                    L"recorded\n");
            break;
        }
        if (!VerifyCapturedPixels(captureIpc, metadata, 96, 64, L"Initial",
                                  redPixelCount)) {
            break;
        }

        // The mock hook must have run after the real helper copied the clean
        // frame; otherwise an all-blue capture would be a false positive.
        const ULONGLONG overlayDeadline = GetTickCount64() + 2000;
        while (testIpc->overlayRuns == 0 &&
               GetTickCount64() < overlayDeadline) {
            Sleep(10);
        }
        if (testIpc->overlayRuns == 0) {
            wprintf(L"FAIL: mock red overlay never executed\n");
            break;
        }

        const LONG64 initialGeneration = metadata.generation;
        const LONG64 initialFrameId = captureIpc->frameId;
        if (testPath == TestPath::HostNtHandle) {
            InterlockedOr(&captureIpc->command,
                          FCS_COMMAND_TEST_REJECT_HOST_NT_NAME);
        }
        if (!RequestResizeAndWaitForNewFrame(
                testIpc, captureIpc, captureFrameEvent, initialGeneration,
                initialFrameId)) {
            break;
        }

        StableMetadata resizedMetadata{};
        if (!ReadStableMetadata(captureIpc, resizedMetadata)) {
            wprintf(L"FAIL: post-resize capture metadata never became stable\n");
            break;
        }
        if (resizedMetadata.generation <= initialGeneration) {
            wprintf(L"FAIL: resize did not publish a new resource generation\n");
            break;
        }
        if (resizedMetadata.sharingMode != expectedHostMode ||
            resizedMetadata.resourceRequestId == metadata.resourceRequestId) {
            wprintf(L"FAIL: resize did not replace the host-owned frame ring "
                    L"(mode=%u, request=%lld->%lld)\n",
                    static_cast<unsigned int>(resizedMetadata.sharingMode),
                    static_cast<long long>(metadata.resourceRequestId),
                    static_cast<long long>(
                        resizedMetadata.resourceRequestId));
            break;
        }
        if (ForcedHostRequestCount() != expectedInitialRequests + 1) {
            wprintf(L"FAIL: resize used an unexpected number of host requests "
                    L"(%u)\n",
                    ForcedHostRequestCount());
            break;
        }
        if (!VerifyCapturedPixels(captureIpc, resizedMetadata, 128, 80,
                                  L"Post-resize", redPixelCount)) {
            break;
        }

        const LONG64 smallFrameId = captureIpc->frameId;
        if (testPath == TestPath::HostNtHandle) {
            InterlockedOr(&captureIpc->command,
                          FCS_COMMAND_TEST_REJECT_HOST_NT_NAME);
        }
        if (!RequestNativeResizeAndWaitForNewFrame(
                testIpc, captureIpc, captureFrameEvent,
                resizedMetadata.generation, smallFrameId)) break;
        StableMetadata nativeMetadata{};
        if (!ReadStableMetadata(captureIpc, nativeMetadata) ||
            nativeMetadata.sharingMode != expectedHostMode ||
            nativeMetadata.resourceRequestId == resizedMetadata.resourceRequestId ||
            ForcedHostRequestCount() != expectedInitialRequests + 2) {
            wprintf(L"FAIL: native-resolution resize did not replace the "
                    L"expected sharing ring\n");
            break;
        }
        if (!VerifyCapturedPixels(captureIpc, nativeMetadata, 2560, 1440,
                                  L"Native 1440p", redPixelCount)) break;

        const wchar_t* pathName = testPath == TestPath::HostNtName
            ? L"host NT name"
            : (testPath == TestPath::HostNtHandle
                   ? L"host duplicated NT handle"
                   : L"host legacy handle");
        wprintf(L"PASS: %ls capture survived ResizeBuffers to native 1440p; "
                L"shadows, one-pixel detail and native HUD retained exactly; "
                L"red overlay excluded\n",
                pathName);
        wprintf(L"Synthetic frames=%lld, overlay runs=%lld, resize count=%ld, "
                L"clean copies=%lld, busy drops=%lld\n",
                testIpc->gameFrames, testIpc->overlayRuns,
                testIpc->resizeCompleted, captureIpc->copiesSubmitted,
                captureIpc->busyDropped);
        passed = true;
    } while (false);

    if (captureIpc) InterlockedExchange(&captureIpc->stopRequested, 1);
    if (testIpc) InterlockedExchange(&testIpc->stopRequested, 1);
    if (child.hProcess &&
        WaitForSingleObject(child.hProcess, 3000) != WAIT_OBJECT_0) {
        // This is only the hidden child launched by this bounded test.
        TerminateProcess(child.hProcess, 2);
        WaitForSingleObject(child.hProcess, 1000);
    }

    DestroyForcedHostRing();

    if (captureIpc) UnmapViewOfFile(captureIpc);
    if (captureFrameEvent) CloseHandle(captureFrameEvent);
    if (captureReadyEvent) CloseHandle(captureReadyEvent);
    if (captureMapping) CloseHandle(captureMapping);
    if (testIpc) UnmapViewOfFile(testIpc);
    if (testReadyEvent) CloseHandle(testReadyEvent);
    if (testMapping) CloseHandle(testMapping);
    if (child.hThread) CloseHandle(child.hThread);
    if (child.hProcess) CloseHandle(child.hProcess);
    return passed ? 0 : 1;
}
