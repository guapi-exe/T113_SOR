"""Build only the DSC T113-S3 / iPad34 standalone U-Boot display stage.
Inputs: verified audio Android boot.img; dsc-splash --frames raw RGB565 output.
No disk or device operations. The signed-off boot image is only read.
"""
import argparse, hashlib, json, os, struct, subprocess, zlib
from pathlib import Path
if __package__:
    from .panel_timing import panel_for_build
else:
    from panel_timing import panel_for_build
here=Path(__file__).resolve().parent
u32=lambda x:struct.pack('>I',x)
le=lambda x:struct.pack('<I',x)
be=lambda s,i:struct.unpack_from('>I',s,i)[0]
sha=lambda s:hashlib.sha256(s).hexdigest()
scan=0x42800000
copy=0x43800000
tile=256*200*2
frame=2048*1536*2
marker=b'dsc,logo-v1\0'
def check(ok,why):
    if not ok:raise ValueError(why)

def parse(blob):
    magic,n,p,ss,r,_,_,_,ns,nd=struct.unpack_from('>10I',blob)
    check((magic,n,p+nd,ss+ns)==(0xd00dfeed,len(blob),ss,len(blob)), 'FDT bounds')
    props={}; nodes={}; path=[]
    while p<ss:
        k=be(blob,p);p+=4
        if k==1:
            e=blob.index(0,p);path.append(blob[p:e].decode());p=(e+4)&~3;nodes['/'.join(path)]=p
        elif k==2:path.pop()
        elif k==3:
            size=be(blob,p);q=ss+be(blob,p+4);p+=8
            props['/'.join(path),blob[q:blob.index(0,q)].decode()]=(p,blob[p:p+size]);p=(p+size+3)&~3
        elif k==4:continue
        elif k==9:break
        else:raise ValueError('FDT token')
    check(not path and k==9 and p==ss,'incomplete tree')
    return nodes,props

def build_tree(old, *, rgb565_dither=False, panel60=False, usb1_host=False):
    check(sha(old)=='5b32a7ee7d3fc64cbcf2f5f8c10f9e976ffae6b3f5899fd2dd87588721cb59d3','wrong board DTB')
    reg='/soc@3000000/disp@5000000'
    nodes,props=parse(old);p=nodes[reg];s,ss,res=struct.unpack_from('>III',old,8)
    check(res==40 and s==88 and old[72:s]==bytes(16),'unexpected memreserve table')
    check(props[reg,'boot_disp'][1]==u32(0) and (reg,'boot_fb0') not in props,'boot display in use')
    # Keep the small DE overlay separate: Fb_copy_boot_fb frees its source
    # before the next vsync. Only its 6 MiB copy is released by the kernel.
    r=struct.pack('>4Q',scan,tile,copy,frame)
    names=bytearray();props_new=bytearray()
    desc=f'{copy:x},800,600,10,1000,0,0,0,0'.encode()+b'\0'
    for key,value in [(b'boot_fb0\0',desc),(marker,u32(1))]:
        props_new+=u32(3)+u32(len(value))+u32(len(old)-ss+len(names))+value+bytes(-len(value)%4)
        names+=key
    raw=bytearray(old);off=props[reg,'boot_disp'][0];raw[off:off+4]=u32(0x100)
    # USB1 is the dedicated Type-A socket. USB0 is upstream to the PC.
    host_nodes=('/soc@3000000/usbc1@0', '/soc@3000000/ehci1-controller@0x04200000',
                '/soc@3000000/ohci1-controller@0x04200400', '/usb1-vbus') if usb1_host else ()
    if usb1_host:
        check(props[host_nodes[0],'usb_port_type'][1]==u32(1),'USB1 is not a host port')
        check(props['/usb1-vbus','regulator-min-microvolt'][1]==u32(5000000),'unexpected USB1 supply')
        for node in host_nodes[1:3]:
            check(props[node,'drvvbus-supply'][1]==props['/usb1-vbus','phandle'][1], 'unexpected VBUS binding')
        for node in host_nodes:
            off,old_status=props[node,'status']
            check(old_status==b'disabled\0','unexpected host status: '+node)
            # A shorter status frees one aligned word. Fill it with FDT_NOP
            # so all following tree offsets and the boot payload size stay fixed.
            raw[off-8:off-4]=u32(5)
            raw[off:off+12]=b'okay\0\0\0\0'+u32(4)
    lcd='/soc@3000000/lcd0@5461000'
    if panel60:
        for key,val in [('lcd_ht',2208), ('lcd_vt',1549), ('lcd_hbp',10), ('lcd_hspw',5),
                        ('lcd_x',2048), ('lcd_y',1536), ('lcd_dclk_freq',205),
                        ('lcd_dsi_format',3), ('lcd_dsi_lane',4)]:
            check(props[lcd,key][1]==u32(val),'unexpected LCD0 '+key)
        ht=props[lcd,'lcd_ht'][0];raw[ht:ht+4]=u32(panel_for_build(True).ht)
    if rgb565_dither:
        for key,val in [('lcd_dsi_format',3),('lcd_dsi_lane',4),('lcd_x',2048),('lcd_y',1536),('lcd_frm',0)]:
            check(props[lcd,key][1]==u32(val),'unexpected LCD0 '+key)
        # Keep Linux panel reinitialization consistent with the inherited TCON.
        frm=props[lcd,'lcd_frm'][0];raw[frm:frm+4]=u32(2)
    out=raw[:72]+r+raw[72:p]+props_new+raw[p:]+names
    struct.pack_into('>III',out,4,len(out),s+len(r),ss+len(r)+len(props_new))
    struct.pack_into('>II',out,32,len(old)-ss+len(names),ss-s+len(props_new))
    new=parse(out)[1];expect={k:v for k,(_,v) in props.items()}
    expect[reg,'boot_disp']=u32(256);expect[reg,'boot_fb0']=desc;expect[reg,'dsc,logo-v1']=u32(1)
    for node in host_nodes:expect[node,'status']=b'okay\0'
    if panel60:expect[lcd,'lcd_ht']=u32(panel_for_build(True).ht)
    if rgb565_dither:expect[lcd,'lcd_frm']=u32(2)
    check({k:v for k,(_,v) in new.items()}==expect,'unrelated DT properties changed')
    return bytes(out)

def package(raw,first,out, *, rgb565_dither=False, panel60=False, usb1_host=False):
    check(len(raw)==3950592 and sha(raw)=='22ef4670b7bdb5f95b63eb23087b96dae6e72a151a77ee3da02029f573749933','requires original DSC audio kernel')
    check(len(first)==tile and first[:2]==b'\xc3\x18' and sha(first)=='43e7b28fb72d243148c652a60f3f0a4bb5d8b51d477a7c227c398b03e0b6778b','wrong DSC mark')
    off=3890256;dt=build_tree(raw[off:off+57137],rgb565_dither=rgb565_dither,panel60=panel60,usb1_host=usb1_host);ks=off-2048+len(dt)
    check(2048+((ks+2047)&~2047)==len(raw)-2048,'ramdisk offset changed')
    image=bytearray(raw);image[off:off+len(dt)]=dt;image[8:12]=le(ks)
    image[576:596]=hashlib.sha1(image[2048:2048+ks]+le(ks)+image[-2048:-2036]+le(12)+le(0)).digest()
    check(image[2048:off]==raw[2048:off] and image[-2048:]==raw[-2048:],'kernel or ramdisk changed')
    (out/'warm.dtb').write_bytes(dt)
    # Run-length encode just the centred, rotation-symmetric tile.
    import itertools
    runs=[(len(list(it)),value) for (value,),it in itertools.groupby(struct.iter_unpack('<H',first))]
    check(all(n<65536 for n,_ in runs) and b''.join(struct.pack('<H',v)*n for n,v in runs)==first,'RLE mismatch')
    with (out/'payload.h').open('w',encoding='ascii') as h:
        for key,value in panel_for_build(panel60).registers().items():
            print(f'#define DSC_{key} 0x{value:08x}u',file=h)
        if rgb565_dither:print('#define DSC_DITHER_RGB565 1',file=h)
        for name,n in dict(KSIZE=ks,DT_OFF=off,SCAN=scan,COPY=copy,OLD_CRC=zlib.crc32(raw),NEW_CRC=zlib.crc32(image),TILE_CRC=zlib.crc32(first)).items():
            print(f'#define {name} 0x{n:08x}u',file=h)
        for name,data in [('warm_dtb',dt),('boot_id',image[576:596])]:
            print(f'static const unsigned char {name}[]={{',file=h)
            for i in range(0,len(data),32):print(','.join(map(str,data[i:i+32]))+',',file=h)
            print('};',file=h)
        print('static const unsigned short runs[][2]={',file=h)
        for n,v in runs:print('{%d,0x%04x},'%(n,v),file=h)
        print('};',file=h)
    return dict(original=sha(raw),patched=sha(image),firstFrame=sha(first),warmTree=sha(dt),warmImageCrc='%08x'%zlib.crc32(image),rleBytes=len(runs)*4)

def main():
    ap=argparse.ArgumentParser();ap.add_argument('image',type=Path);ap.add_argument('marks',type=Path)
    ap.add_argument('dest',type=Path);ap.add_argument('--llvm',type=Path,default=Path('.'))
    ap.add_argument('--rgb565-dither',action='store_true',help='Enable TCON0 RGB565 frame modulation for the DSC 2048x1536 panel')
    ap.add_argument('--usb1-host',action='store_true',help='Enable the dedicated DSC USB1 Type-A socket')
    ap.add_argument('--panel60-lab',action='store_true',help='Lab only: 204 MHz, 2195 x 1549 timing. Match Linux and LT8911 to this panel.')
    a=ap.parse_args(); out=a.dest.resolve();out.mkdir(parents=True,exist_ok=True)
    for k in ['TMP','TEMP','TMPDIR']:os.environ[k]=str(out)
    with a.marks.open('rb') as f: info=package(a.image.read_bytes(),f.read(tile),out,rgb565_dither=a.rgb565_dither,panel60=a.panel60_lab,usb1_host=a.usb1_host)
    if a.usb1_host:info['usb1Host']=True
    if a.panel60_lab:
        timing=panel_for_build(True)
        info['panelTiming']=dict(ht=timing.ht,vt=timing.vt,nominalHz=timing.hz,registers=timing.registers())
    if a.rgb565_dither:info['lcdFrm']=2
    def run(bin,*args):subprocess.run([str(a.llvm/(bin+('.exe' if os.name=='nt' else ''))),*map(str,args)],check=True,cwd=out)
    run('clang','--target=arm-none-eabi','-mcpu=cortex-a7','-marm','-mno-unaligned-access','-mfloat-abi=soft','-ffreestanding','-fno-unwind-tables','-fno-stack-protector','-ffixed-r9','-Os','-std=c11','-Wall','-Wextra','-Werror','-I',out,'-c',here/'display.c','-o','display.o')
    run('ld.lld','-m','armelf','-T',here/'standalone.ld','-o','display.elf','display.o')
    run('llvm-objcopy','-O','binary','display.elf','dsc-logo.bin')
    payload=(out/'dsc-logo.bin').read_bytes();check(0<len(payload)<131072,'image overflow')
    # mkimage -A arm -O u-boot -T standalone -C none -a 42000000 -e 42000000
    header=struct.pack('>7I4B32s',0x27051956,0,0,len(payload),0x42000000,0x42000000,
                       zlib.crc32(payload),17,2,1,0,b'DSC display / LT8911EXB')
    payload=header[:4]+u32(zlib.crc32(header))+header[8:]+payload
    check(len(payload)<131072 and zlib.crc32(payload) not in (0x44534331,0x44534330),'image bound')
    (out/'dsc-logo.uimg').write_bytes(payload)
    info.update(size=len(payload),crc='%08x'%zlib.crc32(payload),sha256=sha(payload))
    print(json.dumps(info,indent=2));(out/'manifest.json').write_text(json.dumps(info,indent=2)+'\n')
if __name__=='__main__':main()
