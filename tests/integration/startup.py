#!/usr/bin/env python3
"""Settings that end the start with exit 78, and /livez with a media thread that hangs.

1. A wrong yes/no value, a wrong log level and two different state directories: exit 78, the setting is named.
2. The output directory belongs to another domain: exit 78, nothing is written there.
3. A media thread hangs (it reads a domain_def.json that is a named pipe): /livez answers 503 after
   10 s and names the thread. It moves again: 200.
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BINARY = os.path.join(os.environ.get("CC_BUILD", os.path.join(ROOT, "build")), "mxl-color-corrector")
WEB = int(os.environ.get("CC_WEB_PORT", "18158"))
NMOS = int(os.environ.get("CC_NMOS_PORT", "18159"))
OUT_ID = "99999999-9999-4999-8999-999999999999"


def http(method, path, body=None, port=WEB):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, method=method)
    try:
        with urllib.request.urlopen(req, timeout=5) as res:
            return res.status, res.read().decode()
    except urllib.error.HTTPError as ex:
        return ex.code, ex.read().decode()
    except OSError:
        return 0, ""


def wait_until(what, pred, seconds):
    start = time.monotonic()
    while time.monotonic() - start < seconds:
        if pred():
            return time.monotonic() - start
        time.sleep(0.05)
    raise SystemExit(f"timed out after {seconds} s waiting for {what}")


def environment(base, **more):
    env = {k: v for k, v in os.environ.items() if k != "CC_STATE_DIR"}
    env.update(CC_CHANNELS="2", MXL_DOMAIN_SCAN_PATH=base, MXL_OUTPUT_DOMAIN_DIR=os.path.join(base, "out"), MXL_OUTPUT_DOMAIN_ID=OUT_ID,
               STATE_DIR=os.path.join(base, "config"), WEB_PORT=str(WEB), NMOS_PORT=str(NMOS), NMOS_SEED="startup-cc", MXL_CLEANUP_ON_EXIT="Yes")
    env.update(more)
    return env


def refused(base, name, **more):
    done = subprocess.run([BINARY], env=environment(base, **more), stderr=subprocess.PIPE, text=True, timeout=20)
    if done.returncode != 78 or name not in done.stderr:
        raise SystemExit(f"{more}: exit {done.returncode}, expected 78 with {name}: {done.stderr}")


def main():
    base = tempfile.mkdtemp(prefix="mxl-cc-startup-")
    refused(base, "MXL_CLEANUP_ON_EXIT", MXL_CLEANUP_ON_EXIT="enabled")
    refused(base, "CC_RGB_CLIP", CC_RGB_CLIP="full")
    refused(base, "CC_LOG_LEVEL", CC_LOG_LEVEL="debug")
    refused(base, "STATE_DIR", CC_STATE_DIR=os.path.join(base, "other"))

    other = os.path.join(base, "other-domain")
    os.mkdir(other)
    definition = os.path.join(other, "domain_def.json")
    with open(definition, "w") as f:
        f.write('{"id":"12121212-1212-4212-8212-121212121212","label":"other"}')
    refused(base, "MXL_OUTPUT_DOMAIN_ID", MXL_OUTPUT_DOMAIN_DIR=other)
    if os.listdir(other) != ["domain_def.json"] or "12121212" not in open(definition).read():
        raise SystemExit(f"something was written into the other domain: {os.listdir(other)}")
    print("wrong settings and another domain: exit 78")

    hang = os.path.join(base, "hang")
    os.mkdir(hang)
    log = open(os.path.join(base, "log"), "w+")
    proc = subprocess.Popen([BINARY], env=environment(base), stderr=log)
    try:
        wait_until("livez", lambda: http("GET", "/livez")[0] == 200, 10)
        os.mkfifo(os.path.join(hang, "domain_def.json"))
        receiver = json.loads(http("GET", "/api/v1/nmos")[1])["channels"][0]["receiver_id"]
        code, _ = http("PATCH", f"/x-nmos/connection/v1.1/single/receivers/{receiver}/staged",
                       {"master_enable": True, "activation": {"mode": "activate_immediate"},
                        "transport_params": [{"mxl_domain_id": "77777777-7777-4777-8777-777777777777", "mxl_flow_id": "88888888-8888-4888-8888-888888888888"}]}, NMOS)
        if code != 200:
            raise SystemExit(f"activation: {code}")
        took = wait_until("livez 503", lambda: http("GET", "/livez")[0] == 503, 15)
        body = http("GET", "/livez")[1]
        if took < 9 or "cc-ch1" not in body or "cc-ch2" in body:
            raise SystemExit(f"livez after {took:.1f} s: {body}")
        wait_until("the log", lambda: "media_thread_stuck cc-ch1" in open(log.name).read(), 2)
        # A writer on the pipe lets the thread go on; without the pipe it does not hang again.
        pipe = os.path.join(hang, "domain_def.json")
        end = os.open(pipe, os.O_WRONLY)
        os.unlink(pipe)
        os.close(end)
        wait_until("livez 200", lambda: http("GET", "/livez")[0] == 200, 5)
        print(f"hanging media thread: /livez 503 after {took:.1f} s ({body.strip()}), then 200 again")
        proc.send_signal(signal.SIGTERM)
        if proc.wait(timeout=15) != 143:
            raise SystemExit(f"exit {proc.returncode}, expected 143")
    finally:
        if proc.poll() is None:
            proc.kill()
    print("startup ok")


if __name__ == "__main__":
    sys.exit(main() or 0)
