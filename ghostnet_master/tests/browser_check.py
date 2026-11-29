#!/usr/bin/env python3
"""Click the embedded page in installed headless Chrome at a phone-sized viewport."""
import base64
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import urllib.request
from websockets.sync.client import connect

ROOT = Path(__file__).resolve().parents[1]
BASE = os.environ.get("GHOSTNET_BASE_URL", "http://192.168.4.1")
OUT = Path(os.environ.get("GHOSTNET_VALIDATION_DIR", ROOT / "validation/console"))
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))

def main():
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ghostnet-chrome-") as profile:
        with (OUT / "browser-process.log").open("w") as logfile:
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
                    requests, errors = [], []
                    def call(method, params=None):
                        nonlocal counter
                        counter += 1
                        ws.send(json.dumps({"id": counter, "method": method, "params": params or {}}))
                        while True:
                            message = json.loads(ws.recv(timeout=20))
                            if message.get("method") == "Network.requestWillBeSent":
                                requests.append(message["params"]["request"]["url"])
                            if message.get("method") == "Runtime.exceptionThrown":
                                errors.append(message["params"])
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
                    call("Network.enable")
                    call("Emulation.setDeviceMetricsOverride", {
                        "width": 390, "height": 844, "deviceScaleFactor": 1, "mobile": True})
                    call("Page.navigate", {"url": BASE + "/"})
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
                    cancellations = []
                    for kind in ["ap", "sta"]:
                        cancelled = evaluate("""(async()=>{
                          document.getElementById('scan-'+%s).click();
                          await new Promise(r=>setTimeout(r,100));
                          const during={scanDisabled:document.getElementById('scan-ap').disabled && document.getElementById('scan-sta').disabled,stopEnabled:!document.getElementById('stop').disabled};
                          document.getElementById('stop').click();
                          const until=Date.now()+7000;
                          while(document.getElementById('status').textContent!=='Stopped.' && Date.now()<until)await new Promise(r=>setTimeout(r,20));
                          await new Promise(r=>setTimeout(r,600));
                          return {kind:%s,during,status:document.getElementById('status').textContent,recovered:!document.getElementById('scan-ap').disabled};
                        })()""" % (json.dumps(kind), json.dumps(kind)))
                        assert cancelled['status'] == 'Stopped.' and cancelled['recovered'] and all(cancelled['during'].values()), cancelled
                        cancellations.append(cancelled)
                    click_and_wait("scan-ap", "Scan complete. 4 results.")
                    screenshot = call("Page.captureScreenshot", {"format": "png"})
                    (OUT / "mobile-ui.png").write_bytes(base64.b64decode(screenshot["data"]))
                    tab_names = evaluate("Array.from(document.querySelectorAll('[role=tab]')).map(b=>b.textContent)")
                    assert tab_names == ['Scan','Attack','Portal','BLE','Network','Hunt','RGB','Terminal'], tab_names
                    panels = []
                    before = len(requests)
                    for key in ['attack','portal','ble','net','hunt','rgb','term']:
                        panel = evaluate("""(()=>{
                          document.getElementById('tab-'+%s).click();
                          const panel=document.getElementById('panel-'+%s);
                          const controls=Array.from(panel.querySelectorAll('button,input,select,textarea'));
                          controls.forEach(c=>{if(c.tagName==='BUTTON'){c.click();c.dispatchEvent(new MouseEvent('click',{bubbles:true}));}});
                          return {name:document.querySelector('[aria-selected=true]').textContent,visible:!panel.hidden,notice:panel.querySelector('.unsupported').textContent,
                            controls:controls.length,disabled:controls.every(c=>c.disabled && c.matches(':disabled')),
                            dialogHidden:document.getElementById('ov').hidden,overflow:document.documentElement.scrollWidth>innerWidth};
                        })()""" % (json.dumps(key), json.dumps(key)))
                        assert panel['visible'] and panel['disabled'] and panel['controls'] and panel['dialogHidden'], panel
                        assert 'Not yet supported by the radio.' in panel['notice'] and not panel['overflow'], panel
                        panels.append(panel)
                        if key == 'attack':
                            screenshot = call('Page.captureScreenshot', {'format':'png'})
                            (OUT / 'mobile-attack-disabled.png').write_bytes(base64.b64decode(screenshot['data']))
                    assert len(requests) == before, requests[before:]
                    # Temporarily enable guarded controls only in this browser DOM:
                    # confirm/cancel must still never dispatch unsupported commands.
                    guards = evaluate("""(()=>{
                      const buttons=Array.from(document.querySelectorAll('[data-guard]'));
                      const checks=buttons.map(button=>{
                        const fieldset=button.closest('fieldset');fieldset.disabled=false;button.disabled=false;
                        button.click();const opened=!document.getElementById('ov').hidden && document.getElementById('ov_t').textContent===button.dataset.guard;
                        document.getElementById('guard-cancel').click();const cancelled=document.getElementById('ov').hidden;
                        button.click();document.getElementById('guard-confirm').click();const confirmed=document.getElementById('ov').hidden;
                        button.disabled=true;fieldset.disabled=true;
                        return {title:button.dataset.guard,opened,cancelled,confirmed};
                      });return checks;
                    })()""")
                    assert len(guards) >= 8 and all(g['opened'] and g['cancelled'] and g['confirmed'] for g in guards), guards
                    assert len(requests) == before, requests[before:]
                    layouts = []
                    for width, height in [(320,740),(390,844),(1280,900)]:
                        call('Emulation.setDeviceMetricsOverride', {'width':width,'height':height,'deviceScaleFactor':1,'mobile':width<500})
                        for key in ['scan','attack','portal','ble','net','hunt','rgb','term']:
                            layout = evaluate("""(()=>{GhostNet.showTab(%s);return {width:innerWidth,panel:%s,overflow:document.documentElement.scrollWidth>innerWidth};})()""" % (json.dumps(key),json.dumps(key)))
                            assert not layout['overflow'], layout
                            layouts.append(layout)
                    evaluate("document.getElementById('tab-scan').focus();document.getElementById('tab-scan').dispatchEvent(new KeyboardEvent('keydown',{key:'End',bubbles:true}));")
                    assert evaluate("document.activeElement.id") == 'tab-term'
                    assert not errors, errors
                    allowed = [BASE+'/', BASE+'/favicon.ico', BASE+'/api/status', BASE+'/api/scan/ap', BASE+'/api/scan/sta', BASE+'/api/stop']
                    assert all(url in allowed for url in requests), requests
                    evaluate("GhostNet.showTab('scan');document.getElementById('toast').classList.remove('on');")
                    screenshot = call('Page.captureScreenshot', {'format':'png'})
                    (OUT / 'desktop-ui.png').write_bytes(base64.b64decode(screenshot['data']))
                    report = {"url": BASE+"/", "viewport": "390x844", "tabs": tab_names,
                              "access_points": ap, "stations": sta, "stop_status": stop["status"],
                              "cancellations": cancellations, "disabled_panels": panels, "guards": guards,
                              "layouts": layouts, "requests": requests, "javascript_errors": errors}
                    (OUT / "browser-checks.json").write_text(json.dumps(report, indent=2) + "\n")
                    print(json.dumps(report, indent=2))
            finally:
                chrome.terminate()
                try: chrome.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    chrome.kill(); chrome.wait()

if __name__ == "__main__":
    main()
