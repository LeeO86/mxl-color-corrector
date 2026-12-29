#!/usr/bin/env python3
"""A source with invalid and missing grains, as a gateway with packet loss writes it.

The pattern writer stamps the grain index into the first luma sample, so each output grain says
which source grain it shows.
1. 47 % valid, 6 % flagged invalid, 47 % never written: every output grain is valid, has all its
   slices, and shows its own source grain or the last valid one (never an old one from the source's
   ring), and both causes are counted.
2. The writer is stopped with an invalid grain as its last: the held output is valid.
3. A source with only invalid grains: black flagged invalid, state no_signal; then a valid one again.
4. A source that goes away and comes back after 1 s with only invalid grains: black CC_HOLD_MAX_S
   after the loss, not after the return.
5. The loss pattern of step 1 from a source that writes slice by slice.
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
BASE = os.environ.get("CC_TMP", "/tmp/mxl-cc-invalid-it")
WEB = int(os.environ.get("CC_WEB_PORT", "18150"))
NMOS = int(os.environ.get("CC_NMOS_PORT", "18151"))
DOMAIN = "77777777-7777-4777-8777-777777777777"
FLOW = "88888888-8888-4888-8888-888888888888"
LINES = 360
INVALID = 1


def http(method, path, body=None, port=WEB):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, method=method)
    with urllib.request.urlopen(req, timeout=5) as res:
        return res.read().decode()


def metric(name, labels=""):
    m = re.search(r"^mxl_color_corrector_" + name + r'\{channel="1"' + re.escape(labels) + r"\} (\S+)$", http("GET", "/metrics"), re.M)
    return float(m.group(1)) if m else 0.0


def channel():
    return json.loads(http("GET", "/api/v1/status"))["channels"][0]


def writer(grains, seconds, slices=LINES):
    return subprocess.Popen(
        [
            os.path.join(BUILD, "mxl-cc-pattern"),
            "--domain", os.path.join(BASE, "src"),
            "--domain-id", DOMAIN,
            "--flow-id", FLOW,
            "--width", "640",
            "--height", str(LINES),
            "--slices", str(slices),
            "--paced", "1",
            "--stamp", "1",
            "--grains", grains,
            "--seconds", str(seconds),
        ]
    )


def sample(domain, flow, *args):
    out = subprocess.run(
        [os.path.join(BUILD, "mxl-cc-sample"), "--domain", os.path.join(BASE, domain), "--flow", flow, *args],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    return json.loads(out)


def follow(flow, count):
    grains = sample("cc-out", flow, "--follow", str(count), "--timeout-ms", "10000")["grains"]
    if len(grains) < count * 0.9:
        raise SystemExit(f"only {len(grains)} of {count} output grains")
    return grains


def age(grain):
    """How many grains old the picture of an output grain is."""
    return (64 + grain[0] % 800 - grain[3]) % 800


def loss_pattern(flow):
    """What is wrong with the output of the loss pattern, None when it is right."""
    try:
        grains = follow(flow, 100)
    except SystemExit as ex:
        return str(ex)
    invalid = [g for g in grains if g[1] & INVALID]
    if invalid:
        return f"{len(invalid)} of {len(grains)} output grains invalid, expected none"
    if any(g[2] != LINES for g in grains):
        return "an output grain without all its slices"
    repeated = [age(g) for g in grains if age(g)]
    if not 40 <= 100 * len(repeated) / len(grains) <= 65:
        return f"{len(repeated)} of {len(grains)} output grains show an earlier picture, expected about 53 %"
    if max(repeated) > 2:
        return f"an output grain shows a picture {max(repeated)} grains old, not the last valid one"
    return None


def check_loss_pattern(flow):
    """Once more when the host was too slow for the corrector or the reader."""
    late = metric("late_grains_total")
    problem = loss_pattern(flow)
    if problem and (metric("late_grains_total") > late or problem.startswith("only")):
        print("again, grains were late:", problem, flush=True)
        problem = loss_pattern(flow)
    if problem:
        raise SystemExit(problem)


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


def main():
    os.makedirs(os.path.join(BASE, "config"), exist_ok=True)
    env = dict(
        os.environ,
        CC_CHANNELS="1",
        MXL_DOMAIN_SCAN_PATH=BASE,
        MXL_OUTPUT_DOMAIN_DIR=os.path.join(BASE, "cc-out"),
        MXL_OUTPUT_DOMAIN_ID="99999999-9999-4999-8999-999999999999",
        CC_STATE_DIR=os.path.join(BASE, "config"),
        WEB_PORT=str(WEB),
        NMOS_PORT=str(NMOS),
        NMOS_SEED="invalid-cc",
        CC_HOLD_MAX_S="2",
    )
    procs = [subprocess.Popen([os.path.join(BUILD, "mxl-color-corrector")], env=env)]
    try:
        wait_until("livez", lambda: http("GET", "/livez"), 15)
        procs.append(writer("VMVMVMVMVMVMVMVMI", 60))
        receiver = json.loads(http("GET", "/api/v1/nmos"))["channels"][0]["receiver_id"]
        http(
            "PATCH",
            f"/x-nmos/connection/v1.1/single/receivers/{receiver}/staged",
            {
                "master_enable": True,
                "activation": {"mode": "activate_immediate"},
                "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": FLOW}],
            },
            port=NMOS,
        )
        wait_until("grains", lambda: metric("grains_processed_total") > 40, 10)
        out = channel()["output_flow"]

        # 1: the loss pattern.
        check_loss_pattern(out)
        flagged, missing = metric("invalid_grains_total", ',cause="flagged"'), metric("invalid_grains_total", ',cause="missing"')
        if flagged < 2 or missing < 5 * flagged:
            raise SystemExit(f"invalid_grains_total: flagged {flagged}, missing {missing}")

        # 2: the last grain of a writer that stops is invalid.
        for _ in range(100):
            procs[-1].send_signal(signal.SIGSTOP)
            if sample("src", FLOW, "--count-invalid", "1")["invalid"] == 1:
                break
            procs[-1].send_signal(signal.SIGCONT)
            time.sleep(0.031)
        else:
            raise SystemExit("the writer did not stop on an invalid grain")
        wait_until("holding", lambda: channel()["state"] == "holding", 2)
        if any(g[1] & INVALID for g in follow(out, 30)):
            raise SystemExit("the held output is flagged invalid before CC_HOLD_MAX_S")
        procs[-1].kill()
        procs[-1].wait(timeout=5)

        # 3: only invalid grains, then valid ones.
        procs.append(writer("I", 5))
        read = metric("invalid_grains_total", ',cause="flagged"') + 80
        wait_until("no_signal", lambda: metric("invalid_grains_total", ',cause="flagged"') > read and channel()["state"] == "no_signal", 5)
        if any(not g[1] & INVALID or g[3] != 64 for g in follow(out, 20)):
            raise SystemExit("expected black grains flagged invalid")
        procs[-1].wait(timeout=10)
        procs.append(writer("V", 6))
        wait_until("a valid source", lambda: channel()["state"] in ("running", "whole_grain"), 3)
        if any(g[1] & INVALID or age(g) for g in follow(out, 30)):
            raise SystemExit("the output is not the source again")

        # 4: away for 1 s, then only invalid grains.
        procs[-1].wait(timeout=10)
        lost = time.monotonic()
        wait_until("holding", lambda: channel()["state"] == "holding", 1)
        time.sleep(1.0)
        reopens = metric("flow_reopens_total")
        procs.append(writer("I", 6))
        wait_until("a re-open", lambda: metric("flow_reopens_total") > reopens, 1)
        wait_until("no_signal", lambda: channel()["state"] == "no_signal", 5)
        limit = time.monotonic() - lost
        if limit > 2.7:
            raise SystemExit(f"no_signal {limit:.1f} s after the loss, more than CC_HOLD_MAX_S (2 s)")
        procs[-1].wait(timeout=10)

        # 5: slice by slice.
        procs.append(writer("VMVMVMVMVMVMVMVMI", 30, slices=36))
        wait_until("slice mode", lambda: channel()["state"] == "running" and channel()["slice_mode"], 5)
        check_loss_pattern(out)
        print("invalid source ok, flagged", flagged, "missing", missing, "no_signal after", round(limit, 2), "s")
    finally:
        for proc in procs:
            if proc.poll() is None:
                proc.send_signal(signal.SIGCONT)
                proc.terminate()
        for proc in procs:
            proc.wait(timeout=15)


if __name__ == "__main__":
    sys.exit(main())
