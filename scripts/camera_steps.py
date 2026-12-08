"""Frames where the race camera ran a step ahead, from a log made with
SFR_TEST_CAMERA_TRACE=1: the eye moves about two steps, then hardly at all.

    python scripts/camera_steps.py game.log
"""
import math
import re
import sys

frames = []
with open(sys.argv[1], errors="replace") as log:
    for line in log:
        found = re.search(r"CAMERA_FRAME (\d+) eye=(\S+) racer=", line)
        if found:
            frames.append((int(found[1]), tuple(map(float, found[2].split(",")))))
if not frames:
    sys.exit("no CAMERA_FRAME lines: was SFR_TEST_CAMERA_TRACE=1 set?")
steps = [math.dist(a[1], b[1]) for a, b in zip(frames, frames[1:])]  # steps[i]: to frames[i + 1]
ahead = [frames[i + 1][0] for i in range(1, len(steps) - 1)
         if 0.2 < steps[i - 1] < 3 and 1.7 < steps[i] / steps[i - 1] < 2.3 and steps[i + 1] < 0.35 * steps[i - 1]]
print(f"{len(frames)} race frames, camera a step ahead in {len(ahead)}: {ahead}")
