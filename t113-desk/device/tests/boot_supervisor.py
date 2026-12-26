"""Run the shipped sh monitor in a disposable directory with controlled child exits.
No real mount, app, reboot, service or device file is used.
"""
from pathlib import Path
import argparse
import json
import os
import subprocess
import tempfile

SOURCE=Path(__file__).resolve().parents[2]/'deploy/factory/supervisor.sh'

def run(shell, directory, script):
    with tempfile.TemporaryDirectory(dir=directory) as folder:
        wd=Path(folder)
        env=os.environ.copy()
        if os.name=='nt':env.update(PATH='/usr/bin:/bin',TMPDIR='.',TMP='.',TEMP='.')
        text=script.replace('apps=/mnt/UDISK/dsc-apps','apps=./apps').replace('/mnt/UDISK/side-screen/start-panel.sh','./panel.sh')
        text=text.replace('/tmp/dsc-ui-ready','./ready').replace('/tmp/dsc-storage-ready','./prepared').replace('/proc/mounts','./mounts')
        text=text.replace('exec /sbin/reboot','echo reboot > ./reboot; exit 0').replace('sync\n',':\n')
        text=text.replace('sleep 1\n','sleep 0.12\n').replace('sleep 2\n','sleep 0.05\n').replace('sleep $((failures*2))',':').replace('-ge 90','-ge 5')
        assert '/sbin/reboot' not in text and 'apps=./apps' in text and 'panel=./panel.sh' in text
        (wd/'super.sh').write_text(text,newline='\n')
        (wd/'prepared').touch();(wd/'mounts').write_bytes(b'/dev/ubi0_8 /mnt/UDISK ubifs rw,relatime 0 0\n')
        apps=wd/'apps'; marker=apps/'.boot-pending'; journal=apps/'state/updates/activating.json'
        for path in ['current/bin/t113-desk','current/bin/dsc-update-helper','current/deploy/start-desk.sh']:
            file=apps/path;file.parent.mkdir(parents=True,exist_ok=True);file.write_bytes(b'#!/bin/sh\nexit 9\n');file.chmod(0o700)
        journal.parent.mkdir(parents=True)
        def case(body,expected,code=0):
            (wd/'seq').write_bytes(b'')
            (wd/'panel.sh').write_text('echo "$DSC_SAFE_MODE:$DSC_BOOT_FAILURES" >> ./seq\n'+body+'\n',newline='\n')
            r=subprocess.run([shell,'super.sh'],cwd=wd,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=12)
            trace=(wd/'seq').read_text().splitlines()
            assert r.returncode==code and trace==expected,(trace,r.returncode,r.stderr[-450:])
            print('OK',trace,flush=True)
        case('exit 7',['0:0','0:1','0:2','1:3'],1)
        assert marker.read_text().strip()=='3'
        case('exit 0',['1:3']);marker.unlink()
        case('if [ "$DSC_BOOT_FAILURES" = 0 ]; then exit 7; fi\necho ok > "$DSC_READY_FILE"\nsleep 0.35',['0:0','0:1'])
        assert not marker.exists()
        case('if [ "$DSC_BOOT_FAILURES" = 0 ]; then exec sleep 3; fi\necho ok > "$DSC_READY_FILE"\nsleep 0.35',['0:0','0:1'])
        assert not marker.exists()
        journal.write_bytes(b'{}');case('exit 0',['1:0']);journal.unlink()
        case('echo retry > "$DSC_MAINTENANCE_FILE"',['0:0']);assert (wd/'reboot').exists()
        (apps/'.maintenance').unlink();marker.unlink()
        (apps/'current/bin/t113-desk').unlink();case('exit 0',['1:0'])
        return dict(interruptedStarts=3,safeModeBounded=True,healthyClearsCounter=True,timeoutRetry=True,missingAppSafe=True,upgradeSafe=True,maintenanceDispatch=True)

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--shell',default='/bin/sh');p.add_argument('--output',type=Path);p.add_argument('--archive',type=Path)
    args=p.parse_args();script=SOURCE.read_text(encoding='utf8')
    if args.archive:
        import tarfile
        with tarfile.open(args.archive) as archive:assert archive.extractfile('etc/dsc-storage/supervisor.sh').read()==script.encode()
    result=run(args.shell,args.output.parent if args.output else None,script)
    if args.output:args.output.write_text(json.dumps(result,indent=2))
