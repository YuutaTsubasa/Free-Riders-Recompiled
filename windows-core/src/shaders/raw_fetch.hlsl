// SPDX-License-Identifier: GPL-3.0-or-later
// Same decoder is executed by translated VS programs and the compute tests.
struct SfrFetchDescriptor {
    uint base, bytes, stride, offset;
    uint format, signedFormat, integerFormat, endian;
    int exponentAdjust; uint reserved0, reserved1, reserved2;
};
#ifndef SFR_FETCH_TEST
#ifndef SFR_FETCH_COUNT
#define SFR_FETCH_COUNT 1
#endif
[[vk::binding(0, 5)]] ByteAddressBuffer sfrVertexBytes : register(t0, space5);
[[vk::binding(5, 4)]] cbuffer SfrFetchConstants : register(b5, space4) {
    SfrFetchDescriptor sfrFetchDescriptors[SFR_FETCH_COUNT];
};
#endif
uint sfrWord(uint address, uint endian) {
    uint value = sfrVertexBytes.Load(address);
    if (endian == 1 || endian == 2)
        value = ((value & 0x00ff00ffu) << 8) | ((value >> 8) & 0x00ff00ffu);
    if (endian == 2 || endian == 3) value = (value << 16) | (value >> 16);
    return value;
}
uint sfrBits(uint base, uint bit, uint width, uint endian) {
    uint address = base + (bit >> 3);
    uint shift = ((address & 3u) << 3) + (bit & 7u);
    uint result = sfrWord(address & ~3u, endian) >> shift;
    if (width > 32u - shift) result |= sfrWord((address & ~3u) + 4u, endian) << (32u - shift);
    return width == 32 ? result : result & ((1u << width) - 1u);
}
float sfrUnsignedFloat(uint value) {
    if (value <= 0x1000000u) return float(value);
    uint high = firstbithigh(value);
    uint significand;
    if (high <= 23) significand = value << (23u - high);
    else {
        uint shift = high - 23u;
        significand = value >> shift;
        uint remainder = value & ((1u << shift) - 1u), halfway = 1u << (shift - 1u);
        if (remainder > halfway || (remainder == halfway && (significand & 1u))) ++significand;
    }
    // Make integer conversion round-to-nearest-even on WARP and hardware alike.
    return asfloat(((high + 127u) << 23) + significand - (1u << 23));
}
float sfrNumber(uint value, uint width, uint signedFormat, uint integerFormat) {
    if (signedFormat != 0) {
        int signedValue = int(value << (32u - width)) >> (32u - width);
        float number = sfrUnsignedFloat(signedValue < 0 ? 0u - uint(signedValue) : uint(signedValue));
        if (signedValue < 0) number = -number;
        if (integerFormat != 0) return number;
        return max(number / sfrUnsignedFloat((1u << (width - 1u)) - 1u), -1.0);
    }
    if (integerFormat != 0) return sfrUnsignedFloat(value);
    return sfrUnsignedFloat(value) / (width == 32 ? 4294967295.0 : sfrUnsignedFloat((1u << width) - 1u));
}
uint sfrFormatBytes(uint format) {
#include "fetch_formats.inc"
}
float4 sfrDecode(SfrFetchDescriptor d, uint address) {
    float4 result = float4(0, 0, 0, 1);
    uint4 widths = 0;
    uint components = 0;
    bool halfFormat = d.format == 31 || d.format == 32;
    bool floatFormat = d.format == 36 || d.format == 37 || d.format == 38 || d.format == 57;
    switch (d.format) {
    case 2: widths = 8; components = 1; break;
    case 6: widths = 8; components = 4; break;
    case 7: widths = uint4(10, 10, 10, 2); components = 4; break;
    case 16: widths = uint4(11, 11, 10, 0); components = 3; break;
    case 17: widths = uint4(10, 11, 11, 0); components = 3; break;
    case 25: case 31: widths = 16; components = 2; break;
    case 26: case 32: widths = 16; components = 4; break;
    case 33: case 36: widths = 32; components = 1; break;
    case 34: case 37: widths = 32; components = 2; break;
    case 35: case 38: widths = 32; components = 4; break;
    case 57: widths = 32; components = 3; break;
    // Declaration adapters for DEC3N and UDEC3: 10-bit XYZ, W defaults to 1.
    case 64: case 65: widths = 10; components = 3; break;
    }
    uint bit = 0;
    // Avoid integer constant arrays: stock WARP treats their elements as floats (DXC #4786).
    [unroll] for (uint i = 0; i < components; ++i) {
        uint value = sfrBits(address, bit, widths[i], d.endian);
        result[i] = halfFormat ? f16tof32(value) : floatFormat ? asfloat(value) :
            sfrNumber(value, widths[i], d.format == 64 ? 1u : d.format == 65 ? 0u : d.signedFormat,
                d.format == 65 ? 1u : d.integerFormat);
        bit += widths[i];
    }
    if ((d.reserved0 & 1u) != 0) result = result.bgra;
    if (d.exponentAdjust == 0) return result;
    return result * exp2(float(d.exponentAdjust));
}
float4 sfrFetchValue(SfrFetchDescriptor d, float vertexIndex, uint knownFormat) {
    if (knownFormat != 0 && d.format != knownFormat) return float4(0, 0, 0, 1);
    // A resolved microcode format is fixed; only declaration placeholders
    // require the generic decoder. This keeps palette loads small.
    if (knownFormat != 0) d.format = knownFormat;
    uint size = sfrFormatBytes(d.format);
    uint index = uint(max(vertexIndex, 0.0));
    if (size == 0 || d.offset > d.bytes || size > d.bytes - d.offset ||
        (d.stride != 0 && index > (d.bytes - d.offset - size) / d.stride)) return float4(0, 0, 0, 1);
    return sfrDecode(d, d.base + index * d.stride + d.offset);
}
#ifndef SFR_FETCH_TEST
float4 sfrFetch(uint descriptor, float vertexIndex, uint knownFormat) {
    return sfrFetchValue(sfrFetchDescriptors[descriptor], vertexIndex, knownFormat);
}
#endif
