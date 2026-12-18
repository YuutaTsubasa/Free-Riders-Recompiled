// SPDX-License-Identifier: GPL-3.0-or-later
// Independently authored synthetic two-map PCF shader; no game shader was copied.
// Legacy filename and the small diagnostic anchors follow shadow_gate.h's test contract.
Texture2D<float4> testMaps[2] : register(t0);
SamplerState testSampler : register(s0);
static const uint s_texShadow_Texture2DDescriptorIndex = 0;
static const uint s_texStageShadow_Texture2DDescriptorIndex = 1;
static const float4 u_TexBaseAlpha = float4(0.75, 0, 0, 0);
static const float4 sfrTargetScale[1] = { float4(1, 1, 1, 1) };
struct PixelShaderOutput { float4 oC0 : SV_Target0; };

float4 tfetch2D(uint index, uint samplerIndex, float2 uv, float2 offset) {
    return testMaps[index].SampleLevel(testSampler, uv + offset / 64.0, 0);
}

PixelShaderOutput main(float2 uv : TEXCOORD0) {
	float4 c255 = asfloat(uint4(0x3E800000, 0x3F800000, 0x40000000, 0x40400000));
	float4 r0 = float4(0, 1, 0, 0), r1 = float4(0.2, 0.3, 0.4, 0.5);
	float4 r2 = float4(0.1, 0.2, 0.3, 0), r4 = 0, r5 = float4(0.4, 0.8, 0, 0.2);
	float4 r6 = 0.75, r7 = 0.125, r9 = float4(0.2, 0.4, 0.6, 0), r10 = float4(uv, 0.6, 0.8);
	float4 r20 = 0, r21 = 0, r22 = 0.7, r23 = float4(1.0 - uv.x, 1.0 - uv.y, uv);
	float4 r24 = 0, r25 = 0, r26 = 0, r27 = 0;
	float ps = 0;
	bool p0 = any(uv < 0.0) || any(uv > 1.0);
	PixelShaderOutput output;

	// Fixed anchors exercise the existing material diagnostic substitutions.
	r9.w = (float)((dot(r1.zxy, r1.zxy)));
	r5.xyw = (float3)((r5.xyw * r0.yyy));
	ps = u_TexBaseAlpha.x * r10.w;
	output.oC0.w = ps;
	r9.xyz = (float3)((r2.zxy + r9.xzy));

	// One map uses the raw-sample emitter form; the other uses its helper form.
	{ float4 sfrSample = testMaps[s_texShadow_Texture2DDescriptorIndex].SampleLevel(testSampler, uv + float2(-0.5, -0.5) / 64.0, 0);
	r20.x = sfrSample.x;
	}
	{ float4 sfrSample = testMaps[s_texShadow_Texture2DDescriptorIndex].SampleLevel(testSampler, uv + float2(0.5, -0.5) / 64.0, 0);
	r20.y = sfrSample.x;
	}
	{ float4 sfrSample = testMaps[s_texShadow_Texture2DDescriptorIndex].SampleLevel(testSampler, uv + float2(-0.5, 0.5) / 64.0, 0);
	r20.z = sfrSample.x;
	}
	{ float4 sfrSample = testMaps[s_texShadow_Texture2DDescriptorIndex].SampleLevel(testSampler, uv + float2(0.5, 0.5) / 64.0, 0);
	r20.w = sfrSample.x;
	}
	r21.x = tfetch2D(s_texStageShadow_Texture2DDescriptorIndex, 0, uv, float2(-0.5, -0.5)).x;
	r21.y = tfetch2D(s_texStageShadow_Texture2DDescriptorIndex, 0, uv, float2(0.5, -0.5)).x;
	r21.z = tfetch2D(s_texStageShadow_Texture2DDescriptorIndex, 0, uv, float2(-0.5, 0.5)).x;
	r21.w = tfetch2D(s_texStageShadow_Texture2DDescriptorIndex, 0, uv, float2(0.5, 0.5)).x;
	r25.xyzw = (float4)((r22.xxxx >= r20.xyzw));
	r26.xyzw = (float4)((r22.xxxx >= r21.xyzw));
	r24.xyzw = (float4)((r23.xyxz * r23.yzww));
	r4.z = (float)((dot(r24.wzxy, r25.wzxy)));
	r27.x = (float)((dot(r24.wzxy, r26.wzxy)));
	r4.z = (float)((min(r4.z, r27.x)));
	if (p0)
	{
		ps = max(c255.y, c255.y);
		r4.z = ps;
	}
	ps = -abs(r27.y) > 0.0;
	r1.w = (float)((c255.y > r4.z));
	r4.xy = float2(r1.w, r4.z);
	r1.w = 0.25;
	output.oC0.xyz = (float3)((r4.xyz * r6.xyz + r7.xyz));
	clip(output.oC0.w - 0.1);
	output.oC0 *= sfrTargetScale[0]; return output;
}
