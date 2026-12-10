// Real GPU regression for the production preview renderer. All producer
// resources and HWNDs belong to this test; it never discovers or injects a game.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <stdint.h>
#include <stdio.h>

#include "../host/fcs_com.hpp"
#include "../host/fcs_preview.hpp"

namespace fcs::host {

// Inspect the actual GPU back buffer, not dimensions cached in IPC or UI state.
struct PreviewRendererTestAccess {
    static ID3D11Texture2D* Buffer(PreviewRenderer& value) { return value.previewBuffer_; }
    static ID3D11Device* Device(PreviewRenderer& value) { return value.device_; }
    static ID3D11DeviceContext* Context(PreviewRenderer& value) { return value.context_; }
    static IDXGISwapChain*& Swap(PreviewRenderer& value) { return value.previewSwap_; }
    static LONG64 Consumed(PreviewRenderer& value, UINT slot) {
        return value.consumedSequence_[slot];
    }
};

} // namespace fcs::host

namespace {

using fcs::host::ReleaseCom;
using fcs::host::PreviewRendererTestAccess;
constexpr UINT kWidth = 2560;
constexpr UINT kHeight = 1440;

uint32_t Pattern(UINT x, UINT y, UINT frame) {
    const bool shadow = x >= kWidth / 4 && x < 3 * kWidth / 4 && y < kHeight / 2;
    const UINT red = shadow ? (x + frame) % 32 : (x + frame * 19) % 256;
    const UINT green = shadow ? (y + frame) % 32 : (y + frame * 7) % 256;
    const UINT blue = shadow ? (x + y + frame) % 32
                            : ((x / 31) ^ (y / 17) ^ frame) % 256;
    return red | (green << 8) | (blue << 16) | 0xff000000u;
}

struct Producer {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11Texture2D* textures[FCS_SLOT_COUNT]{};
    IDXGIKeyedMutex* mutexes[FCS_SLOT_COUNT]{};
    uint64_t handles[FCS_SLOT_COUNT]{};
    uint64_t adapterLuid = 0;
    uint32_t* pixels = nullptr;
    ID3D11Query* completion = nullptr;
    LONG64 sequences[FCS_SLOT_COUNT]{};
    bool plain = false;

    ~Producer() {
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
            ReleaseCom(mutexes[slot]);
            ReleaseCom(textures[slot]);
        }
        ReleaseCom(completion);
        ReleaseCom(context);
        ReleaseCom(device);
        if (pixels) VirtualFree(pixels, 0, MEM_RELEASE);
    }

    bool Initialize(bool plainMode) {
        plain = plainMode;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &device, nullptr, &context);
        if (FAILED(hr)) return false;
        IDXGIDevice* dxgiDevice = nullptr;
        IDXGIAdapter* adapter = nullptr;
        DXGI_ADAPTER_DESC adapterDesc{};
        hr = device->QueryInterface(__uuidof(IDXGIDevice),
                                   reinterpret_cast<void**>(&dxgiDevice));
        if (SUCCEEDED(hr)) hr = dxgiDevice->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetDesc(&adapterDesc);
        ReleaseCom(adapter);
        ReleaseCom(dxgiDevice);
        if (FAILED(hr)) return false;
        adapterLuid = static_cast<uint32_t>(adapterDesc.AdapterLuid.LowPart) |
            (static_cast<uint64_t>(static_cast<uint32_t>(adapterDesc.AdapterLuid.HighPart)) << 32);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth;
        desc.Height = kHeight;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = plain ? D3D11_RESOURCE_MISC_SHARED : D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
            hr = device->CreateTexture2D(&desc, nullptr, &textures[slot]);
            if (SUCCEEDED(hr) && !plain) hr = textures[slot]->QueryInterface(
                __uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&mutexes[slot]));
            IDXGIResource* resource = nullptr;
            if (SUCCEEDED(hr)) hr = textures[slot]->QueryInterface(
                __uuidof(IDXGIResource), reinterpret_cast<void**>(&resource));
            HANDLE handle = nullptr;
            if (SUCCEEDED(hr)) hr = resource->GetSharedHandle(&handle);
            ReleaseCom(resource);
            if (FAILED(hr) || !handle) return false;
            handles[slot] = reinterpret_cast<uint64_t>(handle);
        }
        pixels = static_cast<uint32_t*>(VirtualAlloc(nullptr,
            static_cast<SIZE_T>(kWidth) * kHeight * sizeof(uint32_t),
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        D3D11_QUERY_DESC queryDesc{};
        queryDesc.Query = D3D11_QUERY_EVENT;
        return pixels && (!plain || SUCCEEDED(device->CreateQuery(&queryDesc, &completion)));
    }

    bool Publish(FcsIpcV1* ipc, UINT slot, LONG64 sequence, UINT frame) {
        if (plain) {
            if (sequences[slot] && (ipc->slotAckSequence[slot] != sequences[slot] ||
                ipc->slotAckRingId[slot] != ipc->resourceRequestId)) return false;
        } else if (mutexes[slot]->AcquireSync(0, 2000) != S_OK) {
            return false;
        }
        for (UINT y = 0; y < kHeight; ++y) {
            for (UINT x = 0; x < kWidth; ++x) pixels[y * kWidth + x] = Pattern(x, y, frame);
        }
        context->UpdateSubresource(textures[slot], 0, nullptr, pixels,
                                   kWidth * sizeof(uint32_t), 0);
        const HRESULT release = plain ? S_OK : mutexes[slot]->ReleaseSync(1);
        if (plain) context->End(completion);
        // A synthetic producer has no game Present to submit its commands.
        // This Flush is test-only; production capture continues to avoid it.
        context->Flush();
        if (release != S_OK) return false;
        if (plain) {
            const ULONGLONG deadline = GetTickCount64() + 3000;
            HRESULT hr = S_FALSE;
            do {
                // The synthetic producer has no Present; allow its completion
                // query to submit driver work independently of the host test.
                hr = context->GetData(completion, nullptr, 0, 0);
                if (hr != S_FALSE) break;
                Sleep(1);
            } while (GetTickCount64() < deadline);
            if (hr != S_OK) {
                wprintf(L"FAIL: synthetic producer query completion 0x%08lx\n",
                        static_cast<unsigned long>(hr));
                return false;
            }
        }
        sequences[slot] = sequence;
        InterlockedExchange64(&ipc->slotSequence[slot], sequence);
        InterlockedExchange(&ipc->latestSlot, static_cast<LONG>(slot));
        InterlockedExchange64(&ipc->frameId, sequence);
        return true;
    }
};

// Flip-discard makes buffer contents undefined after Present. Capture a GPU
// snapshot immediately before forwarding the real call, while keeping the
// entire transport/copy/presentation path in the production renderer.
class PresentProbe final : public IDXGISwapChain {
public:
    PresentProbe(IDXGISwapChain* real, ID3D11DeviceContext* context,
                 ID3D11Texture2D* buffer, ID3D11Texture2D* snapshot)
        : real_(real), context_(context), buffer_(buffer), snapshot_(snapshot) {
        context_->AddRef();
        buffer_->AddRef();
        snapshot_->AddRef();
    }
    ~PresentProbe() {
        ReleaseCom(snapshot_);
        ReleaseCom(buffer_);
        ReleaseCom(context_);
        ReleaseCom(real_);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IDXGIObject)) ||
            IsEqualIID(iid, __uuidof(IDXGIDeviceSubObject)) || IsEqualIID(iid, __uuidof(IDXGISwapChain))) {
            *out = static_cast<IDXGISwapChain*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(iid, out);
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
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** parent) override { return real_->GetParent(iid, parent); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** device) override { return real_->GetDevice(iid, device); }
    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        ++calls;
        allNonblocking = allNonblocking && interval == 0 && (flags & DXGI_PRESENT_DO_NOT_WAIT) != 0;
        context_->CopyResource(snapshot_, buffer_);
        if (busyNext) {
            busyNext = false;
            ++forcedBusyCalls;
            lastResult = DXGI_ERROR_WAS_STILL_DRAWING;
            return lastResult;
        }
        ++realCalls;
        const HRESULT hr = real_->Present(interval, flags);
        if (SUCCEEDED(hr)) ++successfulCalls;
        lastResult = hr;
        return lastResult;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID iid, void** buffer) override { return real_->GetBuffer(index, iid, buffer); }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen, IDXGIOutput* target) override { return real_->SetFullscreenState(fullscreen, target); }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen, IDXGIOutput** target) override { return real_->GetFullscreenState(fullscreen, target); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override { return real_->GetDesc(desc); }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override {
        return real_->ResizeBuffers(count, width, height, format, flags);
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* desc) override { return real_->ResizeTarget(desc); }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override { return real_->GetContainingOutput(output); }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* statistics) override { return real_->GetFrameStatistics(statistics); }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* count) override { return real_->GetLastPresentCount(count); }

    bool busyNext = false;
    bool allNonblocking = true;
    UINT calls = 0;
    UINT realCalls = 0;
    UINT successfulCalls = 0;
    UINT forcedBusyCalls = 0;
    HRESULT lastResult = S_OK;

private:
    volatile LONG references_ = 1;
    IDXGISwapChain* real_;
    ID3D11DeviceContext* context_;
    ID3D11Texture2D* buffer_;
    ID3D11Texture2D* snapshot_;
};

bool ExpectNativeBuffer(fcs::host::PreviewRenderer& renderer) {
    ID3D11Texture2D* buffer = PreviewRendererTestAccess::Buffer(renderer);
    DXGI_SWAP_CHAIN_DESC swap{};
    D3D11_TEXTURE2D_DESC texture{};
    if (!buffer || !PreviewRendererTestAccess::Swap(renderer) ||
        FAILED(PreviewRendererTestAccess::Swap(renderer)->GetDesc(&swap))) return false;
    buffer->GetDesc(&texture);
    if (texture.Width == kWidth && texture.Height == kHeight &&
        texture.Format == DXGI_FORMAT_R8G8B8A8_UNORM &&
        swap.BufferDesc.Width == kWidth && swap.BufferDesc.Height == kHeight) return true;
    wprintf(L"FAIL: native GPU buffer changed to %ux%u (swap %ux%u)\n",
            texture.Width, texture.Height, swap.BufferDesc.Width, swap.BufferDesc.Height);
    return false;
}

bool ExpectPixels(ID3D11DeviceContext* context, ID3D11Texture2D* snapshot, UINT frame) {
    context->Flush(); // Readback instrumentation belongs only to this test.
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const ULONGLONG deadline = GetTickCount64() + 3000;
    HRESULT hr = E_FAIL;
    do {
        hr = context->Map(snapshot, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING) break;
        Sleep(1);
    } while (GetTickCount64() < deadline);
    if (FAILED(hr)) return false;
    bool matches = true;
    for (UINT y = 0; y < kHeight && matches; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(
            static_cast<const uint8_t*>(mapped.pData) + static_cast<SIZE_T>(y) * mapped.RowPitch);
        for (UINT x = 0; x < kWidth; ++x) {
            if (row[x] != Pattern(x, y, frame)) {
                wprintf(L"FAIL: preview pixel %u,%u is 0x%08x, expected 0x%08x\n",
                        x, y, row[x], Pattern(x, y, frame));
                matches = false;
                break;
            }
        }
    }
    context->Unmap(snapshot, 0);
    return matches;
}

void Report(void*, const wchar_t* text, fcs::host::StatusSeverity) {
    wprintf(L"Preview status: %ls\n", text);
}

} // namespace

bool RunGpuCase(bool plain) {
    using namespace fcs::host;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    HWND parent = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"FCS GPU preview fixture",
        WS_OVERLAPPEDWINDOW, -10000, -10000, 800, 600, nullptr, nullptr, instance, nullptr);
    HWND surface = parent ? CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        0, 0, 800, 450, parent, nullptr, instance, nullptr) : nullptr;
    bool passed = false;
    Producer producer;
    CaptureSession session;
    PreviewRenderer renderer;
    ID3D11Texture2D* snapshot = nullptr;
    do {
        if (!parent || !surface || !producer.Initialize(plain) ||
            !session.Create(GetCurrentProcessId(), parent)) {
            wprintf(L"FAIL: test-owned GPU/session/window setup\n");
            break;
        }
        FcsIpcV1* ipc = session.Data();
        ipc->adapterLuid = producer.adapterLuid;
        ipc->width = kWidth;
        ipc->height = kHeight;
        ipc->format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ipc->sampleCount = 1;
        ipc->sharingMode = plain ? FCS_SHARING_LEGACY_PLAIN_HANDLE : FCS_SHARING_LEGACY_HANDLE;
        ipc->resourceRequestId = 1;
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) ipc->sharedHandles[slot] = producer.handles[slot];
        InterlockedExchange64(&ipc->generation, 2);
        InterlockedExchange(&ipc->command, 0);
        InterlockedExchange(&ipc->state, FCS_STATE_STREAMING);
        renderer.SetOutputWindow(surface);
        const StatusSink status{nullptr, &Report};
        renderer.ConsumeFrames(session, status);
        if (!renderer.HasDevice() || !ExpectNativeBuffer(renderer) ||
            !IsWindowVisible(parent) || !IsWindowVisible(surface)) {
            wprintf(L"FAIL: native renderer setup did not show the parent and child\n");
            break;
        }
        D3D11_TEXTURE2D_DESC snapshotDesc{};
        PreviewRendererTestAccess::Buffer(renderer)->GetDesc(&snapshotDesc);
        snapshotDesc.Usage = D3D11_USAGE_STAGING;
        snapshotDesc.BindFlags = 0;
        snapshotDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        snapshotDesc.MiscFlags = 0;
        if (FAILED(PreviewRendererTestAccess::Device(renderer)->CreateTexture2D(
                &snapshotDesc, nullptr, &snapshot))) break;
        auto* probe = new PresentProbe(PreviewRendererTestAccess::Swap(renderer),
            PreviewRendererTestAccess::Context(renderer),
            PreviewRendererTestAccess::Buffer(renderer), snapshot);
        PreviewRendererTestAccess::Swap(renderer) = probe;

        for (UINT frame = 1; frame <= 4; ++frame) {
            const UINT slot = (frame - 1) % FCS_SLOT_COUNT;
            if (frame == 2) {
                SetWindowPos(parent, nullptr, -10000, -10000, 913, 577, SWP_NOZORDER | SWP_NOACTIVATE);
                SetWindowPos(surface, nullptr, 17, 23, 731, 411, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (frame == 3) probe->busyNext = true;
            if (!producer.Publish(ipc, slot, frame, frame)) {
                wprintf(L"FAIL: %ls producer publication at frame %u\n", plain ? L"plain" : L"keyed", frame);
                break;
            }
            renderer.ConsumeFrames(session, status);
            if (!renderer.HasDevice() || renderer.FailureCount() ||
                (ipc->command & FCS_COMMAND_RECREATE_RESOURCES) ||
                PreviewRendererTestAccess::Consumed(renderer, slot) != frame ||
                !ExpectNativeBuffer(renderer)) {
                wprintf(L"FAIL: renderer consume at frame %u (device=%u failures=%ld command=%ld consumed=%lld)\n",
                    frame, renderer.HasDevice(), renderer.FailureCount(), ipc->command,
                    PreviewRendererTestAccess::Consumed(renderer, slot));
                break;
            }
            if (frame == 3 && (probe->forcedBusyCalls != 1 ||
                probe->lastResult != DXGI_ERROR_WAS_STILL_DRAWING ||
                !renderer.HasPendingGpuWork())) break;

            // Let production retry Present and retire plain consumer queries
            // without an instrumentation Flush/Map. Readback before this point
            // would submit the GPU work and mask a broken no-new-frame retry.
            const UINT callsBeforeRetry = probe->calls;
            const ULONGLONG deadline = GetTickCount64() + 3000;
            while (renderer.HasDevice() && GetTickCount64() < deadline &&
                   (probe->lastResult == DXGI_ERROR_WAS_STILL_DRAWING ||
                    (plain && (ipc->slotAckSequence[slot] != frame ||
                               ipc->slotAckRingId[slot] != 1)))) {
                renderer.ConsumeFrames(session, status);
                Sleep(1);
            }
            if (!renderer.HasDevice() || probe->lastResult == DXGI_ERROR_WAS_STILL_DRAWING ||
                (frame == 3 && probe->calls <= callsBeforeRetry) ||
                PreviewRendererTestAccess::Consumed(renderer, slot) != frame ||
                (plain && (ipc->slotAckSequence[slot] != frame ||
                           ipc->slotAckRingId[slot] != 1)) ||
                !ExpectPixels(PreviewRendererTestAccess::Context(renderer), snapshot, frame)) {
                wprintf(L"FAIL: frame %u did not retire (Present=0x%08lx calls=%u ACK=%lld/%lld expected=%u/1)\n",
                    frame, static_cast<unsigned long>(probe->lastResult), probe->calls,
                    ipc->slotAckSequence[slot], ipc->slotAckRingId[slot], frame);
                break;
            }
            const UINT settledCalls = probe->calls;
            renderer.ConsumeFrames(session, status);
            if (probe->calls != settledCalls) break; // No duplicate copies/presents.
            if (frame == 4) {
                passed = probe->calls >= 5 && probe->realCalls >= 4 &&
                         probe->forcedBusyCalls == 1 &&
                         probe->successfulCalls > 0 && probe->allNonblocking;
            }
        }
    } while (false);
    renderer.Reset();
    ReleaseCom(snapshot);
    session.Close();
    if (parent) DestroyWindow(parent);
    if (!passed) {
        wprintf(L"FAIL: real native-resolution preview GPU regression\n");
        return false;
    }
    wprintf(L"PASS (%ls): native 2560x1440 GPU pixels survive arbitrary window resizing; "
            L"parent visibility, nonblocking Present, and busy-frame recovery\n",
            plain ? L"plain compatibility ring" : L"keyed-mutex ring");
    return true;
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return RunGpuCase(false) && RunGpuCase(true) ? 0 : 1;
}
