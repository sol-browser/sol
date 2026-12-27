"""Per-tab volume (engine patch red_22) through actual CEF, measured at the output.

The page /tone plays a 19 kHz tone at -60 dBFS through Web Audio (practically
inaudible, so the run is quiet). Sol (--probe-tab-volume) steps the tab's volume:
1, 0.5, 0, 2, muted at 2, unmuted, a navigation in the same tab (the site's saved
volume again: none here, so 1), back to 1.
scripts/audio_session_meter.ps1 samples the peak of the test build's own Windows
audio session (other apps, including an installed Sol, are not counted), and each
step's median peak is compared with the full-volume one.

Needs a Sol build against an engine with red_22 (CMake prints "CEF: per-tab volume
available") and a default audio output device. Set RED_BROWSER_TEST_EXE for a
build outside build/Release.
"""
import json
import os
import statistics
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from smoke import ROOT, run

PAGE = b"""<!doctype html><html lang='en'><title>tone</title><h1>tone</h1><script>
window.startTone = () => {
  if (window.__tone) return window.__tone.state;
  const context = new AudioContext();
  const oscillator = context.createOscillator(); oscillator.frequency.value = 19000;
  const gain = context.createGain(); gain.gain.value = 0.001;
  oscillator.connect(gain).connect(context.destination); oscillator.start();
  window.__tone = context; return context.state;
};
</script>"""

# Expected level of each step relative to "full", and the allowed deviation.
# After a navigation Sol gives the tab its site's saved volume (site/site_volume.h); this
# site has none, so the engine's 2.0 (set directly by the probe) goes back to 1.0.
EXPECTED = {'full': 1.0, 'half': 0.5, 'silent': 0.0, 'double': 2.0, 'muted': 0.0, 'unmuted': 2.0,
            'after_navigation': 1.0, 'reset': 1.0, 'menu_half': 0.5, 'menu_full': 1.0}


def main():
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args): pass
        def do_GET(self):
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(PAGE)))
            self.end_headers(); self.wfile.write(PAGE)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    executable = Path(os.environ.get('RED_BROWSER_TEST_EXE', ROOT / 'build/Release/apps/desktop/Release/sol.exe')).resolve()
    meter = subprocess.Popen(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                              str(ROOT / 'scripts/audio_session_meter.ps1'), '-ExecutablePath', str(executable),
                              '-DurationMs', '100000', '-IntervalMs', '40'],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    samples = []
    reader = threading.Thread(target=lambda: samples.extend(json.loads(line) for line in meter.stdout if line.startswith('{')), daemon=True)
    reader.start()
    try:
        _, rows = run(f'http://127.0.0.1:{server.server_port}/tone', ['--probe-tab-volume'], allow_failure=True, timeout=120)
    finally:
        server.shutdown(); server.server_close()
        meter.terminate()
        reader.join(5)
    if any(r['event'] == 'tab_volume_unavailable' for r in rows):
        raise SystemExit('This build has no per-tab volume (engine without red_22)')
    steps = [r for r in rows if r['event'] == 'tab_volume_step']
    audible = {r['details']['step']: r['details']['audible'] for r in rows if r['event'] == 'tab_volume_audible'}
    if not steps or not samples:
        raise SystemExit(f'No data: {len(steps)} steps, {len(samples)} level samples')
    levels = {}
    for index, step in enumerate(steps):
        name = step['details']['step']
        start = step['tick_ms'] + 600
        end = steps[index + 1]['tick_ms'] - 200 if index + 1 < len(steps) else start + 1500
        if name == 'navigated':
            continue
        window = [s['peak'] for s in samples if start <= s['tick'] <= end]
        levels[name] = statistics.median(window) if window else None
        print(json.dumps({'step': name, 'engine_volume': step['details'].get('engine_volume'),
                          'muted': step['details']['muted'], 'samples': len(window), 'median_peak': levels[name],
                          'audible': audible.get(name)}))
    full = levels.get('full') or 0
    ok = full > 0.0002
    for name, ratio in EXPECTED.items():
        level = levels.get(name)
        if level is None:
            ok = False; print(f'{name}: no samples'); continue
        relative = level / full if full else float('nan')
        good = abs(relative - ratio) <= 0.15 * max(ratio, 1) if ratio else level <= full * 0.05
        print(f'{name}: {relative:.3f} of full (expected {ratio})' + ('' if good else '  <-- FAIL'))
        ok = ok and good
    # The tab's audible state is measured before the volume: a tab at 0 keeps its icon.
    ok = ok and audible.get('silent') is True and audible.get('full') is True
    # The tab menu's slider: under Mute while the page plays, the menu stays open, the value is
    # saved for the site, and a silent page has no slider.
    menu = {r['details']['step']: r['details'] for r in rows if r['event'] == 'tab_volume_menu'}
    print(json.dumps(menu))
    shown, half, full_again, silent = (menu.get(name, {}) for name in ('opened', 'after_half', 'after_full', 'silent_page'))
    ok = ok and shown.get('moved') and shown['volume_row'] == shown['mute_row'] + 1 and half.get('open') and half['saved'] == 50 \
        and half['moved'] and full_again.get('open') and full_again['saved'] == 100 \
        and silent.get('open') and silent['mute_row'] >= 0 and silent['volume_row'] == -1
    print(json.dumps({'passed': bool(ok), 'full_peak': full}))
    if not ok:
        raise SystemExit('Tab volume smoke failed')


if __name__ == '__main__':
    main()
