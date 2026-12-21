// etcpak's ETC2 RGBA encoder for the DXVK bridge (dxvk_bcemu.c): the game's DXT textures, decoded, encoded as ETC2 +
// EAC alpha on GPUs without BC formats. etcpak (BSD-3-Clause, Bartosz Taudul; private/deps/etcpak, from
// github.com/wolfpld/etcpak 2.0) is built with it by tools/android/build_native.sh; the PC build leaves it out (its
// GPUs have BC; dxvk_bcemu.c then uses RGBA8).
#include <cstddef>
#include <cstdint>

#include "ProcessRGB.hpp"

extern "C" void etc2_encode_rgba(const uint32_t *bgra, void *dst, uint32_t blocks, size_t width) {
    CompressEtc2Rgba(bgra, static_cast<uint64_t *>(dst), blocks, width, true);
}
