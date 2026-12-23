#include "image_encode.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdint>

namespace sfr {
namespace {

// Bits out, least significant first (DEFLATE's order).
struct LsbWriter {
    std::vector<uint8_t>& out;
    uint32_t buffer = 0;
    int count = 0;
    void put(uint32_t bits, int n) {
        buffer |= bits << count;
        count += n;
        while (count >= 8) {
            out.push_back(uint8_t(buffer));
            buffer >>= 8;
            count -= 8;
        }
    }
    // A Huffman code goes most significant bit first.
    void code(uint32_t code, int n) {
        uint32_t reversed = 0;
        for (int i = 0; i < n; ++i) reversed |= ((code >> i) & 1u) << (n - 1 - i);
        put(reversed, n);
    }
    void flush() {
        if (count) out.push_back(uint8_t(buffer));
        buffer = 0;
        count = 0;
    }
};

// The fixed literal/length code (RFC 1951 3.2.6).
void fixed_literal(LsbWriter& bits, uint32_t symbol) {
    if (symbol < 144) bits.code(0x30 + symbol, 8);
    else if (symbol < 256) bits.code(0x190 + symbol - 144, 9);
    else if (symbol < 280) bits.code(symbol - 256, 7);
    else bits.code(0xC0 + symbol - 280, 8);
}

constexpr std::array<uint16_t, 29> length_base{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                               35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<uint8_t, 29> length_extra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                               3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<uint16_t, 30> distance_base{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                                 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                                 6145, 8193, 12289, 16385, 24577};
constexpr std::array<uint8_t, 30> distance_extra{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void put_match(LsbWriter& bits, uint32_t length, uint32_t distance) {
    size_t l = length_base.size() - 1;
    while (length_base[l] > length) --l;
    fixed_literal(bits, uint32_t(257 + l));
    bits.put(length - length_base[l], length_extra[l]);
    size_t d = distance_base.size() - 1;
    while (distance_base[d] > distance) --d;
    bits.code(uint32_t(d), 5);
    bits.put(distance - distance_base[d], distance_extra[d]);
}

uint32_t adler32(const uint8_t* bytes, size_t length) {
    uint32_t a = 1, b = 0;
    while (length) {
        const size_t run = (std::min)(length, size_t(5552));
        for (size_t i = 0; i < run; ++i) {
            a += bytes[i];
            b += a;
        }
        a %= 65521;
        b %= 65521;
        bytes += run;
        length -= run;
    }
    return (b << 16) | a;
}

uint32_t crc32(const uint8_t* bytes, size_t length, uint32_t crc = 0) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < length; ++i) crc = table[(crc ^ bytes[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put_be32(std::vector<uint8_t>& out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
}

void png_chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put_be32(out, crc32(out.data() + start, out.size() - start));
}

}  // namespace

std::vector<uint8_t> deflate(const uint8_t* bytes, size_t length) {
    std::vector<uint8_t> out;
    out.reserve(length / 3 + 64);
    out.push_back(0x78);
    out.push_back(0x01);  // the fastest level, as said: a hint only
    LsbWriter bits{out};
    // One block, fixed codes, to the end (a block may be any length).
    bits.put(1, 1);  // final
    bits.put(1, 2);  // fixed Huffman
    constexpr uint32_t window = 32768, hash_bits = 15, chain_limit = 16, max_match = 258;
    std::vector<int32_t> head(size_t(1) << hash_bits, -1);
    std::vector<int32_t> previous(window, -1);
    const auto hash = [&](size_t at) {
        const uint32_t v = uint32_t(bytes[at]) | uint32_t(bytes[at + 1]) << 8 | uint32_t(bytes[at + 2]) << 16;
        return (v * 2654435761u) >> (32 - hash_bits);
    };
    const auto insert = [&](size_t at) {
        if (at + 3 > length) return;
        const uint32_t h = hash(at);
        previous[at % window] = head[h];
        head[h] = int32_t(at);
    };
    size_t at = 0;
    while (at < length) {
        uint32_t best_length = 0, best_distance = 0;
        if (at + 3 <= length) {
            const uint32_t limit = uint32_t((std::min)(size_t(max_match), length - at));
            int32_t candidate = head[hash(at)];
            for (uint32_t tries = 0; candidate >= 0 && tries < chain_limit; ++tries) {
                const size_t distance = at - size_t(candidate);
                if (distance > window - 1 || distance == 0) break;
                const uint8_t* a = bytes + at;
                const uint8_t* b = bytes + candidate;
                if (a[best_length] == b[best_length]) {
                    uint32_t n = 0;
                    while (n < limit && a[n] == b[n]) ++n;
                    if (n > best_length) {
                        best_length = n;
                        best_distance = uint32_t(distance);
                        if (n == limit) break;
                    }
                }
                const int32_t next = previous[size_t(candidate) % window];
                if (next >= candidate) break;  // overwritten by a later position
                candidate = next;
            }
        }
        if (best_length >= 3) {
            put_match(bits, best_length, best_distance);
            for (uint32_t i = 0; i < best_length; ++i) insert(at + i);
            at += best_length;
        } else {
            fixed_literal(bits, bytes[at]);
            insert(at);
            ++at;
        }
    }
    fixed_literal(bits, 256);
    bits.flush();
    put_be32(out, adler32(bytes, length));
    return out;
}

std::vector<uint8_t> encode_png(const uint8_t* bgra, uint32_t width, uint32_t height) {
    // Each row: a filter byte, then RGB. The filter (none, sub, up, average,
    // Paeth) with the smallest sum of absolute values, as libpng guesses.
    const size_t stride = size_t(width) * 3;
    std::vector<uint8_t> raw(size_t(height) * (stride + 1));
    std::vector<uint8_t> row(stride), above(stride, 0);
    std::array<std::vector<uint8_t>, 5> tried;
    for (auto& t : tried) t.resize(stride);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* source = bgra + size_t(y) * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 3] = source[x * 4 + 2];
            row[x * 3 + 1] = source[x * 4 + 1];
            row[x * 3 + 2] = source[x * 4];
        }
        uint64_t best_sum = UINT64_MAX;
        int best = 0;
        for (int filter = 0; filter < 5; ++filter) {
            uint64_t sum = 0;
            auto& t = tried[filter];
            for (size_t i = 0; i < stride; ++i) {
                const int a = i >= 3 ? row[i - 3] : 0, b = above[i], c = i >= 3 ? above[i - 3] : 0;
                int predicted = 0;
                switch (filter) {
                case 1: predicted = a; break;
                case 2: predicted = b; break;
                case 3: predicted = (a + b) / 2; break;
                case 4: {
                    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    predicted = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                    break;
                }
                default: break;
                }
                t[i] = uint8_t(row[i] - predicted);
                sum += uint64_t(std::abs(int(int8_t(t[i]))));
            }
            if (sum < best_sum) {
                best_sum = sum;
                best = filter;
            }
        }
        uint8_t* line = raw.data() + size_t(y) * (stride + 1);
        line[0] = uint8_t(best);
        std::memcpy(line + 1, tried[best].data(), stride);
        above.swap(row);
    }
    std::vector<uint8_t> out{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> header;
    put_be32(header, width);
    put_be32(header, height);
    header.insert(header.end(), {8, 2, 0, 0, 0});  // 8-bit RGB, deflate, no interlace
    png_chunk(out, "IHDR", header);
    png_chunk(out, "IDAT", deflate(raw.data(), raw.size()));
    png_chunk(out, "IEND", {});
    return out;
}

namespace {

// The JPEG standard's example tables (ITU T.81 Annex K).
constexpr uint8_t luma_quant[64] = {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
                                    14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
                                    18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
                                    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
constexpr uint8_t chroma_quant[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
                                      24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
                                      99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                      99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
constexpr uint8_t zigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr uint8_t dc_luma_counts[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
constexpr uint8_t dc_luma_values[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t dc_chroma_counts[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
constexpr uint8_t dc_chroma_values[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t ac_luma_counts[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
constexpr uint8_t ac_luma_values[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
    0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
constexpr uint8_t ac_chroma_counts[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
constexpr uint8_t ac_chroma_values[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
    0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
    0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
    0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

struct HuffmanCode {
    std::array<uint16_t, 256> code{};
    std::array<uint8_t, 256> size{};
};
HuffmanCode build_code(const uint8_t* counts, const uint8_t* values) {
    HuffmanCode table;
    uint16_t code = 0;
    size_t k = 0;
    for (int length = 1; length <= 16; ++length) {
        for (int i = 0; i < counts[length - 1]; ++i, ++k) {
            table.code[values[k]] = code++;
            table.size[values[k]] = uint8_t(length);
        }
        code <<= 1;
    }
    return table;
}

// Bits out, most significant first, with a 0 after every 0xFF.
struct MsbWriter {
    std::vector<uint8_t>& out;
    uint32_t buffer = 0;
    int count = 0;
    void put(uint32_t bits, int n) {
        if (!n) return;
        buffer = (buffer << n) | (bits & ((1u << n) - 1));
        count += n;
        while (count >= 8) {
            const uint8_t byte = uint8_t(buffer >> (count - 8));
            out.push_back(byte);
            if (byte == 0xFF) out.push_back(0);
            count -= 8;
        }
    }
    void flush() {
        if (count) put(0x7F, 8 - count);  // pad with ones
    }
};

void put_be16(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

}  // namespace

std::vector<uint8_t> encode_jpeg(const uint8_t* bgra, uint32_t width, uint32_t height, int quality) {
    quality = std::clamp(quality, 1, 100);
    const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    std::array<uint8_t, 64> quant[2];
    for (int i = 0; i < 64; ++i) {
        quant[0][i] = uint8_t(std::clamp((luma_quant[i] * scale + 50) / 100, 1, 255));
        quant[1][i] = uint8_t(std::clamp((chroma_quant[i] * scale + 50) / 100, 1, 255));
    }
    std::vector<uint8_t> out{0xFF, 0xD8};
    // JFIF APP0.
    out.insert(out.end(), {0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0});
    for (int t = 0; t < 2; ++t) {
        out.insert(out.end(), {0xFF, 0xDB});
        put_be16(out, 67);
        out.push_back(uint8_t(t));
        for (int i = 0; i < 64; ++i) out.push_back(quant[t][zigzag[i]]);
    }
    // Baseline, three components, no subsampling.
    out.insert(out.end(), {0xFF, 0xC0});
    put_be16(out, 17);
    out.push_back(8);
    put_be16(out, height);
    put_be16(out, width);
    out.insert(out.end(), {3, 1, 0x11, 0, 2, 0x11, 1, 3, 0x11, 1});
    const auto table = [&](int kind, const uint8_t* counts, const uint8_t* values) {
        size_t n = 0;
        for (int i = 0; i < 16; ++i) n += counts[i];
        out.insert(out.end(), {0xFF, 0xC4});
        put_be16(out, uint32_t(3 + 16 + n));
        out.push_back(uint8_t(kind));
        out.insert(out.end(), counts, counts + 16);
        out.insert(out.end(), values, values + n);
    };
    table(0x00, dc_luma_counts, dc_luma_values);
    table(0x10, ac_luma_counts, ac_luma_values);
    table(0x01, dc_chroma_counts, dc_chroma_values);
    table(0x11, ac_chroma_counts, ac_chroma_values);
    out.insert(out.end(), {0xFF, 0xDA, 0x00, 0x0C, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0});
    static const HuffmanCode dc[2] = {build_code(dc_luma_counts, dc_luma_values), build_code(dc_chroma_counts, dc_chroma_values)};
    static const HuffmanCode ac[2] = {build_code(ac_luma_counts, ac_luma_values), build_code(ac_chroma_counts, ac_chroma_values)};
    // cos((2x+1)uπ/16) with the DCT's scale for u = 0.
    static const auto basis = [] {
        std::array<float, 64> b{};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                b[u * 8 + x] = float((u ? 0.5 : 0.5 / std::sqrt(2.0)) * std::cos((2 * x + 1) * u * 3.14159265358979 / 16));
        return b;
    }();
    MsbWriter bits{out};
    int previous_dc[3] = {0, 0, 0};
    const auto magnitude = [](int v, int& size) {
        int a = std::abs(v);
        size = 0;
        while (a) {
            ++size;
            a >>= 1;
        }
        return v < 0 ? uint32_t(v + (1 << size) - 1) : uint32_t(v);
    };
    float block[3][64];
    for (uint32_t by = 0; by < height; by += 8)
        for (uint32_t bx = 0; bx < width; bx += 8) {
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const uint32_t sx = (std::min)(bx + x, width - 1), sy = (std::min)(by + y, height - 1);
                    const uint8_t* p = bgra + (size_t(sy) * width + sx) * 4;
                    const float r = p[2], g = p[1], b = p[0];
                    block[0][y * 8 + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
                    block[1][y * 8 + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
                    block[2][y * 8 + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
                }
            for (int c = 0; c < 3; ++c) {
                const int t = c ? 1 : 0;
                float rows[64];
                for (int y = 0; y < 8; ++y)
                    for (int u = 0; u < 8; ++u) {
                        float s = 0;
                        for (int x = 0; x < 8; ++x) s += basis[u * 8 + x] * block[c][y * 8 + x];
                        rows[y * 8 + u] = s;
                    }
                int coefficient[64];
                for (int v = 0; v < 8; ++v)
                    for (int u = 0; u < 8; ++u) {
                        float s = 0;
                        for (int y = 0; y < 8; ++y) s += basis[v * 8 + y] * rows[y * 8 + u];
                        coefficient[v * 8 + u] = int(std::lround(s / quant[t][v * 8 + u]));
                    }
                int size = 0;
                const int difference = coefficient[0] - previous_dc[c];
                previous_dc[c] = coefficient[0];
                const uint32_t dc_bits = magnitude(difference, size);
                bits.put(dc[t].code[size], dc[t].size[size]);
                bits.put(dc_bits, size);
                int zeros = 0;
                for (int i = 1; i < 64; ++i) {
                    const int v = coefficient[zigzag[i]];
                    if (!v) {
                        ++zeros;
                        continue;
                    }
                    while (zeros >= 16) {
                        bits.put(ac[t].code[0xF0], ac[t].size[0xF0]);
                        zeros -= 16;
                    }
                    const uint32_t ac_bits = magnitude(v, size);
                    const int symbol = (zeros << 4) | size;
                    bits.put(ac[t].code[symbol], ac[t].size[symbol]);
                    bits.put(ac_bits, size);
                    zeros = 0;
                }
                if (zeros) bits.put(ac[t].code[0x00], ac[t].size[0x00]);
            }
        }
    bits.flush();
    out.insert(out.end(), {0xFF, 0xD9});
    return out;
}

}
