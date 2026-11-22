# Design choices and correctness arguments

## Reuse A1 scheduling

The existing selection, victim ordering, and dispatch helpers remain the only
scheduling implementation. The integrated controller adds admission gates and
resource transitions around them. This keeps preemption/tie-breaking behavior
consistent and allows the original CLI and expected exports to remain valid.
Service and remaining service stay separate; first start is set only once.

## Explicit slots instead of an abstract allocation counter

A count of free beds cannot distinguish four adjacent slots from four isolated
slots. The six-owner array makes contiguous holes and overlap observable.
First/Best/Worst Fit use the same scan, differing only in hole choice. Strict
comparison retains the lowest-address tie-break. Clearing owners coalesces
adjacent holes without a second structure that could drift out of sync.

Memory admission has its own arrival/ID-sorted FIFO. Scheduler priority cannot
skip its head: admission fairness and service priority are distinct concepts.
Only completion frees slots. Holding memory during ready/resource waiting is
required even though it can lower overall utilization. Pool occupancy is
integrated over virtual time for utilization; peak and fragmentation are
sampled after each state update, including zero-duration intermediate states.

## One coordinator, two actual workers

The coordinator alone writes simulation time, process state, remaining work,
ready queues, doctor assignments, and the bed map. Two persistent pthreads
execute actual resource operations. This avoids N OS threads and avoids making
virtual service depend on unpredictable kernel scheduling speed.

A job mutex/condition variable distributes up to two action jobs per batch.
Workers record real thread IDs and rendezvous before entering resource code.
Resource ownership, reservations, acquisition counters, and release generation
are protected together by one resource mutex; availability checking and
assignment are one atomic operation. Separate physical resource copies can
remain owned by different patients across the same service interval. Metadata
updates are brief serialized critical sections, not long global service locks.

Workers publish results under the job mutex and signal the coordinator. The
coordinator waits in a predicate loop and reads patient action fields only once
the batch completes. This establishes a happens-before relationship even for
fields not guarded by the resource mutex during later coordinator reads. A
worker never writes coordinator-owned process state. The coordinator must not
advance while a batch is unfinished. POSIX condition waits replace polling,
busy-waiting, and correctness based on arbitrary sleeps.

## Why blocked patients do not park a worker

If both OS workers slept indefinitely inside resource acquisition, the holder
might be READY without any worker available to execute its release. Instead a
failed action publishes BLOCK; the coordinator marks BLOCKED_RESOURCE and frees
the doctor while the thread returns to its job wait. A release changes a
monotonic generation, triggering retry jobs for previously blocked patients.
The failed attempt records the generation it actually observed under the
resource mutex, avoiding a lost wake-up if another worker releases in the same
batch. Successful retries accumulate ResourceWait, enter READY, and need service
scheduling again. Waiting never advances that patient's WORK_OFFSET.

## Prevention by complete acquisition-episode reservation

An episode starts with ACQUIRE when the logical held set is empty and ends when
RELEASE empties it. Validation scans the known input action sequence, rejects
unbalanced/double/unheld operations, and attaches the episode's union of resource
IDs to its first acquire. The worker atomically checks and reserves that entire
union before granting the first logical acquire. On failure it reserves nothing.
Later operations follow their input offsets and order. Physical reservations
remain until the episode's held set is empty, including reservations of future
assets and early logical releases. Traces distinguish RESERVE/UNRESERVE from
ACQUIRE/RELEASE so this conservative lifetime is visible rather than hidden.

Proof of progress: a blocked acquisition episode holds no bundle. A reserved
episode already owns every resource it can request before becoming empty, so
it cannot block on a different owner's resource. Thus hold-and-wait is removed
and the normal resource wait-for graph cannot contain a cycle. Simulated
preemption retains the entire reservation; releasing a doctor does not break
this property. With finite arrivals and positive finite service, admitted
holders can be rescheduled and finish. Fixed-capacity memory admission then
makes progress as completions release space. Unexpected unsatisfiable states
produce an explicit error, never a silent indefinite wait.

Trade-offs: reservation can serialize opposite-order episodes and hold unused
resources longer than each logical acquisition. It can increase resource/ready/
memory waiting and reduce throughput. Resource admission is not strictly FIFO;
no fairness or starvation guarantee is claimed for an unending input stream.
This policy was chosen over rejecting inverted resource order or implementing
complex rollback, so valid opposite-order input still completes. It is active
by default and cannot be disabled in normal graded runs. Recovery is optional
and is now available behind `--experimental --recovery`; default graded runs
retain prevention. See [EXPERIMENTS.md](EXPERIMENTS.md) for rollback/restore
invariants, FIFO resource reservation, and other optional tradeoffs.

## Bounded unsafe demonstration

Two real threads lock different mutexes (XRAY and MRI), rendezvous, and each
trylocks the other. A second rendezvous ensures neither releases its first
mutex until both attempts have observed EBUSY. This establishes the equivalent
P1 -> P2 -> P1 wait-for cycle. They then release their own mutexes and join; no
thread ever performs an indefinitely blocking second lock. The barriers, not
a guessed sleep duration, force the interleaving. This separate mode displays
the unsafe pattern; normal mode uses the prevention rule above.

## Time and reporting

Virtual integer time measures simulated service/waits, not elapsed wall-clock
thread overhead. Events jump to the next arrival, completion, or work-relative
resource offset. Completion-offset actions must execute and release before
termination/memory deallocation. Baselines without actions follow exactly A2's
completion -> arrival -> memory admission -> scheduling order. Final worker
races can change outcomes; safety, work conservation, and metric decomposition
remain invariant. First start can precede an immediate offset-zero resource
block because dispatch has already occurred; the resource wait is counted
separately from response.

Printing is a separate final phase. Records are sorted before pointer ownership
is established; result formatting never changes scheduling. Total waiting is
C-A-B; memory waiting is M-A; accumulated blocked durations give ResourceWait;
ReadyWait is the remainder. All successful runs assert empty memory and resource
ownership. Input validation and explicit ownership errors are retained in release
builds; additional assertions detect internal invariants during development.
