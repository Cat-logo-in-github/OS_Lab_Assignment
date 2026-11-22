# Optional experiments and local dashboard

These extensions are opt-in. Required A1/A2/final behavior and CSV schemas remain
the default: two doctors, six SPACE slots, FIFO memory admission, original
priority ordering, and atomic episode-bundle deadlock prevention. No time quantum
or round-robin scheduler is added. Experimental flags require `--experimental`;
observational `--snapshots` and `--stats` do not.

## Run and inspect

From the repository root:

```sh
make dashboard
# Open http://127.0.0.1:8765 and stop the server with Ctrl-C.
```

Choose a sample, edit or import input, and run the actual C simulator. The GUI
replays coordinator snapshots; playback speed does not represent real thread or
virtual-time speed. It shows contiguous memory, patient states and effective
priorities, resource ownership/reservations, wait-for edges, detected cycles,
worker traces, CSV export, and a locking microbenchmark. Workloads stay local.
The loopback server accepts at most 128 patients and 200 KB of input per run,
with a 12-second simulator timeout. Use the CLI for larger workloads.

```sh
make
./hospital-final samples/experimental/compaction.txt FCFS FIRST_FIT /tmp/compact.csv --experimental --compact --snapshots /tmp/compact.jsonl --stats /tmp/compact-stats.json
./hospital-final samples/experimental/bypass.txt FCFS NEXT_FIT --experimental --capacity 8 --admission bypass --max-bypass 1
./hospital-final samples/experimental/aging.txt PRIORITY_PREEMPTIVE RANDOM_FIT --experimental --aging 2 --seed 17
./hospital-final samples/experimental/recovery.txt FCFS FIRST_FIT /tmp/recovery.csv --experimental --recovery --trace /tmp/recovery-trace.csv --snapshots /tmp/recovery.jsonl --stats /tmp/recovery-stats.json
./hospital-final samples/final/contention.txt FCFS FIRST_FIT --experimental --resource-fairness fifo
make benchmark
make test
make test-ubsan
```

Result, trace, snapshot, stats, and input paths must be distinct. Snapshot JSONL
contains event frames; stats JSON contains compactions, moved slots, allocation
scan probes, cycle/recovery counts, and policy settings. These separate files
leave standardized CSV rows unchanged. The final CHECK deadlock value describes
the successfully completed system; detected/recovered cycles are in stats/trace.

## Memory experiments

- `--capacity 1..256`: change SPACE capacity. Doctor count remains two; resource
  instances remain the specified single-capacity inventory. TABLE_REQ stays zero.
- `--compact`: if the FIFO head cannot find a contiguous hole despite sufficient
  free space, pack live allocations toward address zero, preserving address
  order. Update each patient's start slot without moving patient records. Stable
  pointers keep scheduling/resource references valid. Relocation has zero modeled
  time cost, so results demonstrate fragmentation effects rather than realistic
  compaction overhead. Stats count moved slots and compactions.
- `NEXT_FIT`: scan from the previous allocation's end, wrapping the search but
  never placing one allocation across the physical boundary.
- `RANDOM_FIT`: seeded reservoir selection among fitting holes. `--seed N` takes
  a positive integer up to INT_MAX; equal inputs/seeds reproduce placement in
  resource-free runs. Real worker races can still change final resource outcomes.
- `--admission fifo|bypass|priority`: FIFO preserves the required head-of-line
  rule; bypass picks the first fitting waiter; priority picks the most urgent
  fitting waiter. `--max-bypass N` caps how often later admissions overtake an
  older waiter. Once protected, it blocks later admissions until it fits. This
  bounds overtaking, with the same possible utilization cost as FIFO.

In `compaction.txt`, P4 is admitted at time 3 with one compaction/two moved slots,
versus time 6 by default. In `bypass.txt`, bypass admits P3 at 2 instead of 6;
a bypass limit of one makes P4 wait until 6 instead of 3. These are sample-specific
outcomes, not a universal allocator ranking.

## Aging and resource fairness

`--aging N` promotes a patient one priority level per N accumulated READY units,
clamped to priority 1. Input priority is preserved in CSV. Credit freezes while
running and excludes memory/resource blocking. Ready-entry tickets break effective
priority ties. Promotion itself is an event, so preemptive priority can interrupt
service without a new arrival. Non-preemptive priority waits for a doctor to
become free; FCFS plus aging is rejected. In `aging.txt`, L first runs at time 8
with interval 2 rather than time 10 without aging.

`--resource-fairness fifo` queues entire acquisition episodes under the ownership
mutex; only the queue head may reserve its full bundle. Queue order is actual
first-attempt order, which can vary between worker threads. QUEUE/QUEUE_GRANT
trace events allow auditing. Granting one bundle wakes the next eligible attempt,
even if the bundles do not conflict. This avoids overtaking at the cost of
head-of-line blocking. It does not claim POSIX mutex acquisition is FIFO.

These policies mitigate starvation at specific queues. They are not a universal
starvation-free guarantee for arbitrary infinite workloads or OS thread schedules.

## Cycle detection and recovery

Default mode prevents hold-and-wait by reserving the whole acquisition episode.
`--recovery` instead allows per-resource acquisition, so blocked patients can hold
resources. Between worker batches the coordinator performs DFS on waiting-patient
to resource-owner edges. This detects cycles beyond one hardcoded XRAY/MRI pair.
The lexicographically largest patient ID in a detected cycle is the victim.

Recovery releases the victim's physical reservations and saves its logical held
set and episode bundle. It retains completed service and the next action index.
On retry it reserves the full episode atomically, restores logical holdings, and
continues the pending action. No service is replayed and no logical acquisition
is counted twice. This is simulated resource rollback; it cannot undo external
medical work or arbitrary real-world side effects. CYCLE_VICTIM, ROLLBACK, and
RESTORE events expose the transition. A snapshot captures the cycle before release.

In `recovery.txt`, a cycle occurs at time 1, P2 is the victim, P1 completes at 6,
and P2 at 11. There is one cycle/recovery and four logical acquisitions. The FIFO
reservation and recovery policies are alternate experiments; combining them is
rejected. The separate `--deadlock-demo` still demonstrates a bounded unsafe
real-mutex pattern; it is distinct from normal simulation recovery.

## Locking benchmark

`make benchmark` builds a real four-pthread counter microbenchmark and reports
median/min/max nanoseconds per operation for a global mutex versus per-resource
mutexes, under shared and independent access. Each run verifies the total counter.
Use `python3 tools/run_benchmarks.py --iterations 100000 --repeats 5` for longer
runs. Thread scheduling, contention and host load affect results; no strategy is
universally faster. This compares locking granularity on counters, not complete
simulator throughput. The simulator retains its ownership mutex to keep atomic
multi-resource reservations easy to verify.

## Verification and submission

`make test` covers the original assignment regression/reference tests, 13
experimental cases (including randomized placement and recovery/fairness stress),
seven local HTTP/API tests, and direct C memory tests. UBSan covers the simulator
suites. Browser review checked baseline/compaction/recovery, visible cycle and
cleared cycle, benchmark results, and narrow/wide layouts. Native browser CSV
save still needs a manual check; CLI/API CSV generation is tested.

`make package` regenerates separate source ZIPs. Final includes the dashboard;
A2 uses its independent Makefile and rejects final-only resource options. A2
memory experiments are available explicitly; baseline submissions need no flags.
ASan/TSan host-runtime limitations documented in README still apply.
