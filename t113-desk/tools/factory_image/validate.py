from image import *
from pathlib import PurePosixPath
ub=here/'unpacked';rt=here/'readback.tar'

def index(tree):
    i={}
    for m in tree:
        assert m.name not in i
        i[m.name]=(m.type,m.linkname,m.mode,m.uid,m.gid,m.devmajor,m.devminor,m.size,sha(tree.extractfile(m).read()) if m.isfile() else None)
    return i

def check_factory_payload(readback, project, arm):
    # Verify both the immutable files and the exact list copied on first boot.
    base = 'opt/dsc/factory/'
    paths = set(factory_card_paths())
    expected = {base + rel for rel in paths}
    actual = {m.name for m in readback if m.name.startswith(base + 'cards/') and not m.isdir()}
    assert actual == expected, (expected - actual, actual - expected)
    index = readback.extractfile('opt/dsc/factory.files').read().decode().splitlines()
    rows = [line for line in index if line.split(' ', 2)[-1].startswith('cards/')]
    verified = []
    for rel in sorted(paths):
        src = (project / rel).read_bytes()
        member = readback.getmember(base + rel)
        assert member.isfile() and member.mode == 0o644 and readback.extractfile(member).read() == src, rel
        verified.append(f'{hashlib.md5(src).hexdigest()} 644 {rel}')
    assert rows == verified, 'Incomplete, stale or duplicated card entries in factory.files'
    for rel, mode in [('bin/dsc-ssh', 0o755), ('licenses/dsc-ssh.LICENSE', 0o644), ('bin/side-screen', 0o755),
                      ('panel/dsc-splash', 0o755)]:
        member = readback.getmember('opt/dsc/' + rel)
        assert member.isfile() and member.mode == mode, rel
        shipped = readback.extractfile(member).read()
        assert shipped and shipped == (arm / member.name.rsplit('/', 1)[-1]).read_bytes(), rel
        if rel == 'panel/dsc-splash':
            check_panel_helper(shipped)
            seed = readback.extractfile('opt/dsc/panel.files').read().decode().splitlines()
            assert [line for line in seed if line.split(' ', 2)[-1] == 'dsc-splash'] == [
                f'{hashlib.md5(shipped).hexdigest()} 755 dsc-splash'
            ], 'Stale or missing dsc-splash in panel.files'
        elif rel == 'bin/dsc-ssh':
            assert shipped[:5] == b'\x7fELF\x01' and shipped[18:20] == b'\x28\0' and b'/proc/net/dev' in shipped
        elif rel.endswith('.LICENSE'):
            assert all(notice in shipped for notice in (b'Go\n\n', b'golang.org/x/crypto\n\n', b'golang.org/x/sys\n\n'))
    assert readback.getmember('opt/dsc/assets/certs/cacert.pem').size > 0


def check():
    data=image.read_bytes();rec=verify_parts(data);base=verify_parts(src.read_bytes())
    assembly.check_nand(dict(rec))
    for key,b in rec:assert (ub/'files'/key).read_bytes()==b,key
    for ix,part in enumerate(('boot-resource','env','env-redund','boot','rootfs')):
        assert (ub/'partitions'/(part+'.img')).read_bytes()==rec[26+ix*2][1]
    boot=(ub/'partitions/boot.img').read_bytes()
    verify_boot(boot)
    env=decode_env(dict(rec)['env.fex'])
    _,address,count,dest=env['lg_sum'].split()
    assert address=='45400000' and dest=='42700000' and int(count,16)==len(boot_logo())
    assert env['lg_ok']==f'itest.l *42700000 == {crc(boot[0x400000:0x400000+int(count,16)]):08x}'
    with (here/'readback.tar').open('wb') as f:subprocess.run([bins/'sqfs2tar.exe',ub/'partitions/rootfs.img'],cwd=here,stdout=f,check=True)
    print('36 entries, 5 partitions, 4 MBR copies, 1 download map and payload checksums OK')
    with tarfile.open(orig) as original,tarfile.open(newtar) as built,tarfile.open(rt) as readback:
        s=index(original);a=index(built);b=index(readback)
        diff=[(k,a.get(k),b.get(k)) for k in a.keys()|b.keys() if a.get(k)!=b.get(k)]
        assert not diff,(len(diff),diff[:3]);print('Rootfs readback:',len(b),'entries identical including all device nodes, permissions, links and hashes')
        assert set(s)-set(b)==set()
        print('Base files updated:',[k for k in s if b.get(k)!=s[k]])
        populate()
        for n,(raw,mode) in new.items():assert b[n][2:5]==(mode,0,0) and readback.extractfile(n).read()==raw,n
        forbidden={'pairing-token','links-private.json','monitor-ed25519.seed','board.key','peer.sha256','board.crt','core.key','authorized_keys','settings.json','settings','printers.json','notes.json','shadow-','history','private.pem'}
        for n,m in b.items():
            assert n.split('/')[-1] not in forbidden and not n.startswith(('mnt/UDISK/','mnt/dsc-apps/')),n
            if m[0]==tarfile.REGTYPE:
                blob=readback.extractfile(n).read()
                if len(blob)<1024*1024:assert not re.search(br'(?m)^-----BEGIN (?:RSA |DSA |OPENSSH |EC |ENCRYPTED )?PRIVATE KEY-----\r?$',blob),n
                if n.endswith('wpa_supplicant.conf'):assert b'psk=' not in blob and b'ssid=' not in blob
        def resolve(n):
            for i in range(9):
                if n not in b:return None
                if b[n][0]!=tarfile.SYMTYPE:return n
                n=posixpath.normpath(posixpath.join('/'+posixpath.dirname(n),b[n][1])).lstrip('/')
            raise RuntimeError(n)
        deps={}
        def binary(n,paths):
            if n in deps:return
            e=ELFFile(io.BytesIO(readback.extractfile(n).read()));assert e.header.e_machine=='EM_ARM'
            deps[n]=[]
            for p in e.iter_segments():
                if p.header.p_type=='PT_INTERP':assert resolve(p.get_interp_name().lstrip('/')),p.get_interp_name()
            dyn=e.get_section_by_name('.dynamic')
            if dyn:
                for d in dyn.iter_tags('DT_NEEDED'):
                    target=next((resolve(j+'/'+d.needed) for j in paths if resolve(j+'/'+d.needed)),None)
                    assert target,(n,d.needed)
                    deps[n].append(target);binary(target,paths)
        for n,(raw,mode) in new.items():
            if raw.startswith(b'\x7fELF'):
                prefix=['opt/dsc/assets/tmux/usr/lib'] if 'assets/tmux/' in n else ['opt/dsc/lib'] if 'factory/' in n else []
                binary(n,prefix+['lib','usr/lib'])
        print('ARM ELF objects including loader dependencies:',len(deps))
        for cmd in 'sh rm sleep reboot hexdump readlink sed cat grep tr cut mv cp chmod sync dirname mkdir md5sum amixer aplay arecord pidof start-stop-daemon fw_printenv insmod iw ifconfig wpa_supplicant udhcpc ntpd'.split():
            assert any(resolve(d+'/'+cmd) for d in ['bin','sbin','usr/bin','usr/sbin']),cmd
        for n in ('usr/res/font/PingFang_Bold.ttf','usr/sbin/aic-wlan-start','lib/modules/5.4.61/aic8800_bsp.ko','lib/modules/5.4.61/aic8800_fdrv.ko','etc/init.d/adbd','dev/console','pseudo_init','etc/rc.common'): assert n in b,n
        assert readback.extractfile('etc/init.d/rcS').read().index(b'\nrc_mount\nrc_load_modules\nrc_load_script\n')>0
        assert readback.extractfile('opt/dsc/factory/bin/t113-desk').read()==(here/'arm/t113-desk').read_bytes()
        verify(here,config)
        assert readback.extractfile('opt/dsc/factory/bin/dsc-update-helper').read()==(here/'arm/dsc-update-helper').read_bytes()
        assert readback.extractfile('etc/dsc-storage/factory-version').read().decode().strip()==version
        assembly.check_root(readback)
        check_factory_payload(readback, root/'t113-desk', here/'arm')
        print('Clean factory config, startup, receiver, SSH and', len(FACTORY_CARDS), 'cards verified')
        (here/'audit.json').write_text(json.dumps(dict(imageSha256=sha(data),items=len(rec),entries=len(b),armObjects=len(deps),flashTested=False),indent=2))
if __name__=='__main__':check()
