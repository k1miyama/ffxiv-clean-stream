#include "fcs_internal.hpp"

namespace fcs::hook {
namespace {

bool FailReadback(HRESULT error, const wchar_t* step) {
    InvalidatePublishedResources();
    ReleaseSharedRing();
    g_captureState.sharingMode = FCS_SHARING_NONE;
    g_captureState.hostFallbackTerminal = true;
    wchar_t text[256]{};
    swprintf_s(text, L"Compatibility capture failed at %ls (0x%08lX). Click Start / Resume to retry.",
        step, static_cast<unsigned long>(static_cast<uint32_t>(error)));
    SetError(static_cast<LONG>(error), text);
    return false;
}

bool CreateReadbackSlot(UINT slot, LONG64 ringId, const D3D11_TEXTURE2D_DESC& desc,
                         wchar_t (&name)[96], uint64_t payloadBytes) {
    HRESULT result = g_captureState.device->CreateTexture2D(
        &desc, nullptr, &g_captureState.sharedTextures[slot]);
    if (FAILED(result)) return FailReadback(result, L"ID3D11Device::CreateTexture2D (staging)");

    D3D11_QUERY_DESC query{};
    query.Query = D3D11_QUERY_EVENT;
    result = g_captureState.device->CreateQuery(
        &query, &g_captureState.plainProducerQueries[slot]);
    if (FAILED(result)) return FailReadback(result, L"ID3D11Device::CreateQuery");

    swprintf_s(name, L"Local\\FCS7.Readback.%lu.%I64x.%u",
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(ringId), slot);
    const uint64_t mappedBytes = sizeof(FcsReadbackHeader) + payloadBytes;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        static_cast<DWORD>(mappedBytes >> 32), static_cast<DWORD>(mappedBytes), name);
    if (!mapping) return FailReadback(HRESULT_FROM_WIN32(GetLastError()), L"CreateFileMappingW");
    const DWORD created = GetLastError();
    if (created == ERROR_ALREADY_EXISTS) {
        CloseHandle(mapping);
        return FailReadback(HRESULT_FROM_WIN32(created), L"CreateFileMappingW (unique ring)");
    }
    g_captureState.readbackMappings[slot] = mapping;
    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0,
                                static_cast<SIZE_T>(mappedBytes));
    if (!view) return FailReadback(HRESULT_FROM_WIN32(GetLastError()), L"MapViewOfFile");
    g_captureState.readbackViews[slot] = view;
    FcsReadbackHeader& header = *static_cast<FcsReadbackHeader*>(view);
    header = {};
    header.magic = FCS_READBACK_MAGIC;
    header.version = FCS_VERSION;
    header.headerBytes = sizeof(header);
    header.producerPid = GetCurrentProcessId();
    header.ringId = static_cast<uint64_t>(ringId);
    header.payloadBytes = payloadBytes;
    header.slot = slot;
    header.width = desc.Width;
    header.height = desc.Height;
    header.format = static_cast<uint32_t>(desc.Format);
    header.rowBytes = desc.Width * FcsReadbackPixelBytes(desc.Format);
    return true;
}

} // namespace

bool ActivateReadbackFallback(bool skipVulkan) {
    const uint64_t payloadBytes = FcsReadbackPayloadBytes(g_captureState.width,
        g_captureState.height, g_captureState.transportFormat);
    if (!g_captureState.device || !g_captureState.context || !g_ipcState.ipc ||
        !payloadBytes) {
        return FailReadback(E_INVALIDARG, L"Validate compatibility frame description");
    }
    const LONG commands = g_ipcState.ipc->command;
    if (!skipVulkan && !(commands & (FCS_COMMAND_REJECT_VULKAN |
                                     FCS_COMMAND_TEST_REJECT_VULKAN)) &&
        CanUseVulkanTransport(g_captureState.device, g_captureState.transportFormat,
                              g_captureState.sourceSamples)) {
        ReleaseSharedRing();
        PublishHostResourceRequest(FCS_SHARING_HOST_VULKAN_NT);
        return false;
    }
    ReleaseSharedRing();
    InterlockedOr(&g_ipcState.ipc->command, FCS_COMMAND_REJECT_PRODUCER_PLAIN);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = g_captureState.width;
    desc.Height = g_captureState.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = g_captureState.transportFormat;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    if (g_captureState.sourceSamples > 1) {
        D3D11_TEXTURE2D_DESC resolve = desc;
        resolve.Usage = D3D11_USAGE_DEFAULT;
        resolve.CPUAccessFlags = 0;
        const HRESULT result = g_captureState.device->CreateTexture2D(
            &resolve, nullptr, &g_captureState.readbackResolve);
        if (FAILED(result)) return FailReadback(result, L"ID3D11Device::CreateTexture2D (resolve)");
    }

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const LONG64 previous = g_ipcState.ipc->resourceRequestId;
    const LONG64 ringId = now.QuadPart > previous ? now.QuadPart : previous + 1;
    wchar_t names[FCS_SLOT_COUNT][96]{};
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (!CreateReadbackSlot(slot, ringId, desc, names[slot], payloadBytes)) return false;
    }

    g_captureState.sharingMode = FCS_SHARING_READBACK_MEMORY;
    g_captureState.requestedHostMode = FCS_SHARING_NONE;
    g_captureState.activeHostRequestId = 0;
    g_captureState.lastHostAttemptGeneration = -1;
    g_captureState.hostFallbackTerminal = false;
    g_captureState.nextSlot = 0;

    BeginMetadataWrite();
    g_ipcState.ipc->producerPid = GetCurrentProcessId();
    g_ipcState.ipc->adapterLuid = g_captureState.adapterLuid;
    g_ipcState.ipc->width = g_captureState.width;
    g_ipcState.ipc->height = g_captureState.height;
    g_ipcState.ipc->format = static_cast<uint32_t>(g_captureState.transportFormat);
    g_ipcState.ipc->sampleCount = g_captureState.sourceSamples;
    g_ipcState.ipc->sharingMode = FCS_SHARING_READBACK_MEMORY;
    g_ipcState.ipc->resourceRequestId = ringId;
    g_ipcState.ipc->hostRequestedSharingMode = FCS_SHARING_NONE;
    g_ipcState.ipc->producerNtStage = g_captureState.ntCreateStage;
    g_ipcState.ipc->producerLegacyStage = g_captureState.legacyCreateStage;
    g_ipcState.ipc->producerPlainStage = g_captureState.plainCreateStage;
    g_ipcState.ipc->producerNtError = static_cast<LONG>(g_captureState.ntCreateError);
    g_ipcState.ipc->producerLegacyError = static_cast<LONG>(g_captureState.legacyCreateError);
    g_ipcState.ipc->producerPlainError = static_cast<LONG>(g_captureState.plainCreateError);
    g_ipcState.ipc->hostNtNamePathError = static_cast<LONG>(g_captureState.hostNtNamePathError);
    g_ipcState.ipc->hostNtHandlePathError = static_cast<LONG>(g_captureState.hostNtHandlePathError);
    g_ipcState.ipc->hostLegacyPathError = static_cast<LONG>(g_captureState.hostLegacyPathError);
    g_ipcState.ipc->hostNtNamePathStage = g_captureState.hostNtNamePathStage;
    g_ipcState.ipc->hostNtHandlePathStage = g_captureState.hostNtHandlePathStage;
    g_ipcState.ipc->hostLegacyPathStage = g_captureState.hostLegacyPathStage;
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        lstrcpynW(g_ipcState.ipc->sharedNames[slot], names[slot], 96);
        g_ipcState.ipc->sharedHandles[slot] = 0;
        InterlockedExchange64(&g_ipcState.ipc->slotSequence[slot], 0);
    }
    InterlockedExchange(&g_ipcState.ipc->latestSlot, -1);
    EndMetadataWrite();
    InterlockedExchange(&g_ipcState.ipc->lastError, S_OK);
    SetMessage(L"Clean frames are reaching the preview using compatibility frame copying.");
    InterlockedExchange(&g_ipcState.ipc->state, FCS_STATE_STREAMING);
    return true;
}

bool PollReadbackFrames(const LARGE_INTEGER&) {
    if (g_captureState.sharingMode != FCS_SHARING_READBACK_MEMORY) return true;
    const LONG64 ringId = g_ipcState.ipc->resourceRequestId;
    bool completed[FCS_SLOT_COUNT]{};
    LONG newest = -1;
    LONG64 newestSequence = g_ipcState.ipc->frameId;
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (g_captureState.plainSlotStates[slot] == PLAIN_SLOT_PUBLISHED &&
            HasExactFrameAck(slot, g_captureState.plainSlotSequences[slot],
                             g_captureState.plainSlotRingIds[slot])) {
            g_captureState.plainSlotStates[slot] = PLAIN_SLOT_FREE;
        }
        if (g_captureState.plainSlotStates[slot] != PLAIN_SLOT_COPY_PENDING) continue;
        const HRESULT ready = g_captureState.context->GetData(
            g_captureState.plainProducerQueries[slot], nullptr, 0,
            D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (FAILED(ready)) return FailReadback(ready, L"ID3D11DeviceContext::GetData");
        if (ready != S_OK) continue;
        if (g_captureState.plainSlotRingIds[slot] != ringId ||
            g_ipcState.ipc->sharingMode != FCS_SHARING_READBACK_MEMORY) {
            return FailReadback(E_UNEXPECTED, L"Validate compatibility frame generation");
        }
        completed[slot] = true;
        if (g_captureState.plainSlotSequences[slot] > newestSequence) {
            newestSequence = g_captureState.plainSlotSequences[slot];
            newest = static_cast<LONG>(slot);
        }
    }

    // Only the newest completed frame earns a CPU copy. Retire older completed
    // work before reusing its staging slot; it was never published to a reader.
    for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
        if (completed[slot] && static_cast<LONG>(slot) != newest) {
            g_captureState.plainSlotStates[slot] = PLAIN_SLOT_FREE;
        }
    }
    if (newest < 0) return true;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT result = g_captureState.context->Map(
        g_captureState.sharedTextures[newest], 0, D3D11_MAP_READ,
        D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (result == DXGI_ERROR_WAS_STILL_DRAWING) return true;
    if (FAILED(result)) return FailReadback(result, L"ID3D11DeviceContext::Map");
    const auto* header = static_cast<const FcsReadbackHeader*>(g_captureState.readbackViews[newest]);
    if (!mapped.pData || mapped.RowPitch < header->rowBytes) {
        g_captureState.context->Unmap(g_captureState.sharedTextures[newest], 0);
        return FailReadback(E_UNEXPECTED, L"Validate staging row pitch");
    }
    auto* destination = static_cast<uint8_t*>(g_captureState.readbackViews[newest]) + sizeof(*header);
    const auto* source = static_cast<const uint8_t*>(mapped.pData);
    for (UINT row = 0; row < header->height; ++row) {
        memcpy(destination + static_cast<size_t>(row) * header->rowBytes,
               source + static_cast<size_t>(row) * mapped.RowPitch, header->rowBytes);
    }
    g_captureState.context->Unmap(g_captureState.sharedTextures[newest], 0);
    MemoryBarrier();
    InterlockedExchange64(&g_ipcState.ipc->slotSequence[newest], newestSequence);
    g_captureState.plainSlotStates[newest] = PLAIN_SLOT_PUBLISHED;
    InterlockedExchange(&g_ipcState.ipc->latestSlot, newest);
    InterlockedExchange64(&g_ipcState.ipc->qpcLastFrame, g_captureState.plainSlotQpc[newest]);
    InterlockedExchange64(&g_ipcState.ipc->frameId, newestSequence);
    if (g_ipcState.frameEvent) SetEvent(g_ipcState.frameEvent);
    return true;
}

} // namespace fcs::hook
