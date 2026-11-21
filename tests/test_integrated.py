"""A2 unit-time oracle, final safety checks, and real worker stress tests."""
import argparse
from collections import deque
import csv
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "hospital"
A2_BINARY = ROOT / "hospital-a2"
FINAL_BINARY = ROOT / "hospital-final"
A2_ONLY = False
SCHEDULERS = ("FCFS", "PRIORITY", "PRIORITY_PREEMPTIVE")
ALLOCATORS = ("FIRST_FIT", "BEST_FIT", "WORST_FIT")
KEYS = ("AVERAGE_WAITING", "AVERAGE_TURNAROUND", "AVERAGE_RESPONSE", "THROUGHPUT",
        "SERVICE_UTILIZATION_PCT", "AVERAGE_MEMORY_WAIT", "COMPLETED_COUNT",
        "BLOCKED_FOR_MEMORY_COUNT")


def encode(patients):
    return f"{len(patients)}\n2\n" + "".join(
        ",".join(map(str, p)) + "\n" for p in patients)


def run(data, scheduler="FCFS", allocator="FIRST_FIT", final=False, trace=False,
        binary=None):
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory) / "input.txt"
        source.write_text(data)
        trace_file = Path(directory) / "trace.csv"
        args = [str(binary or BINARY), str(source), scheduler, allocator]
        if final:
            args.append("--final")
        if trace:
            args += ["--trace", str(trace_file)]
        result = subprocess.run(args, capture_output=True, text=True, timeout=10)
        events = list(csv.reader(trace_file.read_text().splitlines())) if trace_file.exists() else []
        return result, events


def reference(patients, scheduler, allocator):
    """Independent fixed-tick model; all state is Python IDs and six slots."""
    jobs = {p[0]: p for p in patients}
    remaining = {p[0]: p[3] for p in patients}
    ready, active = set(), set()
    queue = deque()
    starts, admissions, completions = {}, {}, {}
    slots = [None] * 6
    peak = fragmentation = area = 0
    time = min(p[1] for p in patients)

    def holes():
        result = []
        for i in range(6):
            if slots[i] is None and (i == 0 or slots[i-1] is not None):
                end = i
                while end < 6 and slots[end] is None:
                    end += 1
                result.append((i, end-i))
        return result

    def observe():
        nonlocal peak, fragmentation
        occupied = sum(p is not None for p in slots)
        peak = max(peak, occupied)
        largest = max((length for _, length in holes()), default=0)
        fragmentation = max(fragmentation, 6-occupied-largest)

    def priority(pid):
        return jobs[pid][2], jobs[pid][1], pid

    def order(pid):
        return (jobs[pid][1], pid) if scheduler == "FCFS" else priority(pid)

    while len(completions) < len(patients):
        for pid in sorted(active.copy()):
            if remaining[pid] == 0:
                active.remove(pid)
                completions[pid] = time
                slots[:] = [None if owner == pid else owner for owner in slots]
                observe()
        queue.extend(sorted(p[0] for p in patients if p[1] == time))
        while queue:
            pid = queue[0]
            candidates = [(start, length) for start, length in holes()
                          if length >= jobs[pid][5]]
            if not candidates:
                break
            if allocator == "BEST_FIT":
                start, _ = min(candidates, key=lambda h: (h[1], h[0]))
            elif allocator == "WORST_FIT":
                start, _ = min(candidates, key=lambda h: (-h[1], h[0]))
            else:
                start, _ = candidates[0]
            slots[start:start+jobs[pid][5]] = [pid] * jobs[pid][5]
            admissions[pid] = time
            ready.add(queue.popleft())
            observe()
        while ready:
            candidate = min(ready, key=order)
            if len(active) == 2:
                if scheduler != "PRIORITY_PREEMPTIVE":
                    break
                victim = max(active, key=priority)
                if jobs[candidate][2] >= jobs[victim][2]:
                    break
                active.remove(victim)
                ready.add(victim)
            ready.remove(candidate)
            active.add(candidate)
            starts.setdefault(candidate, time)
        if len(completions) == len(patients):
            break
        for pid in active:
            remaining[pid] -= 1
        area += sum(owner is not None for owner in slots)
        time += 1
    result = {}
    for pid, arrival, priority_value, service, _, _, _ in patients:
        tat = completions[pid]-arrival
        wt = tat-service
        mw = admissions[pid]-arrival
        result[pid] = (arrival, priority_value, service, starts[pid], completions[pid],
                       wt, tat, starts[pid]-arrival, admissions[pid], mw, wt-mw)
    elapsed = max(completions.values())-min(p[1] for p in patients)
    return result, (peak, 100*area/(6*elapsed), fragmentation)


class IntegratedTests(unittest.TestCase):
    def setUp(self):
        # The independently runnable A2 archive excludes final demonstrations.
        a2_cases = {
            "test_random_a2_against_unit_time_oracle",
            "test_head_of_line_blocks_smaller_later_request",
            "test_full_capacity_and_idle_time", "test_large_integer_times",
            "test_invalid_input",
            "test_cli_options_fail_without_export",
        }
        if A2_ONLY and self._testMethodName not in a2_cases:
            self.skipTest("Final-project test excluded from the A2 checkpoint")

    def parse(self, data, scheduler="FCFS", allocator="FIRST_FIT", final=False,
              trace=False, binary=None):
        result, events = run(data, scheduler, allocator, final, trace, binary)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, "")
        rows = list(csv.reader(result.stdout.splitlines()))
        process_rows = [r for r in rows if r[0] == "PROCESS"]
        self.assertEqual([r[1] for r in process_rows], sorted(r[1] for r in process_rows))
        self.assertTrue(all(len(r) == (14 if final else 13) for r in process_rows))
        processes = {r[1]: tuple(map(int, r[2:])) for r in process_rows}
        self.assertEqual(len(processes), int(data.splitlines()[0]))
        summaries = [r for r in rows if r[0] == "SUMMARY"]
        self.assertEqual(tuple(r[1] for r in summaries), KEYS)
        summary = {r[1]: float(r[2]) for r in summaries}
        pools = [r for r in rows if r[0] == "POOL"]
        self.assertEqual(len(pools), 1)
        self.assertEqual(pools[0][:3], ["POOL", "SPACE", "6"])
        self.assertEqual(len(pools[0]), 6)
        for p in processes.values():
            a, _, b, start, c, wt, tat, rt, m, mw, rw = p[:11]
            resource_wait = p[11] if final else 0
            self.assertGreaterEqual(start, m)
            self.assertGreaterEqual(m, a)
            self.assertGreaterEqual(c, start+b)
            self.assertEqual((tat, wt, rt, mw), (c-a, c-a-b, start-a, m-a))
            self.assertEqual(wt, mw+rw+resource_wait)
            self.assertGreaterEqual(rw, 0)
            self.assertGreaterEqual(resource_wait, 0)
        elapsed = max(p[4] for p in processes.values())-min(p[0] for p in processes.values())
        expected = (
            sum(p[5] for p in processes.values())/len(processes),
            sum(p[6] for p in processes.values())/len(processes),
            sum(p[7] for p in processes.values())/len(processes),
            len(processes)/elapsed,
            100*sum(p[2] for p in processes.values())/(2*elapsed),
            sum(p[9] for p in processes.values())/len(processes),
            len(processes), sum(p[9] > 0 for p in processes.values()),
        )
        for key, expected_value in zip(KEYS, expected):
            self.assertAlmostEqual(summary[key], expected_value,
                                   delta=1e-15 if key == "THROUGHPUT" else 0.00000051)
        for r in summaries[-2:]:
            self.assertRegex(r[2], r"^\d+$")
        peak, utilization, fragmentation = int(pools[0][3]), float(pools[0][4]), int(pools[0][5])
        self.assertTrue(0 <= peak <= 6 and 0 <= utilization <= 100 and 0 <= fragmentation <= 5)
        tail = []
        if final:
            resources = [r for r in rows if r[0] == "RESOURCE"]
            self.assertEqual([r[1] for r in resources], sorted(r[1] for r in resources))
            for r in resources:
                self.assertEqual(len(r), 6)
                self.assertEqual(int(r[2]), 1)
                self.assertTrue(0 <= int(r[3]) <= 1)
                self.assertGreaterEqual(int(r[4]), 0)
                self.assertGreaterEqual(int(r[5]), 0)
            checks = [r for r in rows if r[0] == "CHECK"]
            self.assertEqual(checks, [["CHECK", "EXCLUSIVITY_VIOLATIONS", "0"],
                                     ["CHECK", "UNRESOLVED_DEADLOCKS", "0"],
                                     ["CHECK", "COMPLETED_COUNT", str(len(processes))]])
            tail = resources+checks
        self.assertEqual(rows, process_rows+summaries+pools+tail)
        return processes, (peak, utilization, fragmentation), rows, events

    def check_trace(self, events, processes):
        reserved, held, blocked = {}, {}, {}
        waits = {pid: 0 for pid in processes}
        workers = set()
        for event in events:
            self.assertEqual(len(event), 9)
            _, time, _, thread, _, pid, action, _, resource = event
            time = int(time)
            if action == "WORKER_READY":
                workers.add(thread)
            elif action == "RESERVE":
                self.assertNotIn(resource, reserved)
                reserved[resource] = pid
            elif action == "ACQUIRE":
                self.assertEqual(reserved[resource], pid)
                self.assertNotIn(resource, held)
                held[resource] = pid
            elif action == "RELEASE":
                self.assertEqual(held.pop(resource), pid)
            elif action == "UNRESERVE":
                self.assertEqual(reserved.pop(resource), pid)
                self.assertNotIn(resource, held)
            elif action == "BLOCK":
                blocked.setdefault(pid, time)
            elif action == "UNBLOCK":
                waits[pid] += time-blocked.pop(pid)
        self.assertEqual(reserved, {})
        self.assertEqual(held, {})
        self.assertEqual(blocked, {})
        for pid, p in processes.items():
            self.assertEqual(p[11], waits[pid])
        return workers

    def test_random_a2_against_unit_time_oracle(self):
        rng = random.Random(37102)
        for case in range(100):
            patients = [(f"P{i+1}", rng.randrange(13), rng.randrange(1,5),
                         rng.randrange(1,9), "TEST", rng.randrange(1,7), 0)
                        for i in range(rng.randrange(1,10))]
            rng.shuffle(patients)
            for scheduler in SCHEDULERS:
                for allocator in ALLOCATORS:
                    with self.subTest(case=case, scheduler=scheduler, allocator=allocator):
                        actual, pool, _, _ = self.parse(encode(patients), scheduler, allocator)
                        expected, expected_pool = reference(patients, scheduler, allocator)
                        self.assertEqual(actual, expected)
                        self.assertEqual((pool[0],pool[2]), (expected_pool[0],expected_pool[2]))
                        self.assertAlmostEqual(pool[1], expected_pool[1], delta=0.00000051)
        sample = (ROOT/"samples/a2/fragmentation.txt").read_text()
        for scheduler in SCHEDULERS:
            for allocator in ALLOCATORS:
                _, _, rows, _ = self.parse(sample,scheduler,allocator)
                fixture = ROOT/f"samples/a2/expected/{scheduler}.{allocator}.csv"
                self.assertEqual(rows,list(csv.reader(fixture.read_text().splitlines())))

    def test_head_of_line_blocks_smaller_later_request(self):
        patients = [("P1",0,3,4,"A",4,0), ("P2",1,1,2,"B",3,0), ("P3",1,1,1,"C",1,0)]
        result, _, _, _ = self.parse(encode(patients))
        self.assertEqual(result["P2"][8], 4)
        self.assertEqual(result["P3"][8], 4)

    def test_full_capacity_and_idle_time(self):
        patients = [("P1",5,1,2,"A",6,0), ("P2",20,1,1,"B",6,0)]
        for allocator in ALLOCATORS:
            result, pool, _, _ = self.parse(encode(patients), allocator=allocator)
            self.assertEqual(result["P1"][3:5], (5,7))
            self.assertEqual(result["P2"][3:5], (20,21))
            self.assertEqual(pool, (6,18.75,0))

    def test_large_integer_times(self):
        maximum = 2147483647
        patients = [(f"P{i}",maximum,1,maximum,"A",6,0) for i in range(1,4)]
        for allocator in ALLOCATORS:
            p, pool, _, _ = self.parse(encode(patients), allocator=allocator)
            for i in range(1,4):
                self.assertEqual(p[f"P{i}"][3:5], (i*maximum,(i+1)*maximum))
            self.assertEqual(pool, (6,100.0,0))

    def test_repeated_mixed_bundle_stress(self):
        rng = random.Random(20261123)
        for case in range(20):
            patients = [(f"P{i}",rng.randrange(4),rng.randrange(1,4),5,
                         "TEST",rng.randrange(1,4),0) for i in range(8)]
            actions = []
            for p in patients:
                first, second = rng.sample(["XRAY","MRI","ROOM_1"],2)
                actions += [f"{p[0]},0,ACQUIRE,{first},1",
                            f"{p[0]},1,ACQUIRE,{second},1",
                            f"{p[0]},2,RELEASE,{first},1",
                            f"{p[0]},3,ACQUIRE,{first},1",
                            f"{p[0]},4,RELEASE,{second},1",
                            f"{p[0]},5,RELEASE,{first},1"]
            data = encode(patients)+"3\nXRAY,1\nMRI,1\nROOM_1,1\n48\n"+"\n".join(actions)+"\n"
            for scheduler in SCHEDULERS:
                with self.subTest(case=case,scheduler=scheduler):
                    p, _, _, events = self.parse(data,scheduler,final=True,trace=True)
                    self.check_trace(events,p)

    def test_baseline_final_matches_a2_exactly(self):
        data = (ROOT / "samples/a2/hospital.txt").read_text()
        for scheduler in SCHEDULERS:
            for allocator in ALLOCATORS:
                _, _, a2_rows, _ = self.parse(data, scheduler, allocator)
                _, _, final_rows, _ = self.parse(data, scheduler, allocator, final=True)
                stripped = [r[:-1] if r[0] == "PROCESS" else r for r in final_rows
                            if r[0] != "CHECK"]
                self.assertEqual(a2_rows, stripped)
                for r in final_rows:
                    if r[0] == "PROCESS":
                        self.assertEqual(r[-1], "0")

    def test_separate_checkpoint_executables(self):
        data = (ROOT / "samples/a2/hospital.txt").read_text()
        self.parse(data, binary=A2_BINARY)
        self.parse(data, binary=FINAL_BINARY, final=True)
        resources = (ROOT / "samples/final/contention.txt").read_text()
        result, _ = run(resources, binary=A2_BINARY)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "")

    def test_final_workloads_and_interleavings(self):
        for filename in ["contention", "independent", "reversed_order"]:
            data = (ROOT / f"samples/final/{filename}.txt").read_text()
            for scheduler in SCHEDULERS:
                for allocator in ALLOCATORS:
                    for repetition in range(3):
                        with self.subTest(file=filename, scheduler=scheduler,
                                          allocator=allocator, repetition=repetition):
                            p, _, rows, events = self.parse(data, scheduler, allocator,
                                                            final=True, trace=True)
                            workers = self.check_trace(events, p)
                            self.assertEqual(len(workers), 2)
                            if filename == "independent":
                                self.assertTrue(all(v[11] == 0 for v in p.values()))
                                self.assertTrue(all(v[4] == 4 for v in p.values()))
                                acquire_indices = [i for i,e in enumerate(events) if e[6] == "ACQUIRE"]
                                release_indices = [i for i,e in enumerate(events) if e[6] == "RELEASE"]
                                self.assertLess(max(acquire_indices), min(release_indices))
                            else:
                                self.assertGreater(sum(v[11] for v in p.values()), 0)
                                self.assertGreater(sum(int(r[5]) for r in rows if r[0] == "RESOURCE"), 0)

    def test_repeated_acquisition_episodes(self):
        data = "2\n2\nP1,0,2,5,A,2,0\nP2,0,1,5,B,2,0\n1\nXRAY,1\n8\n"
        for pid in ["P1", "P2"]:
            data += (f"{pid},0,ACQUIRE,XRAY,1\n{pid},1,RELEASE,XRAY,1\n"
                     f"{pid},2,ACQUIRE,XRAY,1\n{pid},5,RELEASE,XRAY,1\n")
        for scheduler in SCHEDULERS:
            p, _, rows, events = self.parse(data, scheduler, final=True, trace=True)
            self.check_trace(events, p)
            self.assertEqual(next(r for r in rows if r[0] == "RESOURCE")[4], "4")

    def test_preemption_retains_memory_and_resources(self):
        data = ("3\n2\nP1,0,3,5,A,2,0\nP2,0,2,5,B,2,0\nP3,1,1,2,C,2,0\n"
                "1\nXRAY,1\n4\nP1,0,ACQUIRE,XRAY,1\nP1,5,RELEASE,XRAY,1\n"
                "P3,0,ACQUIRE,XRAY,1\nP3,2,RELEASE,XRAY,1\n")
        p, _, _, events = self.parse(data, "PRIORITY_PREEMPTIVE", final=True, trace=True)
        self.check_trace(events, p)
        self.assertEqual(p["P3"][11], 4)
        self.assertEqual(p["P1"][4], 5)

    def test_release_and_acquire_at_same_offset(self):
        data = ("1\n2\nP1,0,1,2,A,1,0\n1\nXRAY,1\n4\n"
                "P1,0,ACQUIRE,XRAY,1\nP1,1,RELEASE,XRAY,1\n"
                "P1,1,ACQUIRE,XRAY,1\nP1,2,RELEASE,XRAY,1\n")
        p, _, _, events = self.parse(data, final=True, trace=True)
        self.check_trace(events, p)
        self.assertEqual(p["P1"][4], 2)

    def test_unused_inventory_sorted(self):
        data = "1\n2\nP1,0,1,1,A,1,0\n3\nXRAY,1\nROOM_2,1\nMRI,1\n0\n"
        _, _, rows, _ = self.parse(data, final=True)
        self.assertEqual([r for r in rows if r[0] == "RESOURCE"],
                         [["RESOURCE",name,"1","0","0","0"] for name in ["MRI","ROOM_2","XRAY"]])

    def test_output_file_and_trace_separation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source, output, trace = path/"input", path/"result", path/"trace"
            source.write_text((ROOT/"samples/final/independent.txt").read_text())
            result = subprocess.run([str(BINARY),str(source),"FCFS","FIRST_FIT",
                                     str(output),"--trace",str(trace)],
                                    capture_output=True,text=True,timeout=10)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual(result.stdout,"")
            self.assertTrue(output.read_text().startswith("PROCESS,"))
            self.assertTrue(trace.read_text().startswith("EVENT,"))
            original = source.read_text()
            for destination in [source, path/"alias"]:
                if destination != source:
                    destination.hardlink_to(source)
                result = subprocess.run([str(BINARY),str(source),"FCFS","FIRST_FIT",str(destination)],
                                        capture_output=True,text=True,timeout=10)
                self.assertNotEqual(result.returncode,0)
                self.assertEqual(source.read_text(),original)

    def test_bounded_deadlock_demo(self):
        for _ in range(15):
            result = subprocess.run([str(BINARY),"--deadlock-demo"],
                                    capture_output=True,text=True,timeout=5)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertIn("WAIT_FOR_CYCLE,P1->P2->P1",result.stdout)
            self.assertIn("BOUNDED_EXIT,RESOURCES_RELEASED",result.stdout)

    def test_invalid_input(self):
        base = "1\n2\nP1,0,1,3,A,1,0\n"
        invalid = [
            base.replace("A,1,0", "A,7,0"), base.replace("A,1,0", "A,0,0"),
            base.replace("A,1,0", "A,1,1"), base.replace("P1,", "P 1,"),
            base.replace("3,A", "3x,A"), base.replace("3,A", "-3,A"),
            base.replace("A,1,0", "A,1"), base+"P2,0,1,1,A,1,0\n",
            base+"1\nXRAY,1\n", base+"1\nINVALID,1\n0\n",
            base+"1\nXRAY,2\n0\n", base+"2\nXRAY,1\nXRAY,1\n0\n",
            base+"1\nXRAY,1\n1\nP1,0,ACQUIRE,XRAY,1\n",
            base+"1\nXRAY,1\n1\nP1,0,RELEASE,XRAY,1\n",
            base+"1\nXRAY,1\n2\nP1,4,ACQUIRE,XRAY,1\nP1,4,RELEASE,XRAY,1\n",
            base+"1\nXRAY,1\n2\nP2,0,ACQUIRE,XRAY,1\nP2,2,RELEASE,XRAY,1\n",
            base+"1\nXRAY,1\n2\nP1,0,ACQUIRE,MRI,1\nP1,2,RELEASE,MRI,1\n",
            base+"1\nXRAY,1\n2\nP1,2,ACQUIRE,XRAY,1\nP1,1,RELEASE,XRAY,1\n",
            base+"1\nXRAY,1\n3\nP1,0,ACQUIRE,XRAY,1\nP1,1,ACQUIRE,XRAY,1\nP1,2,RELEASE,XRAY,1\n",
            base+"0\n1\nP1,0,ACQUIRE,XRAY,1\n",
            base+"1\nXRAY,1\n0\nextra\n", base+"0\n0\x00\n",
        ]
        for data in invalid:
            with self.subTest(data=data):
                result, _ = run(data)
                self.assertNotEqual(result.returncode,0)
                self.assertEqual(result.stdout,"")
                self.assertTrue(result.stderr)

    def test_cli_options_fail_without_export(self):
        source = str(ROOT/"samples/a2/hospital.txt")
        for args in [
            [source,"RR","FIRST_FIT"], [source,"FCFS","NO_FIT"],
            [source,"FCFS","FIRST_FIT","--trace"],
            [source,"FCFS","FIRST_FIT","--trace","--final"],
            [source,"FCFS","FIRST_FIT","--unknown"],
        ]:
            with self.subTest(args=args):
                result = subprocess.run([str(BINARY),*args],capture_output=True,
                                        text=True,timeout=10)
                self.assertNotEqual(result.returncode,0)
                self.assertEqual(result.stdout,"")
                self.assertTrue(result.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary",type=Path,default=BINARY)
    parser.add_argument("--a2-binary",type=Path,default=A2_BINARY)
    parser.add_argument("--final-binary",type=Path,default=FINAL_BINARY)
    parser.add_argument("--a2-only",action="store_true")
    parser.add_argument("--failfast",action="store_true")
    args = parser.parse_args()
    BINARY, A2_BINARY, FINAL_BINARY = (p.resolve() for p in
                                     (args.binary,args.a2_binary,args.final_binary))
    A2_ONLY = args.a2_only
    unittest.main(argv=[__file__],verbosity=2,failfast=args.failfast)
