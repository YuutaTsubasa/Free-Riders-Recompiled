#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""BOOT2: derive the necessary PSO set and its first-use order from a CORE_LIVE_PSO_RECORD log.

The necessary set is every key (draw or blit) first used before the first race, ordered by first use (frame,
then log order). The head is the part used before the opening movie is under way (frames before
movie_frame + head_window). Boot waits for the whole set (B10); head is informative, and CORE_BOOT2_HEAD=<n> brings
back the split where boot waits only for the first n and the tail compiles while the movie plays.

  boot2_order.py <pso-record.log> <output> [--err err.txt] [--movie-frame N] [--head-window N]

--err finds the movie start in the same run's stderr: the last PRODUCER_FRAME before MOVIE_START.
"""
import argparse
import re
import sys

LINE = re.compile(r'^frame=(\d+) key=([0-9a-fA-F]{240}) id=(.+?) phase=(\S+) source=(draw|blit)$')


def movie_frame_from_err(path):
    last = None
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            if line.startswith('PRODUCER_FRAME frame='):
                last = int(line.split()[1].split('=')[1])
            elif line.startswith('MOVIE_START'):
                if last is None:
                    raise ValueError('MOVIE_START before any PRODUCER_FRAME')
                return last
    raise ValueError('no MOVIE_START in ' + path)


def derive(lines, movie_frame, head_window):
    records = []
    for number, raw in enumerate(lines):
        raw = raw.rstrip('\r\n')
        if not raw or raw.startswith('#'):
            continue
        m = LINE.match(raw)
        if not m:
            raise ValueError('invalid recorder line %d' % (number + 1))
        records.append((int(m.group(1)), number, m.group(2).lower(), m.group(3), m.group(4), m.group(5)))
    races = [r[0] for r in records if any(p.startswith('course:') for p in r[4].split(','))]
    if not races:
        raise ValueError('the record has no race')
    first_race = min(races)
    seen = {}
    for frame, number, key, ident, phase, source in sorted(records):
        if frame >= first_race:
            continue
        identity = (key, source)
        if identity not in seen:
            seen[identity] = (frame, number, key, ident, source)
    ordered = sorted(seen.values())
    head = sum(1 for r in ordered if r[0] < movie_frame + head_window)
    out = ['# sfr boot2 order v1 first_race_frame=%d movie_frame=%d head=%d entries=%d' % (first_race, movie_frame, head, len(ordered))]
    for frame, _, key, ident, source in ordered:
        out.append('frame=%d key=%s id=%s phase=boot source=%s' % (frame, key, ident, source))
    return out, first_race, head


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument('record')
    parser.add_argument('output')
    parser.add_argument('--err')
    parser.add_argument('--movie-frame', type=int)
    parser.add_argument('--head-window', type=int, default=30)
    args = parser.parse_args(argv)
    if args.movie_frame is None and not args.err:
        parser.error('give --err or --movie-frame')
    movie = args.movie_frame if args.movie_frame is not None else movie_frame_from_err(args.err)
    with open(args.record, 'r', encoding='utf-8') as f:
        lines = f.readlines()
    out, first_race, head = derive(lines, movie, args.head_window)
    with open(args.output, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(out) + '\n')
    print('boot2_order first_race_frame=%d movie_frame=%d head=%d entries=%d' % (first_race, movie, head, len(out) - 1))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
