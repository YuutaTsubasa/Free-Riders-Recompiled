// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "state.h"
#include <d3d12.h>

namespace core::live {
inline D3D12_BLEND pso_factor(uint32_t f,bool alpha) {
        switch(f){case 0:return D3D12_BLEND_ZERO;case 1:return D3D12_BLEND_ONE;
        case 4:return alpha?D3D12_BLEND_SRC_ALPHA:D3D12_BLEND_SRC_COLOR;case 5:return alpha?D3D12_BLEND_INV_SRC_ALPHA:D3D12_BLEND_INV_SRC_COLOR;
        case 6:return D3D12_BLEND_SRC_ALPHA;case 7:return D3D12_BLEND_INV_SRC_ALPHA;
        case 8:return alpha?D3D12_BLEND_DEST_ALPHA:D3D12_BLEND_DEST_COLOR;case 9:return alpha?D3D12_BLEND_INV_DEST_ALPHA:D3D12_BLEND_INV_DEST_COLOR;
        case 10:return D3D12_BLEND_DEST_ALPHA;case 11:return D3D12_BLEND_INV_DEST_ALPHA;
        case 12:return D3D12_BLEND_BLEND_FACTOR;case 13:return D3D12_BLEND_INV_BLEND_FACTOR;
        case 14:case 15:return f==14?D3D12_BLEND_BLEND_FACTOR:D3D12_BLEND_INV_BLEND_FACTOR;
        case 16:if(alpha){return D3D12_BLEND_ONE;}return D3D12_BLEND_SRC_ALPHA_SAT;
        default:return D3D12_BLEND_ONE;}
    }
    // shortcut: factored MIN/MAX uses D3D MIN/MAX, add shader blending if observed on a required route.
inline D3D12_BLEND_OP pso_operation(uint32_t op) {
        if(op==0)return D3D12_BLEND_OP_ADD;if(op==1)return D3D12_BLEND_OP_SUBTRACT;if(op==4)return D3D12_BLEND_OP_REV_SUBTRACT;
        return op==2?D3D12_BLEND_OP_MIN:op==3?D3D12_BLEND_OP_MAX:D3D12_BLEND_OP_ADD;
    }
inline D3D12_GRAPHICS_PIPELINE_STATE_DESC describe(const PipelineKey& k,ID3D12RootSignature* root,bool dynamic_bias) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};std::memset(&d,0,sizeof(d));d.pRootSignature=root;
        d.SampleMask=UINT_MAX;d.SampleDesc.Count=k.samples;d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE(k.topology==4?3:k.topology);
        d.IBStripCutValue=D3D12_INDEX_BUFFER_STRIP_CUT_VALUE(k.strip_cut);
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        const auto cull=k.raster&3;d.RasterizerState.CullMode=cull==1?D3D12_CULL_MODE_FRONT:cull==2?D3D12_CULL_MODE_BACK:D3D12_CULL_MODE_NONE;
        d.RasterizerState.FrontCounterClockwise=(k.raster&4)==0;d.RasterizerState.DepthClipEnable=TRUE;d.RasterizerState.MultisampleEnable=k.samples>1;
        if(((k.raster>>3)&3)==1 && ((!(cull&1) && ((k.raster>>5)&7)!=2) || (!(cull&2) && ((k.raster>>8)&7)!=2)))d.RasterizerState.FillMode=D3D12_FILL_MODE_WIREFRAME;
        d.RasterizerState.SlopeScaledDepthBias=std::bit_cast<float>(k.bias[0]);d.RasterizerState.DepthBias=int32_t(k.bias[1]);
        d.DepthStencilState.DepthEnable=(k.depth&2)!=0;d.DepthStencilState.DepthWriteMask=(k.depth&4)?D3D12_DEPTH_WRITE_MASK_ALL:D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC(((k.depth>>4)&7)+1);d.DepthStencilState.StencilEnable=(k.depth&1)!=0;
        d.DepthStencilState.StencilReadMask=uint8_t(k.stencil_masks>>8);d.DepthStencilState.StencilWriteMask=uint8_t(k.stencil_masks>>16);
        auto face=[&](unsigned s){return D3D12_DEPTH_STENCILOP_DESC{D3D12_STENCIL_OP(((k.depth>>(s+3))&7)+1),D3D12_STENCIL_OP(((k.depth>>(s+9))&7)+1),D3D12_STENCIL_OP(((k.depth>>(s+6))&7)+1),D3D12_COMPARISON_FUNC(((k.depth>>s)&7)+1)};};
        d.DepthStencilState.FrontFace=face(8);d.DepthStencilState.BackFace=(k.depth&0x80)?face(20):face(8);d.DSVFormat=DXGI_FORMAT(k.depth_format);
        d.BlendState.IndependentBlendEnable=TRUE;d.BlendState.AlphaToCoverageEnable=(k.blend_flags&1)!=0;
        for(unsigned i=0;i<4;++i){const bool enabled=(k.blend_flags&(16u<<i))!=0;const auto w=enabled?k.blend[i]:0x10001u;auto& b=d.BlendState.RenderTarget[i];b.BlendEnable=enabled;
            b.SrcBlend=pso_factor(w&31,false);b.DestBlend=pso_factor((w>>8)&31,false);b.BlendOp=pso_operation((w>>5)&7);
            b.SrcBlendAlpha=pso_factor((w>>16)&31,true);b.DestBlendAlpha=pso_factor((w>>24)&31,true);b.BlendOpAlpha=pso_operation((w>>21)&7);b.LogicOp=D3D12_LOGIC_OP_NOOP;b.RenderTargetWriteMask=uint8_t(k.write_mask[i]);
            d.RTVFormats[i]=DXGI_FORMAT(k.formats[i]);if(k.formats[i])d.NumRenderTargets=i+1;}
#if CORE_D3D12_AGILITY
        if(dynamic_bias)d.Flags|=D3D12_PIPELINE_STATE_FLAG_DYNAMIC_DEPTH_BIAS;
#endif
    return d;
}
}
