#pragma once

#include "fcs_formats.hpp"
#include "fcs_ipc.hpp"

// Each named mapping holds this immutable header followed by tightly packed
// rows for one slot. Frame publication and acknowledgement stay in control IPC.
struct alignas(64) FcsReadbackHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t headerBytes;
    uint32_t producerPid;
    uint64_t ringId;
    uint64_t payloadBytes;
    uint32_t slot;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t rowBytes;
};

inline constexpr uint32_t FCS_READBACK_MAGIC = 0x36524246u;

constexpr uint32_t FcsReadbackPixelBytes(DXGI_FORMAT format) {
    switch (FcsTransportFormat(format)) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM: return 4;
    default: return 0;
    }
}

// D3D11 limits Texture2D dimensions to 16384; check before multiplying values
// read from the other process. Use 64-bit sizes for the page-file section.
constexpr uint64_t FcsReadbackPayloadBytes(uint32_t width, uint32_t height,
                                          DXGI_FORMAT format) {
    return width && height && width <= 16384 && height <= 16384
        ? static_cast<uint64_t>(width) * height * FcsReadbackPixelBytes(format) : 0;
}

static_assert(sizeof(FcsReadbackHeader) == 64, "Readback header layout is shared");
