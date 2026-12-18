"""Compare both generated variants, accounting for instruction and ABI changes."""
import bisect
import argparse
import hashlib
import json
from pathlib import Path
import re

from import_patches import ROOT, finish_generation, write_report

FUNCTION = re.compile(r'^PPC_FUNC(?:_IMPL)?\((\w+)\) \{\n(.*?)^\}\n', re.M | re.S)


def functions(directory, selected=None):
    result = {}
    for path in directory.glob('ppc_recomp.*.cpp'):
        for match in FUNCTION.finditer(path.read_text()):
            name, body = match[1].removeprefix('__imp__'), match[2]
            if selected is None: result[name] = hashlib.sha256(body.encode()).hexdigest()
            elif name in selected: result[name] = body
    return result


def instruction_blocks(functions):
    blocks = {}
    for name, body in functions.items():
        if not name.startswith('sub_'): continue
        instructions = list(finish_generation.INSTRUCTION.finditer(body))
        for i, instruction in enumerate(instructions):
            end = instructions[i+1].start() if i+1 < len(instructions) else len(body)
            # A label before the next instruction can change when a patched branch targets it.
            block = re.sub(r'^loc_[0-9A-F]+:\n', '', body[instruction.start():end], flags=re.M)
            blocks[int(name[4:], 16)+i*4] = block
    return blocks


def compare(original, patched, entries):
    left, right = functions(original/'raw'), functions(patched/'raw')
    starts = sorted((int(name[4:], 16), name) for name in left if name.startswith('sub_'))
    addresses = [address for address, name in starts]
    expected = set()
    for entry in entries:
        index = bisect.bisect_right(addresses, entry['address'])-1
        if index >= 0: expected.add(starts[index][1])
    changed = sorted(name for name in left.keys() | right.keys() if left.get(name) != right.get(name))
    final_left, final_right = functions(original/'generated'), functions(patched/'generated')
    final_changed = sorted(name for name in final_left.keys() | final_right.keys()
                           if final_left.get(name) != final_right.get(name))
    left_blocks = instruction_blocks(functions(original/'raw', set(changed)))
    right_blocks = instruction_blocks(functions(patched/'raw', set(changed)))
    patched_addresses = {e['address'] for e in entries}
    other_instructions = sorted(address for address in left_blocks.keys() | right_blocks.keys()
                                if address not in patched_addresses and left_blocks.get(address) != right_blocks.get(address))
    return dict(raw_functions=[len(left), len(right)], raw_changed=changed,
                other_instruction_changes=[f'0x{address:08X}' for address in other_instructions],
                raw_changes_outside_original_patch_functions=sorted(set(changed)-expected),
                added=sorted(right.keys()-left.keys()), removed=sorted(left.keys()-right.keys()),
                generated_changed=final_changed,
                generated_changes_without_raw_changes=sorted(set(final_changed)-set(changed)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, default=ROOT/'build')
    args = parser.parse_args()
    original, patched = (args.build_dir/name for name in ('m14-16-9', 'm14-32-9'))
    assert all((path/'generated/complete.txt').exists() for path in (original, patched)), 'generate both variants first'
    manifest = json.loads((patched/'manifest.json').read_text())
    assert json.loads((original/'manifest.json').read_text())['patch_sha256'] == manifest['patch_sha256'], 'variant patch sources differ'
    entries = [e for g in manifest['groups'] if g['enabled'] for e in g['entries'] if e['classification'] == 'code']
    left, right = (original/'code-image.bin').read_bytes(), (patched/'code-image.bin').read_bytes()
    expected_image = bytearray(left)
    for entry in entries:
        offset = entry['address']-0x82000000
        expected_image[offset:offset+4] = bytes.fromhex(entry['bytes'])
    assert right == expected_image, 'image differs outside enabled code overlays'
    result = compare(original, patched, entries)
    registers = [json.loads((path/'register-locals.json').read_text()) for path in (original, patched)]
    result['register_flow_equal'] = {key: registers[0][key] == registers[1][key]
                                     for key in ('indirect_livein', 'indirect_ret', 'nonvolatile_ret')}
    result['patch_sha256'] = manifest['patch_sha256']
    result['generation_inputs'] = {path.name: (path/'inputs.sha256').read_text() for path in (original, patched)}
    result['code_entries'] = len(entries)
    result['image_changed_bytes'] = sum(a != b for a, b in zip(left, right))
    (patched/'comparison.json').write_text(json.dumps(result, indent=2)+'\n')
    write_report(manifest, '', patched/'patch-report.md', args.build_dir)
    print(json.dumps(result, indent=2))


if __name__ == '__main__': main()
