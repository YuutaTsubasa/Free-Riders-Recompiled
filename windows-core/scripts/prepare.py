"""Generate only from the pinned local XEX, with no network or reference-tree writes."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tomllib
import analyse_switches
from analyse_game import PATTERNS, find_unique_aligned
from generation_paths import generation_path

ROOT = Path(__file__).resolve().parents[1]
# windows-core's own copy when present, else the parent repository's bootstrap copy.
XENONRECOMP = next((p for p in (ROOT/'thirdparty/XenonRecomp', ROOT.parent/'tools/XenonRecomp') if (p/'CMakeLists.txt').exists()), ROOT/'thirdparty/XenonRecomp')
SHA256 = '3d58636bec9b92948f7dbe423c0aa96753349ba014194c4e62d2f809c14643a7'

def toml_value(value):
    if isinstance(value, (str, bool)): return json.dumps(value)
    if isinstance(value, int): return hex(value)
    if isinstance(value, list): return '[' + ', '.join(map(toml_value, value)) + ']'
    if isinstance(value, dict): return '{ ' + ', '.join(f'{k} = {toml_value(v)}' for k,v in value.items()) + ' }'
    raise TypeError(value)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xex', type=Path, required=True, help='verified original game XEX supplied by the developer')
    parser.add_argument('--private-dir', type=Path, default=ROOT/'build/prepared', help='build-local prepared inputs')
    parser.add_argument('--code-image', type=Path)
    parser.add_argument('--recompiler', type=Path)
    parser.add_argument('--patch-manifest', type=Path)
    args = parser.parse_args()
    source = args.xex.read_bytes()
    if hashlib.sha256(source).hexdigest() != SHA256: raise ValueError('unsupported XEX fingerprint')
    private = generation_path(args.private_dir)
    for name in ('image', 'raw'):
        generation_path(private/name)
    private.mkdir(parents=True, exist_ok=True)
    (private / 'default.xex').write_bytes(source)
    image_dir = private / 'image'
    if not (image_dir / 'complete.txt').exists():
        subprocess.run([str(ROOT/'build/tools/image_dump.exe'), str(private/'default.xex'), str(image_dir)], check=True)
    image = (args.code_image or image_dir/'image.bin').read_bytes()
    tables, rejected, count = analyse_switches.analyse(image)
    functions, unplaced = analyse_switches.table_functions(image, tables)
    (private / 'switches.toml').write_text(analyse_switches.to_toml(tables))
    (private / 'switches.json').write_text(json.dumps(analyse_switches.report(tables,rejected,count),indent=1))
    doc = tomllib.loads((ROOT/'config/recomp.toml').read_text())
    config = doc['main']
    for key, pattern in PATTERNS.items():
        found = find_unique_aligned(image[0x210000:0xACC4EC], bytes.fromhex(pattern), 0x82210000)
        if found != config[key]: raise ValueError(f'helper mismatch: {key}')
    config['functions'] += [{'address': f['address'], 'size': f['size']} for f in functions]
    if args.patch_manifest:
        config['functions'] += json.loads(args.patch_manifest.read_text())['continuations']
    config.update(file_path='default.xex', out_directory_path='raw', switch_table_file_path='switches.toml')
    text = '[main]\n' + ''.join(f'{k} = {toml_value(v)}\n' for k,v in config.items())
    for hook in doc.get('midasm_hook', []):
        text += '\n[[midasm_hook]]\n' + ''.join(f'{k} = {toml_value(v)}\n' for k,v in hook.items())
    (private/'recomp.toml').write_text(text)
    (private/'raw').mkdir(exist_ok=True)
    with (private/'recompile.log').open('w') as log:
        subprocess.run([str(args.recompiler or ROOT/'build/tools/thirdparty/XenonRecomp/XenonRecomp/XenonRecomp.exe'),
                        str(private/'recomp.toml'),str(XENONRECOMP/'XenonUtils/ppc_context.h')]
                       + ([str(args.code_image)] if args.code_image else []),
                       stdout=log,stderr=subprocess.STDOUT,check=True)
    print('Generated raw game code; measured switch tables:', len(tables), 'unplaced:', len(unplaced))

if __name__ == '__main__': main()
