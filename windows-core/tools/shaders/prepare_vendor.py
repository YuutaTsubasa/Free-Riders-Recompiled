"""Generate Free Riders adapters without editing the pinned vendor sources."""
import pathlib
import re
import json
import sys

vendor, output, raw = map(pathlib.Path, sys.argv[1:])
source = (vendor / 'shader_recompiler.cpp').read_text()
anchor = 'void ShaderRecompiler::recompile(const VertexFetchInstruction& instr, uint32_t address)\n{\n'
assert source.count(anchor) == 1
source = source.replace(anchor, anchor + '    if (sfr::shaders::emit_raw_fetch(*this, instr, address)) return;\n')

def replace_once(old, new):
    assert source.count(old) == 1, old
    return source.replace(old, new)

# Xenia ucode.h: the first constant uses const0, subsequent constants const1.
anchor = '            std::string regFormatted;'
source = replace_once(anchor, '''            bool relative = false;
            if (!select)
            {
                bool precedingConstant = operand == VECTOR_1 ? !instr.src1Select :
                    operand == VECTOR_2 || operand == SCALAR_0 || operand == SCALAR_1 || operand == SCALAR_CONSTANT_0 ?
                    (!instr.src1Select || !instr.src2Select) : false;
                relative = precedingConstant ? instr.const1Relative : instr.const0Relative;
            }

''' + anchor)
old = 'instr.const0Relative ? (instr.constAddressRegisterRelative ? " + a0" : " + aL") : ""'
source = replace_once(old, 'relative ? (instr.constAddressRegisterRelative ? " + a0" : " + aL") : ""')
assert source.count('assert(!instr.const0Relative && !instr.const1Relative);') == 2
source = source.replace('assert(!instr.const0Relative && !instr.const1Relative);', 'assert(!relative);')

anchor = '                auto findResult = interpolators.find(instr.vectorDest);'
source = replace_once(anchor, '''                if (instr.vectorDest >= 32 && instr.vectorDest <= 37)
                    throw std::runtime_error("unsupported memory export: eA/eM require a writable-memory binding ABI");
''' + anchor)

anchor = 'void ShaderRecompiler::recompile(const TextureFetchInstruction& instr, bool bicubic)\n{\n'
source = replace_once(anchor, anchor + '    if (sfr::shaders::emit_texture_fetch(*this, instr)) return;\n')

# Pixel loop IDs are hardware slots 16..31; count and aL are separate state.
anchor = '                    println("for (aL = 0; aL < i{}.x; aL++)", uint32_t(cfInstr.loopStart.loopId));'
source = replace_once(anchor, '''                    if (isPixelShader)
                        println("for (int sfrLoopCount = 0, aL = i{0}.y; sfrLoopCount < i{0}.x; ++sfrLoopCount, aL += i{0}.z)", uint32_t(cfInstr.loopStart.loopId));
                    else
''' + anchor)
anchor = '            case ControlFlowOpcode::LoopEnd:\n                if (simpleControlFlow)\n                {\n'
source = replace_once(anchor, anchor + '''                    if (isPixelShader && cfInstr.loopEnd.isPredicatedBreak)
                        println("if ({}p0) break;", cfInstr.loopEnd.condition ? "" : "!");
''')
# Rejected inputs must fail one translation, never terminate the host process.
source = re.sub(r'assert\(([^\n]+)\);', lambda m: 'if (!(' + m[1] + ')) throw std::runtime_error(' +
    json.dumps('XenosRecomp precondition: ' + m[1]) + ');', source)
source = source.replace('exit(1);', 'throw std::runtime_error("unsupported vertex semantic mapping");')
output.mkdir(parents=True, exist_ok=True)
(output / 'shader_recompiler.cpp').write_text(source)
common = (vendor / 'shader_common.h').read_text()
fetch = raw.read_text().replace('#include "fetch_formats.inc"', (raw.parent / 'fetch_formats.inc').read_text().rstrip())
assert ')SFR"' not in common + fetch
(output / 'shader_text.h').write_text('inline constexpr char common_hlsl[] = R"SFR(' + common +
    ')SFR";\ninline constexpr char raw_fetch_hlsl[] = R"SFR(' + fetch + ')SFR";\n')
