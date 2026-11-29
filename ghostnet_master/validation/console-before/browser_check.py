#!/usr/bin/env python3
"""Click the embedded page in installed headless Chrome at a phone-sized viewport."""
import base64
import json
from pathlib import Path
import subprocess
import tempfile
import time
import urllib.request
from websockets.sync.client import connect

ROOT = Path(__file__).resolve().parents[1]
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))

def main():
    with tempfile.TemporaryDirectory(prefix="ghostnet-chrome-") as profile:
        with (ROOT / "validation/browser-process.log").open("w") as logfile:
            chrome = subprocess.Popen([
                "/opt/google/chrome/chrome", "--headless=new", "--no-sandbox", "--disable-gpu",
                "--disable-dev-shm-usage", "--no-first-run", "--no-default-browser-check", "--no-proxy-server",
                "--remote-debugging-port=0", "--user-data-dir=" + profile, "about:blank"
            ], stdout=logfile, stderr=logfile)
            try:
                marker = Path(profile) / "DevToolsActivePort"
                deadline = time.monotonic() + 15
                while not marker.exists() and time.monotonic() < deadline:
                    time.sleep(.1)
                assert marker.exists(), "Chrome did not start"
                port = marker.read_text().splitlines()[0]
                with OPENER.open("http://127.0.0.1:" + port + "/json/list") as response:
                    pages = json.load(response)
                page = next(p for p in pages if p["type"] == "page")
                with connect(page["webSocketDebuggerUrl"], proxy=None) as ws:
                    counter = 0
                    def call(method, params=None):
                        nonlocal counter
                        counter += 1
                        ws.send(json.dumps({"id": counter, "method": method, "params": params or {}}))
                        while True:
                            message = json.loads(ws.recv(timeout=20))
                            if message.get("id") == counter:
                                assert "error" not in message, message
                                return message.get("result", {})
                    def evaluate(expression):
                        result = call("Runtime.evaluate", {"expression": expression,
                                      "awaitPromise": True, "returnByValue": True})
                        assert "exceptionDetails" not in result, result
                        return result.get("result", {}).get("value")
                    call("Page.enable")
                    call("Runtime.enable")
                    call("Emulation.setDeviceMetricsOverride", {
                        "width": 390, "height": 844, "deviceScaleFactor": 1, "mobile": True})
                    call("Page.navigate", {"url": "http://192.168.4.1/"})
                    deadline = time.monotonic() + 15
                    ready = False
                    while time.monotonic() < deadline:
                        try:
                            ready = evaluate("typeof GhostNet !== 'undefined' && document.getElementById('mode').textContent.includes('Bench mode')")
                        except AssertionError:
                            ready = False
                        if ready: break
                        time.sleep(.1)
                    assert ready, "Embedded page did not initialize"
                    def click_and_wait(button, expected):
                        return evaluate("""(async()=>{
                          document.getElementById(%s).click();
                          const until=Date.now()+7000;
                          while(document.getElementById('status').textContent!==%s && Date.now()<until)
                            await new Promise(r=>setTimeout(r,30));
                          return {status:document.getElementById('status').textContent,
                            title:document.getElementById('results-title').textContent,
                            rows:Array.from(document.querySelectorAll('tbody tr')).map(tr=>Array.from(tr.cells).map(td=>td.textContent)),
                            overflow:document.documentElement.scrollWidth>window.innerWidth};
                        })()""" % (json.dumps(button), json.dumps(expected)))
                    ap = click_and_wait("scan-ap", "Scan complete. 4 results.")
                    assert ap["status"] == "Scan complete. 4 results." and len(ap["rows"]) == 4, ap
                    assert ap["rows"][0][1] == "Workshop WiFi" and ap["rows"][2][1] == "(hidden)", ap
                    assert not ap["overflow"], ap
                    sta = click_and_wait("scan-sta", "Scan complete. 3 results.")
                    assert sta["status"] == "Scan complete. 3 results." and len(sta["rows"]) == 3, sta
                    assert sta["title"] == "Stations" and sta["rows"][0][0] == "02:AA:BB:CC:DD:01", sta
                    stop = click_and_wait("stop", "Stopped.")
                    assert stop["status"] == "Stopped.", stop
                    click_and_wait("scan-ap", "Scan complete. 4 results.")
                    screenshot = call("Page.captureScreenshot", {"format": "png"})
                    (ROOT / "validation/mobile-ui.png").write_bytes(base64.b64decode(screenshot["data"]))
                    report = {"url": "http://192.168.4.1/", "viewport": "390x844",
                              "access_points": ap, "stations": sta, "stop_status": stop["status"]}
                    (ROOT / "validation/browser-checks.json").write_text(json.dumps(report, indent=2) + "\n")
                    print(json.dumps(report, indent=2))
            finally:
                chrome.terminate()
                try: chrome.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    chrome.kill(); chrome.wait()

if __name__ == "__main__":
    main()
