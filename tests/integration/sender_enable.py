#!/usr/bin/env python3
"""The sender's master_enable (IS-05): false takes the channel's flow off the disk, true brings it back.

1. Off with two readers attached: the flow leaves the domain, the other channel, the receiver and the
   processing go on, and /staged, /active, IS-04, the status, the metric and the disk agree.
2. The same again changes nothing.
3. On: the same flow id, the first grain within 1 s.
4. Off, then a restart: still off. On: the flow is there.
5. Off while the format changes: the new flow is announced, not written; on writes it.
6. Off, the source (fields) goes away, on: the held frame, a field per parity, is written.
"""

import json
import os
import re
import signal
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.environ.get("CC_BUILD", os.path.join(ROOT, "build"))
BASE = os.environ.get("CC_TMP", "/tmp/mxl-cc-sender-it")
WEB = int(os.environ.get("CC_WEB_PORT", "18160"))
NMOS = int(os.environ.get("CC_NMOS_PORT", "18161"))
DOMAIN = "77777777-7777-4777-8777-777777777777"
FLOWS = {360: "88888888-8888-4888-8888-888888888888", 480: "99999999-9999-4999-8999-999999999999"}
OUT = os.path.join(BASE, "cc-out")


def http(method, path, body=None, port=NMOS):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, method=method)
    with urllib.request.urlopen(req, timeout=5) as res:
        return res.read().decode()


def get(path, port=NMOS):
    return json.loads(http("GET", path, port=port))


def check(what, good):
    if not good:
        raise SystemExit(f"failed: {what}")


def wait_until(what, pred, seconds):
    start = time.time()
    while time.time() - start < seconds:
        if pred():
            return time.time() - start
        time.sleep(0.01)
    raise SystemExit(f"timed out after {seconds} s waiting for {what}")


def channel(number=1):
    return get("/api/v1/status", WEB)["channels"][number - 1]


def ids(number=1):
    return get("/api/v1/nmos", WEB)["channels"][number - 1]


def running(number=1):
    return channel(number)["state"] in ("running", "whole_grain")


def on_disk(flow):
    return any(name.startswith(flow) for name in os.listdir(OUT))


def pattern(lines, slices, *extra):
    return subprocess.Popen(
        [os.path.join(BUILD, "mxl-cc-pattern"), "--domain", os.path.join(BASE, "src"), "--domain-id", DOMAIN, "--flow-id", FLOWS[lines],
         "--width", "640", "--height", str(lines), "--slices", str(slices), "--paced", "1", "--stamp", "1", "--seconds", "120", *extra])


def follow(flow, count, timeout_ms="5000"):
    return subprocess.Popen([os.path.join(BUILD, "mxl-cc-sample"), "--domain", OUT, "--flow", flow, "--follow", str(count), "--timeout-ms", timeout_ms],
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)


def grains(flow, count=10):
    """The next output grains: index, flags, valid slices, first luma sample."""
    for _ in range(20):
        out = follow(flow, count).communicate(timeout=20)[0]
        got = json.loads(out)["grains"] if out else []  # none: the new flow has no grain yet
        if got:
            return got
        time.sleep(0.02)
    return []


def switch(on, number=1):
    body = {"master_enable": on, "activation": {"mode": "activate_immediate"}}
    return http("PATCH", f"/x-nmos/connection/v1.2/single/senders/{ids(number)['sender_id']}/staged", body)


def route(lines, number=1):
    body = {"master_enable": True, "activation": {"mode": "activate_immediate"}, "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": FLOWS[lines]}]}
    http("PATCH", f"/x-nmos/connection/v1.1/single/receivers/{ids(number)['receiver_id']}/staged", body)


def agree(on, number=1):
    """Every place that shows the sender's state says the same."""
    row = ids(number)
    flow, sender = row["flow_id"], row["sender_id"]
    wait_until(f"the flow {'on' if on else 'off'} the disk", lambda: on_disk(flow) == on, 1)
    for part in ("staged", "active"):
        check(f"/{part} master_enable", get(f"/x-nmos/connection/v1.2/single/senders/{sender}/{part}")["master_enable"] is on)
    resource = get(f"/x-nmos/node/v1.3/senders/{sender}")
    check("IS-04 subscription and flow_id", resource["subscription"]["active"] is on and resource["flow_id"] == flow)
    check("the flow resource stays", get(f"/x-nmos/node/v1.3/flows/{flow}")["id"] == flow)
    check("the status", channel(number)["sender_enabled"] is on)
    check("the metric", re.search(r'^mxl_color_corrector_sender_enabled\{sender="%d"\} %d$' % (number, on), http("GET", "/metrics", port=WEB), re.M))
    check("ready", http("GET", "/readyz", port=WEB))
    return flow


def start(env, procs):
    procs.append(subprocess.Popen([os.path.join(BUILD, "mxl-color-corrector")], env=env))

    def ready():
        try:
            return bool(http("GET", "/readyz", port=WEB))
        except OSError:
            return False

    wait_until("the start", ready, 10)


def main():
    state = os.path.join(BASE, "config")
    os.makedirs(state, exist_ok=True)
    if os.path.exists(os.path.join(state, "routes.json")):
        os.remove(os.path.join(state, "routes.json"))
    env = os.environ.copy()
    env.update({"CC_CHANNELS": "2", "MXL_DOMAIN_SCAN_PATH": BASE, "MXL_OUTPUT_DOMAIN_DIR": OUT, "MXL_CLEANUP_ON_EXIT": "true", "CC_STATE_DIR": state,
                "WEB_PORT": str(WEB), "NMOS_PORT": str(NMOS), "NMOS_SEED": "sender-it", "NMOS_HOST_ADDRESS": "192.0.2.10"})
    procs = [pattern(360, 8), pattern(480, 240, "--interlace", "interlaced_tff", "--rate", "25")]  # slice by slice, and fields
    source = procs[1]
    try:
        start(env, procs)
        route(360, 1)
        route(360, 2)
        for number in (1, 2):
            switch(True, number)
            wait_until("the output", lambda n=number: running(n), 10)
        flow = agree(True)
        other = agree(True, 2)

        readers = [follow(flow, 100000, "60000"), follow(flow, 100000, "60000")]
        procs[:0] = readers
        time.sleep(0.5)
        check("two readers attached", all(r.poll() is None for r in readers))
        switch(False)
        check("the same flow id while off", agree(False) == flow)
        check("the other sender goes on", agree(True, 2) == other and len(grains(other)) == 10)
        count = channel()["grains"]
        time.sleep(0.5)
        check("the processing goes on", running() and channel()["grains"] > count + 10)
        for reader in readers:
            reader.kill()
            reader.wait()
        check("a reader that goes leaves no flow", not on_disk(flow))
        switch(False)
        agree(False)
        print("off: ok")

        switch(True)
        begin = time.time()
        got = []
        while not got and time.time() - begin < 2:
            got = grains(flow, 1) if on_disk(flow) else []
        took = time.time() - begin
        check(f"the first grain within 1 s, took {took:.2f} s", got and took < 1)
        check("the same flow id", agree(True) == flow)
        switch(True)
        check("on twice", agree(True) == flow and all(not g[1] & 1 for g in grains(flow, 50)))
        print(f"on: ok, first grain after {took:.2f} s")

        switch(False)
        agree(False)
        procs[-1].send_signal(signal.SIGTERM)
        procs[-1].wait(timeout=15)
        start(env, procs)
        wait_until("the processing after the restart", lambda: running() and running(2), 10)
        check("off after a restart", agree(False) == flow and agree(True, 2) == other)
        switch(True)
        check("on after a restart", agree(True) == flow and len(grains(flow)) == 10)
        print("restart: ok")

        switch(False)
        route(480)
        wait_until("the new format", lambda: channel()["height"] == 480 and running(), 10)
        taller = agree(False)
        check("another flow id for another format", taller != flow and not on_disk(flow))
        switch(True)
        check("the new format is written", agree(True) == taller and len(grains(taller)) == 10)
        print("format change: ok")

        switch(False)
        agree(False)
        count = channel()["grains"]
        wait_until("both fields without a writer", lambda: channel()["grains"] > count + 2, 2)
        source.kill()
        wait_until("the hold", lambda: channel()["state"] == "holding", 5)
        switch(True)
        agree(True)
        held = grains(taller, 50)
        check(f"both fields are held: {held[:3]}", len({g[3] for g in held}) == 2)
        check(f"the held picture is written and valid: {held[:3]}", len(held) == 50 and all(not g[1] & 1 for g in held) and len({(g[0] % 2, g[3]) for g in held}) == 2)
        print("source gone: ok")
    finally:
        for proc in procs:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=15)


if __name__ == "__main__":
    sys.exit(main() or 0)
