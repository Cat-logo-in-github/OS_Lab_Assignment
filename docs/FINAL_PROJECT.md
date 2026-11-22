# Final Project: Integrated Hospital Simulation

Team: Yesirat, Parshwa Doshi, Sudyotman Sudershan.
The final executable retains all A1 schedulers and A2 allocators/admission rules,
and integrates actual pthread resource workers, synchronization, and active
normal-run deadlock prevention. A2 remains a separate runnable checkpoint.

## Build and demonstrate

```sh
make
# Exact A2-compatible baseline, final export format:
./hospital-final samples/a2/hospital.txt PRIORITY_PREEMPTIVE BEST_FIT
# Exclusive-resource contention plus memory blocking:
./hospital-final samples/final/contention.txt FCFS FIRST_FIT /tmp/contention.csv --trace /tmp/contention-trace.csv
# Separate nurse instances can be owned during overlapping work:
./hospital-final samples/final/independent.txt FCFS FIRST_FIT --trace /tmp/independent-trace.csv
# Same work, one nurse: contention and wake-up:
./hospital-final samples/final/shared_nurse.txt FCFS FIRST_FIT --trace /tmp/shared-nurse-trace.csv
# Equivalent unsafe circular wait, controlled and bounded:
./hospital-final --deadlock-demo
# Opposite-order input completes using mandatory prevention:
./hospital-final samples/final/reversed_order.txt FCFS FIRST_FIT --trace /tmp/prevented-trace.csv
```

Use any of FCFS, PRIORITY, PRIORITY_PREEMPTIVE with FIRST_FIT, BEST_FIT, WORST_FIT.
OUTPUT is optional; omitted or `-` means stdout. Trace goes to its own file or
to stderr with `--trace -`. No trace/prose is mixed with the result records.
Use C11/POSIX, pthreads, Make, and Python 3 for test/compare/package helpers.

## Input: unchanged A2 prefix plus optional sections

N and Q, then N seven-field process rows, exactly as A2. Optional sections are:

```text
R
RESOURCE_ID,1
... R resource rows ...
K
ID,WORK_OFFSET,ACQUIRE_OR_RELEASE,RESOURCE_ID,1
... K action rows ...
```

R and K may be zero. If R is present, K and all specified rows must also appear.
An unchanged A2 input without these sections is a valid final baseline. Hospital
allows these unique instance IDs: XRAY, MRI, NURSE_1, NURSE_2, NURSE_3, ROOM_1,
ROOM_2. Every declared instance has capacity 1; a subset may be declared.

WORK_OFFSET is completed patient service, from 0 through SERVICE, not absolute
virtual time. Actions must be nondecreasing within a patient, and input order
breaks equal-offset ties. ACQUIRE/RELEASE units are 1. Referenced IDs/resources
must exist. A patient cannot double-acquire an instance it still logically
holds or release an unheld instance. Every acquisition must eventually release;
including releases at SERVICE before termination. Invalid definitions fail
before simulation, rather than leaving workers waiting indefinitely.

## Concurrency and synchronization

Two persistent real pthreads perform resource operations. A coordinator owns
virtual time, patient states, doctors, and the bed map. It dispatches at most two
simulated service patients; workers receive resource-action batches via a job
mutex and condition variable. A predicate-based rendezvous forces both workers
to enter a two-job batch before either handles resource metadata. Ownership,
reservation checks/assignments, counters, and release generation use a separate
resource mutex so check-and-update is atomic. No correctness relies on sleeps.

A failed acquisition publishes BLOCK to the coordinator, which transitions the
patient to BLOCKED_RESOURCE, frees its doctor, and retains its bed slots. The
worker returns to its condition wait and can process other jobs. Releases
publish a new generation, enabling blocked patients to retry using the same
thread-safe event path. A successful grant ends resource waiting and returns
the patient to READY; it must be scheduled again. This prevents stranded workers
from stopping a holder's release. Condition predicates and generation snapshots
avoid lost wake-ups. Process-field publication uses the batch mutex; the
coordinator never races an unfinished worker batch. See DESIGN_CHOICES.md.

Virtual service time differs from kernel thread scheduling: starting a pthread
job does not consume extra simulated service, and the host may interleave worker
operations differently each run. The zero-action baseline remains deterministic.
The trace is produced by the actual executing workers, with real pthread IDs;
it is not a precomputed single-threaded concurrency script.

Example trace fields:

`EVENT,virtual_time,THREAD,actual_thread_id,PROCESS,id,event,RESOURCE,name`

WORKER_READY records from two different IDs appear before their batch's resource
updates. RESERVE/UNRESERVE expose physical bundle ownership; ACQUIRE/RELEASE
expose the input's logical operations. BLOCK and UNBLOCK show contention and
wake-up. MEM_ADMIT includes a slot range; COMPLETE shows release of memory.

## Active deadlock prevention

Normal mode atomically reserves the resource union for an acquisition episode:
from its first ACQUIRE with an empty logical held set until RELEASE next empties
that set. If any needed resource is reserved by another patient, the entire
attempt blocks and reserves nothing. A successful episode already has every
resource needed before ending, so it cannot wait while holding a partial bundle.
Input order, including opposite-order requests, still executes at the specified
work offsets. Reservations may retain early logical releases until the episode
ends; this conservative lifetime is explicitly visible in the trace.

| Deadlock condition | Unsafe Hospital example | Normal prevention behavior |
| --- | --- | --- |
| Mutual exclusion | XRAY/MRI have one owner each | Retained; exclusive assets must stay safe |
| Hold-and-wait | P1 holds XRAY and waits for MRI | Removed by all-or-nothing episode reservation |
| No preemption | Resources are not forcibly taken away | Retained; simulated doctor preemption keeps reservations |
| Circular wait | P1 waits for P2, which waits for P1 | Cannot form when partial-bundle waiting is removed |

The separate unsafe demo has two real workers holding different mutexes and
trying the opposite mutex. A rendezvous ensures both attempts observe EBUSY;
another prevents early release from hiding the cycle. It prints P1->P2->P1,
then releases both first locks and joins. It demonstrates the equivalent
wait-for cycle using nonblocking second attempts rather than leaving a real
application hung. This is a bounded demonstration, not the normal prevention
mechanism and not a claimed general-purpose recovery algorithm.

Run reversed_order.txt in normal mode to see prevention change the outcome:
one episode owns the complete XRAY/MRI bundle, the other waits without holding
any part, then both finish. The winner can vary with OS scheduling. Both always
finish by virtual time 12; average resource wait is 3, total acquisitions per
resource are 2, and successful checks report zero violations and zero deadlocks.
Conservative reservation reduces concurrent use of assets and can increase
waiting or lower throughput. It provides no FIFO resource fairness guarantee.
Memory FIFO fairness is a separate, strictly enforced default rule. Explicit
experiments add cycle detection/recovery, FIFO resource reservations, memory
capacity/compaction, aging, and a local dashboard; see
[EXPERIMENTS.md](EXPERIMENTS.md). Stock management remains unimplemented.

## Machine-readable result

A2 PROCESS rows gain one final RESOURCE_WAIT integer:

`PROCESS,ID,ARRIVAL,PRIORITY,SERVICE,START,COMPLETION,WAITING,TURNAROUND,RESPONSE,MEM_ADMIT,MEM_WAIT,READY_WAIT,RESOURCE_WAIT`

All process rows are ID-sorted. Then output A2's eight SUMMARY records in the
same order and the SPACE POOL record. Append one RESOURCE row per declared
instance, sorted by resource ID, followed by three CHECK rows:

```text
RESOURCE,RESOURCE_ID,1,MAX_SIMULTANEOUS_HOLDERS,ACQUISITIONS,WAIT_EVENTS
CHECK,EXCLUSIVITY_VIOLATIONS,0
CHECK,UNRESOLVED_DEADLOCKS,0
CHECK,COMPLETED_COUNT,N
```

These labels describe fields; actual names/counts replace placeholders and no
header is printed. Maximum holders counts the observed exclusive physical
reservation (zero for unused declarations). ACQUISITIONS counts logical acquire
actions. WAIT_EVENTS counts unsuccessful acquisition attempts, including retries
that still conflict; the trace identifies the actual conflicting bundle asset.
CHECK rows are emitted only after successful completion and ownership cleanup;
an unexpected unsatisfiable state fails clearly rather than claiming success.

Total waiting decomposes as:

`C - A - B = MEM_WAIT + READY_WAIT + RESOURCE_WAIT`

MEM_WAIT = memory admission - arrival. RESOURCE_WAIT sums virtual intervals
between resource block and successful grant. READY_WAIT is the remainder,
including preempted slices. First start is the first doctor dispatch, so an
immediate offset-zero acquisition block can still have response zero.

All A2 metric definitions remain: throughput N/E, doctors 100*sum(service)/(2E),
memory 100*time-weighted occupied slots/(6E), memory wait, peak occupancy, and
maximum free-slots-minus-largest-hole fragmentation. E is first arrival through
last completion. Shared-resource waiting consumes no service and keeps memory.
Unchanged A2 baseline inputs give exactly the same numeric results, plus zero
RESOURCE_WAIT and the CHECK records; no RESOURCE rows appear without declarations.

## Observed resource comparison

For FCFS / FIRST_FIT, independent.txt and shared_nurse.txt have identical two
patients, arrivals, service durations (4 each), and one-slot requests. The former
uses two nurse copies; the latter uses the same nurse for both patients.

| Resource model | Avg total wait | Avg resource wait | Last completion | Throughput | Doctor utilization | Memory utilization |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Separate NURSE_1 and NURSE_2 | 0 | 0 | 4 | 0.500 | 100% | 33.333% |
| Shared NURSE_1 | 2 | 2 | 8 | 0.250 | 50% | 25% |

Separate instances are acquired by different real workers before either is
released, with overlapping ownership over [0,4). For the shared instance one
patient blocks and wakes at 4, so two acquisitions are serialized. Which patient
waits is not deterministic. Each nurse's occupied interval covers the full
observation period in its case (100% resource reservation utilization), while
reduced doctor/memory utilization shows the impact of that exclusive bottleneck.
Resource utilization is explained from trace reservation intervals; the mandated
machine-readable schema intentionally includes only the specified resource counts.

The contention.txt workload combines FIFO bed waiting and XRAY blocking in a
single run. Fragmentation.txt distinguishes allocators; the A2 README gives
all nine measured policy combinations. Zero modeled switching cost does not
mean threads have no real overhead: mutex/condition/creation costs affect wall
execution, but the virtual-time metrics intentionally do not charge them.

## Complete deterministic example

`./hospital-final samples/final/independent.txt FCFS FIRST_FIT` outputs:

```text
PROCESS,P1,0,1,4,0,4,0,4,0,0,0,0,0
PROCESS,P2,0,1,4,0,4,0,4,0,0,0,0,0
SUMMARY,AVERAGE_WAITING,0.000000
SUMMARY,AVERAGE_TURNAROUND,4.000000
SUMMARY,AVERAGE_RESPONSE,0.000000
SUMMARY,THROUGHPUT,0.500000000000000
SUMMARY,SERVICE_UTILIZATION_PCT,100.000000
SUMMARY,AVERAGE_MEMORY_WAIT,0.000000
SUMMARY,COMPLETED_COUNT,2
SUMMARY,BLOCKED_FOR_MEMORY_COUNT,0
POOL,SPACE,6,2,33.333333,1
RESOURCE,NURSE_1,1,1,1,0
RESOURCE,NURSE_2,1,1,1,0
CHECK,EXCLUSIVITY_VIOLATIONS,0
CHECK,UNRESOLVED_DEADLOCKS,0
CHECK,COMPLETED_COUNT,2
```

## Verification and submission

`make test` runs A1 regressions, independent A2 reference comparisons, direct
memory-placement checks, same-resource contention, independent copies,
wake-up, repeated/equal-offset acquisitions, resource-retaining preemption,
completion-offset releases, mixed-bundle stress, invalid definitions, and
repeated bounded unsafe demonstrations. Trace validation reconstructs ownership
and blocked-time intervals. `make test-ubsan` checks undefined behavior. Clang
static analysis is clean. On this host even empty AddressSanitizer/ThreadSanitizer
programs hang/crash, respectively; no successful result is claimed for them.

`make package` produces a standalone FinalProject_Hospital.zip, separate from
the A2 checkpoint ZIP. Include all source, Makefile, README, design/presentation
docs, examples, tests, comparison tools, and manifest. Build and test after
extracting. One member submits on the Final Project Classroom assignment.
The specification lists November 21, 2026 EoD and a joint November 23 presentation
(five minutes plus five minutes Q&A). All members must understand the whole model.
