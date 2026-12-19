#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>

#include "../common/fcs_ipc.hpp"
#include "../common/fcs_readback.hpp"
#include "fcs_session.hpp"
#include "fcs_status.hpp"

namespace fcs::host {

struct PreviewFailure {
    const wchar_t* step = nullptr;
    // S_OK denotes a validation failure without a DirectX return code.
    HRESULT error = S_OK;
    StableMetadata metadata{};
    wchar_t gpuDescription[128]{};
    UINT gpuVendorId = 0;
    UINT gpuDeviceId = 0;
};

struct PreviewPresentStats {
    LONG64 epochQpc = 0;
    uint64_t accepted = 0;
    uint64_t busyRetries = 0;
    bool hasSwapDescription = false;
    DXGI_SWAP_EFFECT swapEffect = DXGI_SWAP_EFFECT_DISCARD;
    UINT swapFlags = 0;
    UINT presentFlags = 0;
};

class PreviewRenderer final {
public:
    PreviewRenderer() = default;
    ~PreviewRenderer();

    PreviewRenderer(const PreviewRenderer&) = delete;
    PreviewRenderer& operator=(const PreviewRenderer&) = delete;

    void SetOutputWindow(HWND window) { outputWindow_ = window; }
    void Reset();
    void ResetFailureCount() { viewerFailureCount_ = 0; lastFailure_ = {}; }

    bool HasDevice() const { return device_ != nullptr; }
    LONG FailureCount() const { return viewerFailureCount_; }
    const PreviewFailure& LastFailure() const { return lastFailure_; }
    PreviewPresentStats PresentStats() const;
    bool HasPendingGpuWork() const {
        if (presentPending_) return true;
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
            if (plainAckPending_[slot]) return true;
        }
        return false;
    }

    void ServiceHostResourceRequest(CaptureSession& session, StatusSink status);
    void ConsumeFrames(CaptureSession& session, StatusSink status);

private:
    friend struct PreviewRendererTestAccess;

    void RecordFailure(const StableMetadata& metadata,
                       const wchar_t* failedStep, HRESULT error);
    bool SetupFailed(CaptureSession& session, const StableMetadata& metadata,
                     StatusSink status, const wchar_t* text,
                     const wchar_t* failedStep, HRESULT error = S_OK,
                     bool rejectSharedResources = false);
    bool CreateHostOwnedViewer(CaptureSession& session,
                               const StableMetadata& metadata,
                               StatusSink status);
    bool CreateViewerForMetadata(CaptureSession& session,
                                 const StableMetadata& metadata,
                                 StatusSink status);
    bool EnsureViewer(CaptureSession& session, StatusSink status);
    void RequestResourceRecreate(CaptureSession& session, StatusSink status,
                                 const wchar_t* text,
                                 const wchar_t* failedStep, HRESULT error = S_OK);
    bool PollPlainConsumerAcks(CaptureSession& session, StatusSink status);
    bool PresentPreview(CaptureSession& session, StatusSink status);
    HRESULT OpenReadbackRing(const StableMetadata& metadata, DWORD producerPid,
                             const wchar_t*& failedStep);
    void ConsumeReadbackFrames(CaptureSession& session, StatusSink status);
    void ResetReadbackRing();

    HWND outputWindow_ = nullptr;
    ID3D11Device* device_ = nullptr;
    ID3D11Device1* device1_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain* previewSwap_ = nullptr;
    ID3D11Texture2D* previewBuffer_ = nullptr;
    UINT presentFlags_ = DXGI_PRESENT_DO_NOT_WAIT;
    bool presentPending_ = false;
    ID3D11Texture2D* sharedTextures_[FCS_SLOT_COUNT]{};
    IDXGIKeyedMutex* keyedMutexes_[FCS_SLOT_COUNT]{};
    HANDLE sharedNtHandles_[FCS_SLOT_COUNT]{};
    HANDLE readbackMappings_[FCS_SLOT_COUNT]{};
    const FcsReadbackHeader* readbackViews_[FCS_SLOT_COUNT]{};
    ID3D11Query* plainConsumerQueries_[FCS_SLOT_COUNT]{};
    bool plainAckPending_[FCS_SLOT_COUNT]{};
    LONG64 plainPendingSequence_[FCS_SLOT_COUNT]{};
    LONG64 plainPendingRingId_[FCS_SLOT_COUNT]{};
    LONG64 openGeneration_ = -1;
    LONG64 openResourceRequestId_ = 0;
    FcsSharingMode openSharingMode_ = FCS_SHARING_NONE;
    LONG64 consumedSequence_[FCS_SLOT_COUNT]{};
    LONG64 lastPlainPreviewSequence_ = 0;
    LONG viewerFailureCount_ = 0;
    PreviewFailure lastFailure_{};
    StableMetadata openMetadata_{};
    LONG64 ownedHostRequestId_ = 0;
    FcsSharingMode ownedHostSharingMode_ = FCS_SHARING_NONE;
    LONG64 failedHostRequestId_ = 0;
    PreviewPresentStats presentStats_{};
};

} // namespace fcs::host
