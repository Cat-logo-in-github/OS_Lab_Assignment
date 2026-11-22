# Emergency Hospital Management: A1, A2, and Final Project

CS-3710 Operating Systems project in C. Patients are simulated processes, two
doctors are parallel service units, six emergency-bed slots are the contiguous
memory pool, and named hospital assets are synchronized shared resources.

## Team

- Yesirat (Yesy01)
- Parshwa Doshi
- Sudyotman Sudershan

## Build and run

Requirements: a C11/POSIX compiler (Clang or GCC), pthreads, Make, and Python 3 for
tests/comparisons/packaging. No third-party Python packages are required.
Run from the repository root:

```sh
make
# Original A1 interface and output remain supported.
./hospital samples/hospital.txt PRIORITY_PREEMPTIVE
# A2: seven-field input, scheduler, allocator, optional output file.
./hospital-a2 samples/a2/hospital.txt PRIORITY_PREEMPTIVE BEST_FIT /tmp/a2-results.csv
# Final: same interface, with resource actions and an optional separate trace.
./hospital-final samples/final/contention.txt PRIORITY_PREEMPTIVE FIRST_FIT /tmp/final-results.csv --trace /tmp/hospital-trace.csv
# Final accepts unchanged A2 input and adds zero resource waiting/check records.
./hospital-final samples/a2/hospital.txt FCFS FIRST_FIT
# Controlled unsafe pattern: two real threads, guaranteed bounded exit.
./hospital-final --deadlock-demo
# The corresponding reversed acquisition order makes progress in safe mode.
./hospital-final samples/final/reversed_order.txt FCFS FIRST_FIT --trace /tmp/safe-resources.csv
```

Output can be omitted or `-` to use stdout. `--trace -` uses stderr. Diagnostics
and trace messages never appear in the machine-readable result. Input, result,
and trace paths must be distinct; existing input files are protected from
accidental output overwrites, including hard-link aliases.

The general `hospital` executable chooses A1 mode with two arguments, A2 mode
when an allocator is supplied, and final mode when resource sections or `--final`
are supplied. `hospital-final` always uses the final result format for extended
inputs. `hospital-a2` rejects resource sections and final-only options, preserving
an independently demonstrable A2 checkpoint. A2 never starts worker threads.

## Algorithms and lifecycle

All required Hospital schedulers are retained: FCFS, PRIORITY (non-preemptive),
and PRIORITY_PREEMPTIVE. Lower numeric priority is more urgent; category labels
are descriptive. Equal priority never preempts. Ready ordering is arrival/ID for
FCFS and priority/arrival/ID for Priority. A preemption victim has the largest
priority number, then later arrival, then larger lexicographic ID. Free doctor
slots are filled in ascending slot order before preempting anyone.

All three contiguous allocators are selectable: FIRST_FIT, BEST_FIT, WORST_FIT.
By default SPACE has exactly six slots; Hospital TABLE_REQ must be zero. Memory requests
are admitted strictly by arrival time then ID: a blocked FIFO head cannot be
bypassed. Memory remains allocated during ready waiting, preemption, and resource
blocking; it is released only at completion. No compaction is performed in default mode.

Patients follow NEW -> BLOCKED_MEMORY/READY -> RUNNING -> TERMINATED, with
RUNNING -> READY on preemption and RUNNING -> BLOCKED_RESOURCE -> READY on an
unavailable resource. Blocked patients perform no service. Only two patients can
receive simulated service at a time.

## Architecture and design choices

| File | Responsibility and rationale |
| --- | --- |
| CreatAndSchedule.c | Original A1 parsing, scheduling, and output; existing selection helpers are reused by the integrated path. |
| hospital.h | One patient record and shared interfaces; pointer-based queues avoid copies losing progress/ownership. |
| input.c | Seven-field input, optional resource/action sections, validation, and acquisition-episode planning. Invalid or unbalanced actions fail before execution. |
| memory.c / memory.h | Slot occupancy map (six by default): contiguous holes, deterministic placement, natural coalescing, peak/fragmentation observations. |
| integrated.c / integrated.h | Single coordinator for virtual time, FIFO memory admission, states, doctors, waiting-time accounting, and reporting. |
| resources.c / resources.h | Two actual POSIX workers, mutex-protected ownership, condition-variable batches, bundle prevention, optional FIFO/recovery, and bounded unsafe demo. |
| experiments.c | Opt-in priority aging, observational JSON event snapshots, and experimental statistics. |
| tools/dashboard_server.py / dashboard/ | Loopback GUI that runs the C simulator and renders memory and resource wait-for graphs. |

Comments beside the implementations explain why the structures, event ordering,
blocking mechanism, and prevention policy were chosen and their trade-offs.
The coordinator advances to arrivals, service completions, and work-relative
resource actions. It does not sleep. Both workers enter a batch rendezvous
before resource updates; thread IDs and WORKER_READY events expose real overlap.
No resource-blocked patient occupies a worker indefinitely: releases enable a
thread-safe retry event and the patient then returns to READY for rescheduling.

Normal runs use **atomic acquisition-episode reservations**. Before the first
ACQUIRE in an episode, reserve the union of resources used until the process's
logical held set next becomes empty. Grant all or none under one mutex. Execute
the listed acquisitions/releases at their work offsets; keep reservations until
the episode ends. This removes hold-and-wait even for opposite acquisition
orders. It is conservative: a future resource, or an early logical release,
can stay reserved longer than necessary. This trades utilization/fairness for a
simple prevention guarantee. There is no claim of starvation-free resource locks.
See the detailed reasoning in [design notes](docs/DESIGN_CHOICES.md).

## Input and output contracts

- [A1 input, output, metrics, and comparisons](docs/ASSIGNMENT1.md)
- [A2 full contract and measured nine-way comparison](docs/ASSIGNMENT2.md)
- [Final contract, synchronization, safety, and deadlock demonstrations](docs/FINAL_PROJECT.md)
- [Optional experiments, CLI flags, local dashboard, and design tradeoffs](docs/EXPERIMENTS.md)
- [Five-minute joint presentation and viva preparation](docs/JOINT_PRESENTATION.md)

A2 process rows are `ID,ARRIVAL,PRIORITY,SERVICE,CATEGORY,SPACE_REQ,TABLE_REQ`,
preceded by N and Q on separate lines. Final input optionally appends resource
count/definitions and action count/rows. Use the exact Hospital inventory:
XRAY, MRI, NURSE_1, NURSE_2, NURSE_3, ROOM_1, ROOM_2, each with capacity 1.
An input may declare only the assets it uses.

All process IDs must be nonempty and whitespace-free in A2/final. Counts,
priorities, service, arrivals, requests, offsets, and units are validated;
integers are bounded by INT_MAX (2147483647 on the tested platform). IDs and
categories use dynamic storage; timestamps use 64-bit integers. Blank lines at
the end, CRLF, and a missing final newline are accepted. Quoted CSV is unsupported.
Default Hospital mode has no simulated I/O blocking, compaction, switching
overhead, or time quantum. Explicit experiments add compaction and aging. No medicine or blood-stock extension is implemented.

For each patient, waiting = completion - arrival - original service. It is split
into memory wait, ready wait, and (in final mode) resource wait. Utilization uses
the interval from first arrival to last completion and includes internal idle
gaps. Memory utilization is time-weighted occupancy; external fragmentation is
free slots minus the largest free run, with its maximum sampled after each
allocation/release, even intermediate updates at one timestamp.

## Measured A2 comparison

Generated by `python3 tools/compare_integrated.py samples/a2/fragmentation.txt`.
Times are virtual units; utilization columns are percentages.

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

This workload distinguishes all three allocation policies. With preemptive
Priority, Best Fit reduces average memory wait from 2.1 to 0.9 and finishes at 22
rather than First Fit's 23. Worst Fit has still lower memory wait (0.8) but does
not finish earlier (23). FIFO admission, placement, and scheduling interact;
smaller memory wait does not guarantee minimum completion time. These are
measurements for this workload, not a universal ranking.

For actual resource concurrency, `independent.txt` uses two different nurse
copies: both patients finish at 4, with 100% doctor utilization and zero resource
wait. `shared_nurse.txt` changes them to one shared nurse: one waits 4 units,
last completion is 8, average waiting is 2, and doctor utilization is 50%.
Which patient wins the real-worker race is intentionally unspecified.

## Tests

```sh
make test
make test-ubsan
make compare
```

Tests retain the original 21 A1 cases (120 randomized workloads across three
schedulers), add 16 integrated cases (100 A2 workloads across nine combinations,
resource ownership/wake-up/preemption/repeated-acquisition checks and 60 mixed
bundle stress runs), and directly test memory placement/ties/coalescing in C.
Resource-free final results must match A2 exactly apart from appended zero
RESOURCE_WAIT and required CHECK rows. Trace checks reconstruct holders and
resource-blocked durations. The bounded unsafe demo is repeatedly checked with
an external test timeout as an additional guard.

Normal tests and UBSan checks pass on the development host. Clang static analysis
reports no findings. AddressSanitizer hangs and ThreadSanitizer crashes even for
an empty main on this host, so those runtimes are not claimed as passing. A
combined AddressSanitizer/UBSan target remains available as `make test-sanitize`
on supported hosts. Finite input files terminate; unbounded workloads and strict
resource-lock fairness are outside this implementation's guarantees. The array
scheduler/arrival scans favor readability, with O(N^2) baseline work plus actions.
Optional experiments add memory capacity/compaction, Next/Random Fit, bounded
admission bypass, aging, FIFO resource reservations, cycle recovery, a locking
microbenchmark, and a local dashboard. Required defaults remain unchanged. See
[EXPERIMENTS.md](docs/EXPERIMENTS.md) for commands, rationale, and limitations.

The expanded suite adds 13 experimental cases and seven local dashboard/API
cases, plus direct C Next Fit/compaction/capacity tests. Start the dashboard with
`make dashboard` and open http://127.0.0.1:8765. Run `make benchmark` for the
four-thread locking microbenchmark; it measures counters, not simulator throughput.

## Separate submissions

```sh
make package
```

This creates `submissions/Assignment2_Hospital.zip` and
`submissions/FinalProject_Hospital.zip`, each with its own top-level directory,
source, Makefile, README, examples, tests, documentation, and SHA-256 manifest.
The A2 archive uses the A2-only Makefile/parser and is independently runnable.
The final archive retains A1/A2/final modes. Binaries, debug symbols, Git metadata,
local A1.zip, and machine-specific artifacts are excluded. Extract and run `make`
and `make test` inside either archive's top-level folder.

One member submits the two separate ZIPs to the corresponding Classroom
assignments. The specifications list November 21, 2026 EoD for both submissions,
and November 23 for the joint five-minute presentation plus five-minute Q&A.
