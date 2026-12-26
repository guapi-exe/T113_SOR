"""Assemble the original DSC cartridges. Ridge needs clang/ld.lld (DSC_LLVM_BIN).
Usage: python tools/pocket_demos.py --header device/src/pocket_demos.h [--out demos]
"""
from pathlib import Path
import argparse

class Cart:
    def __init__(self, title, color):
        self.rom = bytearray(32768)
        self.pc = 0x100
        self.labels, self.refs = {}, []
        self.emit(0, 0xc3, 0x50, 1)  # entry, skip header
        self.rom[0x134:0x134+len(title)] = title.encode('ascii')
        self.rom[0x143] = 0xc0 if color else 0
        self.rom[0x147:0x14a] = bytes([3,0,2])  # MBC1 + battery-backed 8 KiB
        self.pc = 0x150
    def emit(self,*values):
        for b in values:
            self.rom[self.pc] = b
            self.pc += 1
    def label(self,name):
        assert name not in self.labels
        self.labels[name] = self.pc
    def addr(self,op,dest):
        self.emit(op)
        if isinstance(dest,str):
            self.refs.append((self.pc,dest)); dest=0
        self.emit(dest&255,dest>>8)
    def set(self,dest,value):
        self.emit(0x3e,value);self.addr(0xea,dest)
    def done(self):
        for index,key in self.refs:
            self.pc=index; self.emit(self.labels[key]&255,self.labels[key]>>8)
        self.rom[0x14d] = (-sum(self.rom[0x134:0x14d])-25)&255
        self.rom[0x14e:0x150] = (sum(self.rom)&65535).to_bytes(2,'big')
        return self.rom

# Each row is an original two-bit tile. Background, star, ship, rail, marker.
art = [
 ['00000000']*8,
 ['00030000','00030000','00323000','33212330','02323200','03000300','00000000','00000000'],
 ['00033000','00322300','30311303','33211233','32333323','30022003','00011000','00000000'],
 ['00000000']*3+['22222222','11111111']+['00000000']*3,
 ['00000000','00333300','03211230','03133130','03133130','03211230','00333300','00000000'],
 ['00000000','00033000','00333300','03333330','00333300','00033000','00000000','00000000'],
 ['00000000','30000003','33000033','23200232','02333320','00122100','00000000','00000000'],
 ['00000000','00000000','00001000','00012100','00001000','00000000','00000000','00000000'],
]
for digit in ['75557','26227','71747','71717','55711','74717','74757','71111','75757','75717']:
    art.append(['00000000']+['00'+''.join('3' if int(row)&(4>>bit) else '0' for bit in range(3))+'000' for row in digit]+['00000000']*2)
letters={'P':'75744','T':'72222','S':'74717','B':'65656','E':'74647','A':'25755','R':'65655','Y':'55222','L':'44447','I':'72227','N':'56665','G':'74557','O':'75557','H':'55755','C':'74447','D':'65556','V':'55552','X':'55255','F':'74644','U':'55557','K':'55655'}
for rows in letters.values():
    art.append(['00000000']+['00'+''.join('3' if int(row)&(4>>bit) else '0' for bit in range(3))+'000' for row in rows]+['00000000']*2)

def program(pulse):
    cart=Cart('DSC PULSE' if pulse else 'DSC STAR PORT',pulse)
    op,addr,label,put=cart.emit,cart.addr,cart.label,cart.set
    def load(x):addr(0xfa,x)
    def save(x):addr(0xea,x)
    def go(name):addr(0xc3,name)
    def z(name):addr(0xca,name)
    def nz(name):addr(0xc2,name)
    def carry(name):addr(0xda,name)
    def text(row,col,s):
        addr(0x21,0x9800+row*32+col)
        for c in s:op(0x36,18+list(letters).index(c) if c!=' ' else 0,0x23)
    def tone(freq):
        for i,v in enumerate([0x80,0x82,freq,0x87]):op(0x3e,v,0xe0,0x16+i)
    # Variables: x, y in OAM coordinates, player centre, score (BCD), active, pace, keys, seed
    x,y,player,score,live,pace,last,seed=range(0xc000,0xc008)
    top=0xa000
    op(0xf3,0x31,0xfe,0xff) # DI; LD SP,$fffe
    label('wait');op(0xf0,0x44,0xfe,144);carry('wait')
    put(0xff40,0); put(0,10) # LCD off, enable SRAM
    # clear tile map and sprite table
    for name,at,count in [('map',0x9800,1024),('oam',0xfe00,160)]:
        addr(0x21,at);addr(1,count);label(name);op(0xaf,0x22,0x0b,0x78,0xb1);nz(name)
    addr(0x21,'tiles');addr(0x11,0x8000);addr(1,len(art)*16)
    label('copy');op(0x2a,0x12,0x13,0x0b,0x78,0xb1);nz('copy')
    if pulse:
        for reg in [0x68,0x6a]:
            put(0xff00+reg,0x80)
            for v in [0x2062,0x5586,0x5b6b,0x6fff] if reg==0x68 else [0,0x03bf,0x031e,0x7fff]:
                put(0xff01+reg,v&255);put(0xff01+reg,v>>8)
    put(0xff47,0xe4);put(0xff48,0xe4);put(0xff25,0xff);put(0xff24,0x77)
    text(1,1,'PTS');text(1,11,'BEST');text(3,7,'PULSE' if pulse else 'STAR')
    for row in (2,15,9 if pulse else 16):
        addr(0x21,0x9800+row*32);op(6,20);label('hr'+str(row));op(0x36,3,0x23,5);nz('hr'+str(row))
    for i in range(15):
        row=4+i*7%10
        if row not in (9,11):put(0x9800+row*32+(i*11%20),7)
    put(0xfe02,5 if pulse else 1);put(0xfe06,6 if pulse else 2)
    put(0xfe04,80 if pulse else 128)
    put(last,0);put(seed,87);put(pace,0);put(score,0)
    load(top);op(0xfe,0x9a);carry('valid');put(top,0)
    label('valid');text(11,5,'A TO PLAY');put(live,0);put(0xff40,0x93);go('frame')
    label('stop');put(live,0);put(0xfe00,0);put(0xfe05,0);text(11,5,'A TO PLAY')
    label('frame');op(0xf0,0x44,0xfe,144);addr(0xd2,'frame')
    label('vblank');op(0xf0,0x44,0xfe,144);carry('vblank')
    for field,col in [(score,5),(top,16)]:
        load(field);op(0x47,0xcb,0x37,0xe6,15,0xc6,8);save(0x9820+col)
        op(0x78,0xe6,15,0xc6,8);save(0x9820+col+1)
    op(0x3e,0x10,0xe0,0,0xf0,0,0xf0,0,0x2f,0xe6,9,0x47) # A or Start
    load(last);op(0x2f,0xa0,0x4f,0x78);save(last) # C = new buttons
    load(live);op(0xb7);nz('move');op(0x79,0xb7);z('frame')
    put(score,0);put(live,1);put(player,84);put(pace,0)
    addr(0x21,0x9965);op(6,9);label('erase');op(0xaf,0x22,5);nz('erase');go('spawn')
    label('spawn');load(seed);op(0x47,0x87,0x87,0x80,0xc6,53);save(seed)
    op(0xe6,0x7f,0xc6,20);save(player if pulse else x)
    put(y,88 if pulse else 52)
    if pulse:put(x,8)
    go('draw')
    label('move')
    if pulse:
        load(x);op(0xc6,2,0xfe,161);addr(0xd2,'stop');save(x)
        op(0x79,0xb7);z('draw')
    else:
        op(0x3e,0x20,0xe0,0,0xf0,0,0xf0,0,0x2f,0x47,0xe6,2);z('right')
        load(player);op(0xfe,10);carry('fall');op(0xd6,2);save(player);go('fall')
        label('right');op(0x78,0xe6,1);z('fall')
        load(player);op(0xfe,159);addr(0xd2,'fall');op(0xc6,2);save(player)
        label('fall');load(y);op(0x3c,0xfe,128);save(y);carry('draw')
    load(player);op(0x47);load(x);op(0x90,0xc6,9,0xfe,19);addr(0xd2,'stop')
    load(score);op(0xfe,0x99);z('stop');op(0xc6,1,0x27);save(score) # DAA
    op(0x47);load(top);op(0xb8);addr(0xd2,'ping');op(0x78);save(top)
    label('ping');tone(0x49 if pulse else 0x21);go('spawn')
    label('draw');load(x);save(0xfe01);load(y);save(0xfe00);load(player);save(0xfe05);go('frame')
    label('tiles')
    for tile in art:
        for row in tile:
            for b in (0,1):op(sum(((int(v)>>b)&1)<<(7-i) for i,v in enumerate(row)))
    return cart.done()

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--header',type=Path);p.add_argument('--out',type=Path);args=p.parse_args()
    from pocket_extra import rail, ridge
    source='/* Generated by tools/pocket_demos.py. Trailing zero bytes are implicit. */\n'
    for name,rom in [('star.gb',program(0)),('pulse.gbc',program(1)),('rail.nes',rail()),('ridge.gba',ridge())]:
        source+='#define DEMO_'+name.split('.')[0].upper()+'_SIZE '+str(len(rom))+'u\n'
        if args.out:
            args.out.mkdir(parents=True,exist_ok=True);(args.out/name).write_bytes(rom)
        rom=rom.rstrip(b'\0');source+='static const unsigned char demo_'+name.split('.')[0]+'[]={\n'
        for j in range(0,len(rom),20):source+='    '+','.join(str(k) for k in rom[j:j+20])+',\n'
        source+='};\n'
    if args.header:args.header.write_bytes(source.encode('ascii'))
