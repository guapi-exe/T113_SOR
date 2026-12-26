"""Replay native_clip on a paired, idle DSC (original quality / 60 fps)."""
import argparse
import json
import re
import struct
import sys
from collections import deque
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[2]))


def load_clip(path):
    with path.open('rb') as f:
        magic,n,a,b=struct.unpack('<4sIII',f.read(16))
        if magic not in (b'DSC1',b'DSCH') or not 60<=n<=240:
            raise ValueError('Invalid DSC clip')
        packets=[]
        for _ in range(n):
            size,=struct.unpack('<I',f.read(4))
            if not 0<size<=1048576:
                raise ValueError('Invalid frame size')
            pkt=f.read(size)
            if len(pkt)!=size:
                raise ValueError('Short frame')
            packets.append(pkt)
        if f.read(1):
            raise ValueError('Trailing clip data')
    return packets,('%08x'%a,'%08x'%b),magic==b'DSCH'


def evaluate(stamps):
    gaps=[(b-a)&0xffffffff for a,b in zip(stamps,stamps[1:])]
    if not gaps or not sum(gaps):
        raise ValueError('No board timing')
    fps=1000*len(gaps)/sum(gaps)
    ordered=sorted(gaps)
    return dict(frames=len(stamps),fps=round(fps,3),p99_ms=ordered[(len(gaps)*99-1)//100],
                gt20=sum(g>20 for g in gaps),gt25=sum(g>25 for g in gaps),
                gt33=sum(g>33 for g in gaps),worst_ms=max(gaps))


def replay(args):
    from sender import side_screen as app
    payloads,refs,hevc=load_clip(args.clip)
    depth=getattr(args,'depth',3)
    app.ADB=args.adb
    usb=app.USB(args.serial)
    lane='wifi' if args.wifi else 'usb'
    def ctl(cmd):
        result=usb.adb('shell','/mnt/UDISK/dsc-apps/current/bin/side-screen','ctl',cmd)
        return dict(k.split('=',1) for k in result.split() if '=' in k)
    def lcd_counts():
        # Separate DSI transfer flags and IRQ timing from software ACKs.
        # Tina's mgr0 err[...] is outside-safe-period, not err: (DSI).
        try:
            text=usb.adb('shell','cat','/sys/class/disp/disp/attr/sys')
            keys=('err', 'skip', 'irq')
            return {k:int(re.search(r'\b'+k+r':(\d+)', text)[1]) for k in keys}
        except (OSError, TypeError, ValueError):
            return None
    try:
        before=ctl('status')
        if any(before.get(k)!=v for k,v in dict(mode=lane,connected='0',page='0',profile='3',cap='60').items()):
            raise RuntimeError('Requires an idle receiver in original / 60, with no other sender')
        with app.connect(lane,args.config,args.wifi,usb,prefer_hevc=hevc) as sock:
            if (app.protocol_version(sock)==13)!=hevc:
                raise RuntimeError('Clip codec and receiver do not match')
            bulk=bool(getattr(sock,'usb_bulk',False))
            if getattr(args,'require_bulk',False) and not bulk:
                raise RuntimeError('WinUSB unavailable: refusing to count an ADB fallback')
            if (sock.panel_profile,sock.frame_cap)!=(3,60) or sock.panel_degrees not in (0,180):
                raise RuntimeError('Receiver fell back; stopping test')
            seq=0
            def send(length,warm=False):
                nonlocal seq
                pending=deque()
                stamps=[]
                def ack():
                    n,task=pending.popleft()
                    _,kind,shown,_,ms=task.result(timeout=6)
                    if n<=warm and kind==b'VW01':
                        return
                    if kind!=b'VH01' or shown!=n or task.timings.get('degrees',sock.panel_degrees)!=sock.panel_degrees:
                        raise RuntimeError('Invalid frame acknowledgement: %s, %s, %s'%(kind,n,shown))
                    stamps.append(ms)
                with app.FrameTransfer(sock,app.exact,app.send_native,depth,wireless=lane=='wifi') as stream:
                    if stream.native_wifi:stream.wifi_bps=getattr(args,'wifi_bps',40_000_000)
                    for i in range(length):
                        if len(pending)==depth:
                            ack()
                        seq+=1
                        future=stream.submit(True,seq,payloads[i%len(payloads)],interval_us=16667,
                                             preflipped=sock.panel_degrees==180)
                        pending.append((seq,future))
                    while pending:
                        ack()
                return stamps
            lcd_start=lcd_counts()
            first=ctl('status')
            n=args.loops*len(payloads)
            all_stamps=send(n+len(payloads),warm=len(payloads))
            if len(all_stamps)<n+len(payloads)-4:
                raise RuntimeError('Decoder did not warm up')
            stamps=all_stamps[-n:]
            end=ctl('crc')
            stats=evaluate(stamps)
            checked=dict(mode=lane,page='0',connected='1',overlay='1',visible='1',profile='3',
                         cap='60',vwidth='2048',vheight='1536',crc_surface='decoded_yuv420',ui_error='0')
            ok=(all(end.get(k)==v for k,v in checked.items()) and end['crc'] in refs
                and all(end[k]==first[k] for k in ('sessions','verrors','fb_failures'))
                and all(int(end[k])-int(first[k])==len(all_stamps) for k in ('ve','vdirect')))
            passed=ok and 59.8<=stats['fps']<=60.3 and stats['p99_ms']<=20 and stats['gt25']==0
            try:
                cadence=ctl('cadence')
            except ConnectionError:  # Pre-cadence receiver
                cadence={}
            diag={k:v for k,v in end.items() if k in 'vengine_us vpush_us vret_us vdec_us vshow_us vsleep_us vwidth vheight vdirect apct fb_failures verrors fps10 vmapped'.split()}
            report=dict(codec='hevc' if hevc else 'h264',protocol=app.protocol_version(sock),full_colour=getattr(sock,'full_colour',False),stats=stats,verified=ok,passed=passed,crc=end.get('crc'),reference=refs,
                        link=lane,bulk=bulk,wifi_bps=getattr(args,'wifi_bps',40_000_000) if lane=='wifi' else 0,board_ms=stamps,cadence=cadence,diagnostic=diag)
            lcd_end=lcd_counts()
            if lcd_start and lcd_end and all(lcd_end[k]>=v for k,v in lcd_start.items()):
                report['lcd_delta']={k:lcd_end[k]-v for k,v in lcd_start.items()}
            if args.output:
                args.output.write_text(json.dumps(report,indent=2),encoding='utf-8')
            del report['board_ms']
            print(json.dumps(report))
            return 0 if passed else 1
    finally:
        usb.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--require-bulk',action='store_true',help='Abort rather than measure the ADB fallback')
    parser.add_argument('clip',type=Path)
    parser.add_argument('--adb',type=Path,required=True)
    parser.add_argument('--serial',required=True)
    parser.add_argument('--config',type=Path,required=True,help='Existing paired host certificate directory')
    parser.add_argument('--wifi-bps',type=int,default=40_000_000,choices=range(4_000_000,80_000_001),metavar='BPS',help='Native Wi-Fi pacing rate; clip bytes stay identical')
    parser.add_argument('--wifi',help='Use this paired LAN address for video; keep ADB for status')
    parser.add_argument('--loops',type=int,default=30,choices=range(1,91),metavar='1..90')
    parser.add_argument('--output',type=Path)
    parser.add_argument('--depth',type=int,choices=(2,3,4,5),default=3)
    sys.exit(replay(parser.parse_args()))
