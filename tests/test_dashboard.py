"""Loopback API and input-boundary tests for the actual C-backed dashboard."""
import http.client
import json
from pathlib import Path
import sys
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from dashboard_server import Handler, Server, run_simulation


class DashboardTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = Server(("127.0.0.1",0),Handler)
        cls.thread = threading.Thread(target=cls.server.serve_forever,daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown(); cls.server.server_close(); cls.thread.join(timeout=5)

    def request(self, method, path, payload=None, headers=None):
        connection = http.client.HTTPConnection("127.0.0.1",self.server.server_port,timeout=20)
        request_headers = {"Content-Type":"application/json"}
        if headers: request_headers.update(headers)
        try:
            connection.request(method,path,body=json.dumps(payload) if payload is not None else None,
                               headers=request_headers)
            response = connection.getresponse()
            return response.status,response.read(),dict(response.getheaders())
        finally:
            connection.close()

    def test_static_assets_and_sample_inventory(self):
        for path in ["/","/app.js","/style.css"]:
            status,data,headers = self.request("GET",path)
            self.assertEqual(status,200)
            self.assertTrue(data)
            self.assertEqual(headers["X-Content-Type-Options"],"nosniff")
        status,data,_ = self.request("GET","/api/samples")
        self.assertEqual(status,200)
        samples = json.loads(data)
        self.assertEqual(len(samples),8)
        self.assertTrue(all("workload" in item for item in samples))
        self.assertEqual(self.request("GET","/../README.md")[0],404)

    def test_standard_run_executes_c_and_preserves_defaults(self):
        payload = {"workload":(ROOT/"samples/a2/hospital.txt").read_text()}
        status,data,_ = self.request("POST","/api/run",payload)
        self.assertEqual(status,200,data)
        result = json.loads(data)
        self.assertFalse(result["stats"]["experimental"])
        self.assertEqual(result["stats"]["capacity"],6)
        self.assertEqual(result["checks"]["COMPLETED_COUNT"],5)
        self.assertTrue(result["csv"].startswith("PROCESS,"))
        self.assertTrue(result["frames"])

    def test_experimental_recovery_api(self):
        payload = {"workload":(ROOT/"samples/experimental/recovery.txt").read_text(),
                   "experimental":True,"recovery":True}
        status,data,_ = self.request("POST","/api/run",payload)
        self.assertEqual(status,200,data)
        result = json.loads(data)
        self.assertEqual(result["stats"]["recoveries"],1)
        self.assertEqual(result["checks"]["UNRESOLVED_DEADLOCKS"],0)

    def test_observed_unsafe_demo(self):
        status,data,_ = self.request("POST","/api/deadlock-demo",{})
        self.assertEqual(status,200,data)
        self.assertIn("WAIT_FOR_CYCLE,P1->P2->P1",json.loads(data)["output"])

    def test_benchmark_operations_are_measured(self):
        status,data,_ = self.request("POST","/api/benchmark",{})
        self.assertEqual(status,200,data)
        result = json.loads(data)
        self.assertEqual(len(result["rows"]),4)
        self.assertTrue(all(r["operations"] == 20000 and r["min_elapsed_ns"] > 0
                            for r in result["rows"]))

    def test_cross_origin_and_rebinding_rejected(self):
        self.assertEqual(self.request("GET","/",headers={"Host":"attacker.example"})[0],403)
        self.assertEqual(self.request("POST","/api/run",{},headers={"Origin":"https://attacker.example"})[0],403)
        self.assertEqual(self.request("POST","/api/run",{},headers={"Content-Type":"text/plain"})[0],415)

    def test_input_is_data_not_a_shell_command(self):
        workload = (ROOT/"samples/a2/hospital.txt").read_text()
        for payload in [
            {"workload":workload,"scheduler":"FCFS; echo injected"},
            {"workload":workload,"allocator":"../../bin/sh"},
            {"workload":workload,"experimental":"true"},
            {"workload":workload,"experimental":True,"capacity":999},
            {"workload":workload,"experimental":True,"aging":1.2},
        ]:
            with self.subTest(payload=payload):
                with self.assertRaises(ValueError): run_simulation(payload)


if __name__ == "__main__":
    unittest.main(verbosity=2)
