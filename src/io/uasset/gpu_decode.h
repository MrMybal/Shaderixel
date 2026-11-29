#pragma once

#ifdef _WIN32
#include <dxgiformat.h>
#else
// File format identifiers from Unreal's Windows-origin texture metadata.
enum DXGI_FORMAT {
    DXGI_FORMAT_UNKNOWN=0,
    DXGI_FORMAT_BC1_UNORM=71,DXGI_FORMAT_BC1_UNORM_SRGB=72,
    DXGI_FORMAT_BC2_UNORM=74,DXGI_FORMAT_BC2_UNORM_SRGB=75,
    DXGI_FORMAT_BC3_UNORM=77,DXGI_FORMAT_BC3_UNORM_SRGB=78,
    DXGI_FORMAT_BC4_UNORM=80,DXGI_FORMAT_BC4_SNORM=81,
    DXGI_FORMAT_BC5_UNORM=83,DXGI_FORMAT_BC5_SNORM=84,
    DXGI_FORMAT_BC6H_UF16=95,DXGI_FORMAT_BC6H_SF16=96,
    DXGI_FORMAT_BC7_UNORM=98,DXGI_FORMAT_BC7_UNORM_SRGB=99
};
#endif

#include <cstdint>
#include <string>
#include <vector>

// Décompression des formats GPU par blocs (BC1 à BC7) par Direct3D 11 (WARP, rendu logiciel de
// Windows) : un shader lit chaque texel de la texture compressée et l'écrit dans une cible non
// compressée. Résultat identique à celui d'un GPU, sans tables de décodage recopiées à la main.
//
// out : RGBA8 (4 octets/pixel) ou RGBA32F (16 octets/pixel) si floatOut, dense (w * taille pixel).
// data : blocs de la mip, lignes de blocs consécutives (largeur et hauteur arrondies à 4).
bool GpuDecodeBlocks(DXGI_FORMAT format, uint32_t width, uint32_t height, const uint8_t* data, size_t size,
                     bool floatOut, std::vector<uint8_t>& out, std::wstring& error);

// Octets par bloc 4x4 (0 si le format n'est pas compressé par blocs)
uint32_t BlockBytes(DXGI_FORMAT format);
