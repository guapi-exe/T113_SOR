"""Local-only, byte-audited Android appended-DTB OPP enablement. No device operations."""
import hashlib,json,os,struct,zlib
from pathlib import Path
SOURCE=Path(os.environ.get('DSC_TINA_BASE', Path.home() / 'T113S3-build')) / 'side-screen/boot/side-screen-v1.img'
OUT=Path(__file__).resolve().parent
def sha(b):return hashlib.sha256(b).hexdigest()
def properties(b):
    h=struct.unpack_from('>10I',b);assert h[0]==0xd00dfeed and h[1]==len(b)
    strings=b[h[3]:h[3]+h[8]];p=h[2];stack=[];result={}
    while True:
        token=struct.unpack_from('>I',b,p)[0];p+=4
        if token==1:
            end=b.index(0,p);stack.append(b[p:end].decode());p=(end+4)&~3
        elif token==2:stack.pop()
        elif token==3:
            size,nameoff=struct.unpack_from('>II',b,p);p+=8
            name=strings[nameoff:strings.index(0,nameoff)].decode()
            result[('/'.join(stack),name)]={'value':bytes(b[p:p+size]),'offset':p,'lengthOffset':p-8,'size':size}
            p=(p+size+3)&~3
        elif token==4:pass
        elif token==9:break
        else:raise ValueError(token)
    return result
def android_id(kernel,ramdisk,second):
    h=hashlib.sha1()
    for part in (kernel,ramdisk,second):h.update(part);h.update(struct.pack('<I',len(part)))
    return h.digest()
original=SOURCE.read_bytes()
assert len(original)==3950592 and zlib.crc32(original)==0x9c72208d
assert sha(original)=='88ff609883b73f2d3842f3d055509be5a755678c4fe4c4d5f5df99458dbbae16'
assert original[:8]==b'ANDROID!'
ksize=struct.unpack_from('<I',original,8)[0];rsize=struct.unpack_from('<I',original,16)[0]
ssize=struct.unpack_from('<I',original,24)[0];page=struct.unpack_from('<I',original,36)[0]
assert page==2048 and rsize==12 and ssize==0
align=lambda n:(n+page-1)//page*page
kernel=original[page:page+ksize];ramdisk=original[page+align(ksize):page+align(ksize)+rsize]
assert android_id(kernel,ramdisk,b'')==original[576:596]
zsize=3888208;dtb=kernel[zsize:];assert len(dtb)==57112
assert struct.unpack_from('<I',kernel,36)[0]==0x016f2818
assert dtb==SOURCE.with_name('native-v1.dtb').read_bytes()
before=properties(dtb);modified=bytearray(dtb);changes=[];allowed=set(range(576,596))
for frequency in (720000000,912000000,1008000000):
    node=f'/cpu-opp-table/opp@{frequency}';prop=before[(node,'status')]
    assert prop['value']==b'disabled\0' and prop['size']==9
    offset=prop['offset'];struct.pack_into('>I',modified,prop['lengthOffset'],5)
    # Keep DTB section offsets and total size fixed: standard 5-byte status plus
    # 3-byte property alignment, then one standard FDT_NOP in the freed word.
    modified[offset:offset+12]=b'okay\0\0\0\0'+struct.pack('>I',4)
    for n in range(prop['lengthOffset'],prop['lengthOffset']+4):allowed.add(page+zsize+n)
    for n in range(offset,offset+12):allowed.add(page+zsize+n)
    changes.append({'node':node,'property':'status','before':'disabled','after':'okay','dtbValueOffset':offset,'fdtNopOffset':offset+8})
after=properties(modified);assert set(after)==set(before)
for key,prop in before.items():
    if key[0] in [x['node'] for x in changes] and key[1]=='status':assert after[key]['value']==b'okay\0'
    else:assert after[key]['value']==prop['value'],key
for frequency in (1104000000,1200000000):assert after[(f'/cpu-opp-table/opp@{frequency}','status')]['value']==b'disabled\0'
for frequency in (600000000,624000000,648000000):assert after[(f'/cpu-opp-table/test-opp-{frequency}','status')]['value']==b'okay\0'
for prop in ('regulator-min-microvolt','regulator-max-microvolt'):assert struct.unpack('>I',after[('/vdd-cpu',prop)]['value'])[0]==900000
for frequency in (720000000,912000000,1008000000):assert struct.unpack('>I',after[(f'/cpu-opp-table/opp@{frequency}','opp-microvolt-a1')]['value'])[0]==900000
newkernel=kernel[:zsize]+modified
image=bytearray(original);image[page:page+ksize]=newkernel;image[576:596]=android_id(newkernel,ramdisk,b'')
diff=[i for i,(a,b) in enumerate(zip(original,image)) if a!=b]
assert len(image)==len(original) and set(diff)<=allowed
assert image[page:page+zsize]==original[page:page+zsize]
assert image[page+align(ksize):]==original[page+align(ksize):]
crc=f'{zlib.crc32(image):08x}'
(OUT/'side-screen-1008.img').write_bytes(image);(OUT/'native-1008.dtb').write_bytes(modified)
manifest={'source':str(SOURCE),'sourceSize':len(original),'sourceCrc32':'9c72208d','sourceSha256':sha(original),'target':'/side-screen/side-screen-1008.img','size':len(image),'size_hex':f'{len(image):x}','crc32':crc,'sha256':sha(image),'androidIdSha1':bytes(image[576:596]).hex(),'zimageBytes':zsize,'zimageSha256':sha(kernel[:zsize]),'zimageUnchanged':True,'ramdiskBytes':len(ramdisk),'ramdiskSha256':sha(ramdisk),'ramdiskAndTrailingPaddingUnchanged':True,'dtbBytes':len(modified),'dtbSha256':sha(modified),'changes':changes,'changedByteCount':len(diff),'changedImageOffsets':diff,'fixedCpuMicrovolt':900000,'a1OppMicrovoltUnchanged':True,'enabledMHz':[600,624,648,720,912,1008],'disabledMHz':[480,1104,1200],'deviceDeploymentPerformed':False,'note':'OPP maximum enabled to 1008 MHz; actual selected operating frequency remains governed by the existing CPUfreq policy. No kernel/governor/initramfs changes.'}
(OUT/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
env=f'''dsc_mount ubifsmount ubi0:UDISK
dsc_load ubifsload 45000000 /side-screen/side-screen-1008.img
dsc_size itest.l ${{filesize}} == {len(image):x}
dsc_crc crc32 45000000 {len(image):x} 42700000
dsc_good itest.l *42700000 == {crc}
dsc_close ubifsumount
dsc_start echo DSC_CPU1008_NATIVE; bootm 45000000
dsc_select run dsc_mount dsc_load dsc_size dsc_crc dsc_good dsc_close dsc_start; ubifsumount; run t113_select
bootcmd run setargs_nand dsc_select
'''
(OUT/'apply-dsc-cpu1008.env').write_text(env,encoding='ascii')
(OUT/'restore-old-native.env').write_text('bootcmd run setargs_nand t113_select\n',encoding='ascii')
(OUT/'boot-normal-preserved.txt').write_text('boot_normal=sunxi_flash read 45000000 ${boot_partition};bootm 45000000\n',encoding='ascii')
assert not any(line.startswith(('t113_','boot_normal ')) for line in env.splitlines())
print(json.dumps({k:manifest[k] for k in ['size','size_hex','crc32','sha256','androidIdSha1','changedByteCount']},indent=2))
