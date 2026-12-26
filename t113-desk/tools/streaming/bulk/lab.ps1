# Lab only. The stock Tina gadget cannot be rebound from the same ADB shell.
# Use its independent CH340 UART to own a volatile, fail-closed trial.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_-]{1,48}$')][string]$Serial,
    [Parameter(Mandatory)][ValidatePattern('^COM[0-9]{1,3}$')][string]$Port,
    [ValidateSet('Start','Restore','Status')][string]$Action='Status',
    [ValidateSet('25','60','240','600','1200','session')][string]$Duration='session',
    [string]$Binary,
    [string]$Adb
)
$ErrorActionPreference='Stop'
# Windows PowerShell 5.1 initializes PSScriptRoot after parameter binding.
if (!$Binary) { $Binary=Join-Path $PSScriptRoot 'out/dsc-bulk' }
if (!$Adb) { $Adb=Join-Path $PSScriptRoot '../runtime/_internal/adb/adb.exe' }
$dir='/tmp/dsc-video-bulk'
$gadget='/sys/kernel/config/usb_gadget/g1'
$receiver='/opt/dsc/bin/side-screen'
function Board([string[]]$Command) {
    $out=& $Adb -s $Serial @Command
    if ($LASTEXITCODE -ne 0) { throw 'ADB command failed' }
    return (($out -join "`n").Trim())
}
function ConsoleLine([string]$Line, [int]$Millis=400) {
    $uart.DiscardInBuffer()
    $uart.Write($Line+[char]13)
    Start-Sleep -Milliseconds $Millis
    return $uart.ReadExisting()
}
function FileDigest([string]$File) {
    $sha=[System.Security.Cryptography.SHA256]::Create()
    try { return [Convert]::ToBase64String($sha.ComputeHash([IO.File]::ReadAllBytes($File))) }
    finally { $sha.Dispose() }
}
function Upload([string]$Src, [string]$Name) {
    $file=Join-Path $stage $Name
    if ($Name.EndsWith('.sh')) {
        [IO.File]::WriteAllText($file,([IO.File]::ReadAllText($Src) -replace "`r`n","`n"),[Text.Encoding]::ASCII)
    } else { [IO.File]::Copy($Src,$file) }
    $null=Board @('push',$file,"$dir/$Name")
    $null=Board @('pull',"$dir/$Name",($file+'.readback'))
    if ((FileDigest $file) -cne (FileDigest ($file+'.readback'))) {
        throw "Upload mismatch: $Name"
    }
}
$uart=[System.IO.Ports.SerialPort]::new($Port,115200,'None',8,'One')
$uart.WriteTimeout=1200
try {
    $uart.Open()
    $null=ConsoleLine '' 180
    $id=ConsoleLine "cat $gadget/strings/0x409/serialnumber"
    if ($id -cnotmatch ('(?m)^'+[regex]::Escape($Serial)+'\s*$')) { throw 'Expected DSC Linux UART not found' }
    if ($Action -eq 'Restore') {
        ConsoleLine "if [ -L $dir/active.lock ]; then : >$dir/restore; fi" 3400
    } elseif ($Action -eq 'Start') {
        if ((Board @('shell',"cat $gadget/strings/0x409/serialnumber")) -cne $Serial -or
            (Board @('shell',"cat $gadget/idProduct")) -ne '0xd002') { throw 'Requires the stock DSC ADB gadget' }
        if ((Board @('shell','if pidof side-screen >/dev/null; then echo busy; else echo idle; fi')) -ne 'idle') {
            throw 'Return to DSC cards before changing the USB profile.'
        }
        $Binary=(Resolve-Path -LiteralPath $Binary).Path
        $stage=Join-Path (Split-Path $Binary) ('trial-'+[guid]::NewGuid().ToString('N'))
        $null=New-Item -ItemType Directory -Path $stage
        $ok=Board @('shell',"if [ ! -e $dir ] && [ ! -L $dir ]; then mkdir -m 700 $dir && echo DSC1 >$dir/owner; fi; test ! -L $dir && test ! -L $dir/active.lock && grep -qx DSC1 $dir/owner && echo ok")
        if ($ok -ne 'ok') { throw 'Staging directory already in use' }
        Upload $Binary 'dsc-bulk'
        Upload (Join-Path $PSScriptRoot 'session.sh') 'session.sh'
        Upload (Join-Path $PSScriptRoot 'trial.sh') 'trial.sh'
        if ((Board @('shell',"cd $dir && sh -n session.sh && sh -n trial.sh && rm -f restore confirmed && echo ok")) -ne 'ok') { throw 'Invalid launcher' }
        $null=ConsoleLine "cd $dir && { sh session.sh $Serial $Duration >trial.log 2>&1 </dev/null & }" 3600
        if ($Duration -eq 'session') {
            Write-Host 'Choose wired display on the paired DSC within 40 seconds.'
            $until=[DateTime]::UtcNow.AddSeconds(40)
            $previous=-1
            $verified=$false
            while ([DateTime]::UtcNow -lt $until) {
                Start-Sleep -Milliseconds 800
                if (-not ((& $Adb devices 2>$null) -match ('^'+[regex]::Escape($Serial)+'\s+device$')))  { continue }
                try {
                    $state=Board @('shell',"if pidof side-screen >/dev/null; then cat $gadget/idProduct && $receiver ctl cadence && $receiver ctl status; fi")
                    # /12 has no video decoder. Its frames counter is incremented
                    # only after RGB presentation, not for idle keepalives.
                    $counter=if ($state -match '\bstream_version=12\b' -and $state -match '\bpage=0\b' -and
                        $state -match '\bfb_visible=1\b' -and $state -match '\bfb_valid=1\b') { '\bframes=(\d+)' } else { '\bcommits=(\d+)' }
                    if ($state -match '^0x4ee2' -and $state -match '\bbulk=1\b' -and $state -match '\bconnected=1\b' -and
                        $state -match '\bvisible=1\b' -and $state -match $counter) {
                        $n=[int64]$Matches[1]
                        if ($previous -ge 0 -and $n -gt ($previous + 2)) {
                            if ((Board @('shell',"test -L $dir/active.lock && : > $dir/confirmed && echo ok")) -eq 'ok') {
                                $verified=$true
                                break
                            }
                        }
                        $previous=$n
                    }
                } catch { $previous=-1 }
            }
            if (!$verified) {
                $null=ConsoleLine ": >$dir/restore" 3600
                throw 'No paired Bulk video; requested stock USB restore.'
            }
            Start-Sleep -Milliseconds 1450
        }
    }
    ConsoleLine "cat $gadget/idProduct $gadget/UDC /sys/class/udc/4100000.udc-controller/state"
    ConsoleLine "if [ -f $dir/trial.log ]; then cat $dir/trial.log; fi"
} finally { $uart.Dispose() }
