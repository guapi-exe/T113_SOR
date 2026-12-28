"""WinHTTP loopback: two control confirmations, one POST and a revoked token."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import subprocess
import sys
import threading
from pathlib import Path
from tempfile import TemporaryDirectory

class Service(BaseHTTPRequestHandler):
    state = 'on'
    writes = []
    counts = {}

    def send(self, data, code=200):
        raw = (data if isinstance(data, str) else json.dumps(data)).encode()
        self.send_response(code)
        self.send_header('Content-Length', str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        i = self.counts[self.path] = self.counts.get(self.path, 0) + 1
        if self.path == '/metrics':
            assert not self.headers.get('Authorization')
            self.send(f'node_cpu_seconds_total{{cpu="0",mode="idle"}} {3*i}\n'
                      f'node_cpu_seconds_total{{cpu="0",mode="user"}} {i}\n'
                      'node_filesystem_size_bytes{mountpoint="/volume1"} 1000\n'
                      'node_filesystem_avail_bytes{mountpoint="/volume1"} 200\n')
            return
        assert self.headers.get('Authorization') == 'Bearer secret-for-test-only'
        if self.path == '/api/states/light.desk' and i == 2:
            Service.state = 'on'  # user changed the light elsewhere
        light = {'entity_id': 'light.desk', 'state': self.state, 'attributes': {'friendly_name': 'Desk'}}
        if self.path == '/api/states/light.desk':
            self.send(light)
        elif self.path == '/api/states' and not revoked.exists():
            self.send([light, {'entity_id':'sensor.room', 'state':'19'}, {'entity_id':'fan.unselected', 'state':'off'}])
        else:
            self.send({},401)

    def do_POST(self):
        assert self.headers.get('Authorization') == 'Bearer secret-for-test-only'
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        self.writes.append((self.path,body))
        Service.state = 'off'
        self.send([])

Path(sys.argv[3]).mkdir(parents=True, exist_ok=True)
with TemporaryDirectory(dir=sys.argv[3]) as tmp, ThreadingHTTPServer(('127.0.0.1', 0), Service) as server:
    revoked = Path(tmp) / 'revoked'
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        subprocess.run([*sys.argv[1:],str(server.server_port),str(revoked)],check=True,timeout=25)
    finally:
        server.shutdown()
    assert Service.writes == [('/api/services/light/turn_off', {'entity_id':'light.desk'})]
