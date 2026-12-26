"""Boot instruction semantics ported from Free Riders Recompiled (GPL-3.0).
Run before register localization so operands are resolved by the post-pass.
"""
import re


def rewrite(op, args, unsupported, pc=None, guest_fences=False):
    if guest_fences and op in ('sync','lwsync','eieio'):
        order='seq_cst' if op=='sync' else 'acq_rel'
        return [f'std::atomic_thread_fence(std::memory_order_{order});']
    if op in ('stvlx','stvlx128','stvrx','stvrx128') and (m := re.fullmatch(r'v(\d+),(0|r\d+),r(\d+)',args)):
        v,a,b=m.groups()
        address=('' if a in ('0','r0') else f'ctx.{a}.u32 + ')+f'ctx.r{b}.u32'
        side='left' if op.startswith('stvlx') else 'right'
        return [f'ea = {address};',f'core::store_vector_{side}(ea, ctx.v{v});']
    if op == 'vcmpbfp128' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)', args)):
        d,a,b=m.groups()
        return [f'ctx.v{d} = core::compare_bounds(ctx.v{a}, ctx.v{b});']
    if op == 'vupkd3d128' and (m := re.fullmatch(r'v(\d+),v(\d+),(12|20)', args)):
        d,b,imm=m.groups()
        return [f'ctx.v{d} = core::unpack_half(ctx.v{b}, {4 if imm=="20" else 2});']
    if not unsupported: return None
    # Pinned word 0x1108FB11 is VMX128 on Xenon; the decoder selects a PPC405 alias.
    if (pc,op,args)==(0x82A054FC,'mullhwu.','r8,r8,r31'):
        return rewrite('vsldoi128','v8,v8,v63,12',True)
    if op=='vsldoi128' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+),(\d+)',args)):
        d,a,b,shift=m.groups()
        if not 0<=int(shift)<=15: return None
        return [f'simde_mm_store_si128((simde__m128i*)ctx.v{d}.u8, simde_mm_alignr_epi8('
                f'simde_mm_load_si128((const simde__m128i*)ctx.v{a}.u8), '
                f'simde_mm_load_si128((const simde__m128i*)ctx.v{b}.u8), {16-int(shift)}));']
    if op=='vcfpuxws128' and (m := re.fullmatch(r'v(\d+),v(\d+),(\d+)',args)):
        d,b,scale=m.groups()
        if not 0<=int(scale)<=31: return None
        return [f'ctx.v{d} = core::convert_unsigned_words(ctx.v{b}, {int(scale)});']
    if op=='vsrh' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)',args)):
        d,a,b=m.groups()
        return [f'ctx.v{d} = core::shift_right_halfwords(ctx.v{a}, ctx.v{b});']
    if op=='vrlh' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)',args)):
        d,a,b=m.groups()
        return [f'ctx.v{d} = core::rotate_halfwords(ctx.v{a}, ctx.v{b});']
    if op in ('vcmpequh.','vcmpgtsw.','vcmpgtsh.') and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)',args)):
        d=m[1]
        return rewrite(op[:-1],args,True)+[
            f'ctx.cr6.lt = (ctx.v{d}.u64[0] & ctx.v{d}.u64[1]) == UINT64_MAX;',
            'ctx.cr6.gt = 0;',
            f'ctx.cr6.eq = (ctx.v{d}.u64[0] | ctx.v{d}.u64[1]) == 0;',
            'ctx.cr6.so = 0;']
    vector_binary={'vpkswss':'packs_epi32','vpkswss128':'packs_epi32',
                   'vpkshss':'packs_epi16','vpkshss128':'packs_epi16',
                   'vcmpequh':'cmpeq_epi16','vmaxsh':'max_epi16','vminsh':'min_epi16',
                   'vcmpgtsh':'cmpgt_epi16','vcmpgtsw':'cmpgt_epi32',
                   'vsububm':'sub_epi8','vavguh':'avg_epu16',
                   'vmaxuh':'max_epu16','vminuh':'min_epu16','vaddsbs':'adds_epi8',
                   'vadduhs':'adds_epu16','vpkswus128':'packus_epi32',
                   'vminuw':'min_epu32','vsubuhs':'subs_epu16','vmaxuw':'max_epu32'}
    vector_helpers={'vaddsws':'add_signed_words','vpkuwum128':'pack_modulo_words',
                    'vslo128':'shift_left_octets','vpkuhus128':'pack_unsigned_halfwords',
                    'vsrab':'shift_right_bytes','vcmpgtuw':'compare_unsigned_words',
                    'vpkuwus128':'pack_unsigned_words'}
    if op in (*vector_binary,*vector_helpers,'vslh','vsrah') and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)',args)):
        d,a,b=m.groups()
        if op in vector_helpers:
            return [f'ctx.v{d} = core::{vector_helpers[op]}(ctx.v{a}, ctx.v{b});']
        if op in ('vslh','vsrah'):
            return [f'ctx.v{d} = core::shift_halfwords<{str(op=="vsrah").lower()}>(ctx.v{a}, ctx.v{b});']
        intrinsic=vector_binary[op]
        a,b=(b,a) if op.startswith('vpk') else (a,b)
        return [f'simde_mm_store_si128((simde__m128i*)ctx.v{d}.u8, simde_mm_{intrinsic}('
                f'simde_mm_load_si128((const simde__m128i*)ctx.v{a}.u8), simde_mm_load_si128((const simde__m128i*)ctx.v{b}.u8)));']
    if op=='vsel128' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+),v(\d+)',args)):
        d,a,b,c=m.groups()
        return [f'ctx.v{d} = core::select_vector(ctx.v{a}, ctx.v{b}, ctx.v{c});']
    if op in ('cror','crorc'):
        bit=r'(?:4\*cr([0-7])\+)?(lt|gt|eq|so)'
        if m := re.fullmatch(','.join([bit]*3),args):
            d,db,a,ab,b,bb=m.groups()
            return [f'ctx.cr{d or 0}.{db} = (ctx.cr{a or 0}.{ab} | {"!" if op=="crorc" else ""}ctx.cr{b or 0}.{bb}) & 1;']
    if op=='vspltish' and (m := re.fullmatch(r'v(\d+),(-?\d+)',args)):
        destination,value=m.groups()
        if not -16<=int(value)<=15: return None
        return [f'ctx.v{destination} = PPCVRegister'+'{.s16 = {'+', '.join([str(int(value))]*8)+'}};']
    if op=='vsubshs' and (m := re.fullmatch(r'v(\d+),v(\d+),v(\d+)',args)):
        destination,a,b=m.groups()
        return [f'simde_mm_store_si128((simde__m128i*)ctx.v{destination}.s16, simde_mm_subs_epi16('
                f'simde_mm_load_si128((const simde__m128i*)ctx.v{a}.s16), simde_mm_load_si128((const simde__m128i*)ctx.v{b}.s16)));']
    if op in ('bdzf','bdnzt') and (m := re.fullmatch(r'(?:4\*cr([0-7])\+)?(lt|gt|eq|so),(0x[0-9a-f]+)',args)):
        field,bit,target=m.groups()
        helper='counter_zero_false' if op=='bdzf' else 'counter_nonzero_true'
        condition=f'core::{helper}(ctx.ctr.u64, ctx.cr{field or 0}.{bit})'
        return [f'if ({condition}) goto loc_{int(target,16):X};']
    if op in ('bso','bns') and (m := re.fullmatch(r'(?:cr([0-7]),)?(0x[0-9a-f]+)',args)):
        field,target=m.groups()
        return [f'if ({"!" if op=="bns" else ""}ctx.cr{field or 0}.so) goto loc_{int(target,16):X};']
    if op=='eqv' and (m := re.fullmatch(r'r(\d+),r(\d+),r(\d+)',args)):
        d,a,b=m.groups()
        return [f'ctx.r{d}.u64 = ~(ctx.r{a}.u64 ^ ctx.r{b}.u64);']
    if op=='mullhwu.' and (m := re.fullmatch(r'r(\d+),r(\d+),r(\d+)',args)):
        d,a,b=m.groups()
        return [f'ctx.r{d}.u64 = uint32_t(ctx.r{a}.u16) * uint32_t(ctx.r{b}.u16);',
                f'ctx.cr0.compare<int32_t>(ctx.r{d}.s32, 0, ctx.xer);']
    if op in ('subfze','subfze.') and (m := re.fullmatch(r'r(\d+),r(\d+)',args)):
        d,a=m.groups()
        lines=[f'ctx.r{d}.u64 = core::subfze(ctx.r{a}.u64, ctx.xer.ca);']
        if op.endswith('.'): lines.append(f'ctx.cr0.compare<int32_t>(ctx.r{d}.s32, 0, ctx.xer);')
        return lines
    if op=='addme' and (m := re.fullmatch(r'r(\d+),r(\d+)',args)):
        d,a=m.groups()
        return [f'ctx.r{d}.u64 = core::addme(ctx.r{a}.u64, ctx.xer.ca);']
    if op=='addc' and (m := re.fullmatch(r'r(\d+),r(\d+),r(\d+)',args)):
        d,a,b=m.groups()
        return [f'core::addc(ctx.r{d}.u64, ctx.r{a}.u64, ctx.r{b}.u64, ctx.xer.ca);']
    if op=='stfsu' and (m := re.fullmatch(r'f(\d+),(-?\d+)\(r(\d+)\)',args)):
        f,offset,a=m.groups()
        if a=='0' or not -32768<=int(offset)<=32767: return None
        return [f'core::store_single(uint32_t(ctx.r{a}.u32 + ({offset})), ctx.f{f}.u64);',f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    if op=='sthu' and (m := re.fullmatch(r'r(\d+),(-?\d+)\(r(\d+)\)',args)):
        source,offset,a=m.groups()
        if a=='0' or not -32768<=int(offset)<=32767: return None
        return [f'PPC_STORE_U16(uint32_t(ctx.r{a}.u32 + ({offset})), ctx.r{source}.u16);',
                f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    if op in ('lhzu','lhau') and (m := re.fullmatch(r'r(\d+),(-?\d+)\(r(\d+)\)',args)):
        destination,offset,a=m.groups()
        if a=='0' or a==destination or not -32768<=int(offset)<=32767: return None
        value=f'PPC_LOAD_U16(uint32_t(ctx.r{a}.u32 + ({offset})))'
        if op=='lhau': value=f'int64_t(int16_t({value}))'
        return [f'ctx.r{destination}.u64 = {value};',
                f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    if op in ('lbzux','lhzux','lwzux','ldux','stdux','stbux','sthux') and (m := re.fullmatch(r'r(\d+),r(\d+),r(\d+)',args)):
        destination,a,b=m.groups()
        if a=='0' or (not op.startswith('st') and a==destination): return None
        width={'stbux':8,'sthux':16,'stdux':64}.get(op)
        access=(f'PPC_STORE_U{width}(uint32_t(update_address), ctx.r{destination}.u{width});' if width else
                f'ctx.r{destination}.u64 = PPC_LOAD_U{dict(lbzux=8,lhzux=16,lwzux=32,ldux=64)[op]}(uint32_t(update_address));')
        return [f'update_address = ctx.r{a}.u64 + ctx.r{b}.u64;',
                access,
                f'ctx.r{a}.u64 = update_address;']
    if op in ('lfsux','lfdux','stfdux') and (m := re.fullmatch(r'f(\d+),r(\d+),r(\d+)',args)):
        f,a,b=m.groups()
        if a=='0': return None
        access=(f'PPC_STORE_U64(uint32_t(update_address), ctx.f{f}.u64);' if op=='stfdux' else
                f'ctx.f{f}.u64 = PPC_LOAD_U64(uint32_t(update_address));' if op=='lfdux' else
                f'ctx.f{f}.u64 = core::single_to_double_bits(PPC_LOAD_U32(uint32_t(update_address)));')
        return [f'update_address = ctx.r{a}.u64 + ctx.r{b}.u64;',access,
                f'ctx.r{a}.u64 = update_address;']
    if op=='lvehx' and (m := re.fullmatch(r'v(\d+),(0|r\d+),r(\d+)',args)):
        d,a,b=m.groups()
        address=('' if a in ('0','r0') else f'ctx.{a}.u32 + ')+f'ctx.r{b}.u32'
        return [f'ea = {address};',f'ctx.v{d}.u16[7 - ((ea & 15) >> 1)] = PPC_LOAD_U16(ea & ~1u);']
    if op=='lfsu' and (m := re.fullmatch(r'f(\d+),(-?\d+)\(r(\d+)\)',args)):
        destination,offset,a=m.groups()
        if a=='0' or not -32768<=int(offset)<=32767: return None
        return [f'ctx.f{destination}.u64 = core::single_to_double_bits(PPC_LOAD_U32(uint32_t(ctx.r{a}.u32 + ({offset}))));',
                f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    if op=='lfdu' and (m := re.fullmatch(r'f(\d+),(-?\d+)\(r(\d+)\)',args)):
        destination,offset,a=m.groups()
        if a=='0' or not -32768<=int(offset)<=32767: return None
        return [f'ctx.f{destination}.u64 = PPC_LOAD_U64(uint32_t(ctx.r{a}.u32 + ({offset})));',
                f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    if op=='stfdu' and (m := re.fullmatch(r'f(\d+),(-?\d+)\(r(\d+)\)',args)):
        source,offset,a=m.groups()
        if a=='0' or not -32768<=int(offset)<=32767: return None
        return [f'PPC_STORE_U64(uint32_t(ctx.r{a}.u32 + ({offset})), ctx.f{source}.u64);',
                f'ctx.r{a}.u64 = ctx.r{a}.u64 + uint64_t(int64_t({offset}));']
    return None
