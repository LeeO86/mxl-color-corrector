#!/usr/bin/env python3
"""Start, wait until registered, SIGTERM, and check the node and domain are gone."""

import json
import os
import re
import signal
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BUILD = os.environ.get("CC_BUILD", "build")
BASE = os.environ.get("CC_TMP", "/tmp/mxl-cc-life")
REG_PORT = int(os.environ.get("CC_REG_PORT", "18210"))
WEB = int(os.environ.get("CC_WEB_PORT", "18142"))
NMOS = int(os.environ.get("CC_NMOS_PORT", "18143"))
DOMAIN_ID = "66666666-6666-4666-8666-666666666666"


class Registry(BaseHTTPRequestHandler):
    nodes = {}
    devices = {}
    receivers = {}
    down = True  # answers 503 to everything

    def _read(self):
        n = int(self.headers.get("Content-Length", "0") or 0)
        return self.rfile.read(n) if n else b""

    def _send(self, code, body=b"{}"):
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        raw = self._read()
        if Registry.down:
            self._send(503)
            return
        if self.path.startswith("/x-nmos/registration/v1.3/resource"):
            try:
                doc = json.loads(raw.decode() or "{}")
            except json.JSONDecodeError:
                doc = {}
            if doc.get("type") == "node":
                Registry.nodes[doc["data"]["id"]] = doc["data"]
            if doc.get("type") == "device":
                Registry.devices[doc["data"]["id"]] = doc["data"]
            if doc.get("type") == "receiver":
                Registry.receivers[doc["data"]["id"]] = doc["data"]
            self._send(201, b'{"ok":true}')
            return
        if "/health/nodes/" in self.path:
            known = self.path.rsplit("/", 1)[1] in Registry.nodes
            self._send(200 if known else 404, b'{"health":"ok"}')
            return
        self._send(404, b'{"error":"no"}')

    def do_GET(self):
        if Registry.down:
            self._send(503)
            return
        prefix = "/x-nmos/query/v1.3/nodes/"
        if self.path.startswith(prefix):
            node_id = self.path[len(prefix):].strip("/")
            if node_id in Registry.nodes:
                self._send(200, json.dumps(Registry.nodes[node_id]).encode())
                return
            self._send(404, b'{"error":"missing"}')
            return
        self._send(200, b"[]")

    def do_DELETE(self):
        marker = "/resource/nodes/"
        if marker in self.path:
            node_id = self.path.split(marker, 1)[1].strip("/")
            Registry.nodes.pop(node_id, None)
            self._send(204, b"")
            return
        self._send(404, b"{}")

    def log_message(self, fmt, *args):
        return


def text(path, port=WEB):
    import urllib.error
    import urllib.request
    try:
        with urllib.request.urlopen(f"http://127.0.0.1:{port}{path}", timeout=2) as res:
            return res.status, res.read().decode()
    except urllib.error.HTTPError as ex:
        return ex.code, ex.read().decode()


def wait_until(what, pred, seconds):
    deadline = time.time() + seconds
    while time.time() < deadline:
        if pred():
            return
        time.sleep(0.05)
    raise SystemExit(f"timed out after {seconds} s waiting for {what}")


def http(method, path):
    import urllib.request
    req = urllib.request.Request(f"http://127.0.0.1:{WEB}{path}", method=method)
    try:
        with urllib.request.urlopen(req, timeout=2) as res:
            return res.status
    except Exception as ex:
        code = getattr(getattr(ex, "code", None), "__int__", lambda: None)()
        if hasattr(ex, "code"):
            return ex.code
        return 0


def main():
    os.makedirs(BASE, exist_ok=True)
    domain = os.path.join(BASE, "cc-life")
    state = os.path.join(BASE, "config")
    os.makedirs(state, exist_ok=True)
    server = ThreadingHTTPServer(("127.0.0.1", REG_PORT), Registry)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = os.environ.copy()
    env.update(
        {
            "CC_CHANNELS": "1",
            "MXL_DOMAIN_SCAN_PATH": BASE,
            "MXL_OUTPUT_DOMAIN_DIR": domain,
            "MXL_OUTPUT_DOMAIN_ID": DOMAIN_ID,
            "MXL_CLEANUP_ON_EXIT": "true",
            "CC_STATE_DIR": state,
            "WEB_PORT": str(WEB),
            "NMOS_PORT": str(NMOS),
            "NMOS_SEED": "life-cc",
            "NMOS_LABEL": "life-cc",
            "NMOS_HOST_ADDRESS": "10.255.0.1",
            "NMOS_REGISTRY_ADDRESS": "127.0.0.1",
            "NMOS_REGISTRY_PORT": str(REG_PORT),
            "NMOS_QUERY_ADDRESS": "127.0.0.1",
            "NMOS_QUERY_PORT": str(REG_PORT),
            "NMOS_TAGS": '{"urn:x-example:production":["life"],"urn:x-example:function":["cc"]}',
            "SHUTDOWN_TIMEOUT_S": "10",
        }
    )
    # 10.255.0.1 is an address literal for the announcement. Registration still
    # dials 127.0.0.1, which is the registry, not the announced host.
    proc = subprocess.Popen([os.path.join(BUILD, "mxl-color-corrector")], env=env)
    try:
        # Never registered: not ready, with the reason. Registered once: ready.
        wait_until("livez", lambda: http("GET", "/livez") == 200, 10)
        time.sleep(1)
        code, body = text("/readyz")
        if code != 503 or json.loads(body)["status"] != "not registered":
            raise SystemExit(f"readyz without a registration: {code} {body}")
        Registry.down = False
        wait_until("readyz 200", lambda: http("GET", "/readyz") == 200, 20)
        if not Registry.nodes:
            raise SystemExit("node was not registered")
        node_id = next(iter(Registry.nodes))
        # IS-04 v1.3 node schema: nmos-cpp registries reject a node without any of these.
        required = {"id", "version", "label", "description", "tags", "href", "api", "services", "caps", "clocks", "interfaces"}
        missing = required - set(Registry.nodes[node_id])
        if missing:
            raise SystemExit(f"node lacks required IS-04 fields: {sorted(missing)}")
        # A controller finds the IS-05 API through the device's control.
        controls = [d.get("controls") for d in Registry.devices.values()]
        want = [{"href": f"http://10.255.0.1:{NMOS}/x-nmos/connection/{v}/", "type": f"urn:x-nmos:control:sr-ctrl/{v}"} for v in ("v1.1", "v1.2")]
        if controls != [want]:
            raise SystemExit(f"device controls {controls}, expected {want}")
        # The registry goes away: still ready, shown in the body and in a metric. It comes back empty:
        # registered again without a restart.
        Registry.down = True
        wait_until("nmos_registered false", lambda: json.loads(text("/readyz")[1])["nmos_registered"] is False, 10)
        if text("/readyz")[0] != 200 or "mxl_color_corrector_nmos_registered 0" not in text("/metrics")[1]:
            raise SystemExit(f"registry lost: {text('/readyz')}")
        Registry.nodes.clear()
        Registry.down = False
        wait_until("the node to register again", lambda: node_id in Registry.nodes, 10)
        # An activation is in the registry at once, not at the next 5 s update.
        wait_until("nmos_registered true", lambda: json.loads(text("/readyz")[1])["nmos_registered"], 10)
        receiver = json.loads(text("/api/v1/nmos")[1])["channels"][0]["receiver_id"]
        import urllib.request
        patch = {"master_enable": True, "activation": {"mode": "activate_immediate"},
                 "transport_params": [{"mxl_domain_id": DOMAIN_ID, "mxl_flow_id": "22222222-2222-4222-8222-222222222222"}]}
        urllib.request.urlopen(urllib.request.Request(
            f"http://127.0.0.1:{NMOS}/x-nmos/connection/v1.1/single/receivers/{receiver}/staged", data=json.dumps(patch).encode(), method="PATCH"), timeout=2)
        wait_until("the activation in the registry", lambda: Registry.receivers[receiver]["subscription"]["active"], 1)
        # A silent client and a WebSocket client that never reads must not stall /livez and /metrics.
        slow = os.path.join(os.path.dirname(os.path.abspath(__file__)), "slow_client.py")
        if subprocess.run([sys.executable, slow, str(WEB), "10", "/api/v1/events"]).returncode != 0:
            raise SystemExit("slow or silent client stalled the web server")
        ids = lambda: re.findall(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", "".join(text(f"/x-nmos/node/v1.3/{kind}")[1] for kind in ("self", "devices", "sources", "flows", "senders", "receivers")))
        before = ids()
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=15)
        if code != 143:
            raise SystemExit(f"expected exit 143, got {code}")
        if node_id in Registry.nodes:
            raise SystemExit("node was not deregistered")
        if os.path.exists(domain):
            raise SystemExit("output domain was not removed")
        # The same ids after a restart.
        proc = subprocess.Popen([os.path.join(BUILD, "mxl-color-corrector")], env=env)
        wait_until("readyz 200 after a restart", lambda: http("GET", "/readyz") == 200, 20)
        if node_id not in Registry.nodes or ids() != before:
            raise SystemExit(f"other ids after a restart: {before} {ids()}")
        proc.send_signal(signal.SIGTERM)
        proc.wait(timeout=15)
        print("lifecycle ok", node_id)
    finally:
        if proc.poll() is None:
            proc.kill()
        server.shutdown()


if __name__ == "__main__":
    sys.exit(main() or 0)
