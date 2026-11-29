#!/usr/bin/env python3
"""Exercise the actual board HTTP handlers, including cancellation and recovery."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
BASE = os.environ.get("GHOSTNET_BASE_URL", "http://192.168.4.1")
OUT = Path(os.environ.get("GHOSTNET_VALIDATION_DIR", ROOT / "validation/console"))
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))

def request(path, post=False):
    req = urllib.request.Request(BASE + path, data=b"" if post else None)
    with OPENER.open(req, timeout=8) as response:
        assert response.status == 200
        return response.read().decode("utf-8")

def main():
    OUT.mkdir(parents=True, exist_ok=True)
    status = json.loads(request("/api/status"))
    assert status["name"] == "GhostNet" and status["stub_mode"] is True
    page = request("/")
    for text in ["<title>Ghost Console · GhostNet</title>", "Scan APs", "Scan Stations", "Stop", "parseResponse", "Not yet supported by the radio."]:
        assert text in page
    assert '/api/command' not in page and '/api/logs' not in page
    (OUT / "http-index.html").write_text(page)
    replies = {}
    for kind, command in [("ap", "SCANAP"), ("sta", "SCANSTA")]:
        text = request("/api/scan/" + kind, True)
        assert text == (ROOT / f"validation/stub-{command}.txt").read_text()
        (OUT / f"http-{command}.txt").write_text(text)
        replies[command] = len(text.splitlines()) - 1
    assert request("/api/stop", True) == "DONE\n"
    for kind in ["ap", "sta"]:
        with ThreadPoolExecutor(max_workers=2) as pool:
            future = pool.submit(request, "/api/scan/" + kind, True)
            time.sleep(.1)
            assert request("/api/stop", True) == "DONE\n"
            assert future.result() == "DONE\n"
        assert request("/api/scan/ap", True) == (ROOT / "validation/stub-SCANAP.txt").read_text()
    time.sleep(.2)
    final = json.loads(request("/api/status"))
    assert not final["busy"] and final["uptime_ms"] >= status["uptime_ms"]
    report = {"base_url": BASE, "status": final, "stub_records": replies,
              "checks": ["HTTP root 200", "exact SCANAP contract", "exact SCANSTA contract",
                         "idle STOP", "STOP during AP", "STOP during STA", "scan recovery after STOP"]}
    (OUT / "http-checks.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
