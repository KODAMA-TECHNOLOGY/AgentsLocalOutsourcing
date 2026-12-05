"""Windows integration regression: independent launch, loading-time UI responsiveness,
close during startup, cancellation, and explicit stop. Run after build.ps1.
Uses isolated copies/configs; never stops the user's model instance.
"""
import ctypes as c
from ctypes import wintypes as w
import json
import re
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
u = c.WinDLL('user32', use_last_error=True)
u.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t)]
u.SendMessageTimeoutW.restype = w.LPARAM
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
CALLBACK = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
u.EnumWindows.argtypes = [CALLBACK, w.LPARAM]


def window(pid):
    found = []
    @CALLBACK
    def visit(hwnd, _):
        owner = w.DWORD()
        u.GetWindowThreadProcessId(hwnd, c.byref(owner))
        name = c.create_unicode_buffer(256)
        u.GetClassNameW(hwnd, name, len(name))
        if owner.value == pid and name.value == 'LocalAgentConfigWindow':
            found.append(hwnd)
        return True
    u.EnumWindows(visit, 0)
    return found[0] if found else None


def wait_for(fn, seconds=12):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.05)
    raise AssertionError('Timed out waiting for condition')


def open_port(port):
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=.1):
            return True
    except OSError:
        return False


def ping(hwnd, message=0, param=0):
    result = c.c_size_t()
    started = time.perf_counter()
    assert u.SendMessageTimeoutW(hwnd, message, param, 0, 2, 250, c.byref(result)), 'GUI blocked >250 ms'
    return (time.perf_counter() - started) * 1000


def main():
    gxx = shutil.which('g++')
    assert gxx, 'g++ required'
    with tempfile.TemporaryDirectory(prefix='local-agent-regression-') as directory:
        work = Path(directory)
        exe = work / 'dsh-agent.exe'
        stub = work / 'model stub.exe'
        shutil.copy2(ROOT / exe.name, exe)
        subprocess.run([gxx, str(ROOT / 'tests/kobold_stub.cpp'), '-O2', '-static', '-lws2_32', '-o', str(stub)], check=True)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1', 0))
            port = sock.getsockname()[1]
        config = {'auto_start_server': False, 'kobold': {'exe': str(stub), 'config': str(work / "model's config.kcpps"), 'host': '127.0.0.1', 'port': port, 'auto_start': True, 'stop_on_exit': False}}
        path = work / 'agent.config.json'
        def save():
            path.write_text(json.dumps(config), encoding='utf-8')
        def cli(*args):
            return subprocess.run([str(exe), 'kobold', *args], cwd=work, capture_output=True, text=True, timeout=15)
        gui = None
        try:
            save()
            gui = subprocess.Popen([str(exe), 'gui'], cwd=work)
            hwnd = wait_for(lambda: window(gui.pid))
            wait_for(lambda: (work / 'kobold.pid').exists())
            latencies = []
            for _ in range(12):
                latencies.append(ping(hwnd, 0x113, 1))
                time.sleep(.1)
            # Default close during model loading must leave the independent process alive.
            u.PostMessageW(hwnd, 0x10, 0, 0)
            gui.wait(timeout=4)
            preserved_pid = (work / 'kobold.pid').read_text()
            gui = subprocess.Popen([str(exe), 'gui'], cwd=work)
            hwnd = wait_for(lambda: window(gui.pid))
            time.sleep(.3)
            assert (work / 'kobold.pid').read_text() == preserved_pid, 'duplicate model launched during reattach'
            wait_for(lambda: open_port(port))
            ping(hwnd, 0x113, 1)
            u.PostMessageW(hwnd, 0x10, 0, 0)
            gui.wait(timeout=4)
            assert open_port(port)
            assert cli('stop').returncode == 0
            wait_for(lambda: not open_port(port))
            print(f'PASS: GUI during startup max {max(latencies):.1f} ms; close preserves model; reattach avoids duplicate; explicit stop works')
            # CLI waits for readiness then detaches, with file-backed stdout.
            result = cli('start')
            assert result.returncode == 0, result.stderr
            assert open_port(port), 'model died with CLI parent'
            assert 'stub ready' in (work / 'kobold.log').read_text()
            assert cli('stop').returncode == 0
            wait_for(lambda: not open_port(port))
            print('PASS: CLI readiness, redirected logs, detached process lifetime')
            (work / 'kobold.log').write_text('x' * (2 * 1024 * 1024) + '\ntail-sentinel\n', encoding='utf-8')
            tail = cli('log')
            assert tail.returncode == 0 and 'tail-sentinel' in tail.stdout
            assert len(tail.stdout) <= 256 * 1024, 'unbounded log tail'
            print('PASS: multi-megabyte log tail is bounded and preserves final lines')
            # Stop while startup is pending must not be lost when its future completes.
            save()
            gui = subprocess.Popen([str(exe), 'gui'], cwd=work)
            hwnd = wait_for(lambda: window(gui.pid))
            wait_for(lambda: (work / 'kobold.pid').exists())
            enum = (ROOT / 'dsh_agent.cpp').read_text(encoding='utf-8').split('ID_TAB = 1000,', 1)[1].split('};', 1)[0]
            ids = ['ID_TAB'] + re.findall(r'ID_[A-Z_]+', enum)
            stop_id = 1000 + ids.index('ID_KOBOLD_STOP')
            ping(hwnd, 0x111, stop_id)
            wait_for(lambda: not (work / 'kobold.pid').exists())
            for _ in range(3):
                ping(hwnd, 0x113, 1)
                time.sleep(.2)
            u.PostMessageW(hwnd, 0x10, 0, 0)
            gui.wait(timeout=4)
            assert not open_port(port)
            print('PASS: Stop button cancels in-flight startup without blocking UI')
            # Stop-on-exit cancels an in-flight model startup without freezing.
            config['kobold']['stop_on_exit'] = True
            save()
            gui = subprocess.Popen([str(exe), 'gui'], cwd=work)
            hwnd = wait_for(lambda: window(gui.pid))
            wait_for(lambda: (work / 'kobold.pid').exists())
            ping(hwnd)
            u.PostMessageW(hwnd, 0x10, 0, 0)
            gui.wait(timeout=4)
            assert not (work / 'kobold.pid').exists()
            assert not open_port(port)
            print('PASS: stop_on_exit cancels startup and removes PID')
        finally:
            if gui and gui.poll() is None:
                hwnd = window(gui.pid)
                if hwnd:
                    u.PostMessageW(hwnd, 0x10, 0, 0)
                gui.wait(timeout=6)
            cli('stop')

if __name__ == '__main__':
    main()
