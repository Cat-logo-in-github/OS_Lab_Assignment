"""Loopback-only simulator GUI. Invokes the real C executables without a shell."""
import argparse
import csv
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import subprocess
import tempfile
import threading
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT/"dashboard"
SAMPLES = {
    "hospital": ("Hospital baseline", "samples/a2/hospital.txt"),
    "fragmentation": ("Allocator comparison", "samples/a2/fragmentation.txt"),
    "compaction": ("Fragmented memory / compaction", "samples/experimental/compaction.txt"),
    "aging": ("Priority aging", "samples/experimental/aging.txt"),
    "bypass": ("FIFO and bounded bypass", "samples/experimental/bypass.txt"),
    "contention": ("XRAY contention + memory waiting", "samples/final/contention.txt"),
    "independent": ("Independent nurse instances", "samples/final/independent.txt"),
    "recovery": ("Opposite-order cycle and recovery", "samples/experimental/recovery.txt"),
}
RUNNERS = threading.BoundedSemaphore(2)


def integer(payload, key, default, minimum, maximum):
    value = payload.get(key,default)
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError(f"{key} must be an integer from {minimum} to {maximum}")
    return value


def run_simulation(payload):
    if not isinstance(payload,dict):
        raise ValueError("Expected a JSON object")
    workload = payload.get("workload")
    if not isinstance(workload,str) or len(workload.encode()) > 200000:
        raise ValueError("Supply an input file of at most 200 KB")
    try:
        count = int(workload.splitlines()[0])
    except (ValueError,IndexError):
        raise ValueError("The first line must be the patient count") from None
    if not 1 <= count <= 128:
        raise ValueError("Dashboard workloads are limited to 1..128 patients; use the CLI for larger runs")
    scheduler, allocator = payload.get("scheduler","FCFS"), payload.get("allocator","FIRST_FIT")
    experimental = payload.get("experimental",False)
    if type(experimental) is not bool:
        raise ValueError("experimental must be true or false")
    if scheduler not in {"FCFS","PRIORITY","PRIORITY_PREEMPTIVE"}:
        raise ValueError("Unknown scheduler")
    allowed = {"FIRST_FIT","BEST_FIT","WORST_FIT"}
    if experimental: allowed |= {"NEXT_FIT","RANDOM_FIT"}
    if allocator not in allowed:
        raise ValueError("Unknown or disabled allocator")
    with tempfile.TemporaryDirectory(prefix="hospital-dashboard-") as directory:
        path = Path(directory)
        source = path/"input.txt"; source.write_text(workload,encoding="utf-8")
        command = [str(ROOT/"hospital-final"),str(source),scheduler,allocator,
                   "--snapshots",str(path/"frames.jsonl"),"--stats",str(path/"stats.json"),
                   "--trace",str(path/"trace.csv")]
        if experimental:
            admission = payload.get("admission","fifo")
            fairness = payload.get("fairness","none")
            if admission not in {"fifo","bypass","priority"} or fairness not in {"none","fifo"}:
                raise ValueError("Unknown admission/fairness policy")
            command += ["--experimental","--capacity",str(integer(payload,"capacity",6,1,256)),
                        "--admission",admission,"--resource-fairness",fairness,
                        "--seed",str(integer(payload,"seed",1,1,2147483647))]
            for key, flag in [("compact","--compact"),("recovery","--recovery")]:
                if type(payload.get(key,False)) is not bool:
                    raise ValueError(f"{key} must be true or false")
                if payload.get(key): command.append(flag)
            for key, flag in [("aging","--aging"),("max_bypass","--max-bypass")]:
                value = integer(payload,key,0,0,2147483647)
                if value: command += [flag,str(value)]
        result = subprocess.run(command,capture_output=True,text=True,timeout=12)
        if result.returncode:
            raise ValueError(result.stderr.strip()[:4000] or "Simulator failed")
        if (path/"frames.jsonl").stat().st_size > 32000000:
            raise ValueError("Too many timeline frames; reduce the workload or use CLI snapshot export")
        rows = list(csv.reader(result.stdout.splitlines()))
        return {
            "csv": result.stdout,
            "summary": {r[1]:float(r[2]) for r in rows if r[0] == "SUMMARY"},
            "processes": [r for r in rows if r[0] == "PROCESS"],
            "resources": [r for r in rows if r[0] == "RESOURCE"],
            "pool": next(r for r in rows if r[0] == "POOL"),
            "checks": {r[1]:int(r[2]) for r in rows if r[0] == "CHECK"},
            "frames": [json.loads(line) for line in (path/"frames.jsonl").read_text().splitlines()],
            "stats": json.loads((path/"stats.json").read_text()),
            "trace": list(csv.reader((path/"trace.csv").read_text().splitlines())),
        }


class Server(ThreadingHTTPServer):
    daemon_threads = True


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def send(self, status, data, content_type="application/json; charset=utf-8"):
        encoded = json.dumps(data,allow_nan=False).encode() if content_type.startswith("application/json") else data
        self.send_response(status)
        self.send_header("Content-Type",content_type)
        self.send_header("Content-Length",str(len(encoded)))
        self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff")
        self.send_header("Content-Security-Policy","default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(encoded)

    def valid_host(self):
        port = self.server.server_port
        return self.headers.get("Host") in {f"127.0.0.1:{port}", f"localhost:{port}"}

    def do_GET(self):
        if not self.valid_host(): return self.send(403,{"error":"Invalid local host"})
        path = urlsplit(self.path).path
        if path == "/api/samples":
            return self.send(200,[{"id":name,"label":label,"workload":(ROOT/file).read_text()}
                                  for name,(label,file) in SAMPLES.items()])
        files = {"/":("index.html","text/html; charset=utf-8"),
                 "/app.js":("app.js","text/javascript; charset=utf-8"),
                 "/style.css":("style.css","text/css; charset=utf-8")}
        if path not in files: return self.send(404,{"error":"Not found"})
        filename, kind = files[path]
        self.send(200,(ASSETS/filename).read_bytes(),kind)

    def do_POST(self):
        if not self.valid_host(): return self.send(403,{"error":"Invalid local host"})
        origin = self.headers.get("Origin")
        if origin and origin not in {f"http://127.0.0.1:{self.server.server_port}",f"http://localhost:{self.server.server_port}"}:
            return self.send(403,{"error":"Cross-origin requests are not allowed"})
        if self.headers.get("Content-Type","").split(";")[0] != "application/json":
            return self.send(415,{"error":"Use application/json"})
        try:
            length = int(self.headers.get("Content-Length","0"))
            if not 0 < length <= 262144: raise ValueError("Request must be 1..262144 bytes")
            payload = json.loads(self.rfile.read(length))
        except (ValueError,UnicodeError) as error:
            return self.send(400,{"error":str(error)})
        if not RUNNERS.acquire(blocking=False): return self.send(429,{"error":"Two runs are already active"})
        try:
            path = urlsplit(self.path).path
            if path == "/api/run":
                response = run_simulation(payload)
            elif path == "/api/deadlock-demo":
                result = subprocess.run([str(ROOT/"hospital-final"),"--deadlock-demo"],
                                        capture_output=True,text=True,check=True,timeout=5)
                response = {"output":result.stdout}
            elif path == "/api/benchmark":
                from run_benchmarks import benchmark
                response = {"rows":benchmark(iterations=5000,repeats=3)}
            else:
                return self.send(404,{"error":"Not found"})
            self.send(200,response)
        except (ValueError,OSError,subprocess.SubprocessError) as error:
            self.send(400,{"error":str(error)[:4000]})
        finally:
            RUNNERS.release()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port",type=int,default=8765)
    args = parser.parse_args()
    if not 0 <= args.port <= 65535: parser.error("Port must be 0..65535")
    server = Server(("127.0.0.1",args.port),Handler)
    print(f"Hospital dashboard: http://127.0.0.1:{server.server_port}",flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
