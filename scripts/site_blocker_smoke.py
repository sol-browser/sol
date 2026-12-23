"""Site popover ad blocker row with the built-in uBlock Origin (docs/ublock-origin.md).

A loopback page loads an ad script every second. The probe
(--probe-site-settings=blocker) opens the site popover after 10 s, which
reads uBO's popup data (site_blocker_read), and at about 14 s turns the switch off,
which makes the site trusted in uBO and reloads the page. Checks: the row
was on with blocked requests counted, it reads off after the switch, and ad
requests reach the server again afterwards.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import threading
import time
from smoke import run

AD = "/ads/cbr.js"


def main():
    ad_requests = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args): pass

        def do_GET(self):
            if self.path.startswith(AD):
                ad_requests.append(time.monotonic())
                body, kind = b"/* fixture */", "application/javascript"
            else:
                ad = f"http://ad.sol-fixture.localhost:{self.server.server_port}{AD}"
                body = ("<!doctype html><title>Site blocker fixture</title><h1>Site blocker fixture</h1><script>"
                        f"setInterval(() => {{ const s = document.createElement('script'); s.src = {json.dumps(ad)} + '?t=' + Date.now();"
                        " document.head.appendChild(s); }, 1000);</script>").encode()
                kind = "text/html; charset=utf-8"
            self.send_response(200)
            self.send_header("Content-Type", kind)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f"http://localhost:{server.server_port}/site", ["--probe-site-settings=blocker"], allow_failure=True)
    finally:
        server.shutdown(); server.server_close()
    reads = [r for r in rows if r["event"] == "site_blocker_read"]
    changed = next((r for r in rows if r["event"] == "site_blocker_changed"), None)
    before = [r["details"] for r in reads if not changed or r["tick_ms"] < changed["tick_ms"]]
    after = [r["details"] for r in reads if changed and r["tick_ms"] > changed["tick_ms"]]
    # The switch is turned off about 14 s after start; uBO blocks from about
    # 10 s on a fresh profile. Requests 17 s after the first one follow the switch.
    late_ads = sum(1 for t in ad_requests if ad_requests and t >= ad_requests[0] + 17)
    checks = {
        "row_available": any(d.get("available") for d in before),
        "on_and_counting": any(d.get("enabled") and d.get("blocked", 0) >= 1 for d in before),
        "switched_off": bool(changed) and changed["details"].get("enabled") is False,
        "reads_off_after_switch": any(d.get("available") and d.get("enabled") is False for d in after),
        "ads_reach_server_after_switch": late_ads >= 5,
    }
    print(json.dumps({"directory": str(directory), "reads": [r["details"] for r in reads], "ad_requests": len(ad_requests),
                      "late_ads": late_ads, "checks": checks, "passed": all(checks.values())}, indent=2))
    if not all(checks.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
