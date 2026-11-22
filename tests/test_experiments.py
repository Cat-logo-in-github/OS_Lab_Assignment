"""Opt-in semantics, safety invariants, recovery, fairness, and reproducibility."""
import argparse
import csv
import json
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT/"hospital"


def invoke(data, flags=(), scheduler="FCFS", allocator="FIRST_FIT"):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory)
        source = path/"input.txt"; source.write_text(data)
        result = subprocess.run([str(BINARY),str(source),scheduler,allocator,
                                 "--snapshots",str(path/"frames.jsonl"),
                                 "--stats",str(path/"stats.json"),
                                 "--trace",str(path/"trace.csv"),*flags],
                                capture_output=True,text=True,timeout=10)
        frames = [json.loads(row) for row in (path/"frames.jsonl").read_text().splitlines()] if (path/"frames.jsonl").exists() else []
        stats = json.loads((path/"stats.json").read_text()) if (path/"stats.json").exists() else {}
        trace = list(csv.reader((path/"trace.csv").read_text().splitlines())) if (path/"trace.csv").exists() else []
        return result, frames, stats, trace


class Experiments(unittest.TestCase):
    def successful(self, data, flags=(), scheduler="FCFS", allocator="FIRST_FIT"):
        result, frames, stats, trace = invoke(data,flags,scheduler,allocator)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(result.stderr,"")
        rows = list(csv.reader(result.stdout.splitlines()))
        patients = {r[1]:list(map(int,r[2:])) for r in rows if r[0] == "PROCESS"}
        self.assertEqual(len(patients),int(data.splitlines()[0]))
        for p in patients.values():
            self.assertEqual(p[5],p[9]+p[10]+(p[11] if len(p)>11 else 0))
            self.assertTrue(all(value >= 0 for value in p))
        self.assertTrue(frames)
        self.assertEqual(frames[-1]["slots"],[None]*stats["capacity"])
        self.assertTrue(all(p["state"] == "TERMINATED" for p in frames[-1]["patients"]))
        for frame in frames:
            self.assertEqual(len(frame["slots"]),frame["capacity"])
            self.assertLessEqual(sum(p is not None for p in frame["doctors"]),2)
            for p in frame["patients"]:
                positions = [i for i,owner in enumerate(frame["slots"]) if owner == p["id"]]
                if positions:
                    self.assertEqual(len(positions),p["slots"])
                    self.assertEqual(positions,list(range(p["start_slot"],p["start_slot"]+p["slots"])))
        return patients,frames,stats,trace,result.stdout

    def test_no_option_default_results_identical(self):
        data = (ROOT/"samples/a2/fragmentation.txt").read_text()
        baseline = self.successful(data)[4]
        experiment = self.successful(data,["--experimental"])[4]
        self.assertEqual(baseline,experiment)

    def test_semantic_options_require_gate(self):
        data = (ROOT/"samples/a2/hospital.txt").read_text()
        for flags in [["--compact"],["--capacity","8"],["--admission","bypass"],
                      ["--aging","2"],["--recovery"],["--resource-fairness","fifo"]]:
            result,_,_,_ = invoke(data,flags,scheduler="PRIORITY")
            self.assertNotEqual(result.returncode,0)
            self.assertIn("--experimental",result.stderr)
            self.assertEqual(result.stdout,"")
        for allocator in ["NEXT_FIT","RANDOM_FIT"]:
            self.assertNotEqual(invoke(data,allocator=allocator)[0].returncode,0)

    def test_compaction_earlier_admission(self):
        data = (ROOT/"samples/experimental/compaction.txt").read_text()
        baseline = self.successful(data)[0]
        compact,_,stats,_,_ = self.successful(data,["--experimental","--compact"])
        self.assertEqual(baseline["P4"][8],6)
        self.assertEqual(compact["P4"][8],3)
        self.assertEqual((stats["compactions"],stats["moved_slots"]),(1,2))

    def test_capacity_and_invalid_capacity(self):
        data = "1\n2\nP1,0,1,1,A,8,0\n"
        self.assertNotEqual(invoke(data)[0].returncode,0)
        p,_,stats,_,_ = self.successful(data,["--experimental","--capacity","8"])
        self.assertEqual(stats["capacity"],8)
        self.assertEqual(p["P1"][4],1)
        for value in ["0","257","-1","eight"]:
            self.assertNotEqual(invoke(data,["--experimental","--capacity",value])[0].returncode,0)

    def test_bypass_and_bounded_overtaking(self):
        data = (ROOT/"samples/experimental/bypass.txt").read_text()
        strict = self.successful(data)[0]
        bypass = self.successful(data,["--experimental","--admission","bypass"])[0]
        bounded = self.successful(data,["--experimental","--admission","bypass","--max-bypass","1"])[0]
        self.assertEqual(strict["P3"][8],6)
        self.assertEqual(bypass["P3"][8],2)
        self.assertEqual(bypass["P4"][8],3)
        self.assertEqual(bounded["P4"][8],6)

    def test_aging_promotes_at_time_event(self):
        data = (ROOT/"samples/experimental/aging.txt").read_text()
        baseline = self.successful(data,scheduler="PRIORITY_PREEMPTIVE")[0]
        promoted = self.successful(data,["--experimental","--aging","2"],scheduler="PRIORITY_PREEMPTIVE")[0]
        self.assertEqual(baseline["L"][3],10)
        self.assertEqual(promoted["L"][3],8)
        self.assertEqual(promoted["L"][1],5) # Input priority is not rewritten.

    def test_random_experimental_memory_reproducible(self):
        rng = random.Random(20261122)
        for case in range(20):
            records = [f"P{i},{rng.randrange(5)},{rng.randrange(1,7)},{rng.randrange(1,8)},A,{rng.randrange(1,5)},0" for i in range(8)]
            data = "8\n2\n"+"\n".join(records)+"\n"
            for allocator in ["NEXT_FIT","RANDOM_FIT"]:
                flags=["--experimental","--capacity","8","--compact","--admission","priority",
                       "--max-bypass","2","--aging","2","--seed","17"]
                with self.subTest(case=case,allocator=allocator):
                    first = self.successful(data,flags,"PRIORITY_PREEMPTIVE",allocator)[4]
                    second = self.successful(data,flags,"PRIORITY_PREEMPTIVE",allocator)[4]
                    self.assertEqual(first,second)

    def test_resource_fifo_grants_in_enqueued_order(self):
        data = "4\n2\n"+"".join(f"P{i},0,1,3,A,1,0\n" for i in range(4))+"1\nXRAY,1\n8\n"
        data += "".join(f"P{i},0,ACQUIRE,XRAY,1\nP{i},3,RELEASE,XRAY,1\n" for i in range(4))
        for _ in range(12):
            _,_,stats,trace,_ = self.successful(data,["--experimental","--resource-fairness","fifo"])
            enqueued = [e[5] for e in trace if e[6] == "QUEUE"]
            granted = [e[5] for e in trace if e[6] == "QUEUE_GRANT"]
            self.assertEqual(granted,enqueued)
            self.assertEqual(len(granted),4)
            self.assertTrue(stats["resource_fifo"])

    def test_real_cycle_recovery_preserves_completed_service(self):
        data = (ROOT/"samples/experimental/recovery.txt").read_text()
        for _ in range(15):
            p,frames,stats,trace,_ = self.successful(data,["--experimental","--recovery"])
            self.assertEqual(stats["cycles"],1)
            self.assertEqual(stats["recoveries"],1)
            self.assertEqual(p["P1"][4],6)
            self.assertEqual(p["P2"][4],11)
            self.assertTrue(any(e[6] == "ROLLBACK" for e in trace))
            cycle_frames = [f for f in frames if all(p["state"] == "BLOCKED_RESOURCE" for p in f["patients"])]
            self.assertTrue(cycle_frames)
            self.assertEqual(sum(e[6] == "ACQUIRE" for e in trace),4)
            self.assertTrue(all(r["owner"] is None for r in frames[-1]["resources"]))

    def test_conflicting_options_rejected(self):
        data = (ROOT/"samples/a2/hospital.txt").read_text()
        for flags in [["--experimental","--aging","2"],
                      ["--experimental","--max-bypass","2"],
                      ["--experimental","--recovery","--resource-fairness","fifo"]]:
            self.assertNotEqual(invoke(data,flags)[0].returncode,0)

    def test_general_recovery_and_fairness_stress(self):
        rng = random.Random(20261124)
        for case in range(10):
            records = [f"P{i},{rng.randrange(4)},{rng.randrange(1,5)},5,A,{rng.randrange(1,3)},0" for i in range(8)]
            actions = []
            for i in range(8):
                a,b = rng.sample(["XRAY","MRI","ROOM_1"],2)
                actions += [f"P{i},0,ACQUIRE,{a},1",f"P{i},1,ACQUIRE,{b},1",
                            f"P{i},2,RELEASE,{a},1",f"P{i},3,ACQUIRE,{a},1",
                            f"P{i},4,RELEASE,{b},1",f"P{i},5,RELEASE,{a},1"]
            data = "8\n2\n"+"\n".join(records)+"\n3\nXRAY,1\nMRI,1\nROOM_1,1\n48\n"+"\n".join(actions)+"\n"
            for policy in [["--recovery"],["--resource-fairness","fifo"]]:
                with self.subTest(case=case,policy=policy):
                    _,_,stats,trace,_ = self.successful(data,["--experimental","--aging","2",*policy],"PRIORITY_PREEMPTIVE")
                    self.assertEqual(sum(e[6] == "ACQUIRE" for e in trace),24)
                    self.assertEqual(stats["cycles"],stats["recoveries"])
                    if policy[0] == "--resource-fairness":
                        self.assertEqual([e[5] for e in trace if e[6] == "QUEUE"],
                                         [e[5] for e in trace if e[6] == "QUEUE_GRANT"])

    def test_snapshot_json_escapes_ids(self):
        data = '1\n2\nP"1,0,1,1,A,1,0\n'
        p,frames,_,_,_ = self.successful(data)
        self.assertIn('P"1',p)
        self.assertEqual(frames[-1]["patients"][0]["id"],'P"1')

    def test_lock_benchmark_real_counter_totals(self):
        for strategy in ["global","per_resource"]:
            for pattern in ["shared","independent"]:
                result = subprocess.run([str(ROOT/"lock-benchmark"),strategy,pattern,"1000"],
                                        capture_output=True,text=True,check=True,timeout=10)
                stats = json.loads(result.stdout)
                self.assertEqual(stats["operations"],4000)
                self.assertGreater(stats["elapsed_ns"],0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary",type=Path,default=BINARY)
    args = parser.parse_args()
    BINARY = args.binary.resolve()
    unittest.main(argv=[__file__],verbosity=2)
