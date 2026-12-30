from pathlib import Path
from array import array
import argparse, math, subprocess, sys

# Optional private sound bank. Keep user recordings out of source control.
TONES = [('notice','通知音效','*08-352461*'),('done','通知音效','*017-352293*'),
         ('input','通知音效','*bell-sound*'),('error','通知音效','*alert-sound*'),
         ('alarm','闹钟','*023-376906*')]

def run(ffmpeg, source, args, pcm=None):
    return subprocess.run([ffmpeg, '-nostdin', '-loglevel', 'error', *source, '-vn',
                           *args, 'pipe:1'], input=pcm, stdout=subprocess.PIPE, check=True).stdout

def pack(root, ffmpeg):
    data = ['/* Generated locally by tools/pack_desk_tones.py. */']
    total = 0
    for key, folder, pattern in TONES:
        src, = (root / folder).glob(pattern+'.mp3')
        raw = run(ffmpeg, ['-i', str(src)], ['-ac','1','-ar','16000','-f','s16le'])
        values = array('h', raw)
        if sys.byteorder == 'big': values.byteswap()
        if not 1600 <= len(values) <= (240000 if key == 'alarm' else 48000):
            raise ValueError('Unexpected duration: '+key)
        peak = max(abs(x) for x in values)
        rms = math.sqrt(sum(x*x for x in values)/len(values))
        if rms < 1: raise ValueError('Empty tone: '+key)
        gain = min(24500/peak, (3900 if key=='alarm' else 3400)/rms)
        for i,s in enumerate(values):
            values[i] = round(s * gain * min(i/80, (len(values)-1-i)/320, 1))
        if sys.byteorder == 'big': values.byteswap()
        buf = run(ffmpeg, ['-f','s16le','-ac','1','-ar','16000','-i','pipe:0'], ['-f','mulaw'], values.tobytes())
        assert len(buf) == len(values)
        data.append('static const unsigned char tone_'+key+'[] = {')
        for i in range(0,len(buf),32): data.append(','.join(map(str,buf[i:i+32]))+',')
        data.append('};')
        print('%s %.3f s, %d bytes, peak %.1f dBFS'%(key,len(buf)/16000,len(buf),20*math.log10(peak*gain/32768)))
        total += len(buf)
    dst = Path(__file__).resolve().parents[1]/'device/src/dsc_user_tones.h'
    tmp = dst.with_suffix('.tmp')
    tmp.write_text('\n'.join(data)+'\n',encoding='ascii')
    tmp.replace(dst)
    print('Bank:',total,'bytes')

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('root',type=Path)
    ap.add_argument('--ffmpeg', default='ffmpeg')
    args=ap.parse_args()
    pack(args.root,args.ffmpeg)
