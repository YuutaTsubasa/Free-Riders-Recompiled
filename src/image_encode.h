#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sfr {

// PNG and baseline JPEG writers for screenshots (screenshot.h), the other way
// from image_decode.h and written here for the same reason: the build has no
// zlib or JPEG library. Both take BGRA rows from the top (the framebuffer's
// own layout) and drop alpha.
//
// The PNG is DEFLATE with the fixed Huffman codes and a hash-chain LZ77
// search, rows filtered by the usual smallest-sum guess: a little larger
// than zlib's best, made in a fraction of a second for 1080p.
std::vector<uint8_t> encode_png(const uint8_t* bgra, uint32_t width, uint32_t height);
// Baseline JPEG, no chroma subsampling (the game's thin coloured lines stay
// sharp), quality 1..100 as libjpeg scales its tables.
std::vector<uint8_t> encode_jpeg(const uint8_t* bgra, uint32_t width, uint32_t height, int quality = 92);

// DEFLATE with the zlib header and Adler-32 (RFC 1950/1951). Exposed for its
// own test against inflate().
std::vector<uint8_t> deflate(const uint8_t* bytes, size_t length);

}
