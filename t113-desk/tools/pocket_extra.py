"""Build the two additional original demo cartridges, using LLVM only for ARM."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os, subprocess


def backdrop():
    # Emit a short run list. No per-pixel divides in the handheld startup path.
    from itertools import groupby
    def rgb(r,g,b):return r | g<<5 | b<<10
    def pixel(x,y):
        if y in (132,133):return rgb(15,27,27)
        if 135<y<140 and x%16<11:return rgb(6,9,14)
        if y>=85:return rgb(3,4,9)
        if y>67+abs((x*2+42)%109-54)//3:return rgb(8,7,15)
        if y>59+abs((x*3+14)%137-68)//3:return rgb(14,10,21)
        if (x-153)**2+(y-50)**2<442:return rgb(31,26,15)
        t=min(y,74);return rgb(7+t//4,7+t//7,19+t//11)
    runs=groupby(pixel(x,y) for y in range(160) for x in range(240))
    return ',\n'.join(str(sum(1 for _ in g))+','+str(c) for c,g in runs)


def ridge():
    bindir = os.environ.get('DSC_LLVM_BIN', '')
    with TemporaryDirectory() as tmp:
        base = Path(tmp)
        (base/'ridge_backdrop.inc').write_text(backdrop())
        linker = base / 'ridge.ld'
        linker.write_text('SECTIONS { . = 0x08000000; .rom : { KEEP(*(.text.boot)) *(.text*) *(.rodata*) } /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) } }')
        subprocess.run([str(Path(bindir)/'clang'), '--target=arm-none-eabi','-mcpu=arm7tdmi','-marm','-Os','-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-unwind-tables','-I',tmp,'-c',str(Path(__file__).with_name('pocket_ridge.c')),'-o',str(base/'game.o')],check=True)
        subprocess.run([str(Path(bindir)/'ld.lld'),'-T',str(linker),'--oformat=binary',str(base/'game.o'),'-o',str(base/'ridge.gba')],check=True)
        rom=bytearray((base/'ridge.gba').read_bytes())
    assert rom[3]==0xea and rom[0xb2]==0x96 and len(rom)<32768
    rom[0xbd]=(-sum(rom[0xa0:0xbd])-25)&255
    return rom.ljust(32768,b'\0')


def rail():
    # Switch tracks to dodge the copper beacons. 16 KiB NROM + 8 KiB CHR.
    code=bytearray(); labels={}; refs=[]
    def emit(*xs): code.extend(xs)
    def mark(s): labels[s]=len(code)
    def link(op,s):
        emit(op);refs.append((len(code),s,op==0x4c));emit(0)
        if op==0x4c:emit(0)
    def addr(op,v):emit(op,v&255,v>>8)
    def put(v,n):emit(0xa9,n);addr(0x8d,v)
    def ppu(v):put(0x2006,v>>8);put(0x2006,v&255)
    def wait(s):mark(s);addr(0x2c,0x2002);link(0x10,s)
    emit(0x78,0xd8,0xa2,0xff,0x9a,0xe8);addr(0x8e,0x2000);addr(0x8e,0x2001)
    wait('warm');wait('clear');ppu(0x3f00)
    for col in [0x0c,0x11,0x21,0x30]*4+[0x0c,0x1a,0x2a,0x30,0x0c,0x06,0x16,0x28]:put(0x2007,col)
    ppu(0x2000)
    # RLE background: two illuminated lanes, distance stripes, stars.
    for y in range(30):
        for x in range(32):
            tile=1 if x in (9,14,17,22) else 2 if (x in (11,19) and y%3==0) else 3 if (y*71+x*23)%47==1 else 0
            put(0x2007,tile)
    for _ in range(64):put(0x2007,0)
    emit(0xa2,0,0xa9,255);mark('oam');addr(0x9d,0x200);emit(0xe8);link(0xd0,'oam')
    # Player and obstacle each consist of two sprites.
    for i,n in enumerate([194,4,0,88,194,5,0,96,12,6,1,152,12,7,1,160]):put(0x200+i,n)
    put(0x4015,1);put(0x4000,0x85);put(0x4001,8);put(0x4002,0x95)
    put(0,0);put(1,0);put(2,0);put(4,0x5a)
    wait('frame');put(0x2003,0);put(0x4014,2);put(0x2005,0);put(0x2005,0);put(0x2001,0x1e)
    put(0x4016,1);put(0x4016,0);emit(0xa2,8);mark('pad');addr(0xad,0x4016);emit(0x4a,0x26,0,0xca);link(0xd0,'pad')
    emit(0xa5,1);link(0xf0,'play');emit(0xa5,0,0x29,0x80);link(0xf0,'again');put(1,0);put(2,0);put(0x202,0);put(0x206,0);put(0x208,12);put(0x20c,12)
    emit(0xa2,0,0xa9,255);mark('erase');addr(0x9d,0x210);emit(0xe8,0xe0,32);link(0xd0,'erase');mark('again');link(0x4c,'frame')
    mark('play');emit(0xa5,0,0x29,3);link(0xf0,'drop')
    # Carry bit 0 selects the right track.
    emit(0xa5,0,0x4a,0xa9,88);link(0x90,'left');emit(0xa9,152);mark('left');addr(0x8d,0x203);emit(0x18,0x69,8);addr(0x8d,0x207)
    mark('drop');addr(0xad,0x208);emit(0x18,0x69,3);addr(0x8d,0x208);addr(0x8d,0x20c);emit(0xc9,188);link(0x90,'again');emit(0xc9,202);link(0xb0,'score')
    addr(0xad,0x203);addr(0xcd,0x20b);link(0xd0,'again');put(1,1);put(0x202,1);put(0x206,1);put(0x4003,0x19);link(0x4c,'frame')
    mark('score');emit(0xe6,2,0xa5,2);addr(0xcd,0x6000);link(0x90,'point');addr(0x8d,0x6000)
    mark('point');emit(0xa5,2,0x38,0xe9,1,0x29,7,0x0a,0x0a,0xaa,0xa9,218);addr(0x9d,0x210);emit(0xa9,8);addr(0x9d,0x211);emit(0xa9,0);addr(0x9d,0x212);emit(0x8a,0x0a,0x18,0x69,96);addr(0x9d,0x213)
    put(0x4003,0x18);put(0x208,12);put(0x20c,12)
    emit(0xa5,4,0x4a);link(0x90,'lfsr');emit(0x49,0xb8);mark('lfsr');emit(0x85,4,0x29,0x40,0x18,0x69,88);addr(0x8d,0x20b);emit(0x69,8);addr(0x8d,0x20f);link(0x4c,'frame')
    for pos,s,absolute in refs:
        if absolute:code[pos:pos+2]=(0x8000+labels[s]).to_bytes(2,'little')
        else:
            off=labels[s]-pos-1;assert -128<=off<=127,(s,off);code[pos]=off&255
    assert len(code)<16378
    code=code.ljust(16378,b'\0')+b'\x00\x80'*3
    tiles=['00000000 '*8,'01211000 '*8,'00011000 '*4+'00000000 '*4,'00000000 '*3+'00020000 '+'00000000 '*4]
    for shape in [['0000000330000000','0000003223000000','0000032222300000','0033322332233300','0322233223322230','3222111111112223','0311000220001130','0100000330000010'],['3333333333333333','3111222111222113','3112221112221113','3122211122211123','3222111222111223','3221112221112223','3211122211122213','3333333333333333']]:
        for off in [0,8]:tiles.append(' '.join(row[off:off+8] for row in shape))
    tiles.append('00033000 00322300 03222230 32233223 32233223 03222230 00322300 00033000')
    chrdata=bytes(sum(((int(c)>>plane)&1)<<(7-i) for i,c in enumerate(row)) for tile in tiles for plane in (0,1) for row in tile.split())
    return b'NES\x1a\x01\x01\x02'+bytes(9)+code+chrdata.ljust(8192,b'\0')
