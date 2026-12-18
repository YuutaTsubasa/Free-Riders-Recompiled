"""Reject runtime accesses to registers made local by the frozen hook ABI."""
import re
import sys
from pathlib import Path

# LR/MSR stay in context; localized registers require explicit mid-asm operands.
FORBIDDEN = re.compile(r'\bctx\s*\.\s*(?:cr\w*|xer\b|ctr\b|'
                       r'r(?:0|2|11|12|1[4-9]|2[0-9]|3[01])\b|'
                       r'f(?:0|1[4-9]|2[0-9]|3[01])\b|v(?:[01]|1[4-9]|[2-9][0-9]|1[01][0-9]|12[0-7])\b)')


def violations(root):
    return [f'{p}:{n}: {line.strip()}' for p in Path(root).rglob('*')
            if p.is_file() for n, line in enumerate(p.read_text(encoding='utf-8').splitlines(), 1)
            if FORBIDDEN.search(line)]

if __name__ == '__main__':
    found = violations(sys.argv[1])
    print('\n'.join(found) if found else 'Hook ABI guard passed')
    sys.exit(bool(found))
