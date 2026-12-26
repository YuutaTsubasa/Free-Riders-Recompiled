// SPDX-License-Identifier: GPL-3.0-or-later
#include "dxc.h"
#include <Windows.h>
#include <objbase.h>
#include <dxcapi.h>
#include <wrl/client.h>
#include <stdexcept>
#include <fstream>
#include <xxhash.h>

namespace sfr::shaders {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT result, const char* operation) {
    if (FAILED(result)) throw std::runtime_error(std::string(operation) + " HRESULT=" + std::to_string(uint32_t(result)));
}
// The compiler ships next to the game in shader-tools; a development build falls back to the pinned path it was built with.
static std::filesystem::path dxc_dll() {
    wchar_t exe[32768];
    const DWORD length=GetModuleFileNameW(nullptr,exe,DWORD(std::size(exe)));
    if(length && length<std::size(exe)) {
        const auto beside=std::filesystem::path(exe).parent_path()/"shader-tools"/"dxcompiler.dll";
        std::error_code error;
        if(std::filesystem::exists(beside,error))return beside;
    }
    return SFR_DXC_DLL;
}
struct Dxc {
    HMODULE module=nullptr;
    HMODULE validator=nullptr;
    DxcCreateInstanceProc create;
    DxcCreateInstanceProc create_validator;
    uint64_t version;
    Dxc() {
      try {
        const auto compiler_path=dxc_dll();
        auto validator_path=compiler_path.parent_path()/"dxil.dll";
        validator=LoadLibraryExW(validator_path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if(!validator)throw std::runtime_error("cannot load the pinned DXIL validator");
        create_validator=reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(validator,"DxcCreateInstance"));
        if(!create_validator)throw std::runtime_error("dxil.dll lacks DxcCreateInstance");
        module = LoadLibraryExW(compiler_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!module) throw std::runtime_error("cannot load the pinned dxcompiler.dll");
        create = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(module, "DxcCreateInstance"));
        if (!create) throw std::runtime_error("dxcompiler.dll lacks DxcCreateInstance");
        ComPtr<IDxcCompiler3> compiler;
        check(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "create DXC");
        ComPtr<IDxcVersionInfo> info;
        check(compiler.As(&info), "DXC version interface");
        UINT32 major, minor;
        check(info->GetVersion(&major, &minor), "DXC version");
        // Hash the actual compiler DLL too: builds with the same major/minor
        // can emit incompatible library bitcode.
        std::ifstream file(compiler_path, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
        if(bytes.empty())throw std::runtime_error("cannot hash the pinned DXC DLL");
        version = XXH64(bytes.data(),bytes.size(),(uint64_t(major)<<32)|minor);
        std::ifstream validation_file(validator_path,std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(validation_file),{});
        if(bytes.empty())throw std::runtime_error("cannot hash the pinned DXIL validator");
        version=XXH64(bytes.data(),bytes.size(),version);
      } catch(...) {if(module)FreeLibrary(module);if(validator)FreeLibrary(validator);throw;}
    }
    ~Dxc() { FreeLibrary(module);FreeLibrary(validator); }
};
Dxc& dxc() { static Dxc instance; return instance; }
}
uint64_t dxc_version() { return dxc().version; }
void validate_dxil(std::span<const uint8_t> bytes) {
    ComPtr<IDxcUtils> utils;
    check(dxc().create(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "create DXC utilities");
    ComPtr<IDxcBlobEncoding> blob;
    if(bytes.size()>UINT32_MAX)throw std::invalid_argument("DXIL container exceeds UINT32_MAX");
    check(utils->CreateBlob(bytes.data(),UINT32(bytes.size()),0,&blob), "copy DXIL container");
    ComPtr<IDxcValidator> validator;
    check(dxc().create_validator(CLSID_DxcValidator, IID_PPV_ARGS(&validator)), "create DXIL validator");
    ComPtr<IDxcOperationResult> result;
    check(validator->Validate(blob.Get(),DxcValidatorFlags_Default,&result), "validate DXIL container");
    HRESULT status;
    check(result->GetStatus(&status), "DXIL validation status");
    if(FAILED(status)) {
        ComPtr<IDxcBlobEncoding> errors;
        result->GetErrorBuffer(&errors);
        throw std::runtime_error(errors && errors->GetBufferSize() ?
            std::string(static_cast<const char*>(errors->GetBufferPointer()),errors->GetBufferSize()) : "DXIL validation failed without diagnostics");
    }
}
std::vector<uint8_t> compile_hlsl(std::string_view source, const wchar_t* profile, bool spirv, const wchar_t* entry) {
    ComPtr<IDxcCompiler3> compiler;
    check(dxc().create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "create DXC compiler");
    std::vector<LPCWSTR> args{L"-T", profile, L"-HV", L"2021", L"-all-resources-bound", L"-Qstrip_debug"};
    if (!std::wstring_view(profile).starts_with(L"lib")) args.insert(args.end(), {L"-E", entry});
    if (spirv) {
        args.insert(args.end(), {L"-spirv", L"-fvk-use-dx-layout", L"-fspv-target-env=vulkan1.2"});
        if (std::wstring_view(profile).starts_with(L"vs")) args.push_back(L"-fvk-invert-y");
    } else args.insert(args.end(), {L"-Wno-ignored-attributes", L"-Qstrip_reflect"});
    DxcBuffer buffer{source.data(), source.size(), DXC_CP_UTF8};
    ComPtr<IDxcResult> result;
    check(compiler->Compile(&buffer, args.data(), UINT32(args.size()), nullptr, IID_PPV_ARGS(&result)), "compile HLSL");
    HRESULT status;
    check(result->GetStatus(&status), "DXC result status");
    if (FAILED(status)) {
        ComPtr<IDxcBlobUtf8> errors;
        result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
        throw std::runtime_error(errors ? std::string(errors->GetStringPointer(), errors->GetStringLength()) : "DXC failed without diagnostics");
    }
    ComPtr<IDxcBlob> blob;
    check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&blob), nullptr), "DXC object");
    const auto* start = static_cast<const uint8_t*>(blob->GetBufferPointer());
    if(!spirv)validate_dxil({start,blob->GetBufferSize()});
    return {start, start + blob->GetBufferSize()};
}
}
