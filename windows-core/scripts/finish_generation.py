"""Adapt pinned XenonRecomp output, then apply upstream's register-local post-pass."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tomllib
FUNCTION = re.compile(r'PPC_FUNC_IMPL\(([^)]+)\) \{\n(.*?)^\}\n', re.M | re.S)
INSTRUCTION = re.compile(r'^\s*// ([a-z.][a-z0-9.+-]*)(?: (.*))?$', re.M)
from instruction_rewrites import rewrite
from generation_paths import generation_path
from logic_rate_rewrites import rewrite_logic_rate, verify_logic_rate_image, SITES as LOGIC_RATE_SITES
from logic_trace_rewrites import trace_copy, write_entries, PINS as LOGIC_TRACE_PINS

ROOT = Path(__file__).resolve().parents[1]
# windows-core's own copy when present, else the parent repository's bootstrap copy.
XENONRECOMP = next((p for p in (ROOT/'thirdparty/XenonRecomp', ROOT.parent/'tools/XenonRecomp') if (p/'CMakeLists.txt').exists()), ROOT/'thirdparty/XenonRecomp')
INPUT_HOOKS = tomllib.loads((ROOT/'config/recomp.toml').read_text())['input_hooks']
SCHEDULER_HOOKS = [h for h in tomllib.loads((ROOT/'config/recomp.toml').read_text())['midasm_hook'] if 'function' in h]
CAPTURE_OBSERVERS = tomllib.loads((ROOT/'config/recomp.toml').read_text())['capture_observers']
PROBE_ONLY_OBSERVERS = {'sub_' + pc for pc in (
    '824F4DC8', '824F6620', '824F9758', '824F99B8', '824FCE08', '82502CB8', '82504B88',
    '824E9368', '824F4750', '824F8038', '824F8328', '827918B0', '827AAA98', '827AD510')}
CLASSES = 'ctr,xer,cr,nonargument,nonvolatile'
HOST_HOOKS = {'sub_824F56E8', 'sub_82817B48', 'sub_824F4CF0', 'sub_824F4858', 'sub_824F6DC8', 'sub_824E65A0', 'sub_824F5288', 'sub_824F52D0', 'sub_824F8720', 'sub_824F8AD8'}
COHERENCY = {'sub_824F1C08': (0x824F1D88, 0x824F1E64,
    '2ee35adc4c4682b419c1a90fa2f0d62cb45a5328f8fa10938cd6a92a5631ac1d')}
SHADER_OBSERVERS = {
    'sub_824ED588':'f475002b8f25a0e57610f67127f77d66b13b1d029358c70516185a486217aee8',
    'sub_824ED770':'9c4e8a2411c193c2cf8d771d4a7f3e75a288332658030b2453d0357874c0c95a'}
TEXTURE_OBSERVERS = {'sub_8250E188':'379ccbb6bfd9c60b5905bba69480b15434358dd6a2618641ac508d2609bf1269'}

def install_scheduler_hooks(body, name):
    hooks = [h for h in SCHEDULER_HOOKS if h['function'] == name]
    if not hooks: return body
    # Prepared raw may contain the old pre-call wait-result hook and empty queue hooks.
    old_names = {h['name'] for h in SCHEDULER_HOOKS} | {'HelperQueueTakeMidAsmHook', 'HelperQueueTakenMidAsmHook'}
    body = re.sub(r'^\t(?:' + '|'.join(sorted(old_names)) + r')\([^\n]*\);\n', '', body, flags=re.M)
    for h in hooks:
        if 'jump_address_on_true' in h:
            arguments=', '.join('ctx.' + r for r in h.get('registers', []))
            prior=f'\tif ({h["name"]}({arguments})) goto loc_{h["jump_address_on_true"]:X};\n'
            body=body.replace(prior,'')
    instructions = list(INSTRUCTION.finditer(body))
    edits = []
    for h in hooks:
        index = (h['address'] - int(name[4:], 16)) // 4
        if index < 0 or index >= len(instructions): raise ValueError('scheduler site outside body: ' + h['name'])
        site = instructions[index]
        if site[0].strip() != '// ' + h['instruction']: raise ValueError('scheduler instruction changed: ' + h['name'])
        call = '\t' + h['name'] + '(' + ', '.join('ctx.' + r for r in h.get('registers', [])) + ')'
        # A hook with jump_address_on_true returns bool and takes that branch; the label must already be a branch target.
        call = '\tif (' + call[1:] + ') goto loc_' + format(h['jump_address_on_true'], 'X') + ';\n' if 'jump_address_on_true' in h else call + ';\n'
        if h.get('after_instruction', False):
            end = instructions[index + 1].start() if index + 1 < len(instructions) else len(body)
            label = re.search(r'^loc_[0-9A-F]+:', body[site.end():end], re.M)
            offset = site.end() + label.start() if label else end
        else:
            offset = site.end() + 1
        edits.append((offset, call))
    for offset, call in sorted(edits, reverse=True): body = body[:offset] + call + body[offset:]
    return body

def observe_capture(body, name, original=None):
    if name not in CAPTURE_OBSERVERS: return body
    original = body if original is None else original
    if hashlib.sha256(original.replace('\r\n','\n').encode()).hexdigest()!=CAPTURE_OBSERVERS[name]:
        raise ValueError('original capture observer body changed: '+name)
    if name=='sub_8243D728':
        # Completed float4 groups; explicit device bases survive ABI localization.
        anchor='\tPPC_STORE_U64(ctx.r11.u32 + 8, ctx.r9.u64);\n'
        if body.count(anchor)!=1: raise ValueError('inline constants completion changed')
        return body.replace(anchor,anchor+'#if CORE_CAPTURE_MODE\n\tcore::capture_constants(ctx.r11.u32);\n#endif\n')
    prologue='\tPPC_FUNC_PROLOGUE();\n'
    if not body.startswith(prologue) or not body.count('\treturn;\n'):
        raise ValueError('capture observer prologue/return missing: '+name)
    pc=int(name.removeprefix('sub_'),16)
    args='{'+','.join(f'ctx.r{n}.u64' for n in range(3,11))+'}'
    guard='CORE_CAPTURE_MODE >= 2' if pc in {
        0x824EB758, 0x824EB830, 0x824EB908, 0x824EB968, 0x824EB9C8, 0x824EBA20, 0x82500B38
    } else 'CORE_CAPTURE_MODE || CORE_LIVE_COMMANDS'
    entry=f'#if {guard}\n\tconst auto capture_call=core::capture_enter(0x{pc:X},uint32_t(ctx.lr),{args});\n'
    if name=='sub_824FAB08':
        raw_args='{'+','.join(f'ctx.r{n}.u32' for n in range(3,11))+'}'
        entry+=f'\tcore::capture_resolve({raw_args},ctx.f1.u64,ctx.r1.u32);\n'
    entry+='#endif\n'
    leave='' if pc in {0x82508890, 0x825084F8} else f'#if {guard}\n\tcore::capture_leave(capture_call,ctx.r3.u32);\n#endif\n'
    return body.replace(prologue,prologue+entry,1).replace('\treturn;\n',leave+'\treturn;\n')

def observe_texture_return(body, name):
    if name not in TEXTURE_OBSERVERS: return body
    prologue='\tPPC_FUNC_PROLOGUE();\n'
    if hashlib.sha256(body.replace('\r\n','\n').encode()).hexdigest()!=TEXTURE_OBSERVERS[name] or body.count('\treturn;\n')!=1 or not body.startswith(prologue):
        raise ValueError('original texture factory/return changed')
    capture='\tconst uint64_t texture_slot=uint64_t(ctx.r1.u32)+148;\n'
    capture+='\tconst uint32_t texture_output=texture_slot+4<=GuestMemory::size && guest_thread->memory->is_committed(uint32_t(texture_slot),4) ? uint32_t(core::load(uint32_t(texture_slot),4)) : 0;\n'
    return body.replace(prologue,prologue+capture,1).replace('\treturn;\n','\tcore::texture_created(ctx.r3.s32,texture_output);\n\treturn;\n')

def observe_shader_return(body, name):
    if name not in SHADER_OBSERVERS: return body
    if hashlib.sha256(body.replace('\r\n','\n').encode()).hexdigest()!=SHADER_OBSERVERS[name] or body.count('\treturn;\n')!=1:
        raise ValueError('original shader factory/return changed')
    return body.replace('\treturn;\n','\tcore::shader_created(ctx.r3.u32);\n\treturn;\n')

def replace_resource_coherency(body, name, address, original=None):
    if name not in COHERENCY: return body
    begin,end,digest=COHERENCY[name]
    # Fingerprint the original body; capture observers may already have added entry/return calls.
    original = body if original is None else original
    if hashlib.sha256(original.replace('\r\n','\n').encode()).hexdigest()!=digest:
        raise ValueError('resource coherency original body changed')
    instructions=list(INSTRUCTION.finditer(body))
    first,last=(begin-address)//4,(end-address)//4
    boundary=body.rfind(f'loc_{end:X}:',0,instructions[last].start())
    if boundary<instructions[first].start(): raise ValueError('resource coherency exit label missing')
    comments='\n'.join(item[0] for item in instructions[first:last])+'\n'
    return body[:instructions[first].start()]+'\tcore::resource_coherency(ctx.r26.u32, ctx.r23.u32, ctx.r24.u32);\n'+comments+body[boundary:]

def remove_host_hooks(text):
    # Analyze original register flows first; only replace the verified public entry points.
    return re.sub(r'^PPC_FUNC\((\w+)\) \{\n.*?^\}\n',
                  lambda m: '' if m[1] in HOST_HOOKS else
                  m[0].replace(f'PPC_FUNC({m[1]})',f'PPC_FUNC(core_original_{m[1]})',1)
                  if m[1] in INPUT_HOOKS else m[0], text, flags=re.M|re.S)

def check_generated_input_hooks(text):
    found = set()
    for name, body in re.findall(r'^PPC_FUNC\((\w+)\) \{\n(.*?)^\}\n', text.replace('\r\n','\n'), re.M|re.S):
        pin = INPUT_HOOKS.get(name)
        if isinstance(pin, dict):
            if set(pin) != {'generated_sha256'}:
                raise ValueError('unknown input hook pin format: '+name)
            if hashlib.sha256(body.encode()).hexdigest() != pin['generated_sha256']:
                raise ValueError('generated input hook original body changed: '+name)
            found.add(name)
    return found

def split_arguments(text):
    depth = 0
    for i,char in enumerate(text):
        depth += (char=='(') - (char==')')
        if char==',' and not depth: return text[:i],text[i+1:].strip()
    raise ValueError(text)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',help='worktree-local build directory')
    parser.add_argument('--input-dir',type=Path,default=ROOT/'private')
    parser.add_argument('--guest-fences',choices=('ON','OFF'),default='OFF')
    parser.add_argument('--func-census',action='store_true')
    options=parser.parse_args()
    build=generation_path(options.build)
    private=options.input_dir.resolve()
    verify_logic_rate_image(private/'image')
    raw=private/'raw'
    adapted,output=(generation_path(build/name) for name in ('adapted','generated'))
    adapted.mkdir(parents=True,exist_ok=True)
    output.mkdir(parents=True,exist_ok=True)
    config = tomllib.loads((ROOT/'config/recomp.toml').read_text())['main']
    assert all(config[flag] is False for flag in ('skip_lr','skip_msr','ctr_as_local','xer_as_local',
        'reserved_as_local','cr_as_local','non_argument_as_local','non_volatile_as_local'))
    tables={t['base']:t for t in tomllib.loads((private/'switches.toml').read_text()).get('switch',[])}
    mapping = {name:int(address,16) for address,name in re.findall(r'\{ 0x([0-9A-F]+), (\w+) \}',(raw/'ppc_func_mapping.cpp').read_text())}
    names_by_address={address:name for name,address in mapping.items()}
    unsupported = {int(pc,16):op for pc,op in re.findall(r'Unrecognized instruction at 0x([0-9A-F]+): (\S+)',(private/'recompile.log').read_text())}
    functions=0
    remaining=0
    rewritten={}
    found_logic_rate=set()
    trace_originals={}
    for path in raw.glob('*.h'):
        (output/path.name).write_text(path.read_text())

    def transform(match):
        nonlocal functions,remaining
        functions+=1
        name=match[1].removeprefix('__imp__'); body=match[2]; pc=mapping[name]
        if isinstance(INPUT_HOOKS.get(name),str) and hashlib.sha256(body.encode()).hexdigest()!=INPUT_HOOKS[name]:
            raise ValueError('input hook original body changed: '+name)
        original_body=body
        if name in LOGIC_TRACE_PINS: trace_originals[name]=original_body
        body=install_scheduler_hooks(body,name)
        body=observe_shader_return(body,name)
        body=observe_texture_return(body,name)
        body=observe_capture(body,name,original_body)
        body=replace_resource_coherency(body,name,pc,original_body)
        lines=[]; skip_switch=False; last_pc=pc; skip_code=False; indexed_update=False
        labels={int(x,16) for x in re.findall(r'^loc_([0-9A-F]+):',body,re.M)}
        external=set()
        def target_label(target):
            if target not in labels: external.add(target)
            return f'loc_{target:X}'
        for line in body.splitlines():
            if skip_switch:
                if line=='\t}': skip_switch=False
                continue
            if re.match(r'\s*switch \(',line) and last_pc in tables:
                lines.append('\tswitch (ctx.ctr.u32) {')
                for target in sorted(set(tables[last_pc]['labels'])):
                    lines.append(f'\tcase 0x{target:X}: goto {target_label(target)};')
                lines.append(f'\tdefault: core::unsupported(0x{last_pc:X},"unmapped switch target");\n\t}}')
                skip_switch=True
                continue
            instruction=INSTRUCTION.fullmatch(line)
            if instruction:
                last_pc=pc; pc+=4; skip_code=False
                op,args=instruction[1],instruction[2] or ''
                if name in COHERENCY and COHERENCY[name][0]<=last_pc<COHERENCY[name][1]:
                    lines.append(line); skip_code=True; continue
                replacement=rewrite(op,args,unsupported.get(last_pc)==op,last_pc,options.guest_fences=='ON')
                lines.append(line)
                if replacement is not None:
                    indexed_update |= any(s.startswith('update_address = ') for s in replacement)
                    lines.extend('\t'+s for s in replacement)
                    for statement in replacement:
                        if branch := re.search(r'goto loc_([0-9A-F]+);',statement): target_label(int(branch[1],16))
                    rewritten[op]=rewritten.get(op,0)+1
                    skip_code=True
                elif last_pc in unsupported:
                    remaining+=1
                    lines.append(f'\tcore::unsupported(0x{last_pc:08X}, "{unsupported[last_pc]}");')
                continue
            if skip_code and not re.match(r'^loc_[0-9A-F]+:',line): continue
            branch=re.search(r'goto loc_([0-9A-F]+);',line)
            if branch: target_label(int(branch[1],16))
            if '// ERROR' in line:
                line=f'\tcore::unsupported(0x{last_pc:X},"unresolved generated target");'
            line=line.replace('__builtin_unreachable();',f'core::unsupported(0x{last_pc:X},"unreachable generated path");')
            if '__sync_bool_compare_and_swap' in line:
                conditional=re.match(r'(\s*ctx\.\w+\.eq = )__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base \+ (.*?)\), ctx\.reserved\.s(?:32|64), __builtin_bswap(?:32|64)\((.*?)\)\);',line)
                if not conditional: raise ValueError('unmatched conditional store: '+line)
                line=f'{conditional[1]}core::store_conditional(uint32_t({conditional[3]}), {conditional[4]}, {int(conditional[2])//8});'
            reserved=re.match(r'\s*ctx\.reserved\.u(32|64) = \*\(uint(?:32|64)_t\*\)\(base \+ (.*)\);',line)
            if reserved:
                width=int(reserved[1])//8
                line=f'\tctx.reserved.u{reserved[1]} = __builtin_bswap{reserved[1]}(core::load_reserved(uint32_t({reserved[2]}), {width}));'
            if 'simde_mm_store_si128(' in line and 'base +' in line:
                args=line.strip().removeprefix('simde_mm_store_si128(').removesuffix(');')
                dest,value=split_arguments(args)
                address=re.fullmatch(r'\(simde__m128i\*\)\(base \+ (.*)\)',dest)
                if address: line=f'\tcore::store_vector(uint32_t({address[1]}), {value});'
            zero=re.match(r'\s*memset\(base \+ (.*), 0, (32|128)\);',line)
            if zero: line=f'\tcore::zero(uint32_t({zero[1]}), {zero[2]});'
            lines.append(line)
        if external:
            lines.append('\treturn;')
            for target in sorted(external):
                lines.extend([f'loc_{target:X}:',f'\t{names_by_address[target]}(ctx, base);','\treturn;'])
        if indexed_update:
            if lines[0]!='\tPPC_FUNC_PROLOGUE();': raise ValueError('indexed update requires the original leading prologue')
            lines.insert(1,'\tuint64_t update_address{};')
        if any(line.startswith('\tea = ') for line in lines) and '\tuint32_t ea{};' not in lines:
            lines.insert(1,'\tuint32_t ea{};')
        if name in LOGIC_RATE_SITES: found_logic_rate.add(name)
        body=rewrite_logic_rate('\n'.join(lines)+'\n', name, options.func_census)
        return f'PPC_FUNC({name}) {{\n'+body+'}\n'

    for path in raw.glob('*.cpp'):
        text=path.read_text()
        text=re.sub(r'^__attribute__\(\(alias.*\n','',text,flags=re.M)
        text=FUNCTION.sub(transform,text).replace('__rdtsc()','core::time_base()')
        if re.fullmatch(r'ppc_recomp\.\d+\.cpp',path.name):
            text='#include "logic_rate_guest.h"\n'+text
        assert not re.search(r'PPC_CALL_INDIRECT_FUNC\(0x[0-9A-F]+\)',text), 'known fragment tails must use their analyzed direct-call ABI'
        (adapted/path.name).write_text(text)
        if not re.fullmatch(r'ppc_recomp\.\d+\.cpp',path.name): (output/path.name).write_text(text)
    if found_logic_rate != set(LOGIC_RATE_SITES): raise ValueError('missing logic-rate original bodies')
    if set(trace_originals) != set(LOGIC_TRACE_PINS): raise ValueError('missing logic trace original bodies')
    write_entries(output/'logic_trace_entries.inc',INPUT_HOOKS)
    subprocess.run([sys.executable,str(ROOT/'scripts/register_locals.py'),str(adapted),str(output),
                    '--classes',CLASSES,'--jobs','1','--report',str(build/'register-locals.json')],check=True)
    found_hooks=set()
    traces=['#include "runtime.h"','#include "logic_rate_guest.h"','#include "logic_trace.h"']
    traces.extend(f'PPC_FUNC(core_trace_{name});' for name in LOGIC_TRACE_PINS)
    found_trace=set()
    for path in output.glob('ppc_recomp.*.cpp'):
        text=path.read_text()
        found_hooks.update(check_generated_input_hooks(text))
        for name,body in re.findall(r'^PPC_FUNC\((\w+)\) \{\n(.*?)^\}\n',text,re.M|re.S):
            if name in LOGIC_TRACE_PINS:
                traces.append(trace_copy(body,name,trace_originals[name])); found_trace.add(name)
        path.write_text(remove_host_hooks(text))
    if found_trace!=set(LOGIC_TRACE_PINS): raise ValueError('missing localized logic trace bodies')
    (output/'logic_trace_guest.cpp').write_text('\n'.join(traces)+'\n')
    if found_hooks != {name for name,pin in INPUT_HOOKS.items() if isinstance(pin,dict)}:
        raise ValueError('missing generated input hook bodies')
    exports={}
    for module,table in [('xam.xex','xam'),('xboxkrnl.exe','xboxkrnl')]:
        text=(XENONRECOMP/f'XenonUtils/xbox/{table}_table.inc').read_text()
        for ordinal,name,kind in re.findall(r'XE_EXPORT\([^,]+,\s*(0x[\da-fA-F]+|\d+),\s*(\w+),\s*(\w+)\)',text):
            exports['__imp__'+name]=(module,int(ordinal,0),kind)
    imports=list(csv.DictReader((private/'image/imports.tsv').open(),delimiter='\t'))
    wrappers=['#include "runtime.h"']
    entries=[]
    for row in imports:
        name=row['name'];module,ordinal,kind=exports[name]
        wrappers.append(f'PPC_FUNC({name}) {{ core::import(ctx,"{module}",{ordinal}); }}')
        entries.append(f'{{"{module}",{ordinal},"{name}",nullptr}},')
    (output/'import_wrappers.cpp').write_text('\n'.join(wrappers)+'\n')
    (output/'import_entries.inc').write_text('\n'.join(entries)+'\n')
    variables=list(csv.DictReader((private/'image/import_variables.tsv').open(),delimiter='\t'))
    (output/'import_variables.inc').write_text(''.join(f'{{"{v["name"]}",{v["address"]},{v["ordinal"]}}},\n' for v in variables))
    header=(private/'image/xex_header.bin').read_bytes()
    tls=None
    default_stack=None
    for n in range(struct.unpack_from('>I',header,20)[0]):
        key,value=struct.unpack_from('>II',header,24+n*8)
        if key==0x20104: tls=struct.unpack_from('>IIII',header,value)
        if key==0x20200: default_stack=value
    if not tls: raise ValueError('missing TLS template')
    if default_stack is None or not 0<default_stack<=0x100000: raise ValueError('unsupported default stack')
    slots,address,data_size,raw_size=tls
    image=(private/'image/image.bin').read_bytes()
    if not (1<=slots<=2048 and raw_size<=data_size<=65536 and 0x82000000<=address and address-0x82000000+raw_size<=len(image)):
        raise ValueError('unsupported TLS template')
    (output/'bootstrap.inc').write_text(f'constexpr uint32_t tls_raw_address=0x{address:X}, tls_raw_size={raw_size}, tls_data_size={data_size}, tls_slots={slots}, default_stack=0x{default_stack:X};\n')
    implemented=set(re.findall(r'\{"(__imp__\w+)",[^{}"]+\}',(ROOT/'src/imports.cpp').read_text()))
    report=['# Import inventory','',f'Function imports: {len(imports)} (measured).',
            f'Implemented bindings: {sum(row["name"] in implemented for row in imports)} (measured).',
            'The rest log once and stop explicitly with their name and call site.',
            'Verified unavailable services have explicit bindings; unknown signatures do not invent outputs.',
            'Terminal imports stop the host with a BOOT line.','',
            '| Module | Ordinal | Guest thunk | Import | Binding |','|---|---|---|---|---|']
    for row in imports:
        module,ordinal,_=exports[row['name']]
        report.append(f'| {module} | {ordinal} | 0x{int(row["address"]):08X} | {row["name"]} | {"implemented" if row["name"] in implemented else "unimplemented"} |')
    report+=['','## Variable imports','',f'Variable imports: {len(variables)} (measured).',
             'Loader slots are bound to local guest storage. Only the executable module/header chain and kernel version',
             'have startup values. Other slots are zero placeholders, with no GPU or device service behind them.','',
             '| Import | Guest cell | Ordinal |','|---|---|---|']
    report += [f'| {v["name"]} | 0x{int(v["address"]):08X} | {v["ordinal"]} |' for v in variables]
    (ROOT/'docs/IMPORTS.md' if private == (ROOT/'private').resolve() else build/'IMPORTS.md').write_text('\n'.join(report)+'\n',encoding='utf-8')
    sources='set(GUEST_SOURCES\n'+''.join(f'  "${{CMAKE_CURRENT_LIST_DIR}}/{p.name}"\n' for p in sorted(output.glob('*.cpp')))+')\n'
    (output/'sources.cmake').write_text(sources)
    counts={'functions':functions,'imports':len(imports),'unsupported_sites':len(unsupported),'remaining_unsupported_sites':remaining,
            'rewritten_instructions':rewritten,'localization_classes':CLASSES.split(','),
            'guest_fences':options.guest_fences,
            'before_localization_cpp_bytes':sum(p.stat().st_size for p in adapted.glob('ppc_recomp.*.cpp')),
            'after_localization_cpp_bytes':sum(p.stat().st_size for p in output.glob('ppc_recomp.*.cpp'))}
    (build/'generation.json').write_text(json.dumps(counts,indent=2))
    (output/'complete.txt').write_text('finished\n')
    print(json.dumps(counts,indent=2))

if __name__=='__main__': main()
