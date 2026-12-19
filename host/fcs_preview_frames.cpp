#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include "fcs_preview.hpp"

namespace fcs::host {

void PreviewRenderer::RequestResourceRecreate(CaptureSession& session,
                                              StatusSink status,
                                              const wchar_t* text,
                                              const wchar_t* failedStep,
                                              HRESULT error) {
    const LONG64 failedGeneration = openGeneration_;
    // Ring/device changes are retried automatically and are not terminal
    // user-facing errors unless the controller reaches its failure limit.
    RecordFailure(openMetadata_, failedStep, error);
    ReportStatus(status, text);
    if (session.Data() && ++viewerFailureCount_ <= 3) {
        session.RequestResourceRecreate();
    }
    Reset();
    openGeneration_ = failedGeneration;
}

bool PreviewRenderer::PollPlainConsumerAcks(CaptureSession& session,
                                            StatusSink status) {
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (!plainAckPending_[slot]) continue;
        const HRESULT hr = context_->GetData(
            plainConsumerQueries_[slot], nullptr, 0,
            D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) continue;
        if (FAILED(hr)) {
            RequestResourceRecreate(
                session, status,
                L"The preview GPU completion check failed; reconnecting.",
                L"ID3D11DeviceContext::GetData", hr);
            return false;
        }
        if (!session.PublishPlainAck(slot, plainPendingSequence_[slot],
                                     plainPendingRingId_[slot])) {
            // Never acknowledge a frame from a retired generation. Destroying
            // the viewer clears the local pending state without touching IPC.
            RequestResourceRecreate(
                session, status,
                L"The compatibility frame ring changed; reconnecting.",
                L"CaptureSession::PublishPlainAck");
            return false;
        }
        plainAckPending_[slot] = false;
        plainPendingSequence_[slot] = 0;
        plainPendingRingId_[slot] = 0;
    }
    return true;
}

bool PreviewRenderer::PresentPreview(CaptureSession& session, StatusSink status) {
    if (!presentPending_) return true;
    const HRESULT present = previewSwap_->Present(0, presentFlags_);
    if (present == DXGI_ERROR_WAS_STILL_DRAWING) {
        ++presentStats_.busyRetries;
        return true;
    }
    if (FAILED(present)) {
        RequestResourceRecreate(
            session, status,
            present == DXGI_ERROR_DEVICE_REMOVED ||
                    present == DXGI_ERROR_DEVICE_RESET
                ? L"The preview GPU device was reset; reconnecting."
                : L"The clean preview could not present a frame; reconnecting.",
            L"IDXGISwapChain::Present", present);
        return false;
    }
    // A positive status such as OCCLUDED is not an accepted visible frame.
    if (present == S_OK) ++presentStats_.accepted;
    presentPending_ = false;
    return true;
}

void PreviewRenderer::ConsumeFrames(CaptureSession& session,
                                    StatusSink status) {
    FcsIpcV1* ipc = session.Data();
    if (!ipc || ipc->controllerPid != GetCurrentProcessId() ||
        ipc->state != FCS_STATE_STREAMING ||
        !EnsureViewer(session, status)) {
        return;
    }
    // The producer can replace the ring immediately after EnsureViewer
    // returns. Branch only on the mode bound to the objects we actually hold;
    // consulting the live mode here could send an old plain viewer through
    // the keyed path (or vice versa) and dereference an absent interface.
    const FcsSharingMode boundMode = openSharingMode_;
    if (boundMode == FCS_SHARING_NONE ||
        ipc->generation != openGeneration_) {
        return;
    }
    if (boundMode == FCS_SHARING_READBACK_MEMORY) {
        ConsumeReadbackFrames(session, status);
        return;
    }
    const bool plainLegacy =
        boundMode == FCS_SHARING_LEGACY_PLAIN_HANDLE ||
        boundMode == FCS_SHARING_HOST_VULKAN_NT;
    if (plainLegacy &&
        ipc->resourceRequestId != openResourceRequestId_) {
        return;
    }
    // A busy nonblocking Present must be retried even after every ring slot
    // has been consumed, so pending GPU queries can reach the driver.
    if (!PresentPreview(session, status)) return;
    if (plainLegacy && !PollPlainConsumerAcks(session, status)) return;
    LONG newestSlot = -1;
    LONG64 newestSequence = 0;
    for (UINT i = 0; i < FCS_SLOT_COUNT; ++i) {
        const LONG64 sequence = ipc->slotSequence[i];
        if (plainLegacy && sequence > consumedSequence_[i] &&
            sequence <= lastPlainPreviewSequence_) {
            // A defensive monotonicity guard for drivers that report event
            // queries out of order: retire, but never display, the old frame.
            if (!session.PublishPlainAck(
                    i, sequence, openResourceRequestId_)) {
                RequestResourceRecreate(
                    session, status,
                    L"The compatibility frame ring changed; reconnecting.",
                    L"CaptureSession::PublishPlainAck");
                return;
            }
            consumedSequence_[i] = sequence;
            continue;
        }
        if (sequence > consumedSequence_[i] && sequence > newestSequence) {
            newestSequence = sequence;
            newestSlot = static_cast<LONG>(i);
        }
    }
    if (newestSlot < 0) return;

    // Return stale ring slots first so a slow/minimized preview cannot block
    // the game.
    for (UINT i = 0; i < FCS_SLOT_COUNT; ++i) {
        const LONG64 sequence = ipc->slotSequence[i];
        if (static_cast<LONG>(i) == newestSlot ||
            sequence <= consumedSequence_[i]) {
            continue;
        }
        if (plainLegacy) {
            // This slot was never read by the consumer GPU, so it is safe to
            // return immediately without a completion query.
            if (!session.PublishPlainAck(
                    i, sequence, openResourceRequestId_)) {
                RequestResourceRecreate(
                    session, status,
                    L"The compatibility frame ring changed; reconnecting.",
                    L"CaptureSession::PublishPlainAck");
                return;
            }
            consumedSequence_[i] = sequence;
            continue;
        }
        const HRESULT acquire = keyedMutexes_[i]->AcquireSync(1, 0);
        if (acquire == S_OK) {
            consumedSequence_[i] = sequence;
            const HRESULT release = keyedMutexes_[i]->ReleaseSync(0);
            if (release != S_OK) {
                RequestResourceRecreate(
                    session, status,
                    L"The GPU frame ring lost synchronization; reconnecting.",
                    L"IDXGIKeyedMutex::ReleaseSync", release);
                return;
            }
        } else if (acquire != static_cast<HRESULT>(WAIT_TIMEOUT)) {
            RequestResourceRecreate(
                session, status,
                L"The GPU frame ring was abandoned; reconnecting.",
                L"IDXGIKeyedMutex::AcquireSync", acquire);
            return;
        }
    }

    if (plainLegacy) {
        if (plainAckPending_[newestSlot]) return;
        context_->CopyResource(previewBuffer_, sharedTextures_[newestSlot]);
        context_->End(plainConsumerQueries_[newestSlot]);
        plainPendingSequence_[newestSlot] = newestSequence;
        plainPendingRingId_[newestSlot] = openResourceRequestId_;
        plainAckPending_[newestSlot] = true;
        consumedSequence_[newestSlot] = newestSequence;
        lastPlainPreviewSequence_ = newestSequence;
    } else {
        const HRESULT acquire =
            keyedMutexes_[newestSlot]->AcquireSync(1, 0);
        if (acquire == static_cast<HRESULT>(WAIT_TIMEOUT)) return;
        if (acquire != S_OK) {
            RequestResourceRecreate(
                session, status,
                L"The GPU frame ring was abandoned; reconnecting.",
                L"IDXGIKeyedMutex::AcquireSync", acquire);
            return;
        }
        context_->CopyResource(previewBuffer_, sharedTextures_[newestSlot]);
        consumedSequence_[newestSlot] = newestSequence;
        const HRESULT release = keyedMutexes_[newestSlot]->ReleaseSync(0);
        if (release != S_OK) {
            RequestResourceRecreate(
                session, status,
                L"The GPU frame ring lost synchronization; reconnecting.",
                L"IDXGIKeyedMutex::ReleaseSync", release);
            return;
        }
    }
    presentPending_ = true;
    PresentPreview(session, status);
}

} // namespace fcs::host
