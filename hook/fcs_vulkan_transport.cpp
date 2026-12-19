#include "fcs_vulkan_transport.hpp"
#include "fcs_dxvk_interop.hpp"
#include "../common/fcs_formats.hpp"

#include <string.h>

namespace fcs::hook {
namespace {

constexpr GUID kInteropDevice = {0xe2ef5fa5,0xdc21,0x4af7,{0x90,0xc4,0xf6,0x7e,0xf6,0xa0,0x93,0x23}};
constexpr GUID kInteropSurface = {0x5546cf8c,0x77e7,0x4341,{0xb0,0x5d,0x8d,0x4d,0x50,0x00,0xe7,0x7d}};
constexpr GUID kInteropFactory = {0x4c5e1b0d,0xb0c8,0x4131,{0xbf,0xd8,0x9b,0x24,0x76,0xf7,0xf4,0x08}};
constexpr UINT kGenerationCapacity = 3;

template <typename T> void Release(T*& value) {
    if (value) { value->Release(); value = nullptr; }
}

VkFormat VulkanFormat(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
        case DXGI_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
        case DXGI_FORMAT_R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
        default: return VK_FORMAT_UNDEFINED;
    }
}

HRESULT Fail(VulkanCaptureFailure& failure, FcsResourceStage stage,
             const wchar_t* step, HRESULT error, VkResult result = VK_SUCCESS) {
    failure = {error, stage, static_cast<int32_t>(result), step};
    return error;
}

HRESULT VulkanError(VulkanCaptureFailure& failure, FcsResourceStage stage,
                    const wchar_t* step, VkResult result) {
    const HRESULT error = result == VK_ERROR_DEVICE_LOST
        ? DXGI_ERROR_DEVICE_REMOVED : E_FAIL;
    return Fail(failure, stage, step, error, result);
}

#define FCS_VK_INSTANCE_FUNCTIONS(X) \
    X(vkGetPhysicalDeviceProperties2) \
    X(vkGetPhysicalDeviceImageFormatProperties2) \
    X(vkGetPhysicalDeviceMemoryProperties)
#define FCS_VK_DEVICE_FUNCTIONS(X) \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements2) \
    X(vkGetMemoryWin32HandlePropertiesKHR) X(vkAllocateMemory) X(vkFreeMemory) \
    X(vkBindImageMemory) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) \
    X(vkCreateFence) X(vkDestroyFence) X(vkGetFenceStatus) X(vkResetFences) \
    X(vkQueueSubmit)

struct VulkanDispatch {
#define FCS_VK_DECLARE(name) PFN_##name name;
    FCS_VK_INSTANCE_FUNCTIONS(FCS_VK_DECLARE)
    FCS_VK_DEVICE_FUNCTIONS(FCS_VK_DECLARE)
#undef FCS_VK_DECLARE
};

struct VulkanSlot {
    ID3D11Texture2D* intermediate;
    IDXGIVkInteropSurface* surface;
    HANDLE retainedNtHandle;
    VkImage image;
    VkDeviceMemory memory;
    VkCommandPool pool;
    VkCommandBuffer commands;
    VkFence fence;
    bool pending;
};

struct VulkanGeneration {
    bool used;
    bool retired;
    ID3D11Device* owner;
    ID3D11DeviceContext* context;
    IDXGIVkInteropDevice* interop;
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    UINT width;
    UINT height;
    DXGI_FORMAT format;
    VkFormat vkFormat;
    VkImageUsageFlags usage;
    VulkanDispatch vk;
    VulkanSlot slots[FCS_SLOT_COUNT];
};

// Fixed capacity bounds retained VRAM even during rapid host resets. The
// worker polls retired generations after stop/hook loss; no GPU idle or
// consumer wait is ever needed to release the module's own resources.
VulkanGeneration g_generations[kGenerationCapacity]{};
VulkanGeneration* g_current = nullptr;

void DestroyGeneration(VulkanGeneration& generation) {
    for (auto& slot : generation.slots) {
        if (slot.fence) generation.vk.vkDestroyFence(generation.device, slot.fence, nullptr);
        if (slot.pool) generation.vk.vkDestroyCommandPool(generation.device, slot.pool, nullptr);
        if (slot.image) generation.vk.vkDestroyImage(generation.device, slot.image, nullptr);
        if (slot.memory) generation.vk.vkFreeMemory(generation.device, slot.memory, nullptr);
        if (slot.retainedNtHandle) CloseHandle(slot.retainedNtHandle);
        Release(slot.surface);
        Release(slot.intermediate);
    }
    Release(generation.context);
    Release(generation.interop);
    Release(generation.owner);
    generation = {};
}

bool CanDestroyRetired(VulkanGeneration& generation) {
    for (auto& slot : generation.slots) {
        if (!slot.pending) continue;
        const VkResult result = generation.vk.vkGetFenceStatus(generation.device, slot.fence);
        if (result == VK_NOT_READY) return false;
        // A lost Vulkan device cannot execute any further submissions. Vulkan
        // destruction remains valid; keep unrelated transient errors retained.
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) return false;
        slot.pending = false;
    }
    return true;
}

HRESULT LoadDispatch(VulkanGeneration& generation, uint64_t luid,
                       VulkanCaptureFailure& failure) {
    HRESULT hr = generation.owner->QueryInterface(kInteropDevice,
        reinterpret_cast<void**>(&generation.interop));
    if (FAILED(hr)) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                               L"DXVK device interface", hr);
    generation.interop->GetVulkanHandles(&generation.instance, &generation.physical, &generation.device);
    generation.interop->GetSubmissionQueue(&generation.queue, &generation.family);
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    IDXGIVkInteropFactory* interopFactory = nullptr;
    PFN_vkGetInstanceProcAddr getInstance = nullptr;
    hr = generation.owner->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));
    if (SUCCEEDED(hr)) hr = factory->QueryInterface(kInteropFactory, reinterpret_cast<void**>(&interopFactory));
    if (SUCCEEDED(hr)) interopFactory->GetVulkanInstance(nullptr, &getInstance);
    Release(interopFactory); Release(factory); Release(adapter); Release(dxgi);
    if (FAILED(hr) || !getInstance || !generation.device || !generation.physical || !generation.queue)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"DXVK Vulkan handles", E_NOINTERFACE);
    const auto getDevice = reinterpret_cast<PFN_vkGetDeviceProcAddr>(getInstance(generation.instance, "vkGetDeviceProcAddr"));
    if (!getDevice) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"vkGetDeviceProcAddr", E_NOINTERFACE);
#define FCS_VK_LOAD_INSTANCE(name) \
    generation.vk.name = reinterpret_cast<PFN_##name>(getInstance(generation.instance, #name)); \
    if (!generation.vk.name) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"Vulkan instance entry point", E_NOINTERFACE);
    FCS_VK_INSTANCE_FUNCTIONS(FCS_VK_LOAD_INSTANCE)
#undef FCS_VK_LOAD_INSTANCE
#define FCS_VK_LOAD_DEVICE(name) \
    generation.vk.name = reinterpret_cast<PFN_##name>(getDevice(generation.device, #name)); \
    if (!generation.vk.name) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"Vulkan device entry point", E_NOINTERFACE);
    FCS_VK_DEVICE_FUNCTIONS(FCS_VK_LOAD_DEVICE)
#undef FCS_VK_LOAD_DEVICE
    VkPhysicalDeviceIDProperties id{};
    id.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &id;
    generation.vk.vkGetPhysicalDeviceProperties2(generation.physical, &properties);
    if (!id.deviceLUIDValid || memcmp(id.deviceLUID, &luid, sizeof(luid)) != 0)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"Vulkan adapter LUID", E_INVALIDARG);
    return S_OK;
}

HRESULT ValidateFormat(VulkanGeneration& generation, VulkanCaptureFailure& failure) {
    VkPhysicalDeviceExternalImageFormatInfo external{};
    external.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
    external.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    VkPhysicalDeviceImageFormatInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    info.pNext = &external;
    info.format = generation.vkFormat;
    info.type = VK_IMAGE_TYPE_2D;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = generation.usage;
    VkExternalImageFormatProperties externalProperties{};
    externalProperties.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
    VkImageFormatProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    properties.pNext = &externalProperties;
    const VkResult result = generation.vk.vkGetPhysicalDeviceImageFormatProperties2(
        generation.physical, &info, &properties);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"Vulkan external image format", result);
    const auto& externalMemory = externalProperties.externalMemoryProperties;
    if (!(externalMemory.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) ||
        !(externalMemory.compatibleHandleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT) ||
        generation.width > properties.imageFormatProperties.maxExtent.width ||
        generation.height > properties.imageFormatProperties.maxExtent.height ||
        !(properties.imageFormatProperties.sampleCounts & VK_SAMPLE_COUNT_1_BIT))
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"Vulkan native texture capabilities", E_NOTIMPL);
    return S_OK;
}

HRESULT CreateSlot(VulkanGeneration& generation, UINT index, HANDLE host,
                   uint64_t hostHandle, VulkanCaptureFailure& failure) {
    auto& slot = generation.slots[index];
    if (!hostHandle) return Fail(failure, FCS_RESOURCE_STAGE_DUPLICATE_NT_HANDLE,
                                 L"Native shared texture handle", E_INVALIDARG);
    if (!DuplicateHandle(host, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(hostHandle)),
        GetCurrentProcess(), &slot.retainedNtHandle, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return Fail(failure, FCS_RESOURCE_STAGE_DUPLICATE_NT_HANDLE,
                    L"DuplicateHandle native texture", HRESULT_FROM_WIN32(GetLastError()));

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = generation.width;
    desc.Height = generation.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = generation.format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    HRESULT hr = generation.owner->CreateTexture2D(&desc, nullptr, &slot.intermediate);
    if (FAILED(hr)) return Fail(failure, FCS_RESOURCE_STAGE_CREATE_TEXTURE,
                                L"CreateTexture2D private GPU frame", hr);
    hr = slot.intermediate->QueryInterface(kInteropSurface, reinterpret_cast<void**>(&slot.surface));
    if (FAILED(hr)) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                L"DXVK private texture interface", hr);

    VkExternalMemoryImageCreateInfo external{};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    VkImageCreateInfo image{};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.pNext = &external;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = generation.vkFormat;
    image.extent = {generation.width, generation.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = generation.usage;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = generation.vk.vkCreateImage(generation.device, &image, nullptr, &slot.image);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkCreateImage native texture", result);
    VkMemoryWin32HandlePropertiesKHR handleProperties{};
    handleProperties.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
    result = generation.vk.vkGetMemoryWin32HandlePropertiesKHR(generation.device,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, slot.retainedNtHandle, &handleProperties);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkGetMemoryWin32HandlePropertiesKHR", result);
    VkMemoryDedicatedRequirements dedicatedRequirements{};
    dedicatedRequirements.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS;
    VkMemoryRequirements2 requirements{};
    requirements.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
    requirements.pNext = &dedicatedRequirements;
    VkImageMemoryRequirementsInfo2 requirementInfo{};
    requirementInfo.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2;
    requirementInfo.image = slot.image;
    generation.vk.vkGetImageMemoryRequirements2(generation.device, &requirementInfo, &requirements);
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    generation.vk.vkGetPhysicalDeviceMemoryProperties(generation.physical, &memoryProperties);
    const uint32_t bits = requirements.memoryRequirements.memoryTypeBits & handleProperties.memoryTypeBits;
    uint32_t memoryType = UINT32_MAX;
    for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            memoryType = i;
            break;
        }
    }
    if (memoryType == UINT32_MAX) {
        for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
            if (bits & (1u << i)) { memoryType = i; break; }
        }
    }
    if (memoryType == UINT32_MAX) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                             L"Vulkan native memory type", E_NOTIMPL);
    VkMemoryDedicatedAllocateInfo dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = slot.image;
    VkImportMemoryWin32HandleInfoKHR import{};
    import.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR;
    import.pNext = &dedicated;
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    import.handle = slot.retainedNtHandle;
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.pNext = &import;
    // Native D3D11 texture imports obtain the allocation size from Windows.
    allocation.allocationSize = 0;
    allocation.memoryTypeIndex = memoryType;
    result = generation.vk.vkAllocateMemory(generation.device, &allocation, nullptr, &slot.memory);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkAllocateMemory native texture", result);
    result = generation.vk.vkBindImageMemory(generation.device, slot.image, slot.memory, 0);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkBindImageMemory", result);
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = generation.family;
    result = generation.vk.vkCreateCommandPool(generation.device, &pool, nullptr, &slot.pool);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkCreateCommandPool", result);
    VkCommandBufferAllocateInfo command{};
    command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command.commandPool = slot.pool;
    command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command.commandBufferCount = 1;
    result = generation.vk.vkAllocateCommandBuffers(generation.device, &command, &slot.commands);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                L"vkAllocateCommandBuffers", result);
    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    result = generation.vk.vkCreateFence(generation.device, &fence, nullptr, &slot.fence);
    return result == VK_SUCCESS ? S_OK : VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                                    L"vkCreateFence", result);
}

} // namespace

bool CanUseVulkanTransport(ID3D11Device* device, DXGI_FORMAT format, UINT samples) {
    if (!device || samples != 1 || VulkanFormat(format) == VK_FORMAT_UNDEFINED) return false;
    IDXGIVkInteropDevice* interop = nullptr;
    const HRESULT result = device->QueryInterface(kInteropDevice, reinterpret_cast<void**>(&interop));
    Release(interop);
    return SUCCEEDED(result);
}

void PollRetiredVulkanTransports() {
    for (auto& generation : g_generations) {
        if (generation.used && generation.retired && CanDestroyRetired(generation))
            DestroyGeneration(generation);
    }
}

void RetireVulkanTransport() {
    if (g_current) {
        g_current->retired = true;
        g_current = nullptr;
    }
    PollRetiredVulkanTransports();
}

HRESULT OpenVulkanTransport(ID3D11Device* device, DWORD hostPid,
    const uint64_t (&hostHandles)[FCS_SLOT_COUNT], UINT width, UINT height,
    DXGI_FORMAT format, uint64_t adapterLuid, VulkanCaptureFailure& failure) {
    failure = {};
    RetireVulkanTransport();
    if (!device || !hostPid || !width || !height || VulkanFormat(format) == VK_FORMAT_UNDEFINED)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT, L"Vulkan capture description", E_INVALIDARG);
    VulkanGeneration* generation = nullptr;
    for (auto& candidate : g_generations) {
        if (!candidate.used) { generation = &candidate; break; }
    }
    if (!generation) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_IMPORT,
                                 L"Vulkan retired generation capacity", HRESULT_FROM_WIN32(ERROR_BUSY));
    generation->used = true;
    generation->owner = device;
    device->AddRef();
    device->GetImmediateContext(&generation->context);
    generation->width = width;
    generation->height = height;
    generation->format = format;
    generation->vkFormat = VulkanFormat(format);
    generation->usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    HRESULT hr = LoadDispatch(*generation, adapterLuid, failure);
    if (SUCCEEDED(hr)) hr = ValidateFormat(*generation, failure);
    HANDLE controller = nullptr;
    if (SUCCEEDED(hr)) {
        controller = OpenProcess(PROCESS_DUP_HANDLE, FALSE, hostPid);
        if (!controller) hr = Fail(failure, FCS_RESOURCE_STAGE_DUPLICATE_NT_HANDLE,
                                  L"OpenProcess native texture owner", HRESULT_FROM_WIN32(GetLastError()));
    }
    if (SUCCEEDED(hr)) {
        for (UINT slot = 0; slot < FCS_SLOT_COUNT; ++slot) {
            hr = CreateSlot(*generation, slot, controller, hostHandles[slot], failure);
            if (FAILED(hr)) break;
        }
    }
    if (controller) CloseHandle(controller);
    if (FAILED(hr)) {
        // No direct Vulkan submission exists during setup, so partial
        // imported resources can be released immediately.
        DestroyGeneration(*generation);
        return hr;
    }
    g_current = generation;
    return S_OK;
}

HRESULT SubmitVulkanCapture(UINT index, ID3D11Texture2D* backBuffer,
                            VulkanCaptureFailure& failure) {
    failure = {};
    if (!g_current || index >= FCS_SLOT_COUNT || !backBuffer)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT, L"Vulkan capture slot", E_INVALIDARG);
    auto& generation = *g_current;
    auto& slot = generation.slots[index];
    if (slot.pending) return DXGI_ERROR_WAS_STILL_DRAWING;
    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    if (desc.Width != generation.width || desc.Height != generation.height ||
        FcsTransportFormat(desc.Format) != generation.format || desc.SampleDesc.Count != 1 ||
        desc.MipLevels != 1 || desc.ArraySize != 1)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT, L"Vulkan source description", E_INVALIDARG);

    // DXVK owns/tracks this ordinary source read. Direct Vulkan never sees
    // the swapchain image, so no backbuffer reference survives this call.
    generation.context->CopyResource(slot.intermediate, backBuffer);
    VkImage source = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    HRESULT hr = slot.surface->GetVulkanImageInfo(&source, &layout, &info);
    if (FAILED(hr)) return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT,
                                L"GetVulkanImageInfo private frame", hr);
    if (!source || info.extent.width != generation.width || info.extent.height != generation.height ||
        info.format != generation.vkFormat || info.samples != VK_SAMPLE_COUNT_1_BIT ||
        !(info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT, L"Vulkan private image properties", E_NOTIMPL);

    VkResult result = generation.vk.vkResetCommandBuffer(slot.commands, 0);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT,
                                                L"vkResetCommandBuffer", result);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = generation.vk.vkBeginCommandBuffer(slot.commands, &begin);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT,
                                                L"vkBeginCommandBuffer", result);
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier acquire{};
    acquire.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    acquire.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    acquire.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    acquire.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    acquire.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    acquire.dstQueueFamilyIndex = generation.family;
    acquire.image = slot.image;
    acquire.subresourceRange = range;
    generation.vk.vkCmdPipelineBarrier(slot.commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &acquire);
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {generation.width, generation.height, 1};
    generation.vk.vkCmdCopyImage(slot.commands, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    VkImageMemoryBarrier after[2]{};
    after[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    after[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    after[0].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    after[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    after[0].newLayout = layout;
    after[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    after[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    after[0].image = source;
    after[0].subresourceRange = range;
    after[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    after[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    after[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    after[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    after[1].srcQueueFamilyIndex = generation.family;
    after[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    after[1].image = slot.image;
    after[1].subresourceRange = range;
    generation.vk.vkCmdPipelineBarrier(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, after);
    result = generation.vk.vkEndCommandBuffer(slot.commands);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT,
                                                L"vkEndCommandBuffer", result);
    result = generation.vk.vkResetFences(generation.device, 1, &slot.fence);
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT,
                                                L"vkResetFences", result);

    // Finish every fallible recording operation before changing DXVK's image
    // layout. Flush synchronizes its CPU command stream, not GPU completion.
    generation.interop->TransitionSurfaceLayout(slot.surface, &range, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    generation.interop->FlushRenderingCommands();
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &slot.commands;
    generation.interop->LockSubmissionQueue();
    result = generation.vk.vkQueueSubmit(generation.queue, 1, &submit, slot.fence);
    generation.interop->ReleaseSubmissionQueue();
    if (result != VK_SUCCESS) {
        if (result != VK_ERROR_DEVICE_LOST) {
            generation.interop->TransitionSurfaceLayout(slot.surface, &range,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
            generation.interop->FlushRenderingCommands();
        }
        return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_SUBMIT, L"vkQueueSubmit", result);
    }
    slot.pending = true;
    return S_OK;
}

HRESULT PollVulkanCapture(UINT index, bool& completed, VulkanCaptureFailure& failure) {
    completed = false;
    failure = {};
    if (!g_current || index >= FCS_SLOT_COUNT)
        return Fail(failure, FCS_RESOURCE_STAGE_VULKAN_COMPLETION, L"Vulkan completion slot", E_INVALIDARG);
    auto& slot = g_current->slots[index];
    if (!slot.pending) return S_OK;
    const VkResult result = g_current->vk.vkGetFenceStatus(g_current->device, slot.fence);
    if (result == VK_NOT_READY) return S_OK;
    if (result != VK_SUCCESS) return VulkanError(failure, FCS_RESOURCE_STAGE_VULKAN_COMPLETION,
                                                L"vkGetFenceStatus", result);
    slot.pending = false;
    completed = true;
    return S_OK;
}

} // namespace fcs::hook
