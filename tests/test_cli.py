import csv
import io
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

EXE = sys.argv.pop(1)


def run(plan, strict=True):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "plan.tsv"
        path.write_text(plan, encoding="utf-8")
        return subprocess.run([EXE, str(path)] + (["--strict"] if strict else []),
                              capture_output=True, text=True, timeout=10)


def report(result):
    return {row["pass"]: row for row in csv.DictReader(io.StringIO(result.stdout), delimiter="\t")}


def tsv(*records):
    return "".join("\t".join(map(str, record)) + "\n" for record in records)


class CLI(unittest.TestCase):
    def test_demo_strict_and_non_strict(self):
        plan = Path("examples/demo.tsv").read_text()
        result = run(plan)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(run(plan, False).returncode, 0)
        data = report(result)
        self.assertEqual(data["lighting"]["late_by"], "3")
        self.assertEqual(data["final-export"]["start_constraint"], "prerequisite:denoise-ultra")
        self.assertEqual(data["denoise-ultra"]["start_constraint"], "no-worker-tier")

    def test_half_open_and_merged_blocks(self):
        rows = report(run(tsv(("worker", "w", 1), ("block", "w", 3, 8), ("block", "w", 5, 9),
                              ("block", "w", 9, 10), ("pass", "a", 1, 0, 3, 3, "-"),
                              ("pass", "b", 1, 2, 2, 12, "-"))))
        self.assertEqual((rows["a"]["start"], rows["a"]["status"]), ("0", "on-time"))
        self.assertEqual((rows["b"]["start"], rows["b"]["finish"]), ("10", "12"))

    def test_parallel_assignments_and_dependency(self):
        rows = report(run(tsv(("worker", "cpu", 1), ("worker", "gpu", 2),
                              ("pass", "light", 2, 0, 8, 10, "-"),
                              ("pass", "plates", 1, 0, 4, 10, "-"),
                              ("pass", "finish", 1, 0, 2, 10, "light,plates"))))
        self.assertEqual((rows["light"]["start"], rows["plates"]["start"]), ("0", "0"))
        self.assertEqual((rows["finish"]["start"], rows["finish"]["start_constraint"]),
                         ("8", "prerequisite:light"))

    def test_deterministic_sort_independent_of_input_order(self):
        records = [("worker", "gpu", 9), ("worker", "cpu", 1),
                   ("pass", "wide", 1, 0, 5, 5, "-"), ("pass", "short", 1, 0, 1, 5, "-"),
                   ("pass", "p", 1, 0, 2, 2, "-")]
        a, b = run(tsv(*records)), run(tsv(*reversed(records)))
        self.assertEqual(a.stdout, b.stdout)
        rows = report(a)
        self.assertEqual(list(rows), ["p", "short", "wide"])
        self.assertEqual(rows["p"]["worker"], "cpu")

    def test_released_earlier_can_beat_an_earlier_deadline(self):
        rows = report(run(tsv(("worker", "w", 1), ("pass", "future", 1, 4, 1, 4, "-"),
                              ("pass", "now", 1, 0, 3, 9, "-"))))
        self.assertEqual(list(rows), ["now", "future"])
        self.assertEqual(rows["future"]["late_by"], "1")

    def test_max_inputs_do_not_overflow_finish(self):
        result = run(tsv(("worker", "w", 1), ("pass", "a", 1, 1000000000, 1000000000, 0, "-"),
                         ("pass", "b", 1, 0, 1000000000, 0, "a")))
        self.assertEqual(result.returncode, 1)
        self.assertEqual(report(result)["b"]["finish"], "3000000000")

    def test_invalid_records_do_not_emit_partial_reports(self):
        base = tsv(("worker", "w", 1), ("pass", "ok", 1, 0, 1, 1, "-"))
        for record, error in [
            (("block", "other", 0, 1), "unknown blocked worker"),
            (("pass", "bad", 1, 0, 1, 1, "unknown"), "unknown prerequisite"),
            (("pass", "bad", 1, 0, 0, 1, "-"), "zero duration"),
            (("worker", "w", 1), "duplicate worker"),
            (("block", "w", 1, 1), "invalid block"),
            (("block", "w", -1, 1), "invalid time"),
            (("pass", "bad", 1, 0, 1, 1, "bad"), "cycle"),
        ]:
            with self.subTest(record=record):
                result = run(base + tsv(record))
                self.assertEqual(result.returncode, 2)
                self.assertFalse(result.stdout)
                self.assertIn(error, result.stderr)

    def test_seeded_against_minute_reference(self):
        rng = random.Random(2026)
        for _ in range(12):
            blocked = [tuple(sorted(rng.sample(range(25), 2))) for _ in range(5)]
            jobs = [(rng.randrange(15), rng.randrange(1, 5), rng.randrange(18)) for _ in range(8)]
            plan = tsv(("worker", "w", 1), *(("block", "w", a, b) for a, b in blocked),
                       *(("pass", f"p{i}", 1, r, d, limit, "-") for i, (r, d, limit) in enumerate(jobs)))
            result = run(plan)
            clock = 0
            choices = list(range(len(jobs)))
            expected = {}
            while choices:
                candidates = []
                for i in choices:
                    release, duration, deadline = jobs[i]
                    start = max(clock, release)
                    while any(a <= m < b for a, b in blocked for m in range(start, start + duration)):
                        start += 1
                    candidates.append((start, deadline, duration, i))
                start, deadline, duration, i = min(candidates)
                choices.remove(i)
                clock = start + duration
                expected[f"p{i}"] = (str(start), str(clock), str(max(0, clock - deadline)))
            observed = {k: (x["start"], x["finish"], x["late_by"]) for k, x in report(result).items()}
            self.assertEqual(observed, expected)
            self.assertEqual(list(observed), list(expected))


if __name__ == "__main__":
    unittest.main()
