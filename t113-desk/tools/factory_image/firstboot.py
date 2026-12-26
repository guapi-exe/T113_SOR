from validate import *
import tempfile
shell=Path(os.environ.get('DSC_DASH', 'D:/msys2/usr/bin/dash.exe'))
assert shell.is_file()
with tempfile.TemporaryDirectory(dir=here,prefix='sim-') as d:
    wd=Path(d);env=os.environ.copy();env.update(PATH='/usr/bin:/bin',TMPDIR='.',TMP='.',TEMP='.',LC_ALL='C')
    def run(script,*args,reject=False):
        r=subprocess.run([shell,script,*args],cwd=wd,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        if reject:
            assert r.returncode,(script,r.stdout[:100]);print('Rejected:',r.stderr[-100:]);return
        assert r.returncode==0,(script,r.returncode,r.stderr[-680:]);return r.stdout
    with tarfile.open(rt) as tf:
        cnt=0
        for m in tf:
            if not m.isfile() or not m.name.startswith(('opt/dsc/','etc/dsc-storage/','etc/init.d/')):continue
            b=tf.extractfile(m).read()
            if b.startswith(b'#!/bin/sh') and (m.name.startswith(('opt/dsc/','etc/dsc-storage/','etc/init.d/t113-','etc/init.d/rc.modules'))):
                (wd/'syntax').write_bytes(b);run('-n','syntax');cnt+=1
            if m.name.startswith('opt/dsc/'):
                f=wd/m.name;f.parent.mkdir(exist_ok=True,parents=True);f.write_bytes(b)
        for script in ('prepare','start'):
            # Substitute only the test mount table, directory prefix and OS/ELF boundary.
            text=tf.extractfile('etc/dsc-storage/'+script+'.sh').read().decode().replace('/proc/mounts','./mounts').replace('/opt/dsc','./opt/dsc').replace('base=/mnt/UDISK','base=./mnt/UDISK').replace('apps=/mnt/UDISK','apps=./mnt/UDISK').replace('    sync\n','    :\n').replace('/tmp/dsc-runtime.log','./runtime.log').replace('/tmp/dsc-storage-ready','./ready').replace('test -x ./opt/dsc/factory/bin/t113-desk','test -s ./opt/dsc/factory/bin/t113-desk').replace('sync\n',':\n')
            prefix='base=./mnt/UDISK' if script=='prepare' else 'apps=./mnt/UDISK/dsc-apps'
            assert prefix in text.splitlines() and wd.resolve().is_relative_to(here.resolve())
            # MSYS's noacl mounts report ELF payloads as non-executable. Verify their Linux modes from the extracted tar instead.
            for rel in ['bin/t113-desk','bin/dsc-update-helper']:
                assert tf.getmember('opt/dsc/factory/'+rel).mode==0o755
                assert re.search(' 755 '+rel+'\n',tf.extractfile('opt/dsc/factory.files').read().decode())
                for prefix in ('$apps/current/','$app/'):
                    text=text.replace('test -x "'+prefix+rel+'"','test -s "'+prefix+rel+'"')
            (wd/(script+'.sh')).write_text(text,encoding='utf8',newline='\n')
    print('Shell syntax:',cnt)
    rootdata=wd/'mnt/UDISK';apps=rootdata/'dsc-apps';app=apps/'current';token=apps/'state/pairing-token';wifi=rootdata/'wifi/wpa_supplicant.conf'
    def seed():run('prepare.sh')
    def launch():
        run('start.sh','prepare');run('start.sh','run')
        assert (wd/'args').is_file()
        args=(wd/'args').read_text().splitlines();assert args[0]=='--cards' and args[1].endswith('/dsc-apps/current/cards') and '--gpio' in args and '--g2d' in args and '--legacy-helper' in args
        assert './mnt/UDISK/dsc-apps/state/pairing-token' in args and '0.0.0.0' in args
        assert re.fullmatch(b'[0-9a-f]{48}',token.read_bytes())
    mount=wd/'mounts';mount.write_bytes(b'/dev/ubi0_8 /mnt/UDISK ubifs ro,relatime 0 0\n');run('prepare.sh',reject=True)
    assert not rootdata.exists();mount.write_bytes(b'/dev/ubi0_8 /mnt/UDISK ubifs rw,relatime,ubi=0,vol=8 0 0\n')
    binary=wd/'opt/dsc/factory/bin/t113-desk';ok=binary.read_bytes();binary.write_bytes(b'partial')
    run('prepare.sh',reject=True);assert not app.exists();binary.write_bytes(ok);seed()
    for folder,target in [('panel',rootdata/'side-screen'),('factory',app)]:
        src=wd/'opt/dsc'/folder
        for f in src.rglob('*'):
            if f.is_file():assert (target/f.relative_to(src)).read_bytes()==f.read_bytes()
    assert not token.exists() and wifi.read_bytes()==b'ctrl_interface=/var/sockets\nupdate_config=0\n'
    def stub():
        # Stub the final ARM app only. The real launcher runs locally without calling ntpd.
        (app/'bin/t113-desk').write_bytes(b'#!/bin/sh\nprintf "%s\\n" "$@" > ./args\n')
        run('-c','chmod 700 ./mnt/UDISK/dsc-apps/current/bin/t113-desk')
        assert not Path('D:/msys2/usr/sbin/ntpd.exe').exists()
    stub();launch();t1=token.read_bytes();wifi.write_bytes(b'# user fixture\n');(apps/'clock/test').write_bytes(b'clock fixture')
    seed();launch();assert token.read_bytes()==t1 and wifi.read_bytes()==b'# user fixture\n' and (apps/'clock/test').read_bytes()==b'clock fixture'
    assert rootdata.resolve().is_relative_to(here.resolve())
    marker=apps/'.maintenance';ident=apps/'device-id';outside=rootdata/'unrelated.jpg'
    ident.write_bytes(b'dsc-'+b'e'*32);outside.write_bytes(b'keep')
    marker.write_bytes(b'unknown');run('prepare.sh',reject=True);assert token.read_bytes()==t1
    marker.write_bytes(b'retry');(apps/'.boot-pending').write_bytes(b'3');seed();assert token.read_bytes()==t1 and not (apps/'.boot-pending').exists()
    for stage in ('state','clock','wifi','side-screen'):
        marker.write_bytes(b'reset')
        (apps/'clock/test').write_text('test');(apps/'state/pairing.json').write_text('fixture')
        (apps/'state/setup.json').write_text('fixture');wifi.write_text('# fixture')
        text=(wd/'prepare.sh').read_text();assert 'rm -rf "$path"' in text
        (wd/'cut.sh').write_text(text.replace('rm -rf "$path"','rm -rf "$path"\n                    case "$path" in */'+stage+') exit 77;; esac'),newline='\n')
        run('cut.sh',reject=True);assert marker.is_file()
        seed();assert not marker.exists() and not token.exists() and not (apps/'state/pairing.json').exists()
        assert not (apps/'state/setup.json').exists() and not (apps/'clock/test').exists() and b'fixture' not in wifi.read_bytes()
        assert ident.read_bytes()==b'dsc-'+b'e'*32 and outside.read_bytes()==b'keep'
        launch();assert token.read_bytes()!=t1;t1=token.read_bytes()
    print('Reset: 4 interrupted stages, preserved identity/firmware/unrelated files, new tokens OK')
    # Simulate an interrupted update on the current volume and a second outage
    # after isolating the old runtime. Preserve the clocks and pairing files.
    jobs=apps/'state/updates';jobs.mkdir();(jobs/'activating.json').write_bytes(b'{}')
    (apps/'clock/test').write_bytes(b'keep clocks');marker.write_bytes(b'retry')
    cut=(wd/'prepare.sh').read_text().replace('mv "$apps/current" "$saved"','mv "$apps/current" "$saved"\n            exit 77')
    (wd/'partial.sh').write_text(cut,newline='\n');run('partial.sh',reject=True)
    assert not app.exists() and marker.exists();seed()
    assert (app/'bin/t113-desk').read_bytes()==ok and not (jobs/'activating.json').exists()
    assert (jobs/'interrupted.json').is_file() and (apps/'.interrupted/bin/t113-desk').is_file()
    assert token.read_bytes()==t1 and (apps/'clock/test').read_bytes()==b'keep clocks'
    print('Update power-loss test: stock runtime restored; grants and clock retained')
    rootdata.rename(wd/'first-board');seed();assert (app/'bin/t113-desk').read_bytes()==ok;stub();launch();assert token.read_bytes()!=t1
    print('Read-only mount blocked; interrupted installation retried; 2 blank userdata starts, persistent token and settings, launch paths and unique token verified')
(here/'firstboot-result.json').write_text(json.dumps({'sha256':sha(image.read_bytes()),'shellCount':cnt,'interruptedInstall':True,'twoFreshDevices':True,'retention':True,'factoryResetInterruptedStages':4,'retryPreservesState':True,'activationInterrupted':True,'badMarkerBlocked':True,'mode':'host shell simulation with mounted directory and ARM app stub'}))
