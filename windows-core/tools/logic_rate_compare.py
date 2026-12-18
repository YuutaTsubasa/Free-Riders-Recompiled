#!/usr/bin/env python3
"""Report Time Attack differences and explicit tolerances; repeat noise is diagnostic only."""
import argparse
import bisect
import csv
import json
import math
from pathlib import Path


FIELDS = ("position", "rings", "rank", "lap_raw")
TOLERANCES = ("lap_ms", "finish_ms", "rings", "path_time_offset_ms", "cross_track_distance")


def number(row, key):
    value = float(row[key])
    if not math.isfinite(value):
        raise ValueError(f"nonfinite {key}")
    return value


def read_run(path, rate):
    if rate not in (1, 2, 3, 4):
        raise ValueError("logic rate must be 1, 2, 3 or 4")
    path = Path(path)
    if path.is_dir():
        path /= "logic.csv"
    with path.open(encoding="utf-8-sig", newline="") as source:
        lines = source.readlines()
    truncated = bool(lines and not lines[-1].endswith(("\n", "\r")))
    if truncated:
        lines.pop()  # A stopped process can leave a partial final CSV row.
    rows = list(csv.DictReader(lines))
    if not rows:
        raise ValueError(f"{path}: empty telemetry")
    if any(None in r or None in r.values() for r in rows):
        raise ValueError(f"{path}: malformed telemetry row")
    runs = {r["run"] for r in rows if int(r["race_step"]) > 0}
    if len(runs) != 1:
        raise ValueError(f"{path}: expected exactly one racing epoch, got {sorted(runs)}")
    rows = [r for r in rows if r["run"] in runs]
    if any(r["schema"] != "1" for r in rows):
        raise ValueError(f"{path}: unsupported schema")
    configs = {r["config"] for r in rows if int(r["race_step"]) > 0}
    if len(configs) != 1:
        raise ValueError(f"{path}: race configuration changed")
    invalid = [r for r in rows if r["state"] == "invalid"]
    if invalid:
        raise ValueError(f"{path}: invalid gameplay contract: {invalid[0]['reason']}")
    for r in rows:
        if int(r["phase"]) in (10, 11) and int(r["logic_rate"]) != rate:
            raise ValueError(f"{path}: requested comparison x{rate}, observed x{r['logic_rate']}")
    track = []
    for r in rows:
        if r["state"] != "advancing" or not int(r["race_step"]):
            continue
        if int(r["logic_rate"]) != rate:
            raise ValueError(f"{path}: requested comparison x{rate}, observed x{r['logic_rate']}")
        if r["valid"] != "1":
            raise ValueError(f"{path}: missing authoritative fields: {r['issue']}")
        p = {key: number(r, key) for key in ("game_ms", "x", "y", "z", "rings", "rank", "lap_raw")}
        p["race_step"] = int(r["race_step"])
        if track and (p["race_step"] != track[-1]["race_step"]+1 or
                      abs(p["game_ms"]-track[-1]["game_ms"]-1000/(60*rate)) > .001):
            raise ValueError(f"{path}: missing/non-unit step at {p['game_ms']} ms")
        track.append(p)
        if r["finished"] == "1":
            break
    if not track or track[0]["race_step"] != 1 or abs(track[0]["game_ms"]-1000/(60*rate)) > .001:
        raise ValueError(f"{path}: race start was not captured")
    finishes = [r for r in rows if r["valid"] == "1" and r["finished"] == "1"]
    lap_rows = [r for r in rows if r["valid"] == "1" and r.get("lap_times_ms")]
    lap_times = [float(v) for v in lap_rows[-1]["lap_times_ms"].split("|") if v] if lap_rows else []
    if any(not math.isfinite(v) or v < 0 for v in lap_times):
        raise ValueError(f"{path}: invalid captured lap history")
    finish = None
    if finishes:
        f = finishes[-1]
        finish = {key: number(f, key) for key in ("finish_ms", "rings", "rank")}
        finish["lap_times_ms"] = [float(v) for v in f["lap_times_ms"].split("|") if v]
        if (finish["finish_ms"] <= 0 or not finish["lap_times_ms"] or any(not math.isfinite(v) or v < 0 for v in finish["lap_times_ms"]) or
                len(finish["lap_times_ms"]) != int(f["lap_target"])):
            raise ValueError(f"{path}: incomplete authoritative lap history")
    phases = []
    for r in rows:
        phase = int(r["phase"])
        if phase >= 10 and (not phases or phase != phases[-1]["phase"]):
            time = number(r, "timeline_ms")
            if phase == 10 and not phases:
                expected_step = 0 if r["state"] == "paused" else 1
                if (r["state"] not in ("paused", "advancing") or int(r["step"]) != expected_step or
                        abs(time+5000-expected_step*1000/(60*rate)) > .001):
                    raise ValueError(f"{path}: countdown entry was not captured")
                time = -5000.0  # The validated countdown starts at exactly 5000 ms at every rate.
            if phases and time < phases[-1]["game_ms"]-1e-6:
                raise ValueError(f"{path}: phase game time moved backwards")
            phases.append({"phase": phase, "game_ms": time})
    warnings = ["discarded unterminated final CSV row"] if truncated else []
    # A run that falls behind real time behaves differently, so it says nothing about the logic.
    running = [r for r in rows if r["phase"] == "11"]
    behind = (number(running[-1], "wall_s")-number(running[0], "wall_s")-
              (number(running[-1], "game_ms")-number(running[0], "game_ms"))/1000) if running else 0.0
    if behind > .05:
        warnings.append(f"fell {behind:.2f} s behind real time; not a valid measurement")
    return {"path": str(path), "rate": rate, "config": configs.pop(), "track": track,
            "times": [r["game_ms"] for r in track], "finish": finish, "phases": phases,
            "lap_times_ms": lap_times,
            "warnings": warnings,
            "wall_s": number(rows[-1], "wall_s")-number(rows[0], "wall_s")}


def sample(run, time):
    index = bisect.bisect_right(run["times"], time+1e-7)-1
    if index < 0:
        return None
    row = run["track"][index]
    value = dict(row)
    if index+1 < len(run["track"]):
        next_row = run["track"][index+1]
        fraction = (time-row["game_ms"])/(next_row["game_ms"]-row["game_ms"])
        for axis in ("x", "y", "z"):
            value[axis] += fraction*(next_row[axis]-row[axis])
    return value


def difference(left, right):
    values = {key: abs(left[key]-right[key]) for key in FIELDS if key != "position"}
    values["position"] = math.dist([left[k] for k in ("x", "y", "z")], [right[k] for k in ("x", "y", "z")])
    return values


def compare_track(left, right, thresholds=None):
    maxima = dict.fromkeys(FIELDS, 0.0)
    first = None
    count = 0
    end = min(left["times"][-1], right["times"][-1])
    for a in left["track"]:
        time = a["game_ms"]
        if time > end+1e-7:
            break
        b = sample(right, time)
        if b is None:
            continue
        delta = difference(a, b)
        count += 1
        for key, value in delta.items():
            maxima[key] = max(maxima[key], value)
        bad = {key: value for key, value in delta.items() if thresholds is not None and value > thresholds[key]}
        if bad and first is None:
            first = {"game_ms": time, "differences": bad,
                     "left": {k: a[k] for k in ("x", "y", "z", "rings", "rank", "lap_raw")},
                     "right": {k: b[k] for k in ("x", "y", "z", "rings", "rank", "lap_raw")}}
    return {"samples": count, "through_game_ms": end, "maxima": maxima, "first_divergence": first}


def path_sections(run):
    sections = {}
    occurrences = {}
    previous = None
    for row in run["track"]:
        lap = row["lap_raw"]
        if lap != previous:
            occurrences[lap] = occurrences.get(lap, 0)+1
            key = (lap, occurrences[lap])
            sections[key] = []
        sections[key].append(row)
        previous = lap
    return sections


def project_path(source, target):
    """Ordered nearest-segment projection, without a game-time search window."""
    if len(target) < 2:
        return []
    points = [tuple(r[k] for k in ("x", "y", "z")) for r in target]
    segments = [tuple(b-a for a, b in zip(p, q)) for p, q in zip(points, points[1:])]
    lengths2 = [sum(v*v for v in d) for d in segments]
    distance = [0.0]
    for v in lengths2:
        distance.append(distance[-1]+math.sqrt(v))
    source_distance = [0.0]
    for a, b in zip(source, source[1:]):
        source_distance.append(source_distance[-1]+math.dist([a[k] for k in ("x", "y", "z")],
                                                            [b[k] for k in ("x", "y", "z")]))
    matches = [None]*len(source)
    pending = [(0, len(source), 0.0, float(len(segments)))]
    # Midpoint anchors constrain both halves to path order; a crossing cannot swap laps or reverse progress.
    while pending:
        begin, end, low, high = pending.pop()
        if begin == end:
            continue
        middle = (begin+end)//2
        row = source[middle]
        point = tuple(row[k] for k in ("x", "y", "z"))
        expected = source_distance[middle]/source_distance[-1]*distance[-1] if source_distance[-1] else 0.0
        best = None
        for i in range(min(int(low), len(segments)-1), min(int(high)+1, len(segments))):
            delta, length2 = segments[i], lengths2[i]
            raw = sum((v-p)*d for v, p, d in zip(point, points[i], delta))/length2 if length2 else 0.0
            fraction = max(max(0.0, low-i), min(min(1.0, high-i), raw))
            position = tuple(p+fraction*d for p, d in zip(points[i], delta))
            separation2 = sum((v-p)**2 for v, p in zip(point, position))
            progress_error = abs(distance[i]+fraction*math.sqrt(length2)-expected)
            if (best is None or separation2 < best[0]-1e-12 or
                    (abs(separation2-best[0]) <= 1e-12 and progress_error < best[1])):
                best = (separation2, progress_error, i, fraction, position, raw)
        separation2, _, i, fraction, position, raw = best
        cursor = i+fraction
        matched_ms = target[i]["game_ms"]+fraction*(target[i+1]["game_ms"]-target[i]["game_ms"])
        outside = (i == 0 and raw < 0) or (i == len(segments)-1 and raw > 1)
        matches[middle] = {"source_game_ms": row["game_ms"], "matched_game_ms": matched_ms,
                           "time_offset_ms": matched_ms-row["game_ms"],
                           "cross_track_distance": math.sqrt(separation2), "source_position": point,
                           "matched_position": position, "outside_path_extent": outside,
                           "stationary_segment": lengths2[i] == 0}
        pending.append((begin, middle, low, cursor))
        pending.append((middle+1, end, cursor, high))
    return matches


def compare_path(left, right):
    sections = [path_sections(r) for r in (left, right)]
    result = {"matched_samples": 0, "outside_path_extent_samples": 0, "stationary_samples": 0,
              "max_cross_track_distance": None, "max_abs_time_offset_ms": None,
              "min_time_offset_ms": None, "max_time_offset_ms": None,
              "largest_cross_track": None, "largest_time_offset": None, "unmatched_sections": []}
    for direction, (a, b) in enumerate((sections, sections[::-1])):
        for key, source in a.items():
            target = b.get(key, [])
            if len(target) < 2:
                result["unmatched_sections"].append({"direction": "left_to_right" if direction == 0 else "right_to_left",
                                                      "lap_raw": key[0], "occurrence": key[1], "samples": len(source)})
                continue
            for match in project_path(source, target):
                if match.pop("outside_path_extent"):
                    result["outside_path_extent_samples"] += 1
                    continue
                result["matched_samples"] += 1
                match.update(lap_raw=key[0], occurrence=key[1], direction="left_to_right" if direction == 0 else "right_to_left")
                # Both directions report right arrival minus left arrival: negative means the right run leads.
                if direction:
                    match["time_offset_ms"] *= -1
                value = match["cross_track_distance"]
                if result["max_cross_track_distance"] is None or value > result["max_cross_track_distance"]:
                    result["max_cross_track_distance"] = value
                    result["largest_cross_track"] = match
                if match["stationary_segment"]:
                    result["stationary_samples"] += 1
                    continue  # A stopped position has no unique arrival time.
                offset = match["time_offset_ms"]
                if result["max_abs_time_offset_ms"] is None or abs(offset) > result["max_abs_time_offset_ms"]:
                    result["max_abs_time_offset_ms"] = abs(offset)
                    result["largest_time_offset"] = match
                result["min_time_offset_ms"] = offset if result["min_time_offset_ms"] is None else min(result["min_time_offset_ms"], offset)
                result["max_time_offset_ms"] = offset if result["max_time_offset_ms"] is None else max(result["max_time_offset_ms"], offset)
    return result


def tolerance_figures(left, right, path, tolerances):
    def figure(observed, name):
        limit = tolerances[name]
        available = observed is not None and limit is not None
        return {"observed": observed, "tolerance": limit,
                "excess": max(0.0, observed-limit) if available else None,
                "within_tolerance": observed <= limit if available else None}
    values = result_differences(left, right)
    laps = [r.get("lap_times_ms", r["finish"]["lap_times_ms"] if r["finish"] else []) for r in (left, right)]
    return {"per_lap_ms": [{"lap": i+1, "left_ms": a, "right_ms": b, **figure(abs(a-b), "lap_ms")}
                            for i, (a, b) in enumerate(zip(*laps))],
            "finish_ms": figure(values["finish_ms"] if values else None, "finish_ms"),
            "rings": figure(values["rings"] if values else None, "rings"),
            "path_time_offset_ms": figure(path["max_abs_time_offset_ms"], "path_time_offset_ms"),
            "cross_track_distance": figure(path["max_cross_track_distance"], "cross_track_distance")}


def result_differences(left, right):
    if left["finish"] is None or right["finish"] is None:
        return None
    a, b = left["finish"], right["finish"]
    if len(a["lap_times_ms"]) != len(b["lap_times_ms"]):
        raise ValueError("lap counts differ")
    values = {key: abs(a[key]-b[key]) for key in ("finish_ms", "rings", "rank")}
    values.update({f"lap_{i+1}_ms": abs(x-y) for i, (x, y) in enumerate(zip(a["lap_times_ms"], b["lap_times_ms"]))})
    return values


def compare_phases(left, right, noise=None):
    sequence_matches = [p["phase"] for p in left["phases"]] == [p["phase"] for p in right["phases"]]
    differences = []
    first = None
    for i in range(max(len(left["phases"]), len(right["phases"]))):
        a = left["phases"][i] if i < len(left["phases"]) else None
        b = right["phases"][i] if i < len(right["phases"]) else None
        if a is None or b is None or a["phase"] != b["phase"]:
            if noise is not None and first is None:
                first = {"game_ms": min(p["game_ms"] for p in (a, b) if p is not None),
                         "differences": {"phase_sequence": {"left": a, "right": b}}}
            break
        delta = abs(a["game_ms"]-b["game_ms"])
        differences.append({"phase": a["phase"], "delta_ms": delta})
        if noise is not None and i < len(noise["differences"]) and delta > max(noise["differences"][i]["delta_ms"], 1e-6) and first is None:
            first = {"game_ms": min(a["game_ms"], b["game_ms"]),
                     "differences": {"phase_time_ms": delta, "phase": a["phase"]}}
    return {"sequence_matches": sequence_matches, "differences": differences, "first_divergence": first}


def compare(x1, accelerated, tolerances=None):
    if len(x1) != 2 or len(accelerated) != 2:
        raise ValueError("each rate requires two runs")
    rate = accelerated[0]["rate"]
    if any(r["rate"] != 1 for r in x1) or rate not in (2, 3, 4) or any(r["rate"] != rate for r in accelerated):
        raise ValueError("expected two x1 baselines and two runs at the same x2, x3 or x4 rate")
    if len({r["config"] for r in x1+accelerated}) != 1:
        raise ValueError("race configurations differ")
    tolerances = dict.fromkeys(TOLERANCES) | (tolerances or {})
    if any(k not in TOLERANCES or (v is not None and (not math.isfinite(v) or v < 0)) for k, v in tolerances.items()):
        raise ValueError("Time Attack tolerances must be finite nonnegative figures")
    baseline = compare_track(*x1)
    baseline["path"] = compare_path(*x1)
    baseline["results"] = result_differences(*x1)
    baseline["phases"] = compare_phases(*x1)
    thresholds = {key: max(value, 1e-6 if key == "position" else 0) for key, value in baseline["maxima"].items()}
    baseline["thresholds"] = thresholds
    complete = all(r["finish"] is not None for r in x1+accelerated)
    incomplete = [{"path": r["path"], "reason": "no authoritative finish; first_divergence covers captured game time only"}
                  for r in x1+accelerated if r["finish"] is None]
    comparisons = []
    for run in accelerated:
        result = compare_track(x1[0], run, thresholds)
        result["path"] = compare_path(x1[0], run)
        result["time_attack_figures"] = tolerance_figures(x1[0], run, result["path"], tolerances)
        result["run"] = run["path"]
        result["results"] = result_differences(x1[0], run)
        result["result_divergences"] = {}
        if baseline["results"] is not None and result["results"] is not None:
            result["result_divergences"] = {k: v for k, v in result["results"].items()
                                            if v > max(baseline["results"][k], 1e-6 if k.endswith("ms") else 0)}
        events = [result["first_divergence"]] if result["first_divergence"] else []
        result["phases"] = compare_phases(x1[0], run, baseline["phases"])
        if result["phases"]["first_divergence"]:
            events.append(result["phases"]["first_divergence"])
        for key, delta in result["result_divergences"].items():
            time = min(x1[0]["finish"]["finish_ms"], run["finish"]["finish_ms"])
            if key.startswith("lap_"):
                count = int(key.split("_")[1])
                time = min(sum(x1[0]["finish"]["lap_times_ms"][:count]), sum(run["finish"]["lap_times_ms"][:count]))
            events.append({"game_ms": time, "differences": {key: delta}})
        result["first_divergence"] = min(events, key=lambda event: event["game_ms"]) if events else None
        result["phase_changes"] = run["phases"]
        comparisons.append(result)
    figures = [figure for r in comparisons for key, value in r["time_attack_figures"].items()
               for figure in ((value or []) if key == "per_lap_ms" else [value])]
    assessed = all(v["within_tolerance"] is not None for v in figures)
    exceeded = any(v["within_tolerance"] is False for v in figures)
    status = "outside_time_attack_tolerances" if exceeded else "within_time_attack_tolerances" if assessed else "reported"
    if not complete or not baseline["phases"]["sequence_matches"]:
        status = "incomplete"
    elif any(not r["phases"]["sequence_matches"] or r["path"]["unmatched_sections"] for r in comparisons):
        status = "reported" if not exceeded else status
    repeat = compare_track(*accelerated)
    repeat["path"] = compare_path(*accelerated)
    return {"status": status, "time_attack_tolerances": tolerances,
            "incomplete_runs": incomplete,
            "noise_x1_vs_x1": baseline, "x1_phase_changes": [r["phases"] for r in x1],
            f"x{rate}_vs_x1": comparisons, f"x{rate}_vs_x{rate}": repeat,
            "runs": [dict({k: r[k] for k in ("path", "rate", "finish", "wall_s")}, warnings=r.get("warnings", [])) for r in x1+accelerated],
            "method": "Time Attack only. Explicit tolerance figures are separate from observed repeat noise; unspecified tolerances are null and cannot pass. Path figures use symmetric nearest-segment projection within matching lap occurrences, constrained to monotone path order by midpoint anchors; geometric ties use relative travelled distance. No equal-time or fixed-time-window matching for path figures. Negative time offset means the right run reaches the matched position earlier. Outside-extent endpoint samples and stationary arrival times are counted separately. Equal-time maxima, first_divergence and result_divergences remain diagnostics against x1 repeat noise, not acceptance criteria. Two repeats are not a confidence bound. Grand Prix requires AI/attack/rank/finish/crash behavior review, not these tolerances."}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x1", nargs=2, required=True, metavar=("FIRST", "REPEAT"))
    selection = parser.add_mutually_exclusive_group(required=True)
    for rate in (2, 3, 4):
        selection.add_argument(f"--x{rate}", nargs=2, metavar=("FIRST", "REPEAT"))
    parser.add_argument("--output", type=Path)
    for name in TOLERANCES:
        parser.add_argument("--ta-"+name.replace("_", "-"), type=float,
                            help="explicit Time Attack tolerance; omitted means reported without acceptance")
    args = parser.parse_args()
    rate = next(k for k in (2, 3, 4) if getattr(args, f"x{k}") is not None)
    try:
        report = compare([read_run(p, 1) for p in args.x1], [read_run(p, rate) for p in getattr(args, f"x{rate}")],
                         {name: getattr(args, "ta_"+name) for name in TOLERANCES})
    except (OSError, ValueError, KeyError) as error:
        parser.exit(2, f"telemetry rejected: {error}\n")
    print("Time Attack tolerances (null = not set):", json.dumps(report["time_attack_tolerances"], sort_keys=True))
    print("x1 vs x1 noise (diagnostic only):", json.dumps(report["noise_x1_vs_x1"], sort_keys=True))
    for result in report[f"x{rate}_vs_x1"]:
        print(f"{result['run']}: first divergence = {json.dumps(result['first_divergence'], sort_keys=True)}")
        print("  final/lap differences:", json.dumps(result["results"], sort_keys=True))
        print("  result divergences:", json.dumps(result["result_divergences"], sort_keys=True))
        print("  Time Attack figures:", json.dumps(result["time_attack_figures"], sort_keys=True))
        print("  matched path:", json.dumps(result["path"], sort_keys=True))
    print("status:", report["status"])
    for run in report["incomplete_runs"]:
        print(f"incomplete: {run['path']}: {run['reason']}")
    for run in report["runs"]:
        for warning in run["warnings"]:
            print(f"warning: {run['path']}: {warning}")
    if args.output:
        args.output.write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    return 2 if report["status"] == "incomplete" else 1 if report["status"] == "outside_time_attack_tolerances" else 0


if __name__ == "__main__":
    raise SystemExit(main())
