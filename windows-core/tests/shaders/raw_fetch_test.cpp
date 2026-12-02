// SPDX-License-Identifier: GPL-3.0-or-later
#include "shaders/dxc.h"
#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

using Microsoft::WRL::ComPtr;
using namespace sfr::shaders;
void check(HRESULT hr,const char* operation) {if(FAILED(hr))throw std::runtime_error(std::string(operation)+" HRESULT="+std::to_string(uint32_t(hr)));}
struct Descriptor {uint32_t base,bytes,stride,offset,format,signed_format,integer,endian;int32_t exponent;uint32_t reserved[3];};
struct Case {Descriptor descriptor;uint32_t address,padding[3];};
static_assert(sizeof(Descriptor)==48 && sizeof(Case)==64);
struct Format {uint32_t format,count;std::array<unsigned,4> widths;bool half=false,floating=false;};
const Format formats[]={
    {2,1,{8}}, {6,4,{8,8,8,8}}, {7,4,{10,10,10,2}}, {16,3,{11,11,10}}, {17,3,{10,11,11}},
    {25,2,{16,16}}, {26,4,{16,16,16,16}}, {31,2,{16,16},true}, {32,4,{16,16,16,16},true},
    {33,1,{32}}, {34,2,{32,32}}, {35,4,{32,32,32,32}}, {36,1,{32},false,true},
    {37,2,{32,32},false,true}, {38,4,{32,32,32,32},false,true}, {57,3,{32,32,32},false,true},
    {64,3,{10,10,10}}, {65,3,{10,10,10}}
};
float half(uint32_t value) {
    uint32_t sign=(value&32768)<<16,exponent=(value>>10)&31,mantissa=value&1023;
    if(exponent==31)return std::bit_cast<float>(sign|0x7f800000|(mantissa<<13));
    if(exponent)return std::bit_cast<float>(sign|((exponent+112)<<23)|(mantissa<<13));
    if(!mantissa)return std::bit_cast<float>(sign);
    float result=std::ldexp(float(mantissa),-24);return sign ? -result : result;
}
std::array<float,4> reference(const Format& f,const Descriptor& d,std::span<const uint8_t> bytes) {
    std::array<float,4> result={0,0,0,1};unsigned bit=0;
    const unsigned e=d.endian==1?1:d.endian==2?3:d.endian==3?2:0;
    for(unsigned i=0;i<f.count;++i) {
        uint32_t value=0;
        for(unsigned j=0;j<f.widths[i];++j) {
            unsigned pos=bit+j;value|=uint32_t((bytes[(pos/8)^e]>>(pos%8))&1)<<j;
        }
        unsigned width=f.widths[i];
        if(f.half)result[i]=half(value);
        else if(f.floating)result[i]=std::bit_cast<float>(value);
        else {
            bool is_signed=f.format==64 || (f.format!=65 && d.signed_format);bool integer=f.format==65 || d.integer;
            if(is_signed) {
                int64_t v=value;if(value&(1u<<(width-1)))v-=int64_t(1)<<width;
                result[i]=integer?float(v):std::max(float(v)/float((uint64_t(1)<<(width-1))-1),-1.f);
            } else result[i]=integer?float(value):float(value)/float(width==32?0xffffffffull:(uint64_t(1)<<width)-1);
        }
        bit+=width;
    }
    if(d.exponent)for(float& value:result)value=std::ldexp(value,d.exponent);
    return result;
}
ComPtr<ID3D12Resource> buffer(ID3D12Device* device,size_t size,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,bool uav=false) {
    D3D12_HEAP_PROPERTIES properties{};properties.Type=heap;
    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=size;desc.Height=1;
    desc.DepthOrArraySize=1;desc.MipLevels=1;desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if(uav)desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> result;check(device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&result)),"create buffer");return result;
}
void upload(ID3D12Resource* buffer,const void* source,size_t size) {
    void* mapped;D3D12_RANGE empty{};check(buffer->Map(0,&empty,&mapped),"map upload");std::memcpy(mapped,source,size);buffer->Unmap(0,nullptr);
}
int main(int argc,char** argv) try {
    bool hardware=argc==2 && std::string_view(argv[1])=="--hardware";
    if(argc>2 || (argc==2 && !hardware))throw std::invalid_argument("usage: raw_fetch_test [--hardware]");
    std::vector<Case> cases;std::vector<uint8_t> bytes;std::vector<std::array<float,4>> expected;
    std::vector<bool> normalized;
    std::mt19937 random(0x360);
    for(const auto& format:formats)for(uint32_t endian=0;endian<4;++endian)
        for(uint32_t sign=0;sign<2;++sign)for(uint32_t integer=0;integer<2;++integer)for(unsigned pattern=0;pattern<24;++pattern) {
            Case item{};item.descriptor={0,16,0,0,format.format,sign,integer,endian,0,{}};
            item.address=uint32_t(bytes.size());
            item.descriptor.base=item.address;
            item.padding[0]=(pattern&1) ? format.format : 0;
            std::array<uint8_t,16> input{};
            for(unsigned i=0;i<16;++i) {
                input[i]=pattern==0?0:pattern==1?255:pattern==2?128:pattern==3?127:pattern==4?uint8_t(i*17):uint8_t(random());
            }
            if(pattern==5 || pattern==6) {
                uint32_t values[4]={0x3f800000,0xc0000000,0x3f000000,0x40800000};
                if(format.half) {values[0]=0xc0003c00;values[1]=0x44003800;}
                std::memcpy(input.data(),values,16);
                unsigned e=endian==1?1:endian==2?3:endian==3?2:0;
                auto original=input;for(unsigned i=0;i<16;++i)input[i]=original[i^e];
            }
            if(pattern>=6 && pattern<=9) {
                std::array<uint8_t,16> canonical{};unsigned bit=0;
                for(unsigned component=0;component<format.count;++component) {
                    unsigned width=format.widths[component];uint32_t edge=1u<<(width-1);
                    uint32_t value=pattern==6?edge:pattern==7?edge+1:pattern==8?edge-1:0xffffffffu;
                    for(unsigned j=0;j<width;++j)canonical[(bit+j)/8]|=uint8_t(((value>>j)&1)<<((bit+j)%8));
                    bit+=width;
                }
                unsigned e=endian==1?1:endian==2?3:endian==3?2:0;
                for(unsigned i=0;i<16;++i)input[i]=canonical[i^e];
            }
            // Nonzero exponent cases use finite integer values to avoid making
            // CPU/GPU denormal arithmetic part of a vertex format test.
            if(!format.floating && !format.half && pattern>=20)item.descriptor.exponent=int(pattern)-21;
            expected.push_back(reference(format,item.descriptor,input));
            normalized.push_back(!format.floating && !format.half && !integer && format.format!=65);
            cases.push_back(item);bytes.insert(bytes.end(),input.begin(),input.end());
        }
    {
        Case item{};item.address=item.descriptor.base=uint32_t(bytes.size());item.descriptor.bytes=16;item.descriptor.format=6;item.descriptor.reserved[0]=1;
        const std::array<uint8_t,16> input{16,32,64,128};
        cases.push_back(item);bytes.insert(bytes.end(),input.begin(),input.end());expected.push_back({64.f/255,32.f/255,16.f/255,128.f/255});normalized.push_back(true);
    }
    for(unsigned kind=0;kind<4;++kind) {
        auto item=cases[1];
        if(kind==0)item.padding[0]=6;
        if(kind==1){item.padding[0]=0;item.descriptor.offset=16;}
        if(kind==2){item.padding[0]=0;item.descriptor.stride=16;item.padding[1]=1;}
        if(kind==3){item.padding[0]=0;item.descriptor.format=0;}
        cases.push_back(item);expected.push_back({0,0,0,1});normalized.push_back(false);
    }
    std::ifstream file(SFR_RAW_FETCH_HLSL,std::ios::binary);std::string raw((std::istreambuf_iterator<char>(file)),{});
    if(raw.empty())throw std::runtime_error("cannot read raw_fetch.hlsl");
    std::ifstream format_file(std::filesystem::path(SFR_RAW_FETCH_HLSL).parent_path()/"fetch_formats.inc",std::ios::binary);
    const std::string table((std::istreambuf_iterator<char>(format_file)),{});
    const std::string include="#include \"fetch_formats.inc\"";const auto include_at=raw.find(include);
    if(table.empty() || include_at==raw.npos)throw std::runtime_error("cannot expand fetch format table");
    raw.replace(include_at,include.size(),table);
    std::string source="#define SFR_FETCH_TEST\nByteAddressBuffer sfrVertexBytes : register(t0, space5);\n"+raw+R"(
struct TestCase { SfrFetchDescriptor descriptor; uint address; uint3 padding; };
StructuredBuffer<TestCase> cases : register(t1);
RWStructuredBuffer<float4> results : register(u0);
[numthreads(64,1,1)] void shaderMain(uint3 id : SV_DispatchThreadID) {
    if (id.x < SFR_TEST_COUNT) results[id.x] = sfrFetchValue(cases[id.x].descriptor, float(cases[id.x].padding.y), cases[id.x].padding.x);
})";
    source="#define SFR_TEST_COUNT "+std::to_string(cases.size())+"\n"+source;
    auto shader=compile_hlsl(source,L"cs_6_0",false);
    ComPtr<ID3D12Debug> debug;
    if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
    ComPtr<IDXGIFactory6> factory;check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"DXGI factory");
    ComPtr<IDXGIAdapter1> adapter;ComPtr<ID3D12Device> device;
    if(!hardware) {check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)),"WARP adapter");check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"WARP device");}
    else {
        for(UINT i=0;factory->EnumAdapterByGpuPreference(i,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&adapter))!=DXGI_ERROR_NOT_FOUND;++i) {
            DXGI_ADAPTER_DESC1 desc;check(adapter->GetDesc1(&desc),"adapter description");
            if(!(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) && SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device))))break;
            adapter.Reset();
        }
        if(!device)throw std::runtime_error("no D3D12 hardware adapter");
    }
    DXGI_ADAPTER_DESC1 desc;check(adapter->GetDesc1(&desc),"adapter description");std::wcout<<L"adapter="<<desc.Description<<std::endl;
    std::array<D3D12_ROOT_PARAMETER,3> parameters{};
    parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;parameters[0].Descriptor={0,5};
    parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;parameters[1].Descriptor={1,0};
    parameters[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;parameters[2].Descriptor={0,0};
    D3D12_ROOT_SIGNATURE_DESC signature{UINT(parameters.size()),parameters.data(),0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> serialized,errors;check(D3D12SerializeRootSignature(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,&errors),"serialize root signature");
    ComPtr<ID3D12RootSignature> root;check(device->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)),"root signature");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};pipeline.pRootSignature=root.Get();pipeline.CS={shader.data(),shader.size()};
    ComPtr<ID3D12PipelineState> state;auto pipeline_result=device->CreateComputePipelineState(&pipeline,IID_PPV_ARGS(&state));
    if(FAILED(pipeline_result)) {
        ComPtr<ID3D12InfoQueue> info;
        if(SUCCEEDED(device.As(&info)))for(UINT64 i=0;i<info->GetNumStoredMessages();++i) {
            SIZE_T length=0;info->GetMessage(i,nullptr,&length);std::vector<uint8_t> message(length);
            auto* detail=reinterpret_cast<D3D12_MESSAGE*>(message.data());
            if(SUCCEEDED(info->GetMessage(i,detail,&length)))std::cerr<<detail->pDescription<<'\n';
        }
    }
    check(pipeline_result,"compute pipeline");
    size_t size=cases.size()*16;
    auto data=buffer(device.Get(),bytes.size(),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    auto inputs=buffer(device.Get(),cases.size()*sizeof(Case),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    auto output=buffer(device.Get(),size,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,true);
    auto readback=buffer(device.Get(),size,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    upload(data.Get(),bytes.data(),bytes.size());upload(inputs.Get(),cases.data(),cases.size()*sizeof(Case));
    D3D12_COMMAND_QUEUE_DESC queue_desc{};queue_desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;check(device->CreateCommandQueue(&queue_desc,IID_PPV_ARGS(&queue)),"queue");
    ComPtr<ID3D12CommandAllocator> allocator;check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)),"allocator");
    ComPtr<ID3D12GraphicsCommandList> commands;check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),state.Get(),IID_PPV_ARGS(&commands)),"command list");
    commands->SetComputeRootSignature(root.Get());commands->SetComputeRootShaderResourceView(0,data->GetGPUVirtualAddress());
    commands->SetComputeRootShaderResourceView(1,inputs->GetGPUVirtualAddress());commands->SetComputeRootUnorderedAccessView(2,output->GetGPUVirtualAddress());
    commands->Dispatch(UINT((cases.size()+63)/64),1,1);
    D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition={output.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
    commands->ResourceBarrier(1,&barrier);commands->CopyResource(readback.Get(),output.Get());check(commands->Close(),"close command list");
    ID3D12CommandList* list[]={commands.Get()};queue->ExecuteCommandLists(1,list);
    ComPtr<ID3D12Fence> fence;check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"fence");
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("fence event");
    check(queue->Signal(fence.Get(),1),"signal fence");check(fence->SetEventOnCompletion(1,event),"fence completion");
    DWORD wait=WaitForSingleObject(event,60000);CloseHandle(event);if(wait!=WAIT_OBJECT_0)throw std::runtime_error("GPU decode timed out");
    void* mapped;D3D12_RANGE range{0,size};check(readback->Map(0,&range,&mapped),"readback");
    const auto* actual=static_cast<const std::array<float,4>*>(mapped);size_t differences=0;uint32_t max_ulp=0;
    for(size_t i=0;i<cases.size();++i)for(unsigned j=0;j<4;++j) {
        float a=actual[i][j],e=expected[i][j];uint32_t ab=std::bit_cast<uint32_t>(a),eb=std::bit_cast<uint32_t>(e);
        if(ab==eb || (std::isnan(a) && std::isnan(e)))continue;
        uint32_t ulp=ab>eb?ab-eb:eb-ab;
        if(normalized[i] && std::isfinite(a) && std::isfinite(e) && std::signbit(a)==std::signbit(e) && ulp<=1){max_ulp=std::max(max_ulp,ulp);continue;}
        if(differences++<10)std::cerr<<"case="<<i<<" format="<<cases[i].descriptor.format<<" lane="<<j<<" expected="<<e<<" actual="<<a<<" ulp="<<ulp<<'\n';
    }
    readback->Unmap(0,nullptr);
    std::cout<<"formats="<<std::size(formats)<<" cases="<<cases.size()<<" lanes="<<cases.size()*4<<" differences="<<differences<<" normalized_max_ulp="<<max_ulp<<'\n';
    return differences?1:0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
