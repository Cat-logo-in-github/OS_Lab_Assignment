# Assignment 2: Process and Memory Management

Scenario: Emergency Hospital. Team: Yesirat, Parshwa Doshi, Sudyotman Sudershan.
A1's three schedulers and two doctors are retained. A2 integrates a fixed pool
of six emergency-bed slots with contiguous allocation and FIFO admission.

## Build the independent checkpoint

In the working repository:

```sh
make -f Makefile.a2
make -f Makefile.a2 test
make -f Makefile.a2 compare
```

In the extracted Assignment2 archive the A2 Makefile is named Makefile, so use
`make`, `make test`, and `make compare` instead. The checkpoint's parser rejects
final resource sections/options and does not start workers. It shares source
modules with the final version to prevent baseline implementations drifting.
It needs a C11/POSIX compiler, pthread library, Make, and standard-library Python
3 for tests/comparisons. Although shared resource helpers are linked, no actual
concurrency is used by an A2 run.

```sh
./hospital-a2 samples/a2/hospital.txt FCFS FIRST_FIT /tmp/a2-result.csv
./hospital-a2 samples/a2/hospital.txt PRIORITY BEST_FIT
./hospital-a2 samples/a2/hospital.txt PRIORITY_PREEMPTIVE WORST_FIT
```

The CLI is INPUT_FILE SCHEDULER ALLOCATOR [OUTPUT_FILE|-] [--trace FILE|-].
Omitting output or using `-` sends results to stdout. Optional placement traces
are separate; `--trace -` uses stderr. This allows comparisons without mixing
explanatory messages into the standardized export. Original five-field A1
inputs remain supported by using only INPUT_FILE and SCHEDULER arguments.

## Input

N and positive Q each occupy one line, followed by exactly N seven-field rows:

```text
5
2
P1,0,3,10,FEVER,2,0
P2,1,2,8,FRACTURE,1,0
P3,2,1,12,CRITICAL,3,0
P4,3,3,5,MINOR,1,0
P5,4,1,7,SEVERE,2,0
```

Fields: ID, ARRIVAL, PRIORITY, SERVICE, CATEGORY, SPACE_REQ, TABLE_REQ.
IDs are unique, nonempty, and whitespace-free. Arrival is nonnegative;
priority/service/Q are positive. Numeric values must fit INT_MAX. SPACE_REQ
is 1 through 6; Hospital TABLE_REQ is exactly 0. Category is a descriptive,
nonempty comma-free label. Q is validated but Hospital has no Round Robin.
Records can appear in any order. Blank lines at the end, CRLF, and a missing
final newline are accepted. Invalid, extra, missing, or impossible records fail
with a useful stderr diagnostic and nonzero status before result export.

## Architecture and policy

- One Process record stores A1 fields, state, remaining work, contiguous start,
  slot count, and memory-admission time. Dynamic allocation avoids arbitrary
  patient/string-length caps; simulation timestamps use signed 64-bit integers.
- The arrival list is sorted by arrival then lexicographic ID. Processes enter
  one memory FIFO. Only its head can allocate; a smaller later request cannot
  bypass it. On success the head becomes READY and the next request is tried.
- The six-slot occupancy array records an owner per slot. A maximal free run is
  scanned from address 0. First Fit takes the first sufficient run; Best Fit the
  smallest sufficient run; Worst Fit the largest. Equal lengths choose the
  lowest starting address. Allocate at the start of the selected run.
- Memory is retained while READY, RUNNING, or preempted. Only completion releases
  exactly the owned contiguous range. Adjacent freed slots coalesce naturally
  in the occupancy map; there is no compaction or simulated OS malloc arena.
- The coordinator uses the original A1 scheduling helpers: FCFS, non-preemptive
  Priority, and strict preemptive Priority; two identical doctor slots. Smaller
  priority values win, then earlier arrival, then smaller ID. Victim ordering
  is the reverse of that; equal priority never preempts.
- At one timestamp, complete/release in ascending ID order, register arrivals
  in ID order, retry the FIFO head until blocked, then schedule. Lower-numbered
  doctor slots fill first. This makes repeated baseline runs identical.
- The clock jumps to the next arrival/completion. No sleeps are required.
  Waiting for memory never consumes service or occupies a doctor.

## Metrics

Let A = arrival, M = memory admission, S = first start, C = completion,
B = original service, and E = last completion - first arrival.

| Metric | Definition |
| --- | --- |
| Turnaround | C - A |
| Response | S - A |
| Total waiting | C - A - B |
| Memory waiting | M - A |
| Ready waiting | Total waiting - Memory waiting |
| Throughput | N / E |
| Doctor utilization (%) | 100 * sum(B) / (2E) |
| Memory utilization (%) | 100 * integral of occupied slots over time / (6E) |
| Peak occupied | Highest number of occupied slots observed |
| External fragmentation | Total free slots minus largest free contiguous run |
| Max fragmentation | Maximum fragmentation observed after any allocation/release |
| Blocked-for-memory count | Number with M > A |

The interval excludes idle time before first arrival but includes internal gaps.
Fragmentation maxima include intermediate same-timestamp releases in mandated
ID order. A fully empty or fully occupied pool has instantaneous fragmentation
zero, even though its historical maximum may be nonzero. Exact slot requests
have no rounding/internal fragmentation in this model.

## Output

There is no header or prose. Emit one ID-sorted row per patient:

```text
PROCESS,ID,ARRIVAL,PRIORITY,SERVICE,START,COMPLETION,WAITING,TURNAROUND,RESPONSE,MEM_ADMIT,MEM_WAIT,READY_WAIT
```

The words above describe fields; emitted ID/times are actual values. Then emit
SUMMARY rows, each with key/value, in this order: AVERAGE_WAITING,
AVERAGE_TURNAROUND, AVERAGE_RESPONSE, THROUGHPUT, SERVICE_UTILIZATION_PCT,
AVERAGE_MEMORY_WAIT, COMPLETED_COUNT, BLOCKED_FOR_MEMORY_COUNT. Finally emit:

`POOL,SPACE,6,peak_occupied,utilization_pct,max_ext_frag_slots`

Times/counts are integers. Decimal output has at least six places (throughput
fifteen), exceeding the required 1e-3 tolerance. Hospital has no TABLE pool row.

## Measured nine-way comparison

This is one common nontrivial workload, samples/a2/fragmentation.txt. Reproduce
using `make -f Makefile.a2 compare` in the repository or `make compare` in the
A2 archive. This table is generated from the C simulator, not hypothetical data.

| Scheduler | Allocator | Avg wait | Avg response | Avg memory wait | Last completion | Doctor % | Memory % | Peak slots | Max fragmentation |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| FCFS | FIRST_FIT | 3.500 | 3.500 | 2.100 | 23 | 89.130 | 60.145 | 6 | 1 |
| FCFS | BEST_FIT | 3.500 | 3.500 | 1.600 | 23 | 89.130 | 67.391 | 6 | 1 |
| FCFS | WORST_FIT | 3.500 | 3.500 | 1.500 | 23 | 89.130 | 68.841 | 6 | 1 |
| PRIORITY | FIRST_FIT | 3.700 | 3.700 | 2.100 | 23 | 89.130 | 60.870 | 6 | 2 |
| PRIORITY | BEST_FIT | 3.700 | 3.700 | 1.600 | 23 | 89.130 | 68.116 | 6 | 1 |
| PRIORITY | WORST_FIT | 3.200 | 3.200 | 0.800 | 23 | 89.130 | 66.667 | 6 | 1 |
| PRIORITY_PREEMPTIVE | FIRST_FIT | 3.700 | 3.700 | 2.100 | 23 | 89.130 | 60.870 | 6 | 2 |
| PRIORITY_PREEMPTIVE | BEST_FIT | 3.400 | 2.600 | 0.900 | 22 | 93.182 | 70.455 | 6 | 1 |
| PRIORITY_PREEMPTIVE | WORST_FIT | 3.200 | 3.200 | 0.800 | 23 | 89.130 | 66.667 | 6 | 1 |

First Fit is simple and stops early, but its placements produce a maximum
fragmentation of 2 for the priority runs here. Best Fit preserves larger runs
by choosing a tighter hole; for preemptive Priority it finishes at 22 instead
of 23 and raises doctor utilization from 89.130% to 93.182%. Worst Fit spreads
allocation into larger holes; here its lower memory wait (0.8) does not beat
Best Fit's completion time. Best Fit can create tiny unusable holes and Worst
Fit can consume the only large hole on other workloads; neither universally
wins. All policies scan just six slots, so search-speed differences are minor.

FIFO protects arrival order but can leave usable free slots idle behind a
large blocked request. Priority affects only admitted patients: an urgent
patient blocked for memory cannot preempt a running patient. Admitted patients
waiting for doctors continue occupying beds, coupling scheduler and allocator.
For the same arrival/priority/service records without memory constraints, A1
average waiting is 3.5 (FCFS), 3.2 (PRIORITY), and 4.3 (PREEMPTIVE), compared
with A2 First Fit's 3.5, 3.7, and 3.7. Removing some patients from the ready set
can change ordering and even reduce a particular aggregate; memory waiting
need not increase every metric monotonically. All comparisons use zero modeled
switching overhead and a finite workload.

## Verification, assumptions, and limits

Tests include an independent unit-time reference for 100 seeded workloads and
all nine policy combinations (900 comparisons), direct C hole-placement/tie/
coalescing tests, strict head-of-line blocking, full six-slot requests, idle
periods, and 64-bit completion times. All 21 original A1 tests are retained.
Frozen expected exports for the nine-way comparison are under samples/a2/expected.
`make -f Makefile.a2 test-ubsan` adds undefined-behavior checking in the repository;
inside the checkpoint archive use `make test-ubsan`.

The implementation uses readable arrays/scans, not a heap-based large-scale
simulator. The baseline is O(N^2) with O(N) patient storage plus strings. This
checkpoint has no worker concurrency or deadlock subsystem enabled. Explicit
`--experimental` options add memory capacity, compaction, Next/Random Fit,
bounded bypass admission, and aging; see [EXPERIMENTS.md](docs/EXPERIMENTS.md)
in the checkpoint archive, or [the repository copy](EXPERIMENTS.md). The local
dashboard is included only in the final ZIP. Defaults preserve the baseline. Native Windows needs a POSIX environment such as WSL.

## Submission and presentation

The A2 ZIP is independently runnable and separate from the final ZIP. Include
source, README, build instructions, documentation, tests, sample inputs, and
expected output. One group member submits it on the A2 Classroom assignment.
The specification's deadline is November 21, 2026 EoD; the joint presentation
is November 23 (five minutes plus five minutes of questions). All members must
understand allocation choices, FIFO consequences, integration, and the metrics.
