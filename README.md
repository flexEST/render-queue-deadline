# Render Queue Deadline

Will a set of render passes finish before a handoff if the GPU pool is busy or down for maintenance? This offline planner assigns non-preemptible passes to machines, taking render dependencies, release times, minimum hardware tiers, and planned downtime into account. It flags late passes and distinguishes a missing hardware tier from a downstream pass blocked by that missing dependency. No integrations or live operations.

```sh
g++ -std=c++17 -O2 -Wall -Wextra -Werror -pedantic render.cpp -o render-queue-deadline
./render-queue-deadline examples/demo.tsv
./render-queue-deadline examples/demo.tsv --strict
```

In the synthetic demo, lighting needs the GPU and cannot start before the plates finish. A GPU maintenance block pushes lighting to minute 9 and its finish to minute 13, three minutes late. The highest-tier denoise pass cannot run on any configured machine, so the export that depends on it cannot run either. The strict demo intentionally exits 1.

## Input

Use literal tab separators. Time is an integer relative to a common origin, in any consistent unit. Records can be in any order; blank lines and lines beginning with `#` are ignored.

| Record | Columns after record type |
| --- | --- |
| `worker` | worker ID, capability tier (higher can do lower-tier work) |
| `block` | worker ID, start, end (exclusive) |
| `pass` | pass ID, minimum tier, release time, duration, finish deadline, comma-separated prerequisite pass IDs or `-` |

IDs use ASCII letters, digits, underscores, and hyphens, are case-sensitive, and cannot be `-`. Numbers range from 0 to 1,000,000,000 inclusive; duration must be positive. Overlapping and adjacent blocks on the same worker are merged. A pass can end right when another begins or a block starts. A pass finishing at the deadline is on time. Unknown prerequisites/workers, dependency cycles, and malformed or duplicate worker/pass definitions are input errors. Limits: 32 workers, 1,000 passes, 3,000 blocks, 32 prerequisites per pass, 15,000 lines, and 8,192 characters per line.

## Scheduling policy

Among passes whose prerequisites have been processed, choose the earliest feasible assignment. Ties break by earliest deadline, shortest duration, lexical pass ID, lowest sufficient tier, and lexical worker ID. This greedy rule gives a reproducible baseline, not a proof that the most deadlines were met. It cannot rearrange prior assignments and does not model task interruption, network throughput, setup time, or render variability. Compare alternative scenarios by changing the supplied plan.

Output is TSV in assignment/diagnosis order, which is not necessarily finish order. The last column records the binding start constraint: `release`, `prerequisite:ID`, or `worker-availability` (which includes downtime and prior assignments). Unscheduled passes have no timing or lateness estimate; their final column names the missing tier or one unscheduled prerequisite. Exit 0 produces a report, exit 1 is a strict run with a late or unscheduled pass, and exit 2 means invalid input or arguments.

## Test

```sh
sh tests/run.sh
```

The runner needs Python 3 and a compiler with UndefinedBehaviorSanitizer. It builds and runs the same CLI suite in strict optimized and sanitized modes, with binaries in a temporary directory. MIT licensed.
