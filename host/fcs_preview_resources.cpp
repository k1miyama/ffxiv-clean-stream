#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dxgi1_5.h>
#include <stdint.h>
#include <wchar.h>

#include "../common/fcs_formats.hpp"
#include "fcs_com.hpp"
#include "fcs_preview.hpp"

namespace fcs::host {
namespace {

uint64_t PackLuid(const LUID& luid) {
    return static_cast<uint64_t>(static_cast<uint32_t>(luid.LowPart)) |
           (static_cast<uint64_t>(static_cast<uint32_t>(luid.HighPart)) <<
            32);
}

IDXGIAdapter1* FindAdapter(uint64_t packedLuid, PreviewFailure& failure) {
    failure = {L"Find matching GPU adapter", S_OK};
    IDXGIFactory1* factory = nullptr;
    const HRESULT factoryResult = CreateDXGIFactory1(
        __uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
    if (FAILED(factoryResult)) {
        failure = {L"CreateDXGIFactory1", factoryResult};
        return nullptr;
    }
    IDXGIAdapter1* result = nullptr;
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        const HRESULT enumResult = factory->EnumAdapters1(index, &adapter);
        if (enumResult == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (FAILED(enumResult) || !adapter) {
            failure = {L"IDXGIFactory1::EnumAdapters1", enumResult};
            ReleaseCom(adapter);
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        const HRESULT descriptionResult = adapter->GetDesc1(&desc);
        if (SUCCEEDED(descriptionResult) &&
            PackLuid(desc.AdapterLuid) == packedLuid) {
            result = adapter;
            break;
        }
        if (FAILED(descriptionResult)) {
            failure = {L"IDXGIAdapter1::GetDesc1", descriptionResult};
        }
        adapter->Release();
    }
    factory->Release();
    return result;
}

HRESULT CreatePreviewDevice(
    IDXGIAdapter1* adapter, HWND window, UINT width, UINT height,
    DXGI_FORMAT format, IDXGISwapChain** swap, ID3D11Device** device,
    ID3D11DeviceContext** context, UINT& presentFlags) {
    IDXGIFactory5* factory = nullptr;
    BOOL tearing = FALSE;
    if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory5),
            reinterpret_cast<void**>(&factory)))) {
        if (FAILED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                &tearing, sizeof(tearing)))) tearing = FALSE;
        ReleaseCom(factory);
    }
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = tearing ? DXGI_SWAP_EFFECT_FLIP_DISCARD
                              : DXGI_SWAP_EFFECT_DISCARD;
    desc.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        &desc, swap, device, &level, context);
    if (FAILED(hr) && tearing) {
        // Some source formats/drivers support sharing but not flip presentation.
        ReleaseCom(*context);
        ReleaseCom(*device);
        ReleaseCom(*swap);
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        desc.Flags = 0;
        hr = D3D11CreateDeviceAndSwapChain(
            adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &desc, swap, device, &level, context);
    }
    presentFlags = DXGI_PRESENT_DO_NOT_WAIT |
        ((desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)
            ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (SUCCEEDED(hr)) {
        IDXGIFactory* windowFactory = nullptr;
        if (SUCCEEDED((*swap)->GetParent(__uuidof(IDXGIFactory),
                reinterpret_cast<void**>(&windowFactory)))) {
            windowFactory->MakeWindowAssociation(GetAncestor(window, GA_ROOT),
                DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
            ReleaseCom(windowFactory);
        }
        IDXGIDevice1* dxgiDevice = nullptr;
        if (SUCCEEDED((*device)->QueryInterface(__uuidof(IDXGIDevice1),
                reinterpret_cast<void**>(&dxgiDevice)))) {
            dxgiDevice->SetMaximumFrameLatency(1);
            ReleaseCom(dxgiDevice);
        }
    }
    return hr;
}

} // namespace

PreviewRenderer::~PreviewRenderer() {
    Reset();
}

PreviewPresentStats PreviewRenderer::PresentStats() const {
    PreviewPresentStats stats = presentStats_;
    stats.presentFlags = presentFlags_;
    DXGI_SWAP_CHAIN_DESC description{};
    if (previewSwap_ && SUCCEEDED(previewSwap_->GetDesc(&description))) {
        stats.hasSwapDescription = true;
        stats.swapEffect = description.SwapEffect;
        stats.swapFlags = description.Flags;
    }
    return stats;
}

void PreviewRenderer::Reset() {
    ResetReadbackRing();
    for (UINT i = 0; i < FCS_SLOT_COUNT; ++i) {
        ReleaseCom(keyedMutexes_[i]);
        ReleaseCom(plainConsumerQueries_[i]);
        ReleaseCom(sharedTextures_[i]);
        if (sharedNtHandles_[i]) {
            CloseHandle(sharedNtHandles_[i]);
            sharedNtHandles_[i] = nullptr;
        }
        consumedSequence_[i] = 0;
        plainAckPending_[i] = false;
        plainPendingSequence_[i] = 0;
        plainPendingRingId_[i] = 0;
    }
    ReleaseCom(previewBuffer_);
    ReleaseCom(previewSwap_);
    ReleaseCom(context_);
    ReleaseCom(device1_);
    ReleaseCom(device_);
    openGeneration_ = -1;
    openResourceRequestId_ = 0;
    openSharingMode_ = FCS_SHARING_NONE;
    ownedHostRequestId_ = 0;
    ownedHostSharingMode_ = FCS_SHARING_NONE;
    lastPlainPreviewSequence_ = 0;
    presentPending_ = false;
    presentFlags_ = DXGI_PRESENT_DO_NOT_WAIT;
    openMetadata_ = {};
    presentStats_ = {};
    LARGE_INTEGER epoch{};
    if (QueryPerformanceCounter(&epoch)) presentStats_.epochQpc = epoch.QuadPart;
}

void PreviewRenderer::RecordFailure(const StableMetadata& metadata,
                                    const wchar_t* failedStep, HRESULT error) {
    lastFailure_ = {};
    lastFailure_.step = failedStep;
    lastFailure_.error = error;
    lastFailure_.metadata = metadata;
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    DXGI_ADAPTER_DESC description{};
    if (device_ && SUCCEEDED(device_->QueryInterface(
            __uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice))) &&
        SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) &&
        SUCCEEDED(adapter->GetDesc(&description))) {
        wcsncpy_s(lastFailure_.gpuDescription, description.Description, _TRUNCATE);
        lastFailure_.gpuVendorId = description.VendorId;
        lastFailure_.gpuDeviceId = description.DeviceId;
    }
    ReleaseCom(adapter);
    ReleaseCom(dxgiDevice);
}

bool PreviewRenderer::SetupFailed(CaptureSession& session,
                                  const StableMetadata& metadata,
                                  StatusSink status,
                                  const wchar_t* text,
                                  const wchar_t* failedStep, HRESULT error,
                                  bool rejectSharedResources) {
    RecordFailure(metadata, failedStep, error);
    // Resource setup is retried through the compatibility ladder. Keep this
    // as progress until the controller observes the terminal failure count.
    ReportStatus(status, text);
    ++viewerFailureCount_;
    // Rejecting a transport advances the compatibility ladder rather than
    // retrying the same operation. Even earlier setup failures must not stop
    // the final plain-sharing rejection from requesting readback.
    const bool advancesTransport = rejectSharedResources &&
        (metadata.sharingMode == FCS_SHARING_NT_NAME ||
         metadata.sharingMode == FCS_SHARING_LEGACY_HANDLE ||
         metadata.sharingMode == FCS_SHARING_LEGACY_PLAIN_HANDLE);
    if (session.Data() && (advancesTransport || viewerFailureCount_ <= 3)) {
        if (rejectSharedResources) {
            session.RejectSharedResources(metadata);
        } else {
            session.RequestResourceRecreate();
        }
    }
    Reset();
    openGeneration_ = metadata.generation;
    return false;
}

bool PreviewRenderer::CreateHostOwnedViewer(
    CaptureSession& session, const StableMetadata& metadata,
    StatusSink status) {
    Reset();
    HostResourceResponse response{};
    response.requestId = metadata.resourceRequestId;
    response.sharingMode = metadata.requestedHostMode;
    HRESULT hr = S_OK;
    FcsResourceStage failureStage = FCS_RESOURCE_STAGE_NONE;
    const FcsSharingMode requestedMode = metadata.requestedHostMode;
    const bool vulkan = requestedMode == FCS_SHARING_HOST_VULKAN_NT;
    const wchar_t* failedStep = L"Validate requested GPU sharing mode";
    if (requestedMode != FCS_SHARING_HOST_NT_NAME &&
        requestedMode != FCS_SHARING_HOST_LEGACY_HANDLE && !vulkan) {
        hr = E_INVALIDARG;
        failureStage = FCS_RESOURCE_STAGE_CREATE_TEXTURE;
    }

    const DXGI_FORMAT previewFormat = FcsPreviewFormat(metadata.format);
    PreviewFailure adapterFailure{};
    IDXGIAdapter1* adapter = FAILED(hr) || previewFormat == DXGI_FORMAT_UNKNOWN
        ? nullptr : FindAdapter(metadata.adapterLuid, adapterFailure);
    if (SUCCEEDED(hr) && !adapter) {
        hr = FAILED(adapterFailure.error) ? adapterFailure.error : DXGI_ERROR_NOT_FOUND;
        failedStep = previewFormat == DXGI_FORMAT_UNKNOWN
            ? L"Preview format selection" : adapterFailure.step;
        failureStage = FCS_RESOURCE_STAGE_FIND_ADAPTER;
    }

    if (SUCCEEDED(hr)) {
        failedStep = L"D3D11CreateDeviceAndSwapChain";
        hr = CreatePreviewDevice(adapter, outputWindow_, metadata.width,
            metadata.height, previewFormat, &previewSwap_, &device_, &context_,
            presentFlags_);
        if (FAILED(hr)) failureStage = FCS_RESOURCE_STAGE_CREATE_DEVICE;
    }
    ReleaseCom(adapter);
    if (SUCCEEDED(hr)) {
        failedStep = L"IDXGISwapChain::GetBuffer";
        hr = previewSwap_->GetBuffer(
            0, __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(&previewBuffer_));
        if (FAILED(hr)) {
            failureStage = FCS_RESOURCE_STAGE_GET_PREVIEW_BUFFER;
        }
    }

    D3D11_TEXTURE2D_DESC textureDesc{};
    textureDesc.Width = metadata.width;
    textureDesc.Height = metadata.height;
    textureDesc.MipLevels = 1;
    textureDesc.ArraySize = 1;
    textureDesc.Format = metadata.format;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Usage = D3D11_USAGE_DEFAULT;
    textureDesc.BindFlags =
        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    textureDesc.MiscFlags = vulkan
        ? D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE
        : requestedMode == FCS_SHARING_HOST_NT_NAME
        ? D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
              D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX
        : D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    for (UINT slot = 0; SUCCEEDED(hr) && slot < FCS_SLOT_COUNT; ++slot) {
        failedStep = L"ID3D11Device::CreateTexture2D";
        hr = device_->CreateTexture2D(
            &textureDesc, nullptr, &sharedTextures_[slot]);
        if (FAILED(hr)) {
            failureStage = FCS_RESOURCE_STAGE_CREATE_TEXTURE;
            break;
        }
        if (vulkan) {
            failedStep = L"ID3D11Device::CreateQuery";
            const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
            hr = device_->CreateQuery(&query, &plainConsumerQueries_[slot]);
            if (FAILED(hr)) {
                failureStage = FCS_RESOURCE_STAGE_CREATE_QUERY;
                break;
            }
        } else {
            failedStep = L"ID3D11Texture2D::QueryInterface(IDXGIKeyedMutex)";
            hr = sharedTextures_[slot]->QueryInterface(
                __uuidof(IDXGIKeyedMutex),
                reinterpret_cast<void**>(&keyedMutexes_[slot]));
            if (FAILED(hr)) {
                failureStage = FCS_RESOURCE_STAGE_KEYED_MUTEX;
                break;
            }
        }
        if (requestedMode == FCS_SHARING_HOST_NT_NAME || vulkan) {
            IDXGIResource1* resource = nullptr;
            failedStep = L"ID3D11Texture2D::QueryInterface(IDXGIResource1)";
            hr = sharedTextures_[slot]->QueryInterface(
                __uuidof(IDXGIResource1),
                reinterpret_cast<void**>(&resource));
            if (FAILED(hr)) {
                failureStage = FCS_RESOURCE_STAGE_DXGI_RESOURCE;
                ReleaseCom(resource);
                break;
            }
            swprintf_s(response.names[slot], 96,
                       L"Local\\FCS7.HostTexture.%lu.%I64x.%u",
                       static_cast<unsigned long>(GetCurrentProcessId()),
                       static_cast<unsigned long long>(
                           metadata.resourceRequestId),
                       slot);
            failedStep = L"IDXGIResource1::CreateSharedHandle";
            hr = resource->CreateSharedHandle(
                nullptr,
                DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                response.names[slot], &sharedNtHandles_[slot]);
            ReleaseCom(resource);
            if (SUCCEEDED(hr) && !sharedNtHandles_[slot]) hr = E_FAIL;
            if (SUCCEEDED(hr)) {
                response.handles[slot] = static_cast<uint64_t>(
                    reinterpret_cast<uintptr_t>(sharedNtHandles_[slot]));
            }
        } else {
            IDXGIResource* resource = nullptr;
            failedStep = L"ID3D11Texture2D::QueryInterface(IDXGIResource)";
            hr = sharedTextures_[slot]->QueryInterface(
                __uuidof(IDXGIResource),
                reinterpret_cast<void**>(&resource));
            if (FAILED(hr)) {
                failureStage = FCS_RESOURCE_STAGE_DXGI_RESOURCE;
                ReleaseCom(resource);
                break;
            }
            HANDLE sharedHandle = nullptr;
            failedStep = L"IDXGIResource::GetSharedHandle";
            hr = resource->GetSharedHandle(&sharedHandle);
            ReleaseCom(resource);
            if (SUCCEEDED(hr) && !sharedHandle) hr = E_FAIL;
            if (SUCCEEDED(hr)) {
                // Legacy DXGI handles are opaque cross-process values. Keep
                // the creator texture alive and never CloseHandle the value.
                response.handles[slot] = static_cast<uint64_t>(
                    reinterpret_cast<uintptr_t>(sharedHandle));
            }
        }
        if (FAILED(hr)) failureStage = FCS_RESOURCE_STAGE_CREATE_HANDLE;
    }

    response.error = hr;
    response.failureStage = failureStage;
    if (FAILED(hr)) {
        RecordFailure(metadata, failedStep, hr);
        if (failureStage == FCS_RESOURCE_STAGE_FIND_ADAPTER) {
            lastFailure_.error = adapterFailure.error;
        } else if (requestedMode != FCS_SHARING_HOST_NT_NAME &&
                   requestedMode != FCS_SHARING_HOST_LEGACY_HANDLE && !vulkan) {
            lastFailure_.error = S_OK;
        }
        const LONG64 failedRequest = metadata.resourceRequestId;
        Reset();
        failedHostRequestId_ = failedRequest;
        session.PublishHostResponse(response);
        ReportStatus(
            status,
            L"The preview GPU could not create the compatibility frame ring.");
        return false;
    }

    ownedHostRequestId_ = metadata.resourceRequestId;
    ownedHostSharingMode_ = requestedMode;
    failedHostRequestId_ = 0;
    if (!session.PublishHostResponse(response)) {
        Reset();
        return false;
    }
    ReportStatus(
        status, requestedMode == FCS_SHARING_HOST_NT_NAME
            ? L"GPU sharing is ready; waiting for FFXIV to open it..."
            : L"Compatibility GPU sharing is ready; waiting for FFXIV to open it...");
    return true;
}

void PreviewRenderer::ServiceHostResourceRequest(CaptureSession& session,
                                                 StatusSink status) {
    FcsIpcV1* ipc = session.Data();
    if (!ipc || ipc->controllerPid != GetCurrentProcessId()) return;
    StableMetadata metadata{};
    if (!session.ReadStableMetadata(metadata) ||
        metadata.sharingMode != FCS_SHARING_HOST_REQUEST) {
        return;
    }
    if (metadata.resourceRequestId == ownedHostRequestId_ &&
        metadata.requestedHostMode == ownedHostSharingMode_ && device_ &&
        previewSwap_ && previewBuffer_) {
        return;
    }
    if (metadata.resourceRequestId == failedHostRequestId_) return;
    CreateHostOwnedViewer(session, metadata, status);
}

bool PreviewRenderer::CreateViewerForMetadata(
    CaptureSession& session, const StableMetadata& metadata,
    StatusSink status) {
    Reset();
    const DXGI_FORMAT previewFormat = FcsPreviewFormat(metadata.format);
    if (previewFormat == DXGI_FORMAT_UNKNOWN) {
        return SetupFailed(
            session, metadata, status,
            L"The preview does not support this game format.",
            L"Preview format selection");
    }
    PreviewFailure adapterFailure{};
    IDXGIAdapter1* adapter = FindAdapter(metadata.adapterLuid, adapterFailure);
    if (!adapter) {
        return SetupFailed(
            session, metadata, status,
            L"The preview could not find the same GPU used by FFXIV.",
            adapterFailure.step, adapterFailure.error);
    }

    HRESULT hr = CreatePreviewDevice(adapter, outputWindow_, metadata.width,
        metadata.height, previewFormat, &previewSwap_, &device_, &context_,
        presentFlags_);
    adapter->Release();
    if (FAILED(hr)) {
        return SetupFailed(
            session, metadata, status,
            L"The clean preview swap chain could not be created for this game format.",
            L"D3D11CreateDeviceAndSwapChain", hr);
    }
    hr = device_->QueryInterface(
        __uuidof(ID3D11Device1), reinterpret_cast<void**>(&device1_));
    if (FAILED(hr) &&
        (metadata.sharingMode == FCS_SHARING_NT_NAME ||
         metadata.sharingMode == FCS_SHARING_HOST_NT_NAME)) {
        return SetupFailed(
            session, metadata, status,
            L"Direct3D 11.1 GPU sharing is unavailable on this system.",
            L"ID3D11Device::QueryInterface(ID3D11Device1)", hr, true);
    }
    hr = previewSwap_->GetBuffer(
        0, __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(&previewBuffer_));
    if (FAILED(hr)) {
        return SetupFailed(
            session, metadata, status,
            L"The clean preview backbuffer could not be opened.",
            L"IDXGISwapChain::GetBuffer", hr);
    }

    HRESULT openResult = S_OK;
    const wchar_t* openStep = nullptr;
    if (metadata.sharingMode == FCS_SHARING_READBACK_MEMORY) {
        openResult = OpenReadbackRing(metadata, session.TargetPid(), openStep);
    }
    for (UINT i = 0; metadata.sharingMode != FCS_SHARING_READBACK_MEMORY &&
         i < FCS_SLOT_COUNT; ++i) {
        if (SUCCEEDED(openResult)) {
            if (metadata.sharingMode == FCS_SHARING_NT_NAME ||
                metadata.sharingMode == FCS_SHARING_HOST_NT_NAME) {
                openStep = L"ID3D11Device1::OpenSharedResourceByName";
                if (metadata.sharingMode == FCS_SHARING_NT_NAME &&
                    (session.Data()->command & FCS_COMMAND_TEST_REJECT_VIEWER_NT_NAME)) {
                    openResult = E_INVALIDARG;
                } else {
                    openResult = device1_->OpenSharedResourceByName(
                        metadata.names[i],
                        DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                        __uuidof(ID3D11Texture2D),
                        reinterpret_cast<void**>(&sharedTextures_[i]));
                }
            } else {
                openStep = L"ID3D11Device::OpenSharedResource";
                const HANDLE sharedHandle = reinterpret_cast<HANDLE>(
                    static_cast<uintptr_t>(metadata.handles[i]));
                if ((metadata.sharingMode == FCS_SHARING_LEGACY_HANDLE &&
                     (session.Data()->command & FCS_COMMAND_TEST_REJECT_VIEWER_LEGACY)) ||
                    (metadata.sharingMode == FCS_SHARING_LEGACY_PLAIN_HANDLE &&
                     (session.Data()->command & FCS_COMMAND_TEST_REJECT_VIEWER_PLAIN))) {
                    openResult = E_INVALIDARG;
                } else {
                    openResult = device_->OpenSharedResource(
                        sharedHandle, __uuidof(ID3D11Texture2D),
                        reinterpret_cast<void**>(&sharedTextures_[i]));
                }
            }
        }
        if (SUCCEEDED(openResult) &&
            metadata.sharingMode != FCS_SHARING_LEGACY_PLAIN_HANDLE) {
            openStep = L"ID3D11Texture2D::QueryInterface(IDXGIKeyedMutex)";
            openResult = sharedTextures_[i]->QueryInterface(
                __uuidof(IDXGIKeyedMutex),
                reinterpret_cast<void**>(&keyedMutexes_[i]));
        }
        if (SUCCEEDED(openResult) &&
            metadata.sharingMode == FCS_SHARING_LEGACY_PLAIN_HANDLE) {
            D3D11_TEXTURE2D_DESC openedDesc{};
            sharedTextures_[i]->GetDesc(&openedDesc);
            if (openedDesc.Width != metadata.width ||
                openedDesc.Height != metadata.height ||
                openedDesc.MipLevels != 1 || openedDesc.ArraySize != 1 ||
                openedDesc.Format != metadata.format ||
                openedDesc.SampleDesc.Count != 1 ||
                openedDesc.Usage != D3D11_USAGE_DEFAULT ||
                openedDesc.CPUAccessFlags != 0 ||
                (openedDesc.MiscFlags & D3D11_RESOURCE_MISC_SHARED) == 0 ||
                (openedDesc.MiscFlags &
                 D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) != 0) {
                return SetupFailed(
                    session, metadata, status,
                    L"A shared clean-frame surface could not be opened. Click Start / Resume.",
                    L"Validate shared texture description");
            } else {
                openStep = L"ID3D11Device::CreateQuery";
                D3D11_QUERY_DESC queryDesc{};
                queryDesc.Query = D3D11_QUERY_EVENT;
                openResult = device_->CreateQuery(
                    &queryDesc, &plainConsumerQueries_[i]);
            }
        }
    }
    if (FAILED(openResult)) {
        return SetupFailed(
            session, metadata, status,
            L"A shared clean-frame surface could not be opened. Click Start / Resume.",
            openStep, openResult, true);
    }
    ResetFailureCount();
    openGeneration_ = metadata.generation;
    openResourceRequestId_ = metadata.resourceRequestId;
    openSharingMode_ = metadata.sharingMode;
    openMetadata_ = metadata;
    ShowWindow(GetAncestor(outputWindow_, GA_ROOT), SW_SHOWNA);
    return true;
}

bool PreviewRenderer::EnsureViewer(CaptureSession& session,
                                   StatusSink status) {
    StableMetadata metadata{};
    if (!session.ReadStableMetadata(metadata)) return false;
    // HOST_REQUEST is a producer-to-controller handshake, not a consumable
    // resource set. ServiceHostResourceRequest owns this transition. In
    // particular, do not send its intentionally empty handles through the
    // normal viewer-opening path during the brief STREAMING -> WAITING state
    // transition on resize/reconnect.
    if (metadata.sharingMode == FCS_SHARING_HOST_REQUEST) return false;
    if (metadata.generation == openGeneration_) return device_ != nullptr;
    const bool hostOwnedMode =
        metadata.sharingMode == FCS_SHARING_HOST_NT_NAME ||
        metadata.sharingMode == FCS_SHARING_HOST_VULKAN_NT ||
        metadata.sharingMode == FCS_SHARING_HOST_LEGACY_HANDLE;
    if (hostOwnedMode &&
        metadata.resourceRequestId == ownedHostRequestId_ &&
        metadata.sharingMode == ownedHostSharingMode_ && device_ &&
        previewSwap_ && previewBuffer_) {
        openGeneration_ = metadata.generation;
        openResourceRequestId_ = metadata.resourceRequestId;
        openSharingMode_ = metadata.sharingMode;
        openMetadata_ = metadata;
        ResetFailureCount();
        ShowWindow(GetAncestor(outputWindow_, GA_ROOT), SW_SHOWNA);
        return true;
    }
    if (hostOwnedMode) {
        ReportStatus(
            status,
            L"Waiting for FFXIV to request a new controller-owned frame ring...");
        session.RequestResourceRecreate();
        return false;
    }
    return CreateViewerForMetadata(session, metadata, status);
}

} // namespace fcs::host
