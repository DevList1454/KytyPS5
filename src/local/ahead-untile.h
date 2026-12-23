#ifndef EMULATOR_SRC_LOCAL_AHEAD_UNTILE_H_
#define EMULATOR_SRC_LOCAL_AHEAD_UNTILE_H_
// The 64 KB standard tiling (texture tile mode 9) of block-compressed textures undone on the processor, for textures copied
// ahead over the card's copy engine, which has no shaders (KYTY_HIDDEN_AHEAD). The GPU's way: shaders/gpu_tiler_standard64.
//
// An element (4 x 4 texels, 8 or 16 bytes) lies in its 64 KB block at an offset whose bits are its x's and its y's, each moved
// to a place of its own: the two parts are looked up apart and put together.
#include <array>
#include <cstdint>
#include <cstring>

namespace Ahead {

struct Tiling64K {
	uint32_t                  width = 0, height = 0; // a block's elements
	std::array<uint16_t, 128> x {}, y {};
};

[[nodiscard]] constexpr Tiling64K MakeTiling64K(uint32_t element_bytes) {
	Tiling64K tiling {.width = element_bytes == 8 ? 128u : 64u, .height = 64u};
	for (uint32_t i = 0; i < 128; ++i) {
		uint32_t x = 0, y = 0;
		if (element_bytes == 8) {
			x = ((i << 3) & 0x008u) ^ ((i << 5) & 0x0c0u) ^ ((i << 6) & 0x200u) ^ ((i << 7) & 0x800u) ^ ((i << 8) & 0x2000u) ^
			    ((i << 9) & 0x8000u);
			y = ((i << 4) & 0x030u) ^ ((i << 6) & 0x100u) ^ ((i << 7) & 0x400u) ^ ((i << 8) & 0x1000u) ^ ((i << 9) & 0x4000u);
		} else {
			x = ((i << 6) & 0x0c0u) ^ ((i << 7) & 0x200u) ^ ((i << 8) & 0x800u) ^ ((i << 9) & 0x2000u) ^ ((i << 10) & 0x8000u);
			y = ((i << 4) & 0x030u) ^ ((i << 6) & 0x100u) ^ ((i << 7) & 0x400u) ^ ((i << 8) & 0x1000u) ^ ((i << 9) & 0x4000u);
		}
		tiling.x[i] = static_cast<uint16_t>(x);
		tiling.y[i] = static_cast<uint16_t>(y);
	}
	return tiling;
}
inline constexpr Tiling64K Tiling64K8 = MakeTiling64K(8), Tiling64K16 = MakeTiling64K(16);

// Rows [first, last) of a level, `width` elements each, into `linear` (`pitch` elements a row). `blocks` holds the row of blocks
// they all lie in. (`tail_x`, `tail_y`: where a level of the mip tail begins in its one block.)
template <uint32_t Bytes>
inline void Untile64K(const uint8_t* blocks, uint32_t first, uint32_t last, uint32_t width, uint32_t pitch, uint32_t tail_x,
                      uint32_t tail_y, uint8_t* linear) {
	constexpr const Tiling64K& tiling = Bytes == 8 ? Tiling64K8 : Tiling64K16;
	for (uint32_t row = first; row < last; ++row, linear += size_t {pitch} * Bytes) {
		const uint32_t y = tiling.y[(row + tail_y) % tiling.height];
		for (uint32_t x = 0; x < width; ++x) {
			const uint32_t at = x + tail_x;
			std::memcpy(linear + size_t {x} * Bytes,
			            blocks + (size_t {at / tiling.width} << 16u) + (tiling.x[at % tiling.width] ^ y), Bytes);
		}
	}
}

// A copy into a level of an image: `width` x `height` texels at (`x`, `y`), from `at` in the staging memory, `pitch` elements a row.
struct LevelCopy {
	uint32_t level = 0, x = 0, y = 0, width = 0, height = 0, pitch = 0;
	uint64_t at = 0;
};

// The 64 KB block at `offset` of a texture (`layout`: guest_gpu/tile.h's, its levels in elements; `width`, `height`: its first
// level's texels) undone into `linear` (64 KB), and the copies out of it: a rectangle of one level, or every level of the mip tail;
// none for a block of padding.
template <typename Layout, typename Copies>
inline void UntileBlock(const Layout& layout, uint32_t levels, uint32_t width, uint32_t height, uint32_t element_bytes, uint64_t offset,
                        const uint8_t* block, uint8_t* linear, Copies& copies) {
	const Tiling64K& tiling = element_bytes == 8 ? Tiling64K8 : Tiling64K16;
	const auto       undo   = [&](uint32_t rows, uint32_t columns, uint32_t pitch, uint32_t tail_x, uint32_t tail_y, uint8_t* to) {
        if (element_bytes == 8) Untile64K<8>(block, 0, rows, columns, pitch, tail_x, tail_y, to);
        else Untile64K<16>(block, 0, rows, columns, pitch, tail_x, tail_y, to);
	};
	uint64_t used = 0;
	for (uint32_t level = 0; level < levels; ++level) {
		const auto& mip = layout.mips[level];
		if (offset < mip.offset || offset >= mip.offset + mip.size) continue;
		const uint32_t texels_x = width >> level != 0 ? width >> level : 1, texels_y = height >> level != 0 ? height >> level : 1;
		if (level >= layout.first_tail_level) {
			undo(mip.height, mip.width, mip.width, mip.tail_x, mip.tail_y, linear + used);
			copies.push_back({level, 0, 0, texels_x, texels_y, mip.width, used});
			used += uint64_t {mip.width} * mip.height * element_bytes;
			continue;
		}
		const uint32_t index = static_cast<uint32_t>((offset - mip.offset) >> 16u), across = mip.padded_width / tiling.width;
		const uint32_t x = index % across * tiling.width, y = index / across * tiling.height;
		if (x >= mip.width || y >= mip.height) return;
		const uint32_t columns = mip.width - x < tiling.width ? mip.width - x : tiling.width;
		const uint32_t rows    = mip.height - y < tiling.height ? mip.height - y : tiling.height;
		undo(rows, columns, tiling.width, 0, 0, linear);
		copies.push_back({level, x * 4, y * 4, texels_x - x * 4 < columns * 4 ? texels_x - x * 4 : columns * 4,
		                  texels_y - y * 4 < rows * 4 ? texels_y - y * 4 : rows * 4, tiling.width, 0});
		return;
	}
}

} // namespace Ahead

#endif // EMULATOR_SRC_LOCAL_AHEAD_UNTILE_H_
