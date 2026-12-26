"""Create a short native 60 Hz test stream, no desktop capture or board writes."""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from sender import motion_video as mv
import numpy as np


def generate(output,hevc=False):
    enc=mv.MotionEncoder(3,wide=True,hevc=hevc)
    enc.tune_usb_60()
    enc.start()
    dec=mv.av.CodecContext.create('hevc' if hevc else 'h264','r')
    dec.thread_count=1
    y,x=np.indices((1536,2048),dtype=np.int32)
    # Moving fine text-like strokes, scroll, colour edges and a shaded background.
    page=(40+(x//19+y//17)%98).astype('uint8')
    page[(y%32<19)&(x%78<66)&(x%13<4)]=218
    a=np.empty((2304,2048),dtype='uint8')
    a[1536:,::2]=96+(x[::2,::2]//30)%61
    a[1536:,1::2]=158-(y[::2,::2]//18)%61
    packets=[]
    signatures=set()
    elapsed=[]
    for i in range(120):
        a[:1536]=np.roll(page,(-7*i,3*i),axis=(0,1))
        a[330:850,12*i:12*i+510]=225
        a[365:815,12*i+35:12*i+475]=35+i
        frame=mv.av.VideoFrame.from_ndarray(a,format='nv12')
        t=time.perf_counter_ns()
        packet=enc.encode(None,i+1,force_key=i==0,image=frame)
        elapsed.append((time.perf_counter_ns()-t)/1e6)
        assert 0<len(packet)<=1048576
        packets.append(packet)
        frames=dec.decode(mv.av.Packet(packet))
        assert len(frames)==1
        d=frames[0].to_ndarray(format='nv12')
        assert d.shape==(2304,2048)
        crc=zlib.crc32(d)&0xffffffff
        signatures.add(crc)
    assert len(signatures)==len(packets)
    d[1536:]=d[1536:].reshape(768,1024,2)[:,:,::-1].reshape(768,2048).copy()
    crc21=zlib.crc32(d)&0xffffffff
    with output.open('wb') as f:
        f.write(struct.pack('<4sIII',b'DSCH' if hevc else b'DSC1',len(packets),crc,crc21))
        for packet in packets:
            f.write(struct.pack('<I',len(packet)))
            f.write(packet)
    print('frames=%d unique=%d bytes=%d Mbps=%.2f NV12=%08x NV21=%08x encode_ms_p50_p95_max='%(
        len(packets),len(signatures),output.stat().st_size,sum(map(len,packets))*8*60/len(packets)/1e6,crc,crc21),
        np.round(np.percentile(elapsed[8:],[50,95,100]),3))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    parser.add_argument('--hevc',action='store_true')
    args=parser.parse_args()
    generate(args.output,args.hevc)
