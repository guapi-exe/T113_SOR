"""Black box test for the opt-in DSC MediaRenderer. No DSC credentials.

Use with a spare receiver on its waiting screen: python tv_cast.py BOARD_IP
[file.mp4] [--stall] [--finish]. With a 10–180 s MP4, these flags check
recovery from a silent sender, pause, seek, progress and the final handoff.
"""
import argparse
from contextlib import contextmanager
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from ipaddress import IPv4Address
from pathlib import Path
import secrets
import socket
import threading
import time
import xml.etree.ElementTree as ET
from xml.sax.saxutils import escape

RENDERER = 'urn:schemas-upnp-org:device:MediaRenderer:1'
SERVICE = 'urn:schemas-upnp-org:service:'
AV, RC, CM = 'AVTransport', 'RenderingControl', 'ConnectionManager'

def discover(board, local, unicast=False):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind((local, 0))
        s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(local))
        s.settimeout(1.25)
        query = ('M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n'
                 'MAN: "ssdp:discover"\r\nMX: 1\r\nST: '+RENDERER+'\r\n\r\n')
        for _ in range(3):
            s.sendto(query.encode(), (board if unicast else '239.255.255.250', 1900))
            until = time.monotonic()+1.3
            while time.monotonic()<until:
                try:
                    data, peer = s.recvfrom(4096)
                except socket.timeout:
                    break
                if peer[0]!=board:
                    continue
                headers = dict((k.lower(),v.strip()) for k,_,v in
                               (line.partition(':') for line in data.decode().splitlines()[1:]))
                if headers.get('st')==RENDERER:
                    assert headers['location']==f'http://{board}:17836/description.xml'
                    return headers['usn'].partition('::')[0]
    raise RuntimeError('No response from the selected TV')

class Controller:
    def __init__(self, board):
        self.board=str(IPv4Address(board))
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.connect((self.board,1900))
            self.local=s.getsockname()[0]
    def request(self,path,method='GET',body=None,headers=None,expected=200):
        c=http.client.HTTPConnection(self.board,17836,timeout=4)
        try:
            c.request(method,path,body=body,headers=headers or {})
            r=c.getresponse(); data=r.read(65536)
            assert r.status==expected,(path,r.status,data[:360])
            return r.headers,ET.fromstring(data) if data else None
        finally:
            c.close()
    def soap(self,action,service=AV,expected=200,quote='"',**args):
        ns=SERVICE+service+':1'
        args=({'InstanceID':0} if service!=CM else {}) | ({'Channel':'Master'} if service==RC else {}) | args
        params=''.join(f'<{k}>{escape(str(v))}</{k}>' for k,v in args.items())
        data=('<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body>'
              f'<u:{action} xmlns:u="{ns}">{params}</u:{action}></s:Body></s:Envelope>').encode()
        _,doc=self.request('/'+service+'/control','POST',data,
                           {'SOAPACTION':f'{quote}{ns}#{action}{quote}','Content-Type':'text/xml; charset=utf-8'},expected)
        if expected!=200:
            return doc.findtext('.//{*}errorCode')
        assert doc.find('.//{'+ns+'}'+action+'Response') is not None
        return {x.tag:x.text for x in doc[0][0]}
    def info(self):
        return self.soap('GetTransportInfo')['CurrentTransportState']
    def wait(self,state):
        for _ in range(50):
            if self.info()==state:return
            time.sleep(.15)
        raise AssertionError(self.soap('GetTransportInfo'))

@contextmanager
def media_source(c, path, stall=False):
    release=threading.Event()
    prefix='/'+secrets.token_hex(12)
    stats={'gets':0,'events':[]}
    class Handler(BaseHTTPRequestHandler):
        def log_message(self,*args): pass
        def do_NOTIFY(self):
            if self.path!=prefix+'/events':return self.send_error(404)
            length=int(self.headers.get('Content-Length',-1))
            assert 0<length<8192
            event=ET.fromstring(self.rfile.read(length))
            inner=ET.fromstring(event.findtext('.//{*}LastChange'))
            stats['events'].append(inner.find('.//{*}TransportState').attrib['val'])
            self.send_response(200);self.end_headers()
        def do_GET(self):
            if not path or self.path.partition('?')[0]!=prefix+'/media'+path.suffix:return self.send_error(404)
            size=path.stat().st_size
            start,end=self.headers.get('Range','bytes=0-').split('=')[-1].split('-')
            start=int(start); end=min(int(end),size-1) if end else size-1
            if start<0 or start>end:return self.send_error(416)
            stats['gets']+=1
            self.send_response(206 if 'Range' in self.headers else 200)
            if 'Range' in self.headers:self.send_header('Content-Range',f'bytes {start}-{end}/{size}')
            self.send_header('Accept-Ranges','bytes')
            self.send_header('Content-Type',{'.mp3':'audio/mpeg','.jpg':'image/jpeg','.wav':'audio/wav'}.get(path.suffix,'video/mp4'))
            self.send_header('Content-Length',str(end-start+1));self.end_headers()
            if stall:
                # Valid HTTP headers but no media bytes, like a stalled sender.
                release.wait(25)
                return
            try:
                with path.open('rb') as f:
                    f.seek(start)
                    while start<=end:
                        chunk=f.read(min(65536,end-start+1))
                        if not chunk:break
                        self.wfile.write(chunk);start+=len(chunk)
            except (ConnectionError,TimeoutError):pass
    class Source(ThreadingHTTPServer):
        def verify_request(self,s,client):
            s.settimeout(4);return client[0]==c.board
    with Source((c.local,0),Handler) as srv:
        worker=threading.Thread(target=srv.serve_forever,args=(.05,),daemon=True);worker.start()
        try:yield f'http://{c.local}:{srv.server_port}{prefix}',stats
        finally:release.set();srv.shutdown();worker.join()


def check_stalled_source(c,path):
    with media_source(c,path,stall=True) as (url,stats):
        try:
            c.soap('SetAVTransportURI',CurrentURI=url+'/media'+path.suffix,CurrentURIMetaData='')
            c.soap('Play',Speed=1)
            start=time.monotonic()
            while time.monotonic()-start<23:
                info=c.soap('GetTransportInfo')
                if info['CurrentTransportState']=='STOPPED':
                    assert stats['gets'] and info['CurrentTransportStatus']=='ERROR_OCCURRED', info
                    print('Stalled stream released after %.1f s; retrying on the same receiver' % (time.monotonic()-start),flush=True)
                    return
                assert info['CurrentTransportState']=='TRANSITIONING', info
                time.sleep(.4)
            raise AssertionError('Receiver stuck waiting for media')
        finally:
            c.soap('Stop')
            c.soap('SetAVTransportURI',CurrentURI='',CurrentURIMetaData='')


def check_end(c,duration):
    # A successful last frame does not mean that the video plane retired.
    # Require a completed handoff and another responsive query after teardown.
    def seconds(clock):
        h,m,s=map(int,clock.split(':'))
        return h*3600+m*60+s
    length=seconds(duration)
    assert 10<=length<=180,'Use a 10–180 second test clip with a known duration'
    deadline=time.monotonic()+length+20
    last_position=None
    last_frame=time.monotonic()
    while time.monotonic()<deadline:
        status=c.soap('GetTransportInfo')
        assert status['CurrentTransportStatus']=='OK',status
        if status['CurrentTransportState']=='STOPPED':
            position=c.soap('GetPositionInfo')['RelTime']
            assert seconds(position)>=length-2,(position,duration)
            time.sleep(.75)
            assert c.info()=='STOPPED','Receiver did not stay idle after EOS'
            print('End of stream:',position,'receiver ready',flush=True)
            return
        # During video playback RelTime is tied to delivered pictures.
        # A frozen picture followed by a jump to EOS isn't a successful run.
        position=c.soap('GetPositionInfo')['RelTime']
        if position!=last_position:
            last_position=position
            last_frame=time.monotonic()
        assert time.monotonic()-last_frame<8,('No video progress',position,status)
        time.sleep(.75)
    raise AssertionError('Playback or display teardown timed out')


def check_audio_clock(c):
    """Exercise both mute commands during playback, not just at idle."""
    old = c.soap('GetVolume', RC)['CurrentVolume']
    assert int(old) and c.soap('GetMute', RC)['CurrentMute'] == '0'
    def advancing(label):
        # The DLNA position is reported in whole seconds. The old driver
        # stalled the DAC on mute, then rolled the clock back by 2–3 s.
        first = last = c.soap('GetPositionInfo')['RelTime']
        end = time.monotonic() + 2.6
        while time.monotonic() < end:
            time.sleep(.16)
            now = c.soap('GetPositionInfo')['RelTime']
            assert now >= last, (label, 'clock ran backwards', last, now)
            last = now
        assert last > first and c.info() == 'PLAYING', (label, first, last)
    c.soap('SetMute', RC, DesiredMute=1)
    advancing('mute')
    c.soap('SetMute', RC, DesiredMute=0)
    advancing('unmute')
    c.soap('SetVolume', RC, DesiredVolume=0)
    advancing('zero')
    c.soap('SetVolume', RC, DesiredVolume=old)
    advancing('restore')
    print('Audio clock: mute / unmute / zero / restore passed', flush=True)

def check(c,path,stall=False,finish=False,audio_clock=False):
    udn=discover(c.board,c.local)
    device=c.request('/description.xml')[1].find('{*}device')
    assert device.findtext('{*}UDN')==udn
    print('Discovered:',device.findtext('{*}friendlyName'),flush=True)
    for service in (AV,RC,CM):
        xml=c.request('/'+service+'.xml')[1]
        names={s.findtext('{*}name') for s in xml.findall('.//{*}stateVariable')}
        assert all(s.text in names for s in xml.findall('.//{*}relatedStateVariable'))
    sink=c.soap('GetProtocolInfo',CM)['Sink'].split(',')
    for mime in ('video/mp4','video/x-m4v','audio/x-wav','audio/x-m4a','audio/mpeg','image/jpeg'):
        assert f'http-get:*:{mime}:*' in sink
    for quote in ("'",''):
        assert c.soap('GetProtocolInfo',CM,quote=quote)['Sink'].split(',')==sink
    assert c.info() in ('NO_MEDIA_PRESENT','STOPPED'),'TV is in use'
    for bad in ['file:///tmp/invalid','http://127.0.0.1:17832/','http://'+c.board+':17832/','http://169.254.1.2/']:
        assert c.soap('SetAVTransportURI',CurrentURI=bad,CurrentURIMetaData='',expected=500)=='716'
    if not path:return
    if stall:check_stalled_source(c,path)
    with media_source(c,path) as (url,stats):
        old=c.soap('GetVolume',RC)['CurrentVolume'];oldmute=c.soap('GetMute',RC)['CurrentMute']
        h,_=c.request('/AVTransport/event','SUBSCRIBE',headers={'NT':'upnp:event','Callback':'<'+url+'/events>','Timeout':'Second-300'})
        time.sleep(.24)
        try:
            c.soap('SetMute',RC,DesiredMute=1)
            assert c.soap('GetMute',RC)['CurrentMute']=='1'
            c.soap('SetVolume',RC,DesiredVolume=37)
            assert c.soap('GetVolume',RC)['CurrentVolume']=='37'
            c.soap('SetMute',RC,DesiredMute=0)
            item=url+'/media'+path.suffix+'?test=1&part=2'
            c.soap('SetAVTransportURI',CurrentURI=item,CurrentURIMetaData='')
            assert c.soap('GetMediaInfo')['CurrentURI']==item
            c.soap('Play',Speed=1);c.wait('PLAYING')
            # A successful Play response and a GET do not prove the decoder
            # got past startup. Observe the clock advancing before exercising Seek.
            p=c.soap('GetPositionInfo')
            if path.suffix.lower() not in ('.jpg','.jpeg'):
                first=p['RelTime'];deadline=time.monotonic()+4
                while p['RelTime']==first and time.monotonic()<deadline:
                    time.sleep(.25)
                    assert c.info()=='PLAYING','Playback stopped before advancing'
                    p=c.soap('GetPositionInfo')
                assert p['RelTime']>first,'Playback did not advance'
            print('Playback:',p['RelTime'],p['TrackDuration'],flush=True)
            assert stats['gets']>0 and c.info()=='PLAYING'
            if path.suffix.lower() not in ('.jpg','.jpeg'):
                if audio_clock:check_audio_clock(c)
                c.soap('Pause');c.wait('PAUSED_PLAYBACK');time.sleep(.35)
                frozen=c.soap('GetPositionInfo')['RelTime']
                # Intentional pause must outlast the six-second decoder watchdog.
                time.sleep(7 if stall else 1.12)
                assert c.info()=='PAUSED_PLAYBACK'
                assert c.soap('GetPositionInfo')['RelTime']==frozen,'Did not pause'
                c.soap('Play',Speed=1);c.wait('PLAYING');time.sleep(.3)
                c.soap('Seek',Unit='REL_TIME',Target='00:00:04');time.sleep(1.4)
                position=c.soap('GetPositionInfo')['RelTime'];print('After seek:',position,flush=True)
                assert position>='00:00:04'
                if finish:check_end(c,p['TrackDuration'])
        finally:
            c.soap('Stop');c.wait('STOPPED');c.soap('SetVolume',RC,DesiredVolume=old);c.soap('SetMute',RC,DesiredMute=oldmute)
            time.sleep(.25);c.request('/AVTransport/event','UNSUBSCRIBE',headers={'SID':h['SID']})
            print(stats)
        assert c.info()=='STOPPED' and 'PLAYING' in stats['events'] and stats['events'][-1]=='STOPPED'
        c.soap('SetAVTransportURI',CurrentURI='',CurrentURIMetaData='')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('receiver');parser.add_argument('media',nargs='?',type=Path)
    parser.add_argument('--stall',action='store_true',help='Withhold the media body first, verify timeout, then retry normally')
    parser.add_argument('--finish',action='store_true',help='After seek, wait for natural completion and check the receiver again')
    parser.add_argument('--audio-clock',action='store_true',help='Check mute/resume on a 20+ second MP4 with audio')
    opts=parser.parse_args()
    if opts.audio_clock and (not opts.media or opts.media.suffix.lower()!='.mp4'):
        parser.error('--audio-clock requires an MP4 sample with audio')
    if opts.finish and (not opts.media or opts.media.suffix.lower()!='.mp4'):
        parser.error('--finish requires an MP4 sample')
    if opts.stall and (not opts.media or opts.media.suffix.lower()!='.mp4'):
        parser.error('--stall requires an MP4 sample')
    check(Controller(opts.receiver),opts.media,opts.stall,opts.finish,opts.audio_clock)
