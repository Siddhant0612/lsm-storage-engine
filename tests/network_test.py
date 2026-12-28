import concurrent.futures
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from urllib.error import HTTPError

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root))
from network.client import Client

token = secrets.token_hex(32)


def expect(status, fn):
    try:
        fn()
    except HTTPError as err:
        assert err.code == status, err
    else:
        raise AssertionError("request unexpectedly succeeded")


def exercise(path, tls=False):
    args = [sys.executable, str(root/"network/server.py"), "--db", str(path/"db"), "--port", "0"]
    ca = None
    if tls:
        ca = str(path/"cert.pem")
        key = str(path/"key.pem")
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                        "-days", "1", "-subj", "/CN=localhost", "-addext",
                        "subjectAltName=IP:127.0.0.1", "-keyout", key, "-out", ca],
                       check=True, stderr=subprocess.DEVNULL)
        args += ["--cert", ca, "--key", key]
    proc = subprocess.Popen(args, env=dict(os.environ, LSM_TOKEN=token),
                            stdout=subprocess.PIPE, text=True)
    try:
        line = proc.stdout.readline()
        assert line.startswith("Listening"), line
        url = ("https" if tls else "http") + "://127.0.0.1:" + line.split()[-1]
        client = Client(url, token, ca)
        assert "true" in client.call("/health")
        expect(401, lambda: Client(url, "wrong", ca).get("x"))
        if tls:
            assert client.get("persist") == "before restart"
            print("TLS and restart recovery passed")
            return
        client.put("persist", "before restart")
        client.batch([{"op":"put","key":"a","value":"old"},
                      {"op":"put","key":"a","value":"नमस्ते"},
                      {"op":"put","key":"b","value":""}])
        assert client.scan("a","c")==[["a","नमस्ते"],["b",""]]
        expect(400,lambda:client.batch([{"op":"delete","key":"a"},{"op":"bad"}]))
        assert client.get("a")=="नमस्ते"
        client.delete("a")
        assert client.get("a") is None
        expect(413, lambda: client.put("large","x"*1048576))
        expect(400, lambda: client.scan("", "z", 257))
        def worker(i):
            cli=Client(url,token)
            for j in range(15):
                k=f"worker:{i}:{j}"
                cli.put(k,"x\x00y")
                assert cli.get(k)=="x\x00y"
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            list(pool.map(worker,range(6)))
        assert len(client.scan("worker:", "worker;", 100))==90
        assert "lsm_stall_us" in client.call("/metrics")
        print("HTTP, auth, limits, atomicity, Unicode, concurrency and metrics passed")
    finally:
        proc.terminate()
        proc.wait(timeout=15)
        assert proc.returncode == 0, proc.returncode


with tempfile.TemporaryDirectory() as d:
    exercise(Path(d))
    if "--tls" in sys.argv:
        exercise(Path(d), True)
