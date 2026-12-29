"""Run with python tv_phone_file.py webkit [chromium]. Optional Playwright test.

Use a real disk-backed File and a real HTTP body. Network interception and
in-memory file fixtures can both hide a lost File.slice offset on WebKit.
"""
import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from random import Random
import sys
import tempfile
import threading

from playwright.sync_api import sync_playwright


SOURCE = Path(__file__).resolve().parents[1] / 'src' / 'tv_phone.inc'
PAGE = ''.join(json.loads(line.rstrip(';')) for line in SOURCE.read_text('utf8').splitlines()
               if line.startswith('"')).encode('utf8')
DATA = Random(121).randbytes(4 * 98304 + 257)
RANGES = [(0, 98304), (98304, 98304), (len(DATA) - 257, 257), (129, 98304)]


class Receiver(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, payload):
        page = isinstance(payload, bytes)
        body = payload if page else json.dumps(payload).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8' if page else 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.reply(PAGE if self.path == '/' else b'')

    def do_POST(self):
        data = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        state = self.server
        if self.path == '/cast/file':
            state.active = True
        if self.path in ('/cast/status', '/cast/file'):
            return self.reply({'name': 'DSC', 'active': state.active, 'pending': False})
        if self.path == '/cast/block':
            state.blocks.append((int(self.headers['X-DSC-Part']), data))
        i = len(state.blocks)
        if i < len(RANGES):
            start, length = RANGES[i]
            self.reply({'part': i + 1, 'offset': start, 'length': length})
        else:
            self.reply({'done': True})
            state.done.set()


def exercise(browser, path, fallback):
    with ThreadingHTTPServer(('127.0.0.1', 0), Receiver) as server:
        server.active, server.blocks, server.done = False, [], threading.Event()
        threading.Thread(target=server.serve_forever, daemon=True).start()
        page = browser.new_page(viewport={'width': 390, 'height': 844}, has_touch=True)
        try:
            if fallback:
                page.add_init_script('Blob.prototype.arrayBuffer = undefined; window.AbortController = undefined')
            page.goto(f'http://127.0.0.1:{server.server_port}/#' + 'a' * 24)
            page.locator('main').wait_for(state='visible', timeout=5000)
            page.locator('#media').set_input_files(str(path), timeout=5000)
            assert server.done.wait(timeout=5), 'file transfer did not finish'
            expected = [(i + 1, DATA[o:o + n]) for i, (o, n) in enumerate(RANGES)]
            assert server.blocks == expected, 'wrong part index or file offset'
        finally:
            page.close()
            server.shutdown()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as directory, sync_playwright() as pw:
        source = Path(directory) / 'clip.mp4'
        source.write_bytes(DATA)
        for engine in sys.argv[1:] or ('webkit', 'chromium'):
            if engine not in ('webkit', 'chromium', 'firefox'):
                raise ValueError(engine)
            opts = {}
            if executable := os.getenv('DSC_' + engine.upper() + '_BIN'):
                opts['executable_path'] = executable
            browser = getattr(pw, engine).launch(**opts)
            try:
                for fallback in (False, True):
                    exercise(browser, source, fallback)
                    print(engine, browser.version, 'FileReader' if fallback else 'ArrayBuffer', 'PASS')
            finally:
                browser.close()
