"""Compare complete old/new HLSL; emitters also smoke-compile live texture fetches."""
import subprocess
import sys


def main():
    current, baseline, pack, *image = sys.argv[1:]
    outputs = []
    for executable in (current, baseline):
        result = subprocess.run(
            [executable, '--translation-output', pack, *image], capture_output=True, timeout=90
        )
        if result.returncode == 77:
            print(result.stdout.decode(errors='replace').strip())
            return 77
        if result.returncode:
            raise RuntimeError(result.stderr.decode(errors='replace'))
        if not result.stdout:
            raise RuntimeError('empty translation output')
        outputs.append(result.stdout)
    if outputs[0] != outputs[1]:
        at = next((i for i, (a, b) in enumerate(zip(*outputs)) if a != b),
                  min(map(len, outputs)))
        raise AssertionError(f'old/new HLSL differs at byte {at}')
    print(f'old/new HLSL byte-identical: {len(outputs[0])} bytes')


if __name__ == '__main__':
    sys.exit(main())
