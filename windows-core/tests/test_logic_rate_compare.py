import csv
import importlib.util
import io
import math
import struct
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("logic_rate_compare", ROOT / "tools/logic_rate_compare.py")
compare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compare)


def run(rate=1, offset=0):
    track = [{"game_ms": i*1000/(60*rate), "race_step": i, "x": i/rate+offset,
              "y": 0, "z": 0, "rings": 3, "rank": 1, "lap_raw": 1} for i in range(1, 61*rate)]
    return {"path": f"x{rate}", "rate": rate, "config": "same", "track": track,
            "times": [r["game_ms"] for r in track], "phases": [{"phase": 10, "game_ms": -5000}],
            "finish": {"finish_ms": 1000, "rings": 3, "rank": 1, "lap_times_ms": [1000]}, "wall_s": 1}


class LogicRateCompareTest(unittest.TestCase):
    def test_rate_alignment_and_noise(self):
        for rate in (2, 3, 4):
            with self.subTest(rate=rate):
                result = compare.compare([run(), run(offset=.25)], [run(rate, .2), run(rate)])
                self.assertEqual(result["status"], "reported")
                self.assertAlmostEqual(result["noise_x1_vs_x1"]["maxima"]["position"], .25)
                self.assertEqual(len(result[f"x{rate}_vs_x1"]), 2)
                self.assertAlmostEqual(result[f"x{rate}_vs_x{rate}"]["maxima"]["position"], .2)
                self.assertIsNone(result[f"x{rate}_vs_x1"][0]["first_divergence"])

    def test_cli_selects_repeated_rate_and_retains_x2_keys(self):
        for rate in (2, 3, 4):
            with self.subTest(rate=rate), patch.object(sys, "argv", ["compare", "--x1", "a", "b", f"--x{rate}", "c", "d"]), \
                    patch.object(compare, "read_run", side_effect=lambda path, k: run(k)) as reader, \
                    patch("sys.stdout", new_callable=io.StringIO):
                self.assertEqual(compare.main(), 0)
                self.assertEqual([call.args[1] for call in reader.call_args_list], [1, 1, rate, rate])

    def test_rate_selection_rejects_unsupported_or_mixed_runs(self):
        for rate in (0, 5):
            with self.assertRaisesRegex(ValueError, "logic rate"):
                compare.read_run("unused.csv", rate)
        for baseline, repeated in (([run(2), run()], [run(3), run(3)]),
                                   ([run(), run()], [run(3), run(4)]),
                                   ([run(), run()], [run(5), run(5)])):
            with self.assertRaisesRegex(ValueError, "same x2, x3 or x4"):
                compare.compare(baseline, repeated)

    def test_first_divergence_is_game_time(self):
        altered = run(2)
        altered["track"][19]["x"] += 1
        altered["wall_s"] = 999
        result = compare.compare([run(), run()], [altered, run(2)])
        first = result["x2_vs_x1"][0]["first_divergence"]
        self.assertEqual(result["status"], "reported")
        self.assertAlmostEqual(first["game_ms"], 1000/6)
        self.assertEqual(set(first["differences"]), {"position"})

    def test_results_and_incomplete_are_not_success(self):
        altered = run(2)
        altered["finish"]["lap_times_ms"] = [1001]
        result = compare.compare([run(), run()], [altered, run(2)])
        self.assertEqual(result["status"], "reported")
        self.assertEqual(result["x2_vs_x1"][0]["time_attack_figures"]["per_lap_ms"][0]["observed"], 1)
        altered["finish"] = None
        self.assertEqual(compare.compare([run(), run()], [altered, run(2)])["status"], "incomplete")

    def test_unfinished_run_retains_first_divergence_and_explanation(self):
        altered = run(2)
        altered["track"][19]["x"] += 1
        altered["finish"] = None
        result = compare.compare([run(), run()], [altered, run(2)])
        self.assertEqual(result["status"], "incomplete")
        self.assertAlmostEqual(result["x2_vs_x1"][0]["first_divergence"]["game_ms"], 1000/6)
        self.assertIsNone(result["x2_vs_x1"][0]["results"])
        self.assertEqual(result["incomplete_runs"][0]["path"], "x2")
        self.assertIn("no authoritative finish", result["incomplete_runs"][0]["reason"])

    def test_phase_exit_finish_and_truncated_run_fixture(self):
        row = {"schema": "1", "run": "1", "logic_rate": "1", "step": "301", "race_step": "1", "phase": "11",
               "state": "advancing", "reason": "unit_step", "valid": "1", "issue": "ok", "game_ms": "16.666666667",
               "timeline_ms": "16.666666667", "x": "1", "y": "2", "z": "3", "rings": "4", "rank": "1",
               "lap_raw": "1", "lap_target": "1", "finished": "0", "finish_ms": "", "lap_times_ms": "",
               "config": "same", "wall_s": "1"}
        out = io.StringIO()
        writer = csv.DictWriter(out, fieldnames=row)
        writer.writeheader(); writer.writerow(row)
        unfinished = out.getvalue()
        writer.writerow(dict(row, phase="12", state="outside", reason="left_running_phase", lap_raw="2",
                             finished="1", finish_ms="33.333333334", lap_times_ms="33.333333334",
                             game_ms="33.333333334", timeline_ms="33.333333334"))
        with patch.object(Path, "open", return_value=io.StringIO(out.getvalue())):
            result = compare.read_run("logic.csv", 1)
        self.assertAlmostEqual(result["finish"]["finish_ms"], 33.333333334)
        self.assertEqual(result["phases"][-1]["phase"], 12)
        self.assertEqual(len(result["track"]), 1)
        # x1a-r1 was stopped at present and its last buffered row had no newline.
        with patch.object(Path, "open", return_value=io.StringIO(unfinished+"1,1,1,302,2,11,advancing")):
            result = compare.read_run("logic.csv", 1)
        self.assertIsNone(result["finish"])
        self.assertEqual(len(result["track"]), 1)
        self.assertEqual(result["warnings"], ["discarded unterminated final CSV row"])

    def test_phase_sequence_and_time_are_compared(self):
        altered = run(2)
        altered["phases"][0]["game_ms"] = -4999
        result = compare.compare([run(), run()], [altered, run(2)])
        self.assertEqual(result["status"], "reported")
        self.assertEqual(result["x2_vs_x1"][0]["first_divergence"]["game_ms"], -5000)
        altered["phases"][0]["phase"] = 11
        self.assertEqual(compare.compare([run(), run()], [altered, run(2)])["status"], "reported")

    def test_explicit_tolerances_are_reported_and_not_derived_from_noise(self):
        altered = run(2)
        altered["finish"].update(finish_ms=1003, rings=5, lap_times_ms=[1002])
        limits = dict(lap_ms=1, finish_ms=4, rings=1, path_time_offset_ms=5, cross_track_distance=.1)
        result = compare.compare([run(), run()], [altered, run(2)], limits)
        figures = result["x2_vs_x1"][0]["time_attack_figures"]
        self.assertEqual(result["time_attack_tolerances"], limits)
        self.assertEqual(result["status"], "outside_time_attack_tolerances")
        self.assertEqual(figures["per_lap_ms"][0]["excess"], 1)
        self.assertEqual(figures["rings"]["excess"], 1)
        self.assertTrue(figures["finish_ms"]["within_tolerance"])
        self.assertEqual(compare.compare([run(), run()], [run(2), run(2)], limits)["status"], "within_time_attack_tolerances")
        for limit in (-1, float("nan"), float("inf")):
            with self.assertRaisesRegex(ValueError, "tolerances"):
                compare.compare([run(), run()], [run(2), run(2)], {"rings": limit})

    def test_path_projection_separates_lead_from_cross_track_gap(self):
        left, right = run(), run(2, .3)
        for row in right["track"]:
            row["y"] = 1.25
        result = compare.compare_path(left, right)
        self.assertAlmostEqual(result["max_cross_track_distance"], 1.25)
        self.assertAlmostEqual(result["min_time_offset_ms"], -5)
        self.assertAlmostEqual(result["max_time_offset_ms"], -5)
        self.assertGreater(result["outside_path_extent_samples"], 0)

    def test_curved_path_same_geometry_at_different_speed_and_repeated_laps(self):
        left, right = run(), run(2)
        def path(rate):
            rows = []
            for lap in (1, 2):
                for i in range(81*rate):
                    progress = i/(80*rate)
                    angle = progress*4*math.pi  # Two overlapping loops inside each lap.
                    rows.append({"x": math.sin(angle), "y": 0, "z": math.cos(angle), "lap_raw": lap,
                                 "game_ms": (lap-1)*10000+progress*10000-(lap*525 if rate == 2 else 0)})
            return rows
        left["track"], right["track"] = path(1), path(2)
        result = compare.compare_path(left, right)
        self.assertLess(result["max_cross_track_distance"], .004)
        self.assertAlmostEqual(result["min_time_offset_ms"], -1050, delta=.001)
        self.assertAlmostEqual(result["max_time_offset_ms"], -525, delta=.001)
        self.assertEqual(result["unmatched_sections"], [])

    def test_path_reports_reverse_direction_spike_and_missing_lap(self):
        left, right = run(), run(2)
        right["track"][25]["y"] = 2
        result = compare.compare_path(left, right)
        self.assertAlmostEqual(result["max_cross_track_distance"], 2)
        self.assertEqual(result["largest_cross_track"]["direction"], "right_to_left")
        for row in right["track"]:
            row["lap_raw"] = 2
        result = compare.compare_path(left, right)
        self.assertIsNone(result["max_cross_track_distance"])
        self.assertEqual(len(result["unmatched_sections"]), 2)

    def test_stationary_path_has_no_invented_arrival_time(self):
        left, right = run(), run(2)
        for r in (left, right):
            for row in r["track"]:
                row["x"] = 1
        result = compare.compare_path(left, right)
        self.assertEqual(result["max_cross_track_distance"], 0)
        self.assertIsNone(result["max_abs_time_offset_ms"])
        self.assertGreater(result["stationary_samples"], 0)

    def test_unfinished_run_reports_completed_laps(self):
        left, right = run(), run(2)
        left["finish"] = right["finish"] = None
        left["lap_times_ms"], right["lap_times_ms"] = [83100, 80200], [82700, 80100]
        result = compare.compare([left, left], [right, right], {"lap_ms": 300})
        figures = result["x2_vs_x1"][0]["time_attack_figures"]
        self.assertEqual(result["status"], "incomplete")
        self.assertEqual([v["observed"] for v in figures["per_lap_ms"]], [400, 100])
        self.assertIsNone(figures["finish_ms"]["observed"])

    def test_actual_float_clock_does_not_shift_countdown_entry(self):
        phases = []
        for rate in (1, 2, 3, 4):
            f32 = lambda value: struct.unpack("!f", struct.pack("!f", value))[0]
            dt = f32(f32(f32(1/60)*f32(1/rate))*1000)
            self.assertEqual(struct.unpack("!I", struct.pack("!f", dt))[0],
                             {1: 0x41855556, 2: 0x41055556, 3: 0x40B1C71E, 4: 0x40855556}[rate])
            base = {"schema": "1", "run": "1", "logic_rate": str(rate), "step": "1", "race_step": "0",
                    "phase": "10", "state": "advancing", "reason": "countdown_step", "valid": "1", "issue": "ok",
                    "game_ms": "0", "timeline_ms": str(-5000+dt), "x": "1", "y": "2", "z": "3", "rings": "4",
                    "rank": "1", "lap_raw": "1", "finished": "0", "config": "same", "wall_s": "1"}
            rows = [base, dict(base, phase="11", timeline_ms="0", step=str(300*rate)),
                    dict(base, phase="11", state="advancing", race_step="1", step=str(300*rate+1), game_ms=str(dt), timeline_ms=str(dt))]
            out = io.StringIO()
            writer = csv.DictWriter(out, fieldnames=base)
            writer.writeheader()
            writer.writerows(rows)
            with patch.object(Path, "open", return_value=io.StringIO(out.getvalue())):
                phases.append(compare.read_run("logic.csv", rate)["phases"])
        self.assertTrue(all(phase == phases[0] for phase in phases))

    def test_paused_rate_change_is_rejected_at_every_rate(self):
        for rate in (1, 2, 3, 4):
            dt = 1000/(60*rate)
            row = {"schema": "1", "run": "1", "logic_rate": str(rate), "race_step": "1", "phase": "11",
                   "state": "advancing", "reason": "unit_step", "valid": "1", "issue": "ok", "game_ms": str(dt),
                   "timeline_ms": str(dt), "x": "1", "y": "2", "z": "3", "rings": "4", "rank": "1",
                   "lap_raw": "1", "finished": "0", "config": "same", "wall_s": "1"}
            for paused_rate in (rate, rate % 4 + 1):
                out = io.StringIO()
                writer = csv.DictWriter(out, fieldnames=row)
                writer.writeheader()
                writer.writerows([row, dict(row, state="paused", logic_rate=str(paused_rate))])
                with self.subTest(rate=rate, paused_rate=paused_rate), patch.object(Path, "open", return_value=io.StringIO(out.getvalue())):
                    if paused_rate == rate:
                        self.assertEqual(compare.read_run("logic.csv", rate)["rate"], rate)
                    else:
                        with self.assertRaisesRegex(ValueError, "requested comparison"):
                            compare.read_run("logic.csv", rate)

    def test_missing_authoritative_fields_and_skipped_steps_rejected(self):
        row = {"schema": "1", "run": "1", "logic_rate": "1", "race_step": "1", "phase": "11",
               "state": "advancing", "reason": "unit_step", "valid": "1", "issue": "ok", "game_ms": "16.666666667",
               "timeline_ms": "16.666666667", "x": "1", "y": "2", "z": "3", "rings": "4", "rank": "1",
               "lap_raw": "1", "finished": "0", "config": "same", "wall_s": "1"}
        def read(rows):
            out = io.StringIO()
            writer = csv.DictWriter(out, fieldnames=row)
            writer.writeheader()
            writer.writerows(rows)
            with patch.object(Path, "open", return_value=io.StringIO(out.getvalue())):
                return compare.read_run("logic.csv", 1)
        self.assertIsNone(read([row])["finish"])
        with self.assertRaisesRegex(ValueError, "missing authoritative"):
            read([dict(row, valid="0", issue="rider_record")])
        with self.assertRaisesRegex(ValueError, "missing/non-unit"):
            read([row, dict(row, race_step="3", game_ms="50")])
        with self.assertRaisesRegex(ValueError, "nonfinite"):
            read([dict(row, game_ms="nan")])

    def test_configuration_mismatch_rejected(self):
        other = run(2)
        other["config"] = "other course"
        with self.assertRaisesRegex(ValueError, "configurations"):
            compare.compare([run(), run()], [run(2), other])


if __name__ == "__main__":
    unittest.main()
