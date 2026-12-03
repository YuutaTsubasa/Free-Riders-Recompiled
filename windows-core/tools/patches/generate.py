"""Import on every build; regenerate one isolated aspect variant when inputs change."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

import import_patches as patches
from generation_paths import generation_path

ROOT = patches.ROOT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aspect', choices=('16:9', '32:9'), required=True)
    parser.add_argument('--patch-file', type=Path, required=True)
    parser.add_argument('--input-dir', type=Path, default=ROOT/'private')
    parser.add_argument('--xex', type=Path)
    parser.add_argument('--build-dir', type=Path)
    parser.add_argument('--guest-fences', choices=('ON', 'OFF'), default='OFF')
    parser.add_argument('--func-census', action='store_true')
    parser.add_argument('--tool', type=Path, default=ROOT/'build/tools/tools/patches/patch_codegen.exe')
    args = parser.parse_args()
    private = generation_path(args.build_dir or ROOT/'build'/('m14-'+args.aspect.replace(':', '-')))
    for name in ('image', 'raw', 'adapted', 'generated'):
        generation_path(private/name)
    xex = args.xex or args.input_dir/'default.xex'
    private.mkdir(parents=True, exist_ok=True)
    # Keep the original decoded image for validation; only runtime/codegen use the overlay.
    manifest = patches.import_set(args.patch_file, xex, args.input_dir/'image', private, args.aspect, args.tool)
    inputs = [ROOT/'config/recomp.toml', ROOT/'config/logic_trace_pins.json', args.tool, *sorted((ROOT/'scripts').glob('*.py')),
              *(ROOT/'tools/patches'/name for name in ('generate.py', 'import_patches.py'))]
    digest = hashlib.sha256(json.dumps(manifest, sort_keys=True).encode())
    digest.update(args.guest_fences.encode())
    if args.func_census: digest.update(b'CORE_FUNC_CENSUS')
    for path in inputs:
        digest.update(path.read_bytes())
    stamp = private/'inputs.sha256'
    fingerprint = digest.hexdigest()
    if stamp.exists() and stamp.read_text() == fingerprint and (private/'generated/complete.txt').exists():
        print(f'M14 {args.aspect}: live patch verified; generated tree current')
        return
    (private/'generated/complete.txt').unlink(missing_ok=True)
    for name in ('raw', 'adapted', 'generated'):
        for path in (private/name).glob('ppc_recomp.*.cpp'): path.unlink()
    image_dir = private/'image'
    image_dir.mkdir(exist_ok=True)
    for source in (args.input_dir/'image').iterdir():
        if source.is_file(): shutil.copyfile(source, image_dir/source.name)
    subprocess.run([sys.executable, str(ROOT/'scripts/prepare.py'), '--xex', str(xex),
                    '--private-dir', str(private), '--code-image', str(private/'code-image.bin'),
                    '--recompiler', str(args.tool), '--patch-manifest', str(private/'manifest.json')], check=True)
    shutil.copyfile(private/'code-image.bin', image_dir/'image.bin')
    subprocess.run([sys.executable, str(ROOT/'scripts/finish_generation.py'), str(private),
                    '--input-dir', str(private), '--guest-fences', args.guest_fences,
                    *(['--func-census'] if args.func_census else [])], check=True)
    shutil.copyfile(private/'manifest.json', private/'generated/patch_manifest.json')
    stamp.write_text(fingerprint)


if __name__ == '__main__': main()
