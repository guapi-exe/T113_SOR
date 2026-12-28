from buildfs import *
import zlib
factory=release/'factory'
name=assembly.basename(version)
image=here/(name+'.img')
manifest=here/(name+'.manifest.json')
crc=zlib.crc32
le=lambda d,i:struct.unpack_from('<I',d,i)[0]
u32=lambda n:struct.pack('<I',n)

def checksum(data):
    assert sys.byteorder=='little' and not len(data)%4
    return u32(sum(memoryview(data).cast('I'))&0xffffffff)

def records(im):
    assert im[:8]==b'IMAGEWTY' and le(im,8)==0x300 and struct.unpack_from('<Q',im,24)[0]==len(im) and le(im,60)==36 and le(im,64)==1024
    pos=37*1024;items=[]
    for i in range(36):
        p=(i+1)*1024
        assert le(im,p)==256 and le(im,p+4)==1024
        key=im[p+36:p+292].split(b'\0')[0].decode('ascii')
        size,real,off=struct.unpack_from('<QQQ',im,p+292)
        assert size==(real+15)//16*16 and pos==off and pos+size<=len(im),(key,real,size,pos,off)
        items.append((key,im[off:off+real]))
        pos=off+(size+1023)//1024*1024
    assert pos==len(im)
    return items

def decode_env(b):
    assert len(b)==131072 and le(b,0)==crc(b[5:]) and b[4]==1
    raw=b[5:].split(b'\0\0',1)[0].split(b'\0');env=dict(e.decode('ascii').split('=',1) for e in raw)
    assert len(env)==len(raw)
    return env

def verify_parts(im):
    rec=records(im);fsmap=dict(rec)
    assert len(fsmap)==34 and rec[28:30]==rec[30:32]
    mbr=fsmap['sunxi_mbr.fex'];dl=fsmap['dlinfo.fex'];sectors={};last=0x8000
    for i in range(4):
        m=mbr[i*16384:i*16384+16384]
        assert crc(m[4:])==le(m,0) and m[8:16]==b'softw411' and le(m,24)==8 and le(m,20)==i
        assert m[32:1056]==mbr[32:1056]
    for i in range(8):
        p=32+128*i;part=mbr[p+32:p+48].split(b'\0')[0].decode();start=le(mbr,p+4);cap=le(mbr,p+12)
        assert start==last and not le(mbr,p) and not le(mbr,p+8),(part,start,last,cap)
        last=start+cap;sectors[part]=(start,cap)
    assert list(sectors)==['boot-resource','env','env-redund','boot','rootfs','private','rootfs_data','UDISK']
    assert sectors['UDISK'][1]==0 and sectors['boot'][1]==16384 and sectors['rootfs'][1]==124928
    assert dl[8:16]==b'softw411' and crc(dl[4:])==le(dl,0) and le(dl,16)==5
    for i in range(5):
        p=32+72*i;k=26+2*i;part=dl[p:p+16].split(b'\0')[0].decode()
        assert part==list(sectors)[i] and sectors[part]==(le(dl,p+20),le(dl,p+28))
        assert le(dl,p+68)==1 and le(dl,p+64)==0
        for j in (0,1):
            assert dl[p+32+16*j:p+48+16*j]==im[(k+j+1)*1024+16:(k+j+1)*1024+32]
        assert len(rec[k][1])<=sectors[part][1]*512
        assert rec[k+1][1]==checksum(rec[k][1]),part
    decode_env(fsmap['env.fex']);return rec

def boot_logo():
    prog=(here/'logo/dsc-logo.uimg').read_bytes()
    meta_logo=json.loads((here/'logo/manifest.json').read_bytes())
    assert 64<len(prog)<0x20000 and len(prog)==meta_logo['size'] and sha(prog)==meta_logo['sha256']
    assert meta_logo['original']==sha(panel('side-screen-audio.img')) and meta_logo['firstFrame']=='43e7b28fb72d243148c652a60f3f0a4bb5d8b51d477a7c227c398b03e0b6778b'
    assert crc(prog)==int(meta_logo['crc'],16) and crc(prog) not in (0x44534331,0x44534330)
    return prog

def compose_env(raw):
    e=decode_env(raw);bootvars=meta['boot']
    for k in ['lg_accept','lg_start','aud_crc','aud_good','bootcmd']:e[k]=bootvars[k]
    logo=boot_logo();e['lg_ok']=f'itest.l *42700000 == {crc(logo):08x}'
    e.update(cma='20M',lg_load='sunxi_flash read 45000000 boot 420000',lg_sum=f'crc32 45400000 {len(logo):x} 42700000',lg_run='bootm 45400000',lg_select='run lg_load aud_crc aud_good lg_sum lg_ok lg_run lg_accept lg_start; run boot_normal')
    assert e['bootcmd']=='run setargs_nand lg_select' and e['boot_partition']=='boot'
    assert e['boot_normal']=='sunxi_flash read 45000000 $'+'{boot_partition};bootm 45000000'
    assert e['nand_root']=='/dev/ubiblock0_5' and e['init']=='/pseudo_init'
    data=b'\0'.join((k+'='+v).encode('ascii') for k,v in e.items())+b'\0\0';assert len(data)<len(raw)-5
    data=data.ljust(len(raw)-5,b'\0');result=u32(crc(data))+raw[4:5]+data
    assert decode_env(result)==e;return result

def verify_boot(boot):
    logo=boot_logo();end=0x400000+len(logo)
    ker=boot[:0x3c4800];prog=boot[0x400000:end]
    assert len(boot)==0x420000 and ker==panel('side-screen-audio.img') and prog==logo
    assert crc(ker)==0x52967df6 and crc(prog)==crc(logo)
    assert ker[:8]==b'ANDROID!' and le(ker,36)==2048 and le(ker,24)==0
    assert le(ker,2048+36)==0x016f2818 and ker[2048+3888208:2048+3888212]==bytes.fromhex('d00dfeed')
    h=hashlib.sha1();offset=2048
    for n in [le(ker,8),le(ker,16),le(ker,24)]:
        h.update(ker[offset:offset+n]);h.update(u32(n));offset+=((n+2047)//2048)*2048
    assert offset==len(ker) and h.digest()==ker[576:596]
    magic,hcrc,stamp,ln,load,entry,dcrc,osv,arch,typ,comp=struct.unpack_from('>7I4B',prog)
    assert (magic,ln,load,entry,arch,typ,comp)==(0x27051956,len(prog)-64,0x42000000,0x42000000,2,1,0)
    assert crc(prog[:4]+bytes(4)+prog[8:64])==hcrc and crc(prog[64:])==dcrc
    assert not any(boot[0x3c4800:0x400000]) and not any(boot[end:])

def assemble(im,replacements):
    items=records(im);res=bytearray(im[:37*1024]);changes=set()
    for i,(key,b) in enumerate(items):
        p=(i+1)*1024;off=struct.unpack_from('<Q',im,p+308)[0]
        nxt=off+((len(b)+1023)//1024)*1024
        data=replacements.get(key,b)
        if data!=b:changes.add(key)
        struct.pack_into('<QQQ',res,p+292,(len(data)+15)//16*16,len(data),len(res))
        res.extend(data)
        assert len(data)%1024==len(b)%1024
        res.extend(im[off+len(b):nxt])
    struct.pack_into('<Q',res,24,len(res));assert changes==set(replacements)
    return bytes(res)

def make():
    im=src.read_bytes();assert sha(im)==basejson['sha256']=='05e97205bebb76119accb802e033e968bae7958355e911cc5eefc38123db80ab'
    rec=verify_parts(im);base=dict(rec);assert assemble(im,{})==im
    boot=panel('side-screen-audio.img').ljust(0x400000,b'\0')+boot_logo();boot=boot.ljust(0x420000,b'\0')
    verify_boot(boot);parts={'env.fex':compose_env(base['env.fex']),'boot.fex':boot,'rootfs.fex':sq.read_bytes()}
    assert parts['rootfs.fex'][:4]==b'hsqs' and len(parts['rootfs.fex'])%131072==0
    parts.update({'V'+k:checksum(v) for k,v in parts.items()})
    data=assemble(im,parts);image.write_bytes(data)
    rd=image.read_bytes();assert rd==data;check=verify_parts(rd)
    assembly.check_nand(dict(check))
    for (key,b),(k,v) in zip(rec,check):assert k==key and v==parts.get(key,b)
    assert rec[:28]==check[:28]
    verify_boot(dict(check)['boot.fex'])
    tag=sha(rd);desc=dict(schemaVersion=1,kind='system-image',targetModel='t113-s3',version=version,payloadMode='full',archiveSha256=tag,files=[dict(path=image.name,bytes=len(rd),sha256=tag)])
    manifest.write_text(json.dumps(desc,indent=2)+'\n',encoding='utf8')
    (here/(image.name+'.sha256')).write_text(tag+'  '+image.name+'\n',encoding='ascii')
    print(name,len(data),tag,'boot & checks OK')
if __name__=='__main__':make()
