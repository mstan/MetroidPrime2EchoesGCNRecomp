#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Open current-build Echoes QA scenes and record each review result."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time
from uuid import uuid4

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gcnllr' / 'tools'))
from common import digest, write_json
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'gcnllr/tools'))
import workflow_support as workflow
request = workflow.request


class Review:
    def __init__(self, manifest, hidden):
        self.directory = manifest.parent
        self.bundle = json.loads(manifest.read_text(encoding='utf-8'))
        self.hidden = hidden
        self.runtime = json.loads(self.path('runtime_receipt').read_text(encoding='utf-8'))
        module = json.loads(self.path('module_receipt').read_text(encoding='utf-8'))
        self.executable = Path(self.runtime['executable'])
        self.module = Path(module['module'])
        libraries = self.runtime['runtime_libraries']
        workflow.artifact_closure(self.path('runtime_receipt'), self.path('module_receipt'))
        if not self.runtime['configuration']['game_state']:
            raise RuntimeError('The review build lacks current-build checkpoint support.')
        hashes = [self.runtime['sha256'], module['sha256'], *sorted(libraries.values())]
        self.identity = hashlib.sha256(''.join(hashes).encode('ascii')).hexdigest()
        self.process = None
        self.case = None
        self.port = None
        self.notes = self.directory / 'review-results.json'
        self.results = json.loads(self.notes.read_text(encoding='utf-8')) if self.notes.exists() else []

    def path(self, key):
        return (self.directory / self.bundle[key]).resolve()

    def command(self, command, **args):
        return request(self.port, command, **args)

    def menu_command(self, case):
        return case.get('menu_command', self.bundle['menu_command'])

    def start(self, case):
        self.close()
        self.case = case
        if 'state' not in case:
            subprocess.Popen(self.menu_command(case), cwd=self.directory)
            return
        state = (self.directory / case['state']).resolve(strict=True)
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            self.port = listener.getsockname()[1]
        self.session = workflow.prepare_session(self.directory, uuid4().hex, fresh=True)['session']
        cache = self.directory / 'cache'
        cache.mkdir(exist_ok=True)
        env = dict(os.environ)
        for name in ('SDL_AUDIODRIVER', 'SDL_AUDIO_DRIVER', 'GCNLLR_TEST_MUTED_AUDIO_DEVICE',
                     'GCNLLR_DISPLAY_PIXEL_ASPECT'):
            env.pop(name, None)
        env['SDL_WINDOW_ACTIVATE_WHEN_SHOWN'] = '0' if self.hidden else '1'
        env['GCNLLR_CONTROLLER_PROFILE'] = str(self.path('controller_profile'))
        env['GCNLLR_EFB_SCALE'] = str(self.bundle.get('render_scale', 1))
        if self.bundle.get('fit_to_screen', True):
            env['GCNLLR_DISPLAY_PIXEL_ASPECT'] = '0x80418AF8'
        argv = [self.executable, self.path('bios'), '--play', '--disc', self.path('disc'),
                '--module', self.module, '--graphics', self.session/'data', cache,
                '--debug-port', str(self.port), '--checkpoint-id', self.identity, '--start-state', state]
        if self.hidden:
            argv.extend(('--hidden', '--mute'))
        self.started = time.monotonic()
        with (self.session/'runtime.log').open('xb') as log:
            self.process = subprocess.Popen(argv, cwd=self.session, env=env, stdout=log,
                                            stderr=subprocess.STDOUT,
                                            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))

    def ready(self):
        if self.process.poll() is not None:
            raise RuntimeError(f'The test game exited. See {self.session / "runtime.log"}.')
        try:
            state = self.command('execution_state')
        except (ConnectionError, TimeoutError):
            return False
        if not state['paused'] or not state['presents'] or state['failed']:
            raise RuntimeError('The test game did not reach a paused, rendered checkpoint.')
        return True

    def close(self):
        if self.process and self.process.poll() is None:
            self.command('quit')
            self.process.wait()
        self.process = None
        self.case = None

    def restart(self):
        self.command('pause')
        self.command('load_state', path=str((self.directory / self.case['state']).resolve()))

    def record(self, case, result, notes):
        if result != 'Deferred' and (not self.case or self.case['id'] != case['id']):
            raise RuntimeError('Load this scenario before recording its result.')
        row = {'case': case['id'], 'result': result, 'notes': notes,
               'build': case.get('build', self.identity),
               'time': datetime.now(timezone.utc).isoformat(timespec='seconds')}
        if self.case and self.case['id'] == case['id'] and self.process and self.process.poll() is None:
            path = self.session / f'review-{uuid4().hex}.ppm'
            try:
                reply = self.command('screenshot', path=str(path))
                row.update(capture=str(path), field=reply['field'])
            except (OSError, RuntimeError) as error:
                row['capture_error'] = str(error)
        self.results.append(row)
        write_json(self.notes, self.results)


def verify(review):
    for case in review.bundle['cases']:
        if 'state' not in case:
            if not Path(review.menu_command(case)[0]).is_file():
                raise RuntimeError('The ordinary Play launcher is missing.')
            continue
        review.start(case)
        try:
            while not review.ready():
                time.sleep(.1)
            ready_seconds = time.monotonic() - review.started
            review.restart()
            if not review.ready() or review.command('controller_state')['overridden']:
                raise RuntimeError(f'Restart failed for {case["name"]}.')
            print(f'{case["name"]} loaded in {ready_seconds:.2f} seconds', flush=True)
        finally:
            review.close()


def run_panel(review):
    import tkinter as tk
    from tkinter import messagebox, ttk

    window = tk.Tk()
    window.title('Metroid Prime 2 Echoes playtest')
    body = ttk.Frame(window, padding=16)
    body.pack(fill='both', expand=True)
    cases = review.bundle['cases']
    selection = ttk.Combobox(body, values=[case['name'] for case in cases], state='readonly', width=58)
    selection.pack(fill='x')
    selection.current(0)
    details = tk.StringVar()
    status = tk.StringVar()
    ttk.Label(body, textvariable=details, wraplength=610, justify='left').pack(anchor='w', pady=10)
    controls = ttk.Frame(body)
    controls.pack(fill='x', pady=(0, 12))
    ttk.Label(body, text='Review notes').pack(anchor='w')
    notes = tk.Text(body, width=68, height=5, wrap='word')
    notes.pack(fill='both', expand=True)
    decisions = ttk.Frame(body)
    decisions.pack(fill='x', pady=8)
    ttk.Label(body, textvariable=status, wraplength=610, justify='left').pack(anchor='w')

    def selected():
        return cases[selection.current()]

    def refresh(_event=None):
        case = selected()
        details.set(f'{case["steps"]}\n\n{case["expected"]}')
        previous = next((row for row in reversed(review.results) if row['case'] == case['id']), None)
        notes.delete('1.0', 'end')
        if previous:
            notes.insert('1.0', previous['notes'])
            status.set(f'Last recorded result for this case was {previous["result"]}.')
        else:
            status.set('')

    def safe(action):
        try:
            action()
        except (OSError, RuntimeError, ValueError) as error:
            messagebox.showerror('Echoes playtest', str(error), parent=window)

    def load():
        case = selected()
        review.start(case)
        if not review.process:
            status.set('Follow the selected steps.' if 'menu_command' in case else
                       'Opened the launcher. Use Play and follow the selected steps.')
            return
        child = review.process
        status.set(f'Loading {review.case["name"]}…')

        def wait_for_game():
            if review.process is not child:
                return
            if review.ready():
                status.set(f'Paused on {review.case["name"]}. Select Play when ready.')
            else:
                window.after(100, lambda: safe(wait_for_game))

        window.after(100, lambda: safe(wait_for_game))

    def control(command, message):
        if not review.process or review.process.poll() is not None:
            raise RuntimeError('Load a scenario first.')
        review.command(command)
        status.set(message)

    def restart():
        if not review.process or review.process.poll() is not None:
            raise RuntimeError('Load a scenario first.')
        review.restart()
        status.set(f'Restarted {review.case["name"]} and paused.')

    def menus():
        review.close()
        subprocess.Popen(review.bundle['menu_command'], cwd=review.directory)
        status.set('Opened the ordinary Play route.')

    def record(result):
        review.record(selected(), result, notes.get('1.0', 'end-1c'))
        status.set(f'Saved {result} for {selected()["name"]}.')

    selection.bind('<<ComboboxSelected>>', refresh)
    for label, action in (
        ('Open selected', load), ('Restart', restart),
        ('Play', lambda: control('resume', 'Running. Click the game to use your controls.')),
        ('Pause', lambda: control('pause', 'Paused.')),
        ('Play from menus', menus),
    ):
        ttk.Button(controls, text=label, command=lambda action=action: safe(action)).pack(side='left', padx=(0, 5))
    for result in ('Pass', 'Bug found', 'Deferred'):
        ttk.Button(decisions, text=result, command=lambda result=result: safe(lambda: record(result))).pack(
            side='left', padx=(0, 5))

    def close():
        review.close()
        window.destroy()

    window.protocol('WM_DELETE_WINDOW', lambda: safe(close))
    refresh()
    window.after_idle(lambda: safe(load))
    window.mainloop()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('--check', action='store_true', help='Check a prepared bundle with a hidden, muted game')
    args = parser.parse_args()
    review = Review(args.manifest.resolve(), args.check)
    if args.check:
        verify(review)
    else:
        run_panel(review)
