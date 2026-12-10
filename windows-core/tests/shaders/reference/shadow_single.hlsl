// SPDX-License-Identifier: GPL-3.0-or-later
// Independently authored synthetic four-tap PCF shader with an outside-range select.
Texture2D<float4> testDepth : register(t0);
SamplerState testSampler : register(s0);
static const uint s_texShadow_Texture2DDescriptorIndex = 0;
struct PixelShaderOutput { float4 oC0 : SV_Target0; };

float4 tfetch2D(uint index, uint samplerIndex, float2 uv, float2 offset) {
    return testDepth.SampleLevel(testSampler, uv + offset / 32.0, 0);
}
float selectWrapper(bool condition, float inside, float outside) {
    return condition ? inside : outside;
}

PixelShaderOutput main(float2 uv : TEXCOORD0) {
	float4 c254 = asfloat(uint4(0x40000000, 0x40400000, 0x3F800000, 0x3E800000));
	float4 r16 = 0, r17 = 0.6, r18 = float4(1.0 - uv.x, 1.0 - uv.y, uv);
	float4 r19 = 0, r20 = 0, r21 = float4(any(uv < 0.0) || any(uv > 1.0), 0, 0, 0);
	r16.x = tfetch2D(s_texShadow_Texture2DDescriptorIndex, 0, uv, float2(-0.5, -0.5)).x;
	r16.y = tfetch2D(s_texShadow_Texture2DDescriptorIndex, 0, uv, float2(0.5, -0.5)).x;
	r16.z = tfetch2D(s_texShadow_Texture2DDescriptorIndex, 0, uv, float2(-0.5, 0.5)).x;
	r16.w = tfetch2D(s_texShadow_Texture2DDescriptorIndex, 0, uv, float2(0.5, 0.5)).x;
	r19.xyzw = (float4)((r17.xxxx >= r16.xyzw));
	r18.xyzw = (float4)((r18.xyxz * r18.yzww));
	r20.y = (float)((dot(r18.wzxy, r19.wzxy)));
	r20.y = (float)((selectWrapper(r21.x == 0.0, r20.y, c254.z)));
	r21.z = (float)((c254.z > r20.y));
	PixelShaderOutput output;
	output.oC0 = float4(r20.y, r21.z, uv.x, 1.0);
	return output;
}
