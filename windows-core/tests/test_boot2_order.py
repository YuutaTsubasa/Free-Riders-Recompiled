#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""BOOT2: necessary-set derivation (first use before the first race, ordered by first use, head split)."""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import boot2_order  # noqa: E402


def key(n):
    return ('%02x' % n) * 120


def line(frame, n, phase='boot', source='draw', ident=None):
    ident = ident or 'pso-%016x vs=0000000000000001/9 ps=0000000000000002/9' % n
    return 'frame=%d key=%s id=%s phase=%s source=%s\n' % (frame, key(n), ident, phase, source)


def check(value, message):
    if not value:
        raise AssertionError(message)


def main():
    lines = [
        '# comment\n',
        line(700, 5),
        line(2, 1),
        line(2, 2),
        line(650, 3, source='blit', ident='copy-41-1'),
        line(5000, 4, phase='course:1d'),  # first race at 5000
        line(4999, 6, phase='misc'),
        line(6000, 7, phase='boot'),        # after the first race: not necessary
        line(800, 1, phase='misc'),         # repeated key: keeps its first use
    ]
    out, first_race, head = boot2_order.derive(lines, movie_frame=618, head_window=40)
    check(first_race == 5000, 'first race frame')
    frames = [int(l.split()[0].split('=')[1]) for l in out[1:]]
    check(frames == [2, 2, 650, 700, 4999], 'ordered by first use, before the race only: %r' % frames)
    check(head == 3, 'head = frames before movie_frame + window: %d' % head)
    check(out[0].startswith('# sfr boot2 order v1 first_race_frame=5000 movie_frame=618 head=3 entries=5'), 'header')
    check(out[3].endswith('source=blit') and 'id=copy-41-1' in out[3], 'blit kept')
    check(all(' phase=boot ' in l for l in out[1:]), 'entries tagged boot')
    # Same key as draw and blit are different identities.
    out2, _, _ = boot2_order.derive([line(1, 9), line(1, 9, source='blit', ident='copy-1-0'), line(9, 1, phase='course:2n')], 0, 10)
    check(len(out2) == 3, 'draw and blit identities')
    for bad in ([line(1, 1)], ['frame=1 key=zz id=x phase=boot source=draw\n']):
        try:
            boot2_order.derive(bad, 0, 0)
        except ValueError:
            pass
        else:
            raise AssertionError('expected rejection')
    with tempfile.TemporaryDirectory() as d:
        err = os.path.join(d, 'err.txt')
        with open(err, 'w') as f:
            f.write('PRODUCER_FRAME frame=616 qpc_ms=1\nPRODUCER_FRAME frame=618 qpc_ms=1\nMOVIE_START player=0x1\nPRODUCER_FRAME frame=619\n')
        check(boot2_order.movie_frame_from_err(err) == 618, 'movie frame from err')
        record = os.path.join(d, 'rec.log')
        with open(record, 'w') as f:
            f.writelines(lines)
        output = os.path.join(d, 'order.log')
        check(boot2_order.main([record, output, '--err', err, '--head-window', '40']) == 0, 'cli')
        with open(output) as f:
            check(f.readline().startswith('# sfr boot2 order v1 first_race_frame=5000 movie_frame=618 head=3'), 'cli output')
    print('boot2 order tests passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
