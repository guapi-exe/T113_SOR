"""Exercise partial headers/bodies and the request limit against a real server."""
from pathlib import Path
import json,secrets,socket,subprocess,time,urllib.request,urllib.error

root=Path(__file__).resolve().parents[2]
work=root.parent/'output/dsc-smooth-20261205/http-regression'
work.mkdir(parents=True,exist_ok=True)
token=secrets.token_hex(24);token_file=work/'token';token_file.write_text(token)
with socket.socket() as probe:probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
base=f'http://127.0.0.1:{port}'
def request(path,auth=True):
    r=urllib.request.Request(base+path,headers={'Authorization':'Bearer '+token} if auth else {})
    try:
        with urllib.request.urlopen(r,timeout=2) as resp:return resp.status,json.load(resp)
    except urllib.error.HTTPError as e:return e.code,json.load(e)
def raw(parts):
    with socket.create_connection(('127.0.0.1',port),timeout=2) as s:
        s.settimeout(3)
        for part in parts:s.sendall(part);time.sleep(.002)
        response=b''
        while True:
            try:b=s.recv(65536)
            except ConnectionResetError:
                if not response:return -1
                break
            if not b:break
            response+=b
    status=int(response.split(b' ',2)[1])
    if status>=400:print('HTTP diagnostic:',status,response.split(b'\r\n\r\n',1)[-1][:250])
    return status
log=(work/'server.log').open('wb')
p=subprocess.Popen([str(root/'.build/device-v04-win/Release/t113-desk.exe'),'--headless','--home','--width','320','--height','240','--cards',str(root/'cards'),'--state',str(work/'state'),'--token-file',str(token_file),'--port',str(port)],stdout=log,stderr=log)
checks=[]
try:
    for _ in range(100):
        try:
            if request('/v1/health',False)[0]==200:break
        except OSError:pass
        if p.poll() is not None:raise RuntimeError('Test server exited')
        time.sleep(.02)
    assert request('/v1/state',False)[0]==401;checks.append('authentication preserved')
    assert request('/v1/state')[0]==200;checks.append('small authenticated request')
    body=json.dumps({'type':'rotate','delta':1,'padding':'x'*32000}).encode()
    header=f'POST /v1/input HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer {token}\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n'.encode()
    assert raw([header[:17],header[17:41],header[41:]]+[body[i:i+1900] for i in range(0,len(body),1900)])==200
    checks.append('32 KiB body across multiple receives')
    assert raw([header+body+b'!'])==400;checks.append('trailing body byte rejected after growth')
    oversized=f'POST /v1/input HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer {token}\r\nContent-Length: 1048577\r\n\r\n'.encode()
    assert raw([oversized]) in (400,413);checks.append('1 MiB request limit preserved')
    long_header=f'GET /v1/state HTTP/1.1\r\nAuthorization: Bearer {token}\r\nX-Test: '+('x'*8100)+'\r\n\r\n'
    # Windows may reset the connection when rejecting an unread header tail.
    assert raw([long_header.encode()]) in (400,413,-1);checks.append('oversized header rejected or connection closed')
    assert request('/v1/state')[0]==200;checks.append('server remains usable after rejections')
    (work/'result.json').write_text(json.dumps({'passed':checks},indent=2))
    print('HTTP regression passed:',len(checks),'checks')
finally:
    p.terminate();p.wait(timeout=5);log.close();token_file.unlink(missing_ok=True)
