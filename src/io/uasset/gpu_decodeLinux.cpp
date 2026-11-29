#include "gpu_decode.h"
#define BCDEC_IMPLEMENTATION
#define BCDEC_BC4BC5_PRECISE
#include <bcdec.h>
#include <algorithm>
#include <cstring>

uint32_t BlockBytes(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM:
        return 8;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
        return 16;
    default:
        return 0;
    }
}
bool GpuDecodeBlocks(DXGI_FORMAT f, uint32_t w, uint32_t h, const uint8_t *data, size_t size, bool floatOut, std::vector<uint8_t> &out,
                     std::wstring &error) {
    const auto bytes = BlockBytes(f);
    const uint64_t bw = (uint64_t(w) + 3) / 4, bh = (uint64_t(h) + 3) / 4;
    if (!bytes || !w || !h || uint64_t(w) * h > (1ull << 28) || bw * bh * bytes > size) {
        error = L"Invalid block-compressed texture";
        return false;
    }
    out.resize(size_t(w) * h * (floatOut ? 16 : 4));
    for (uint32_t y = 0; y < h; y += 4)
        for (uint32_t x = 0; x < w; x += 4) {
            const auto block = data + ((y / 4) * bw + x / 4) * bytes;
            float rgb[16 * 3]{};
            uint8_t rgba[16 * 4];
            std::fill(std::begin(rgba), std::end(rgba), 255);
            switch (f) {
            case DXGI_FORMAT_BC1_UNORM:
            case DXGI_FORMAT_BC1_UNORM_SRGB:
                bcdec_bc1(block, rgba, 16);
                break;
            case DXGI_FORMAT_BC2_UNORM:
            case DXGI_FORMAT_BC2_UNORM_SRGB:
                bcdec_bc2(block, rgba, 16);
                break;
            case DXGI_FORMAT_BC3_UNORM:
            case DXGI_FORMAT_BC3_UNORM_SRGB:
                bcdec_bc3(block, rgba, 16);
                break;
            case DXGI_FORMAT_BC4_UNORM:
            case DXGI_FORMAT_BC4_SNORM: {
                float r[16];
                bcdec_bc4_float(block, r, 4, f == DXGI_FORMAT_BC4_SNORM);
                for (int i = 0; i < 16; ++i) {
                    rgb[i * 3] = r[i];
                    rgba[i * 4] = uint8_t(std::clamp(r[i], 0.f, 1.f) * 255 + .5f);
                    rgba[i * 4 + 1] = rgba[i * 4 + 2] = 0;
                }
                break;
            }
            case DXGI_FORMAT_BC5_UNORM:
            case DXGI_FORMAT_BC5_SNORM: {
                float rg[32];
                bcdec_bc5_float(block, rg, 8, f == DXGI_FORMAT_BC5_SNORM);
                for (int i = 0; i < 16; ++i) {
                    rgb[i * 3] = rg[i * 2];
                    rgb[i * 3 + 1] = rg[i * 2 + 1];
                    rgba[i * 4] = uint8_t(std::clamp(rg[i * 2], 0.f, 1.f) * 255 + .5f);
                    rgba[i * 4 + 1] = uint8_t(std::clamp(rg[i * 2 + 1], 0.f, 1.f) * 255 + .5f);
                    rgba[i * 4 + 2] = 0;
                }
                break;
            }
            case DXGI_FORMAT_BC6H_UF16:
            case DXGI_FORMAT_BC6H_SF16:
                bcdec_bc6h_float(block, rgb, 12, f == DXGI_FORMAT_BC6H_SF16);
                break;
            default:
                bcdec_bc7(block, rgba, 16);
                break;
            }
            const bool hdr = f == DXGI_FORMAT_BC6H_UF16 || f == DXGI_FORMAT_BC6H_SF16 ||
                             f == DXGI_FORMAT_BC4_UNORM || f == DXGI_FORMAT_BC4_SNORM ||
                             f == DXGI_FORMAT_BC5_UNORM || f == DXGI_FORMAT_BC5_SNORM;
            for (uint32_t by = 0; by < 4 && y + by < h; ++by)
                for (uint32_t bx = 0; bx < 4 && x + bx < w; ++bx) {
                    auto i = by * 4 + bx;
                    size_t dest = (size_t(y + by) * w + x + bx) * 4;
                    for (int c = 0; c < 4; ++c) {
                        float v = hdr ? (c == 3 ? 1.f : rgb[i * 3 + c]) : rgba[i * 4 + c] / 255.f;
                        if (floatOut)
                            memcpy(out.data() + (dest + c) * 4, &v, 4);
                        else
                            out[dest + c] = uint8_t(std::clamp(v, 0.f, 1.f) * 255 + .5f);
                    }
                }
        }
    return true;
}
