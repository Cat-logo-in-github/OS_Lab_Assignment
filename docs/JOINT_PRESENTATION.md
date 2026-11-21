# Joint A2 / Final presentation and viva

Team: Yesirat, Parshwa Doshi, Sudyotman Sudershan.
The specification provides five minutes to present and five minutes for Q&A.
All members must understand all components; no live modification is required.

## Five-minute sequence

**0:00-0:40 - Model and retained A1**
Patients are processes, two doctors are virtual CPUs, six adjacent bed slots
are contiguous memory, and named nurse/room/diagnostic assets are shared
exclusive resources. The three Hospital schedulers are retained unchanged.

**0:40-1:40 - A2 admission and actual nine-way comparison**

```sh
make
./hospital-a2 samples/a2/hospital.txt PRIORITY_PREEMPTIVE BEST_FIT
python3 tools/compare_integrated.py samples/a2/fragmentation.txt
```

Explain First/Best/Worst Fit, lowest-address ties, strict FIFO head-of-line
blocking, no compaction, and retention until completion. On the comparison
workload Best Fit + preemptive Priority finishes at 22 versus First Fit's 23,
while Worst Fit has lower memory wait without the earliest completion.

**1:40-2:50 - Real concurrency and integration**

```sh
./hospital-final samples/final/contention.txt PRIORITY_PREEMPTIVE FIRST_FIT --trace /tmp/contention-trace.csv
./hospital-final samples/final/independent.txt FCFS FIRST_FIT --trace /tmp/independent-trace.csv
cat /tmp/independent-trace.csv
```

Point out two distinct real worker thread IDs and WORKER_READY entries before
resource operations. Conflicting requests block/wake; independent nurse copies
can both be owned. Memory remains held while blocked, and blocked patients
release doctors. Explain C-A-B = memory wait + ready wait + resource wait.

**2:50-4:10 - Unsafe cycle and safe prevention**

```sh
./hospital-final --deadlock-demo
./hospital-final samples/final/reversed_order.txt FCFS FIRST_FIT --trace /tmp/safe-trace.csv
```

Name the four conditions: mutual exclusion, hold-and-wait, no preemption,
circular wait. The bounded two-thread demo exposes a cycle using trylocks;
normal all-or-nothing episode reservation breaks hold-and-wait. The opposite
resource order completes safely. State the conservative reservation/fairness
trade-off and distinguish logical release from physical unreservation.

**4:10-5:00 - Correctness, baseline, and deliverables**

```sh
./hospital-final samples/a2/hospital.txt PRIORITY_PREEMPTIVE BEST_FIT
make test
```

The resource-free final baseline reproduces A2 metrics exactly. Successful
CHECK rows have zero exclusivity violations/deadlocks and all patients completed.
Show separate independently runnable Assignment2 and FinalProject ZIP files.

## Short viva answers

- **Why slots, not a free counter?** Contiguity and fragmentation require positions.
- **Why FIFO separate from scheduler?** Arrival fairness governs memory; urgency
  governs only already-admitted patients. Later small requests cannot bypass.
- **What is fragmentation?** Total free slots minus largest contiguous free run;
  it is distinct from time-weighted pool utilization and historical peak slots.
- **Why retain beds after preemption/blocking?** The specification's allocation
  lifetime is arrival admission through final completion, not one service slice.
- **What executes concurrently?** Two actual pthreads perform resource updates.
  The coordinator keeps a virtual clock and selects patients; OS scheduling
  chooses the real thread interleaving, not the simulated CPU policy.
- **How are shared fields safe?** Resource mutex for ownership/counters; job
  mutex/condition for jobs, barriers, completion, and publication. The coordinator
  updates process states only after worker batches complete.
- **Why not block the worker itself on an unavailable resource?** Both workers
  could become unavailable to execute the holder's release. Publish BLOCK and
  retry through synchronized events, leaving workers available for other jobs.
- **How avoid lost wake-ups?** Wait on predicates; a failed attempt records its
  release-generation snapshot under the resource mutex. Retry after changes.
- **Why acquire a bundle?** Remove hold-and-wait without rejecting reversed
  resource orders. Reserved assets may be unused longer; this is the cost.
- **Does doctor preemption release resources?** No; held/reserved assets remain.
- **How is the unsafe demo bounded?** Force both first locks and both trylock
  failures before either unlocks; never block on the second resource.
- **What would a faster implementation change?** More efficient queues/indexes
  for large workloads; finer metadata locks or a less conservative prevention
  policy could improve concurrency but complicate correctness.
- **How verified?** A1 regressions, an independent unit-time A2 oracle over all
  nine combinations, direct placement tests, repeated threaded stress, trace
  invariants, UBSan, and static analysis. ASan/TSan runtimes fail even on empty
  programs on this host, so do not claim they passed.
