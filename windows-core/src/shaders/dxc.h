#pragma once
#include "shader_library.h"
#include <string_view>
namespace sfr::shaders {
uint64_t dxc_version();
void validate_dxil(std::span<const uint8_t> bytes);
std::vector<uint8_t> compile_hlsl(std::string_view source, const wchar_t* profile, bool spirv,
                                const wchar_t* entry = L"shaderMain");
TranslatedShader translate(std::span<const uint8_t>, TranslationOptions);
struct HlslShader { std::string source; Reflection reflection; uint32_t specialization_mask = 0; };
HlslShader translate_hlsl(std::span<const uint8_t>, TranslationOptions, bool specialize = true,
                          std::string_view common_override = {});
}
