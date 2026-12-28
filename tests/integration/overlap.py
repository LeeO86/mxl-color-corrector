#!/usr/bin/env python3
"""Two correctors with the same settings overlap (old and new instance), MXL_CLEANUP_ON_EXIT=true.

The first one runs a channel.
1. A second one starts on other ports and stops: the first one goes on in the same files.
2. A second one cannot start because the port is in use (exit 75): the same.
3. Without a source nobody writes, so the second one removes the domain. The first one makes it again
   for its next flow.
4. The first one stops: the output domain is removed.
"""

import json
import os
import signal
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.environ.get("CC_BUILD", os.path.join(ROOT, "build"))
BASE = os.environ.get("CC_TMP", "/tmp/mxl-cc-overlap-it")
WEB = int(os.environ.get("CC_WEB_PORT", "18154"))
NMOS = int(os.environ.get("CC_NMOS_PORT", "18155"))
WEB2 = int(os.environ.get("CC_WEB_PORT_2", "18156"))
NMOS2 = int(os.environ.get("CC_NMOS_PORT_2", "18157"))
DOMAIN = "77777777-7777-4777-8777-777777777777"
FLOW = "88888888-8888-4888-8888-888888888888"
OUT = os.path.join(BASE, "cc-out")


def http(method, path, body=None, port=WEB):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, method=method)
    with urllib.request.urlopen(req, timeout=5) as res:
        return res.read().decode()


def wait_until(what, pred, seconds):
    start = time.monotonic()
    while time.monotonic() - start < seconds:
        try:
            if pred():
                return
        except OSError:
            pass
        time.sleep(0.02)
    raise SystemExit(f"timed out after {seconds} s waiting for {what}")


def corrector(web, nmos):
    env = dict(
        os.environ,
        CC_CHANNELS="1",
        MXL_DOMAIN_SCAN_PATH=BASE,
        MXL_OUTPUT_DOMAIN_DIR=OUT,
        MXL_OUTPUT_DOMAIN_ID="99999999-9999-4999-8999-999999999999",
        MXL_CLEANUP_ON_EXIT="true",
        CC_STATE_DIR=os.path.join(BASE, "config"),
        WEB_PORT=str(web),
        NMOS_PORT=str(nmos),
        NMOS_SEED="overlap-cc",
        NMOS_DNS_SD="false",
    )
    return subprocess.Popen([os.path.join(BUILD, "mxl-color-corrector")], env=env)


def activate(enable):
    receiver = json.loads(http("GET", "/api/v1/nmos"))["channels"][0]["receiver_id"]
    http(
        "PATCH",
        f"/x-nmos/connection/v1.1/single/receivers/{receiver}/staged",
        {
            "master_enable": enable,
            "activation": {"mode": "activate_immediate"},
            "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": FLOW}],
        },
        port=NMOS,
    )


def files():
    """The inodes of domain_def.json and of the data file of the output flow."""
    flow = json.loads(http("GET", "/api/v1/status"))["channels"][0]["output_flow"]
    found = []
    for path in (os.path.join(OUT, "domain_def.json"), os.path.join(OUT, flow + ".mxl-flow", "data")):
        found.append(os.stat(path).st_ino if flow and os.path.exists(path) else None)
    return found


def running():
    """The channel writes output that a new reader can read."""
    flow = json.loads(http("GET", "/api/v1/status"))["channels"][0]["output_flow"]
    if None in files():
        return False
    out = subprocess.run(
        [os.path.join(BUILD, "mxl-cc-sample"), "--domain", OUT, "--flow", flow, "--follow", "10", "--timeout-ms", "2000"],
        check=False,
        capture_output=True,
        text=True,
    )
    return out.returncode == 0 and len(json.loads(out.stdout)["grains"]) >= 8


def main():
    os.makedirs(os.path.join(BASE, "config"), exist_ok=True)
    source = subprocess.Popen(
        [os.path.join(BUILD, "mxl-cc-pattern"), "--domain", os.path.join(BASE, "src"), "--domain-id", DOMAIN, "--flow-id", FLOW,
         "--width", "640", "--height", "360", "--rate", "50", "--slices", "360", "--paced", "1", "--seconds", "120"]
    )
    procs = [source, corrector(WEB, NMOS)]
    first = procs[1]
    try:
        wait_until("the first one", lambda: http("GET", "/readyz"), 15)
        activate(True)
        wait_until("the output", running, 10)
        before = files()

        # 1: the second one starts, takes the same route from the state, and stops.
        second = corrector(WEB2, NMOS2)
        procs.append(second)
        wait_until("the second one", lambda: json.loads(http("GET", "/api/v1/status", port=WEB2))["channels"][0]["output_flow"], 15)
        time.sleep(1)
        second.send_signal(signal.SIGTERM)
        if second.wait(timeout=15) != 143:
            raise SystemExit(f"expected exit 143, got {second.returncode}")
        if files() != before:
            raise SystemExit(f"the second one changed the files of the first one: {before} -> {files()}")
        wait_until("the output after the second one", running, 3)

        # 2: the port is in use.
        third = corrector(WEB, NMOS)
        procs.append(third)
        if third.wait(timeout=15) != 75:
            raise SystemExit(f"expected exit 75, got {third.returncode}")
        if files() != before or not running():
            raise SystemExit(f"a failed start changed the files of the first one: {before} -> {files()}")

        # 3: no source, no flow: the domain goes, and comes back with the next flow.
        activate(False)
        wait_until("no output flow", lambda: not any(name.endswith(".mxl-flow") for name in os.listdir(OUT)), 3)
        second = corrector(WEB2, NMOS2)
        procs.append(second)
        wait_until("the second one", lambda: http("GET", "/readyz", port=WEB2), 15)
        second.send_signal(signal.SIGTERM)
        second.wait(timeout=15)
        if os.path.exists(OUT):
            raise SystemExit("the domain that nobody writes was kept")
        activate(True)
        wait_until("the output in the domain made again", running, 5)

        # 4: the last one removes it.
        first.send_signal(signal.SIGTERM)
        if first.wait(timeout=15) != 143:
            raise SystemExit(f"expected exit 143, got {first.returncode}")
        if os.path.exists(OUT):
            raise SystemExit("the last one did not remove the domain")
        print("overlap ok")
    finally:
        for proc in procs:
            if proc.poll() is None:
                proc.terminate()
        for proc in procs:
            proc.wait(timeout=15)


if __name__ == "__main__":
    sys.exit(main())
