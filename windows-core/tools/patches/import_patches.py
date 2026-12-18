"""Import the live Xenia TOML; never store a second editable patch set."""
import argparse
import bisect
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
import analyse_switches
import finish_generation
import register_locals
from prepare import SHA256
from generation_paths import generation_path
from report import write_report



def parse_patches(source):
    doc = tomllib.loads(source.decode('utf-8-sig'))
    if not isinstance(doc.get('hash'), list) or not doc['hash']:
        raise ValueError('patch file must contain a nonempty hash list')
    if any(not isinstance(h, str) or len(h) != 16 or any(c not in '0123456789abcdefABCDEF' for c in h) for h in doc['hash']):
        raise ValueError('invalid Xenia module hash')
    if doc.get('title_id') != '5345084D':
        raise ValueError('unexpected title_id')
    names = set()
    groups = []
    for group in doc.get('patch', []):
        name, enabled = group.get('name'), group.get('is_enabled', False)
        if not isinstance(name, str) or not name or name in names or type(enabled) is not bool:
            raise ValueError('invalid/duplicate patch group or enabled state')
        names.add(name)
        entries = []
        for kind, values in group.items():
            if kind in ('name', 'desc', 'author', 'is_enabled'): continue
            if kind not in ('be32', 'f32') or not isinstance(values, list):
                raise ValueError(f'{name}: unsupported patch type {kind}')
            for value in values:
                if set(value) != {'address', 'value'}:
                    raise ValueError(f'{name}: unsupported entry fields')
                address, number = value['address'], value['value']
                if type(address) is not int or not 0 <= address <= 0xFFFFFFFC or address % 4:
                    raise ValueError(f'{name}: invalid aligned guest address')
                if kind == 'be32' and (type(number) is not int or not 0 <= number <= 0xFFFFFFFF):
                    raise ValueError(f'{name}: invalid be32')
                if kind == 'f32' and (type(number) not in (int, float) or not math.isfinite(number)):
                    raise ValueError(f'{name}: invalid f32')
                entries.append({'address': address, 'type': kind, 'bytes': struct.pack('>I' if kind == 'be32' else '>f', number).hex()})
        if not entries: raise ValueError(f'{name}: empty patch group')
        groups.append({'name': name, 'enabled': enabled, 'entries': entries})
    if not groups: raise ValueError('empty patch set')
    return doc['hash'], groups


def pe_sections(image):
    if image[:2] != b'MZ': raise ValueError('missing decoded PE DOS header')
    pe = struct.unpack_from('<I', image, 60)[0]
    if image[pe:pe+4] != b'PE\0\0': raise ValueError('missing PE signature')
    count, optional = struct.unpack_from('<H', image, pe+6)[0], pe+24
    if struct.unpack_from('<H', image, optional)[0] != 0x10B: raise ValueError('expected PE32')
    base = struct.unpack_from('<I', image, optional+28)[0]
    table = optional + struct.unpack_from('<H', image, pe+20)[0]
    sections = []
    for i in range(count):
        offset = table+i*40
        name = image[offset:offset+8].rstrip(b'\0').decode('ascii')
        size, rva = struct.unpack_from('<II', image, offset+8)
        flags = struct.unpack_from('<I', image, offset+36)[0]
        if rva+size > len(image): raise ValueError('section outside image')
        sections.append({'name': name, 'address': base+rva, 'size': size, 'executable': bool(flags & 0x20000000)})
    return base, sections


def module_hash_span(xex):
    # Xenia UserModule::CalculateHash hashes first..last code descriptor pages.
    security = struct.unpack_from('>I', xex, 16)[0]
    count = struct.unpack_from('>I', xex, security+0x180)[0]
    if security+0x184+count*24 > len(xex): raise ValueError('invalid XEX descriptors')
    descriptors = [struct.unpack_from('>I', xex, security+0x184+i*24)[0] for i in range(count)]
    # shortcut: pinned disc uses one 64 KiB page per descriptor; reject other layouts until supported.
    if any(d >> 4 != 1 for d in descriptors): raise ValueError('unsupported XEX descriptor layout')
    code = [i for i, d in enumerate(descriptors) if d & 15 == 1]
    if not code: raise ValueError('no XEX code pages')
    return code[0]*65536, (code[-1]+1-code[0])*65536


def page_descriptors(xex, base, image_size):
    security = struct.unpack_from('>I', xex, 16)[0]
    size, stored_size = struct.unpack_from('>II', xex, security)
    count = struct.unpack_from('>I', xex, security+0x180)[0]
    if (not count or size != 0x184+count*24 or security+size > len(xex)
            or stored_size != image_size or struct.unpack_from('>I', xex, security+0x110)[0] != base):
        raise ValueError('invalid XEX page descriptors')
    cursor, descriptors = base, []
    for i in range(count):
        offset = security+0x184+i*24
        word = struct.unpack_from('>I', xex, offset)[0]
        end = cursor+(word >> 4)*0x10000
        if not word >> 4 or word & 15 not in (1, 2, 3) or end > base+image_size:
            raise ValueError('invalid XEX page descriptor')
        descriptors.append(dict(index=i, offset=offset, word=word, address=cursor, end=end))
        cursor = end
    if cursor != base+image_size: raise ValueError('incomplete XEX page coverage')
    return descriptors


def classify(groups, image, base, sections, descriptors=()):
    functions = analyse_switches.Image(image).pdata()
    starts = sorted(functions)
    occupied = set()
    special_sites = set(register_locals.SITE_READS) | set(register_locals.OBSERVED_RESTORES)
    special_names = (set(register_locals.CLOBBERS) | set(register_locals.WRITE_THROUGH)
                     | set(finish_generation.COHERENCY) | set(finish_generation.SHADER_OBSERVERS)
                     | set(finish_generation.TEXTURE_OBSERVERS) | set(finish_generation.INPUT_HOOKS))
    errors = []
    for group in groups:
        for entry in group['entries']:
            address = entry['address']
            matches = [s for s in sections if s['address'] <= address and address+4 <= s['address']+s['size']]
            overlaps = [s for s in sections if address < s['address']+s['size'] and address+4 > s['address']]
            present = [d for d in descriptors if d['address'] <= address and address+4 <= d['end']]
            padding = (not overlaps and base <= address and address+4 <= base+len(image)
                       and image[address-base:address-base+4] == bytes(4) and len(present) == 1)
            if len(matches) != 1 and not padding:
                entry.update(section='outside sections', classification='error', original=image[address-base:address-base+4].hex(), function=None, hook=False, special=False)
                errors.append(f'{address:#x} is outside a unique PE section')
                continue
            section = matches[0] if matches else {'name': 'image padding', 'executable': False}
            entry.update(section=section['name'], classification='padding data' if padding else 'code' if section['executable'] else 'data', original=image[address-base:address-base+4].hex())
            if padding: entry['page_descriptor'] = present[0]
            index = bisect.bisect_right(starts, address)-1
            begin = starts[index] if index >= 0 and address < functions[starts[index]] else None
            entry['function'] = f'sub_{begin:08X}' if section['executable'] and begin else None
            entry['hook'] = entry['function'] in finish_generation.HOST_HOOKS
            entry['special'] = entry['function'] in special_names or bool(begin and any(begin <= s < functions[begin] for s in special_sites))
            if group['enabled']:
                if address in occupied: errors.append(f'overlapping enabled patch at {address:#x}')
                occupied.add(address)
    if errors: raise ValueError('; '.join(errors))
    return groups


def write_table(groups, output, aspect):
    entries = [e for g in groups if g['enabled'] for e in g['entries'] if e['classification'] in ('data', 'padding data')] if aspect == '32:9' else []
    lines = ['// Generated from the live Xenia TOML. Do not edit.', '#include "patches/game_patches.h"', 'namespace core {', 'std::span<const GamePatch> game_patches() {']
    if entries:
        lines += ['  static constexpr GamePatch patches[] = {']
        lines += [f'    {{0x{e["address"]:08X}, {{{", ".join("0x"+e["bytes"][i:i+2] for i in range(0,8,2))}}}}},' for e in entries]
        lines += ['  };', '  return patches;']
    else: lines += ['  return {};']
    lines += ['}', '}']
    output.write_text('\n'.join(lines)+'\n', encoding='utf-8')


def branch_continuations(groups, image):
    functions = analyse_switches.Image(image).pdata()
    fragments = {}
    for group in groups:
        if not group['enabled']: continue
        for entry in group['entries']:
            word, source = int(entry['bytes'], 16), entry['address']
            if entry['classification'] != 'code' or word >> 26 != 18 or word & 1: continue
            target = analyse_switches.branch_target(source, word)
            for begin, end in functions.items():
                if begin < target < end and not begin <= source < end:
                    # Cross-function cave tails need a callable continuation for register-flow analysis.
                    fragments[target] = {'address': target, 'size': end-target}
    return sorted(fragments.values(), key=lambda f: f['address'])


def import_set(patch_file, xex_file, image_dir, output, aspect, hash_tool, report=None):
    output = generation_path(output)
    report = report if report is not None else output/'patch-report.md'
    source, xex = patch_file.read_bytes(), xex_file.read_bytes()
    if hashlib.sha256(xex).hexdigest() != SHA256: raise ValueError('unsupported XEX fingerprint')
    hashes, groups = parse_patches(source)
    image = (image_dir/'image.bin').read_bytes()
    base, sections = pe_sections(image)
    start, length = module_hash_span(xex)
    digest = subprocess.check_output([str(hash_tool), '--hash', str(xex_file), str(image_dir/'image.bin'), str(start), str(length)], text=True).strip()
    if digest.upper() not in [h.upper() for h in hashes]: raise ValueError(f'Xenia module hash mismatch: {digest}')
    manifest = {'patch_file': patch_file.name, 'patch_sha256': hashlib.sha256(source).hexdigest(), 'xex_sha256': SHA256,
                'module_hash': digest, 'hash_offset': start, 'hash_length': length, 'aspect': aspect,
                'enabled_groups': [g['name'] for g in groups if g['enabled']] if aspect == '32:9' else [], 'groups': groups}
    try:
        classify(groups, image, base, sections, page_descriptors(xex, base, len(image)))
    except ValueError as error:
        write_report(manifest, str(error), report, output.parent)
        raise
    write_report(manifest, '', report, output.parent)
    manifest['continuations'] = branch_continuations(groups, image) if aspect == '32:9' else []
    patched = bytearray(image)
    if aspect == '32:9':
        for group in groups:
            if group['enabled']:
                for entry in group['entries']:
                    if entry['classification'] == 'code':
                        address = entry['address']-base
                        patched[address:address+4] = bytes.fromhex(entry['bytes'])
    output.mkdir(parents=True, exist_ok=True)
    (output/'code-image.bin').write_bytes(patched)
    write_table(groups, output/'game_patch_table.cpp', aspect)
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf-8')
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--patch-file', type=Path, required=True)
    parser.add_argument('--xex', type=Path, required=True)
    parser.add_argument('--image-dir', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--aspect', choices=('16:9','32:9'), required=True)
    parser.add_argument('--hash-tool', type=Path, default=ROOT/'build/tools/tools/patches/patch_codegen.exe')
    parser.add_argument('--report', type=Path, help='default: <output>/patch-report.md')
    args = parser.parse_args()
    manifest = import_set(args.patch_file, args.xex, args.image_dir, args.output, args.aspect, args.hash_tool, args.report)
    print(f'Imported {len(manifest["groups"])} groups, module hash {manifest["module_hash"]}, aspect {args.aspect}')


if __name__ == '__main__': main()
