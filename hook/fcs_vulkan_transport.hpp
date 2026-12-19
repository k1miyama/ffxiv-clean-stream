#pragma once

#include <d3d11.h>
#include "../common/fcs_ipc.hpp"

namespace fcs::hook {

struct VulkanCaptureFailure {
    HRESULT error;
    FcsResourceStage stage;
    int32_t vulkanResult;
    const wchar_t* step;
};

// Caller serializes these operations with the capture gate. The module owns
// only private DEFAULT textures and imported NT allocations; it never retains
// a swapchain buffer. Existing exact ACK state remains the caller's authority.
bool CanUseVulkanTransport(ID3D11Device* device, DXGI_FORMAT format, UINT samples);
HRESULT OpenVulkanTransport(ID3D11Device* device, DWORD hostPid,
    const uint64_t (&hostHandles)[FCS_SLOT_COUNT], UINT width, UINT height,
    DXGI_FORMAT format, uint64_t adapterLuid, VulkanCaptureFailure& failure);
HRESULT SubmitVulkanCapture(UINT slot, ID3D11Texture2D* backBuffer,
                            VulkanCaptureFailure& failure);
HRESULT PollVulkanCapture(UINT slot, bool& completed,
                          VulkanCaptureFailure& failure);
void RetireVulkanTransport();
void PollRetiredVulkanTransports();

} // namespace fcs::hook
