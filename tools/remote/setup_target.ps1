# Prepares a Windows test PC for tools/remote/bench.py. Run once ON THE TEST PC, as administrator, logged in as the
# user that will run the tests.   Undo: setup_target.ps1 -Undo
#  - installs and starts the OpenSSH server; key login only, only for $User, only from $ControllerIp
#  - turns off standby on AC power (the display may still turn off)
# If $User is an administrator, whoever holds the private key has administrator access to this PC over SSH.
param(
    [string]$ControllerIp,
    [string]$PublicKey,
    [string]$User = $env:USERNAME,
    [switch]$Undo
)
$ErrorActionPreference = 'Stop'
$ssh = "$env:ProgramData\ssh"
$state = "$ssh\halowall_bench.json"
$conf = "$ssh\sshd_config"
$marker = '# halowall-bench'
$tag = 'halowall-bench'  # key comment

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not ([Security.Principal.WindowsPrincipal]$id).IsInRole('Administrators')) { throw 'Run as administrator.' }

function Get-StandbySeconds {  # setting index, read by GUID (works in every display language)
    $k = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
    $scheme = (Get-ItemProperty $k).ActivePowerScheme
    $p = "$k\$scheme\238c9fa8-0aad-41ed-83f4-97be242c8f20\29f6c1db-86da-48c5-9fdb-f2b67b1f44da"
    if (Test-Path $p) { (Get-ItemProperty $p).ACSettingIndex }
}
function Remove-Key([string]$file) {
    if (Test-Path $file) {
        $keep = @(Get-Content $file | Where-Object { $_ -notmatch "\s$tag$" })
        [IO.File]::WriteAllLines($file, [string[]]$keep)
    }
}

if ($Undo) {
    if (-not (Test-Path $state)) { throw "nothing to undo ($state not found)" }
    $s = Get-Content $state -Raw | ConvertFrom-Json
    Remove-Key $s.keyFile
    if (Test-Path "$conf.halowall-backup") { Move-Item "$conf.halowall-backup" $conf -Force }
    if ($null -ne $s.standby) { powercfg /change standby-timeout-ac ([int]($s.standby / 60)) }
    Remove-NetFirewallRule -Name HaloWallBench-SSH -ErrorAction SilentlyContinue
    if ($s.installed) {
        Stop-Service sshd -Force
        Set-Service sshd -StartupType Disabled
        Remove-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0 | Out-Null
    } else {
        Restart-Service sshd
    }
    foreach ($r in @($s.firewallDisabled)) { if ($r -and -not $s.installed) { Enable-NetFirewallRule -Name $r } }
    Unregister-ScheduledTask HaloWallBench -Confirm:$false -ErrorAction SilentlyContinue
    Remove-Item $state
    'Undone.'
    return
}

if ($ControllerIp -notmatch '^\d{1,3}(\.\d{1,3}){3}$') { throw 'ControllerIp: an IPv4 address is required' }
if ($PublicKey -notmatch "^ssh-ed25519 [A-Za-z0-9+/=]+ $tag$") { throw 'PublicKey: an ed25519 key is required' }
$sid = (New-Object Security.Principal.NTAccount($env:COMPUTERNAME, $User)).Translate([Security.Principal.SecurityIdentifier]).Value
$profileDir = (Get-CimInstance Win32_UserProfile -Filter "SID='$sid'").LocalPath
if (-not $profileDir) { throw "no profile for $User" }
$isAdmin = @(Get-LocalGroupMember -SID S-1-5-32-544 | Where-Object { $_.SID.Value -eq $sid }).Count -gt 0

$old = if (Test-Path $state) { Get-Content $state -Raw | ConvertFrom-Json }
$installed = [bool]($old -and $old.installed)
if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) {
    'Installing the OpenSSH server (takes a few minutes)...'
    Add-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0 | Out-Null
    if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) { throw 'OpenSSH server was not installed (Windows Update reachable? reboot pending?)' }
    $installed = $true
}

# Firewall first, so port 22 is never open to everyone.
$disabled = @()
if ($old) { $disabled = @($old.firewallDisabled) }
foreach ($r in @(Get-NetFirewallRule -Name 'OpenSSH-Server-In-TCP*' -ErrorAction SilentlyContinue)) {
    if ("$($r.Enabled)" -eq 'True') { Disable-NetFirewallRule -Name $r.Name; $disabled += $r.Name }
}
Remove-NetFirewallRule -Name HaloWallBench-SSH -ErrorAction SilentlyContinue
New-NetFirewallRule -Name HaloWallBench-SSH -DisplayName 'HaloWall bench SSH' -Direction Inbound -Protocol TCP `
    -LocalPort 22 -RemoteAddress $ControllerIp -Action Allow -Profile Any | Out-Null

if (-not (Test-Path $conf)) {  # created on the first start
    Start-Service sshd
    Start-Sleep 2
    Stop-Service sshd
}
$keyFile = if ($isAdmin) { "$ssh\administrators_authorized_keys" } else { "$profileDir\.ssh\authorized_keys" }
$standby = if ($old) { $old.standby } else { Get-StandbySeconds }
@{ installed = $installed; firewallDisabled = $disabled; standby = $standby; keyFile = $keyFile } |
    ConvertTo-Json | Set-Content $state -Encoding utf8

# The first value of a keyword wins, so ours go on top.
if (-not (Test-Path "$conf.halowall-backup")) { Copy-Item $conf "$conf.halowall-backup" }
$base = @(Get-Content "$conf.halowall-backup")
$mine = @($marker, 'PubkeyAuthentication yes', 'PasswordAuthentication no', 'KbdInteractiveAuthentication no',
          'GSSAPIAuthentication no', 'AllowTcpForwarding no', "AllowUsers $($User.ToLower())")
[IO.File]::WriteAllLines($conf, [string[]]($mine + $base))
& "$env:WINDIR\System32\OpenSSH\sshd.exe" -t -f $conf
if ($LASTEXITCODE) { throw 'sshd_config is not valid' }

New-Item -ItemType Directory -Force (Split-Path $keyFile) | Out-Null
Remove-Key $keyFile
$lines = @()
if (Test-Path $keyFile) { $lines = @(Get-Content $keyFile) }
[IO.File]::WriteAllLines($keyFile, [string[]]($lines + "from=`"$ControllerIp`" $PublicKey"))
if ($isAdmin) {  # sshd ignores the file unless only Administrators and SYSTEM can write it
    icacls $keyFile /inheritance:r /grant '*S-1-5-32-544:F' /grant '*S-1-5-18:F' | Out-Null
} else {
    icacls $keyFile /inheritance:r /grant "*${sid}:F" /grant '*S-1-5-18:F' /grant '*S-1-5-32-544:F' | Out-Null
}
if ($LASTEXITCODE) { throw 'icacls failed' }

powercfg /change standby-timeout-ac 0
Set-Service sshd -StartupType Automatic
Restart-Service sshd
"Ready: user '$User' (administrator: $isAdmin), from $ControllerIp only. Host key:"
& "$env:WINDIR\System32\OpenSSH\ssh-keygen.exe" -lf "$ssh\ssh_host_ed25519_key.pub"
