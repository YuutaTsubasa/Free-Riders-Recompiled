// SPDX-License-Identifier: GPL-3.0-or-later
// Independently authored synthetic base-texture shader; no shadow sampling.
Texture2D<float4> testColour : register(t0);
SamplerState testSampler : register(s0);

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
	float4 r15 = testColour.Sample(testSampler, uv);
	float4 r16 = 0;
	r16.x = (float)((1.0 > r15.w));
	clip(r15.w - 0.2);
	return float4(r15.rgb * float3(0.3, 0.6, 0.9), r16.x);
}
