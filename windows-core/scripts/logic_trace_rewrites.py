"""Pinned diagnostic copies; ordinary bodies and their direct calls stay untouched."""
import hashlib
import json
from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parents[1]
PINS = json.loads((ROOT/'config/logic_trace_pins.json').read_text())
INPUT_HOOKS=tomllib.loads((ROOT/'config/recomp.toml').read_text())['input_hooks']
# These pinned wrappers compile to leaf tail calls, so their callees own the redirection.
TAIL_WRAPPERS={'sub_'+pc for pc in ('82256878','82257460','82296950','822A15B0','822A7378','822AB150','82357D60')}
INSTRUCTION = re.compile(r'^\t// ([a-z][a-z0-9.+-]*(?: [^\n]*)?)$', re.M)

def trace_copy(body, name, original):
    pin=PINS.get(name)
    if pin is None: return ''
    if hashlib.sha256(original.replace('\r\n','\n').encode()).hexdigest()!=pin['sha256']:
        raise ValueError('logic trace original body changed: '+name)
    instructions=list(INSTRUCTION.finditer(body)); start=int(name[4:],16)
    local=set(re.findall(r'^\t(?:PPCRegister|PPCCRRegister|PPCVRegister|PPCXERRegister) (\w+)',body,re.M))
    def registers(text):
        return re.sub(r'ctx\.(\w+)',lambda m:m[1] if m[1] in local else m[0],text)
    edits=[]
    for pc,expected,operation in pin['sites']:
        index=(pc-start)//4
        if index>=len(instructions) or instructions[index][1]!=expected:
            raise ValueError(f'logic trace instruction changed: {pc:08X}')
        instruction=instructions[index]
        end=instructions[index+1].start() if index+1<len(instructions) else len(body)
        block=body[instruction.end():end]
        if operation=='speed':
            stores=list(re.finditer(r'PPC_STORE_U32\(([^,\n]+), ([^;\n]+)\);',block))
            if len(stores)!=1: raise ValueError(f'logic trace store shape changed: {pc:08X}')
            store=stores[0]; address,value=store[1],store[2]
            # Evaluate the effective address before the store; callback sees the exact binary32 values.
            replacement=('{ const uint32_t logic_trace_address=uint32_t('+address+'); '
                'const uint32_t logic_trace_old=PPC_LOAD_U32(logic_trace_address); '
                'PPC_STORE_U32(logic_trace_address, '+value+'); '
                f'core::logic_trace::speed_store(0x{pc:X},logic_trace_address,logic_trace_old,uint32_t({value})); }}')
            edits.append((instruction.end()+store.start(),instruction.end()+store.end(),replacement))
        elif operation=='ring':
            anchor='\tsub_82280570(ctx, base);\n'
            if block.count(anchor)!=1: raise ValueError('logic trace award call changed')
            offset=instruction.end()+block.index(anchor)+len(anchor)
            edits.append((offset,offset,registers('\tcore::logic_trace::ring_award(ctx.r31.u32,ctx.r30.u32);\n')))
        elif operation=='contact':
            offset=instruction.end()+1
            edits.append((offset,offset,registers('\tcore::logic_trace::contact(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.f0.f64);\n')))
        else: raise ValueError('unknown logic trace operation')
    for begin,end,replacement in sorted(edits,reverse=True): body=body[:begin]+replacement+body[end:]
    prologue='\tPPC_FUNC_PROLOGUE();\n'
    if not body.startswith(prologue): raise ValueError('logic trace prologue moved')
    entry=f'\tcore::logic_trace::Frame logic_trace_frame(0x{start:X},uint32_t(ctx.lr),ctx.r3.u32);\n'
    offset=INSTRUCTION.search(body).start()
    body=body[:offset]+entry+body[offset:]
    body=re.sub(r'\b(sub_[0-9A-F]+)\(ctx, base\);',lambda m:'core_trace_'+m[0] if m[1] in PINS and m[1] not in INPUT_HOOKS else m[0],body)
    return f'PPC_FUNC(core_trace_{name}) {{\n'+body+'}\n'

def write_entries(path,input_hooks):
    lines=[]
    for name in PINS:
        if name in TAIL_WRAPPERS: continue
        original='core_original_'+name if name in input_hooks else name
        lines.extend([f'PPC_FUNC({original});',f'PPC_FUNC(core_trace_{name});'])
    lines.append('static const core::logic_trace::Redirect logic_trace_entries[] = {')
    for name in PINS:
        if name in TAIL_WRAPPERS: continue
        original='core_original_'+name if name in input_hooks else name
        lines.append(f'{{0x{name[4:]},reinterpret_cast<void*>({original}),reinterpret_cast<void*>(core_trace_{name})}},')
    lines.append('};')
    path.write_text('\n'.join(lines)+'\n')
