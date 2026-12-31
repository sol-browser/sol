"""Check the developer toolbar with the real shell, capture host and DevTools."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from struct import unpack
from tempfile import TemporaryDirectory
from threading import Thread
import argparse
import json

from smoke import run


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        body = b'<!doctype html><title>Local tools</title><style>body{background:#436876}</style><h1>Local fixture</h1>'
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def leave_check(directory, rows):
    rounds, current = [], None
    for row in rows:
        event, details = row['event'], row.get('details', {})
        if event == 'developer_leave_start':
            current = dict(details, finished=[], timeouts=0, activation_requests=0)
        elif current is None:
            continue
        elif event == 'page_transition_finished' and details.get('browser_id', -1) != -1:
            current['finished'].append(details.get('total_ms'))
        elif event == 'page_transition_painted':
            current.setdefault('painted_first', not current['finished'])
        elif event == 'page_transition_timeout':
            current['timeouts'] += 1
        elif event == 'page_activation_requested':
            current['activation_requests'] += 1
        elif event == 'developer_leave_end':
            rounds.append({**current, **details})
            current = None
    checks = {
        'shell': json.loads((directory / 'summary.json').read_text())['passed'],
        'rounds': len(rounds) == 7 and all(r['from_local'] for r in rounds),
        'left': all(r['left'] and r['placed'] for r in rounds[:6]),
        # Once the switch has settled, a page may still select itself (Back to tab in PiP).
        'later_request_returns': rounds[-1:] != [] and not rounds[-1]['left'] and rounds[-1]['activation_requests'] == 1,
        # The page left stays on screen until the next one has painted.
        'painted_before_shown': all(r.get('painted_first') or r['timeouts'] for r in rounds),
        # Keyboard focus can only be judged while the test window is in front.
        'keyboard': all(r['keyboard'] for r in rounds[:6] if r['foreground']),
    }
    result = dict(checks=checks, foreground_rounds=sum(r['foreground'] for r in rounds), rounds=rounds)
    (directory / 'developer-leave.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))
    if not all(checks.values()):
        raise RuntimeError(f'Leaving a developer tab failed: {directory}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--clicks', action='store_true', help='Use the foreground test window and sample colors during real clicks')
    modes.add_argument('--address-focus', action='store_true', help='Check the developer address style and real page click in isolation')
    modes.add_argument('--dock-clicks', action='store_true', help='Check repeated native clicks beside docked DevTools')
    modes.add_argument('--leave', action='store_true', help='Check that leaving a local tab is never undone or cut short')
    args = parser.parse_args()
    with ThreadingHTTPServer(('127.0.0.1', 0), Page) as server, TemporaryDirectory() as folder:
        Thread(target=server.serve_forever, daemon=True).start()
        host = f'127.0.0.1:{server.server_port}'
        origin = 'http://' + host
        mode = '--probe-developer-mode=clicks' if args.clicks else '--probe-developer-mode'
        if args.address_focus:
            mode = '--probe-developer-mode=address-focus'
        if args.dock_clicks:
            mode = '--probe-developer-mode=dock-clicks'
        if args.leave:
            mode = '--probe-developer-mode=leave'
        directory, rows = run(origin + '/source', ['--probe-link-headers=devtools', mode,
                                                  f'--probe-downloads-dir={folder}'], allow_failure=True, timeout=60)
        server.shutdown()
        def phases(event):
            return {r['details']['phase']: r['details'] for r in rows if r['event'] == event}
        shell = phases('devtools_probe_shell')
        geometry = phases('developer_geometry')
        insets = sorted(round(r['details']['inset']) for r in rows if r['event'] == 'developer_split')
        focus = [r['details'] for r in rows if r['event'] == 'split_focus_step']
        events = [r['event'] for r in rows]
        if args.leave:
            leave_check(directory, rows)
            return
        if args.dock_clicks:
            during = events[events.index('dock_clicks_start'):events.index('dock_clicks_end')]
            checks = {
                'shell': json.loads((directory / 'summary.json').read_text())['passed'],
                'page_clicks': during.count('dock_page_click') == 10 and
                    phases('devtools_probe_page').get('dockClicks', {}).get('clicks') == 10,
                'windows_visible': during.count('dock_windows_visible') == 60 and 'dock_windows_obscured' not in during,
                'restack_count': during.count('devtools_native_restack'),
            }
            (directory / 'developer-dock-clicks.json').write_text(json.dumps(checks, indent=2))
            print(json.dumps(checks, indent=2))
            if not all(checks[key] for key in ('shell', 'page_clicks', 'windows_visible')) or checks['restack_count']:
                raise RuntimeError(f'Docked DevTools click smoke failed: {directory}')
            return
        if args.address_focus:
            checks = {
                'shell': json.loads((directory / 'summary.json').read_text())['passed'],
                'editing_ring': all(shell.get('addressEditing', {}).get(key) for key in ('editing', 'singleRing')),
                'page_click': 'developer_address_page_click' in events,
                'address_released': shell.get('addressReleased', {}).get('released') is True and
                    shell['addressReleased']['url'] == origin + '/source',
                'selection_hidden': shell.get('addressReleased', {}).get('selectionHidden') is True,
            }
            (directory / 'developer-address-focus.json').write_text(json.dumps(checks, indent=2))
            print(json.dumps(checks, indent=2))
            if not all(checks.values()):
                raise RuntimeError(f'Developer address focus smoke failed: {directory}')
            return
        layouts = events[events.index('split_focus_start'):events.index('split_focus_end')].count('devtools_split_layout') if (
            'split_focus_start' in events and 'split_focus_end' in events) else -1
        panels = phases('devtools_probe_frontend')
        choices = next((r['details'] for r in rows if r['event'] == 'developer_choices'), {})
        pictures = list(Path(folder).glob('*.png'))
        size = unpack('>II', pictures[0].read_bytes()[16:24]) if pictures else (0, 0)
        first = shell.get('initial', {})
        top = geometry.get('initial', {}).get('top', -100)
        checks = {
            'shell': json.loads((directory / 'summary.json').read_text())['passed'],
            'toolbar': first.get('height') == 40 and first.get('url') == origin + '/source',
            'no_address_tooltip': all(shell.get(phase, {}).get('addressTooltip') == ''
                                      for phase in ('initial', 'history', 'edited')),
            'standard_address': all(shell.get(phase, {}).get('compact') == '127.0.0.1'
                                    and shell[phase]['duplicates'] is False
                                    for phase in ('initial', 'history', 'edited', 'disabled')),
            'tab_label': first.get('label') == host,
            'tools': first.get('tools') == ['site', 'copy', 'portrait', 'capture', 'console', 'network', 'inspect'],
            'no_native_tool_titles': first.get('toolTitles') is False,
            'native_inset': abs(first.get('bottom', 0) - top) <= 1 and all(g['bounds'] for g in geometry.values()),
            'history': shell.get('history', {}).get('url') == origin + '/tools?q=1#hello',
            'edit': shell.get('edited', {}).get('url') == origin + '/edited?q=1#hello',
            'portrait': len(pictures) == 1 and min(size) > 100,
            'origin_choices': choices == dict(disabled=True, other_port=True, other_scheme=True),
            'private_write_rejected': 'developer_private_write_rejected' in events,
            'split': shell.get('split', {}).get('single') and insets == [30, 70],
            'disabled_rejected': shell.get('split', {}).get('disabledRejected'),
            'restored': shell.get('restored', {}).get('single'),
            'focus': len(focus) == 6 and all(step['focused'] for step in focus),
            'stable_docks': len(focus) == 6 and all(step['visible'] == step['placed'] == 2 for step in focus),
            'headers': all(shell.get(f'focus{i}', {}).get('headers') == 2 for i in range(6)),
            'focus_without_layout': layouts == 0,
            'independent_controls': 'split_independent_control' in events,
            'disabled': shell.get('disabled', {}).get('tools') == [] and geometry.get('disabled', {}).get('top', 9999) < top,
        }
        if args.clicks:
            checks['native_clicks'] = events.count('split_native_click') == 6
            checks['stable_colors'] = events.count('split_pixels_stable') == 60 and 'split_pixels_changed' not in events
        for name, panel in [('console', 'console'), ('network', 'network'), ('inspect', 'elements')]:
            checks[name] = any(panel in tab.lower() for tab in panels.get(name, {}).get('tabs', []))
        result = dict(checks=checks, shell=shell, geometry=geometry, panels=panels, portrait=size, insets=insets,
                      focus=focus, layouts=layouts)
        (directory / 'developer-toolbar.json').write_text(json.dumps(result, indent=2))
        print(json.dumps(result, indent=2))
        if not all(checks.values()):
            raise RuntimeError(f'Developer toolbar smoke failed: {directory}')


if __name__ == '__main__':
    main()
