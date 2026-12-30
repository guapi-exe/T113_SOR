from extract import *
import io,stat,posixpath,re,copy
from elftools.elf.elffile import ELFFile
release=root/'output/dsc-firmware-20261216'
version='0.9.1-preview.3'
full=release/('DSC-T113S3-'+version)/'full'/('DSC-'+version+'-full')
base_version=version
from protection import configuration,verify
config=configuration()
version=config['version']
deploy=root/'t113-desk/deploy/factory'
pkg=here.parent/'dsc-package-1216'
checks=json.loads((pkg/'base-sha256.json').read_bytes());meta=json.loads((pkg/'bootmeta.json').read_bytes());snapshot=pkg/'base'
def board(s):
    b=(snapshot/s).read_bytes();assert sha(b)==checks[s],s
    return b
def panel(s):return board('mnt/UDISK/side-screen/'+s)
newtar=here/'built.tar';sq=here/'rootfs.fex';stamp=1797379200
os.environ['SOURCE_DATE_EPOCH']=str(stamp)
from assembly import Assembly, BATTERY_PATH, BATTERY_TAG
assembly=Assembly.from_environment(os.environ)
new={}
def add(name,b,mode=0o644):
    assert isinstance(b,bytes) and name not in new and not re.search('[^a-zA-Z0-9._+/-]',name) and not name.startswith('/') and '..' not in name
    new[name]=(b,mode)
def seed(which):
    base='opt/dsc/'+which+'/'
    rows=[f'{hashlib.md5(b).hexdigest()} {m:o} {n[len(base):]}\n' for n,(b,m) in sorted(new.items()) if n.startswith(base)]
    add(base[:-1]+'.files',''.join(rows).encode(),0o600)
    print(which,len(rows),sum(len(b) for n,(b,m) in new.items() if n.startswith(base)))

# The authenticated 0.9.1 baseline predates the current native card APIs.
# Do not mix scripts from that archive with the firmware built from this tree.
FACTORY_CARDS = ('clock', 'calendar', 'github', 'servers', 'smart-home', 'smart-slot',
                 'ai-usage', 'system', 'pc-monitor', 'music', 'weather', 'notes', 'printers')


def factory_card_paths():
    for card_id in FACTORY_CARDS:
        for part in ('manifest.json', 'card.lua'):
            yield f'cards/{card_id}/{part}'


def add_factory_cards(project):
    project = project.resolve(strict=True)
    for rel in factory_card_paths():
        path = project / rel
        if path.resolve(strict=True) != path or not path.is_file():
            raise ValueError(f'Invalid factory card path: {rel}')
        data = path.read_bytes()
        if not data:
            raise ValueError(f'Empty factory card file: {rel}')
        if path.name == 'card.lua' and len(data) > 128 * 1024:  # DESK_MAX_SOURCE
            raise ValueError(f'Card script exceeds firmware limit: {rel}')
        if path.name == 'manifest.json':
            card = json.loads(data)
            if (card.get('id') != path.parent.name or card.get('entry') != 'card.lua'
                    or not card.get('version') or not {'preview', 'detail'} <= set(card.get('surfaces', []))):
                raise ValueError(f'Invalid factory card manifest: {rel}')
        add('opt/dsc/factory/' + rel, data)


def check_panel_helper(data):
    # Old helpers also advertise SPLASH_V2, but cannot recover a running LCD
    # with intermittent scanout faults. Check the stripped ARM artifact itself.
    if data[:6] != b'\x7fELF\x01\x01' or data[18:20] != b'\x28\x00':
        raise ValueError('Expected a little-endian ARM32 dsc-splash')
    for option in (b'DSC_SPLASH_V2', b'--recover-dsi', b'--supports-output-recovery',
                   b'--recover-output', b'--supports-intermittent-recovery', b'--recover-intermittent'):
        if option + b'\x00' not in data:
            raise ValueError(f'Incompatible dsc-splash: missing {option.decode()}')


def populate():
    verify(here,config)
    archive=Path(str(full)+'.tar.gz');manifest=json.loads(Path(str(full)+'.manifest.json').read_bytes());files={a['path']:a for a in manifest['files']}
    assert manifest['version']==base_version and len(files)==54 and sha(archive.read_bytes())==manifest['archiveSha256']=='ea48605b1bbaf55d55eeb88a38cbe3f576cb6db46464bb63997451ab4d41a28e'
    with tarfile.open(archive) as t:
        for m in t:
            if m.isdir():continue
            assert m.isfile() and m.name.startswith('t113-desk/')
            rel=m.name[len('t113-desk/'):];f=files.pop(rel);b=t.extractfile(m).read()
            assert len(b)==f['bytes'] and sha(b)==f['sha256']
            if rel.startswith('cards/'):continue  # Verify first, then replace the full set below.
            if rel in ('bin/t113-desk','bin/dsc-update-helper','bin/side-screen'):b=(here/'arm'/Path(rel).name).read_bytes()
            writable=rel.startswith(('deploy/','bin/')) and rel!='bin/side-screen'
            mode=0o755 if rel.startswith(('deploy/','bin/')) or rel.endswith(('/run-tmux','/usr/bin/tmux')) or m.mode&0o111 else 0o644
            add('opt/dsc/'+('factory/' if writable else '')+rel,b,mode)
    assert not files
    add('opt/dsc/bin/dsc-ssh',(here/'arm/dsc-ssh').read_bytes(),0o755)
    add('opt/dsc/licenses/dsc-ssh.LICENSE',(here/'arm/dsc-ssh.LICENSE').read_bytes())
    add_factory_cards(root/'t113-desk')
    assert new['opt/dsc/bin/side-screen'][0]==(here/'arm/side-screen').read_bytes()
    assert new['opt/dsc/factory/bin/t113-desk'][0]==(here/'arm/t113-desk').read_bytes()
    assert new['opt/dsc/factory/bin/dsc-update-helper'][0]==(here/'arm/dsc-update-helper').read_bytes()
    for n in ('audio.sh','service.sh','performance.sh','dsc-splash','lvgl-bridge','side-screen','start-panel.sh'):
        if n=='dsc-splash':
            b=(here/'arm'/n).read_bytes()
            check_panel_helper(b)
        elif n in ('service.sh','start-panel.sh'):b=(deploy/n).read_bytes()
        else:b=panel(n)
        add('opt/dsc/panel/'+n,b,0o755)
    for n in ['factory','panel']:seed(n)
    for n in ['prepare.sh','start.sh','supervisor.sh']: add('etc/dsc-storage/'+n,(deploy/n).read_bytes(),0o755)
    add('etc/dsc-storage/runtime.env',b'DSC_RUNTIME_RESOURCES=/opt/dsc\n',0o600)
    if assembly.battery:add(BATTERY_PATH,BATTERY_TAG,0o600)
    add('etc/dsc-storage/apps-v1',b'factory-udisk-v1\n',0o600)
    add('etc/init.d/rc.modules',(deploy/'rc.modules').read_bytes(),0o755)
    add('etc/init.d/t113-side-screen',board('etc/init.d/t113-side-screen'),0o755)
    for path,digest in [('etc/asound.conf','0a19af788540c038ad27c49f38f9bc9a7c8c50a898ba857e2e90e6ebedf75972'),('etc/init.d/t113-audio','19d6780166d4b1440100edeb5955e3fb7a9f8e21bbe9fe6d283f4b410dd18a19')]:
        b=Path(__file__).with_name(Path(path).name).read_bytes();assert sha(b)==digest;add(path,b,0o755 if 'init.d/' in path else 0o644)
    add('etc/init.d/load_script.conf',b'adbd\nt113-audio\nt113-side-screen\n')
    for name in ('etc/wpa_supplicant.conf','etc/wifi/wpa_supplicant.conf'):
        add(name,b'ctrl_interface=/var/sockets\nupdate_config=0\n',0o600)
    add('etc/dsc-storage/factory-version',(version+'\n').encode())

def build():
    assert sha(orig.read_bytes())=='78b0fee7ce1ab6c175dd9dcb0821260786995c43faa7722f51ba5a8ab0c6ebbd'
    populate()
    with tarfile.open(orig) as tf,tarfile.open(newtar,'w',format=tarfile.GNU_FORMAT) as out:
        known=set()
        for m in tf:
            if m.name in new:continue
            assert m.name not in known and not m.islnk();known.add(m.name)
            out.addfile(copy.copy(m),tf.extractfile(m) if m.isfile() else None)
        if 'run' not in known:
            m=tarfile.TarInfo('run');m.type=tarfile.DIRTYPE;m.mode=0o755;m.mtime=stamp;out.addfile(m);known.add(m.name)
        for name,(b,mode) in sorted(new.items()):
            for parent in reversed(Path(name).parents):
                n=parent.as_posix()
                if n=='.' or n in known:continue
                m=tarfile.TarInfo(n);m.type=tarfile.DIRTYPE;m.mode=0o755;m.mtime=stamp;out.addfile(m);known.add(n)
            assert name not in known;known.add(name)
            m=tarfile.TarInfo(name);m.size=len(b);m.mode=mode;m.mtime=stamp;out.addfile(m,io.BytesIO(b))
    with tarfile.open(newtar) as staged:assembly.check_root(staged)
    with newtar.open('rb') as f:subprocess.run([bins/'tar2sqfs.exe','-q','-s','-c','gzip','-j','4','-b','262144','-B','4096','-e','-f',sq],cwd=here,stdin=f,check=True)
    data=sq.read_bytes();assert data[:4]==b'hsqs'
    data+=b'\0'*(-len(data)%131072);assert len(data)<=124928*512
    sq.write_bytes(data);print('rootfs',len(known),len(data),sha(data))
if __name__=='__main__':build()
