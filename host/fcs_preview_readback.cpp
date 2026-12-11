#include "fcs_preview.hpp"

namespace fcs::host {

void PreviewRenderer::ResetReadbackRing() {
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (readbackViews_[slot]) UnmapViewOfFile(readbackViews_[slot]);
        if (readbackMappings_[slot]) CloseHandle(readbackMappings_[slot]);
        readbackViews_[slot] = nullptr;
        readbackMappings_[slot] = nullptr;
    }
}

HRESULT PreviewRenderer::OpenReadbackRing(const StableMetadata& metadata,
                                         DWORD producerPid,
                                         const wchar_t*& failedStep) {
    failedStep = L"Validate compatibility frame mapping";
    const uint64_t payload = FcsReadbackPayloadBytes(
        metadata.width, metadata.height, metadata.format);
    if (!payload || payload > SIZE_MAX - sizeof(FcsReadbackHeader)) return E_INVALIDARG;
    const SIZE_T bytes = static_cast<SIZE_T>(payload + sizeof(FcsReadbackHeader));
    const UINT rowBytes = metadata.width * FcsReadbackPixelBytes(metadata.format);
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        failedStep = L"OpenFileMappingW";
        readbackMappings_[slot] = OpenFileMappingW(FILE_MAP_READ, FALSE, metadata.names[slot]);
        if (!readbackMappings_[slot]) return HRESULT_FROM_WIN32(GetLastError());
        failedStep = L"MapViewOfFile";
        readbackViews_[slot] = static_cast<const FcsReadbackHeader*>(MapViewOfFile(
            readbackMappings_[slot], FILE_MAP_READ, 0, 0, bytes));
        if (!readbackViews_[slot]) return HRESULT_FROM_WIN32(GetLastError());
        const FcsReadbackHeader& header = *readbackViews_[slot];
        failedStep = L"Validate compatibility frame mapping";
        if (header.magic != FCS_READBACK_MAGIC || header.version != FCS_VERSION ||
            header.headerBytes != sizeof(FcsReadbackHeader) || header.producerPid != producerPid ||
            header.ringId != static_cast<uint64_t>(metadata.resourceRequestId) ||
            header.slot != slot || header.width != metadata.width || header.height != metadata.height ||
            header.format != static_cast<UINT>(metadata.format) || header.rowBytes != rowBytes ||
            header.payloadBytes != payload) return E_INVALIDARG;
    }
    return S_OK;
}

void PreviewRenderer::ConsumeReadbackFrames(CaptureSession& session, StatusSink status) {
    FcsIpcV1* ipc = session.Data();
    if (!ipc || ipc->resourceRequestId != openResourceRequestId_ ||
        ipc->generation != openGeneration_ || !PresentPreview(session, status)) return;

    LONG64 sequences[FCS_SLOT_COUNT]{};
    LONG newestSlot = -1;
    LONG64 newestSequence = lastPlainPreviewSequence_;
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        const LONG64 sequence = ipc->slotSequence[slot];
        MemoryBarrier();
        // A recreated viewer must not read globally acknowledged bytes: the
        // producer is already allowed to reclaim that slot for another frame.
        if (sequence <= consumedSequence_[slot] ||
            (ipc->slotAckSequence[slot] == sequence &&
             ipc->slotAckRingId[slot] == openResourceRequestId_)) continue;
        sequences[slot] = sequence;
        if (sequence > newestSequence) {
            newestSequence = sequence;
            newestSlot = static_cast<LONG>(slot);
        }
    }
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (!sequences[slot] || static_cast<LONG>(slot) == newestSlot) continue;
        if (!session.PublishPlainAck(slot, sequences[slot], openResourceRequestId_)) return;
        consumedSequence_[slot] = sequences[slot];
    }
    if (newestSlot < 0 || ipc->generation != openGeneration_ ||
        ipc->resourceRequestId != openResourceRequestId_) return;
    const FcsReadbackHeader* view = readbackViews_[newestSlot];
    if (!view) return;
    MemoryBarrier();
    const void* pixels = reinterpret_cast<const BYTE*>(view) + sizeof(FcsReadbackHeader);
    context_->UpdateSubresource(previewBuffer_, 0, nullptr, pixels, view->rowBytes, 0);
    // UpdateSubresource snapshots caller memory before returning. The GPU may
    // still be uploading it, but it no longer reads this shared-memory slot.
    consumedSequence_[newestSlot] = newestSequence;
    lastPlainPreviewSequence_ = newestSequence;
    if (!session.PublishPlainAck(newestSlot, newestSequence, openResourceRequestId_)) return;
    presentPending_ = true;
    PresentPreview(session, status);
}

} // namespace fcs::host
