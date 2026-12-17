<#
.SYNOPSIS
  Builds the hue-simple-switch firmware on a build PC and copies the result back here.

.DESCRIPTION
  So a build on another PC leaves this one free for agents and other builds (README, "Remote build").
  Build PCs, in order of preference (the table $BuildHosts below):
    inv-build         LAN, 20 threads / 31 GB
    zenbooktom-build  Tailscale, 8 GB
  Both use the Arduino data folder D:\a15h (shared with hue-round-switch) for the build process only.
  A host that does not answer within 5 s is skipped. The first host whose build slot is free builds. If all are
  busy: with -NoWait, exit code 3; else wait for the slot on the first reachable host. No host reachable: exit 4.
  -HostAlias uses only the hosts given.
  - Sends the last commit (HEAD of this folder) to the build PC's bare repo (D:/hue-build/hue-simple-switch.git) as
    refs/heads/build/<name>, where <name> is the folder that holds this checkout (a worktree's own folder).
    Uncommitted changes are NOT sent: commit first, or use -WorkingTree. config.h is gitignored and never sent: the
    build PC gets a config.h with this checkout's SERIAL_DEBUG value (or -SerialDebug).
  - On the build PC: takes this firmware's slot lock D:\hue-build\hue-simple-switch.lock (one Simple build at a time
    per PC; it runs beside hue-round-switch's and GigaDash's builds, which have their own locks). Until a build with
    this sketch.yaml has passed in that data folder (marker D:\a15h\hue-profiles-installed\<hash>), the whole build
    also holds D:\hue-build\install.lock, which hue-round-switch's script takes too: two installs of the same core
    at once corrupt it. Then it checks the commit out in
    D:\hue-build\work\<name>\hue-simple-switch and runs scripts/build-firmware.ps1 there, with its objects in
    D:\hue-build\obj\<name>-hue-simple-switch and an empty sketchbook (D:\hue-build\arduino-user). -Clean is passed on.
  - Prunes old builds at the end of a successful build, while it still holds the slot lock: of this firmware's work
    folders (D:\hue-build\work\*\<sketch>), build folders (D:\hue-build\obj\*-<sketch>) and build refs
    (refs/heads/build/* in the bare repo), it keeps the newest 3 builds (this one included) and anything used in the
    last 14 days; the rest is deleted. A failed prune only warns. Refs with no folder are left alone.
  - Copies the outputs back into build/esp32.esp32.XIAO_ESP32C6, the folder a local build uses.
  Needs the SSH host aliases in ~/.ssh/config (key auth).

.EXAMPLE
  pwsh -NoProfile -File scripts/remote-build.ps1
  pwsh -NoProfile -File scripts/remote-build.ps1 -WorkingTree -NoWait
  pwsh -NoProfile -File scripts/remote-build.ps1 -HostAlias zenbooktom-build
#>
[CmdletBinding()]
param(
    # Passed to build-firmware.ps1 on the build PC: build everything again.
    [switch]$Clean,
    # SERIAL_DEBUG for the build PC's config.h. -1 (default): the value in this checkout's config.h, else 0.
    [ValidateSet(-1, 0, 1)]
    [int]$SerialDebug = -1,
    # SSH host alias(es) to use, in order. Default: every host in $BuildHosts, in its order.
    [string[]]$HostAlias,
    # Bare repo and work root on the build PCs.
    [string]$RemoteRepo = 'D:/hue-build/hue-simple-switch.git',
    [string]$RemoteWork = 'D:\hue-build\work',
    # Build the working tree as it is (tracked changes and untracked, not ignored files) instead of the last commit.
    # Nothing in the local repo changes: the snapshot is a temporary commit object.
    [switch]$WorkingTree,
    # Do not wait if every build PC is busy: exit with code 3 right away.
    [switch]$NoWait
)

# The build PCs, in order of preference.
#   DataDir: ARDUINO_DIRECTORIES_DATA for the build process only. It is short:
#            under inv-build's long user profile path, GCC include paths pass Windows' 260-character limit
#            (GigaDash learnt this). D:\a15h holds the Hue core (Arduino-ESP32 3.3.12), apart from GigaDash's D:\a15.
$BuildHosts = @(
    [pscustomobject]@{ Alias = 'inv-build';        DataDir = 'D:\a15h' }
    [pscustomobject]@{ Alias = 'zenbooktom-build'; DataDir = 'D:\a15h' }
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sketch = Split-Path -Leaf $root   # the sketch folder name; the remote work folder ends in it too
$ssh = Join-Path $env:WINDIR 'System32\OpenSSH\ssh.exe'
$scp = Join-Path $env:WINDIR 'System32\OpenSSH\scp.exe'
foreach ($tool in $ssh, $scp) { if (-not (Test-Path $tool)) { throw "remote-build: $tool not found (Windows OpenSSH client)" } }
$rel = 'build\esp32.esp32.XIAO_ESP32C6'
$outputs = 'hue-simple-switch.ino.bin', 'hue-simple-switch.ino.bootloader.bin', 'hue-simple-switch.ino.partitions.bin',
    'hue-simple-switch.ino.merged.bin', 'boot_app0.bin', 'hue-simple-switch.ino.elf', 'hue-simple-switch.ino.map'

Push-Location $root
try {
    if ($WorkingTree) {
        # Snapshot the working tree into a commit object through a temporary index; the real index is untouched.
        $tmpIndex = Join-Path ([IO.Path]::GetTempPath()) ("hue-remote-index-" + [guid]::NewGuid())
        try {
            $env:GIT_INDEX_FILE = $tmpIndex
            git read-tree HEAD; if ($LASTEXITCODE -ne 0) { throw 'remote-build: git read-tree failed' }
            git add -A; if ($LASTEXITCODE -ne 0) { throw 'remote-build: git add failed' }
            $tree = (git write-tree).Trim()
        } finally {
            Remove-Item Env:GIT_INDEX_FILE -ErrorAction SilentlyContinue
            Remove-Item $tmpIndex -ErrorAction SilentlyContinue
        }
        $commit = (git commit-tree $tree -p HEAD -m 'remote-build working tree snapshot').Trim()
    } else {
        if (git status --porcelain --untracked-files=no) {
            Write-Warning 'remote-build: uncommitted changes are not sent; the build uses the last commit (or use -WorkingTree).'
        }
        $commit = (git rev-parse HEAD).Trim()
    }
    $short = $commit.Substring(0, 7)
    # One work folder per local checkout, so parallel worktrees don't overwrite each other on the build PC.
    $name = ((Split-Path -Leaf (Split-Path -Parent $root)) -replace '[^A-Za-z0-9._-]', '-')
    $ref = "refs/heads/build/$name"

    if ($SerialDebug -eq -1) {
        $SerialDebug = 0
        $cfg = Join-Path $root 'config.h'
        if ((Test-Path $cfg) -and ((Get-Content -Raw $cfg) -match '(?m)^\s*#define\s+SERIAL_DEBUG\s+([01])\b')) { $SerialDebug = [int]$Matches[1] }
    }

    $base = Split-Path -Parent $RemoteWork
    # Marker name of "this sketch.yaml profile is installed in the data folder": hash of sketch.yaml (LF line ends).
    # Same formula in hue-round-switch's script.
    $profileText = ((git cat-file -p "${commit}:sketch.yaml") -join "`n").TrimEnd("`n")
    if ($LASTEXITCODE -ne 0) { throw "remote-build: sketch.yaml not in $short" }
    $profileMark = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash(
        [Text.Encoding]::UTF8.GetBytes($profileText))).Replace('-', '').Substring(0, 16).ToLowerInvariant()
    $buildArgs = @('-ObjPath', "'$base\obj\$name-$sketch'")
    if ($Clean) { $buildArgs += '-Clean' }
    $bareWin = $RemoteRepo -replace '/', '\'

    # Runs on the build PC at the end of a successful build, still under the slot lock. Keeps the newest 3 builds of
    # this firmware (this one included) and any used in the last 14 days; deletes the rest: work folder, build
    # folder and ref. Used = time of the .last-build marker in the work folder (else the folder), or the build
    # folder's time. A ref with no folder is left alone (a build that is waiting for the lock has pushed its ref
    # but has no folder yet). A prune error is a warning, never a build failure.
    $pruneTemplate = @'
try {
    $keepNewest = 3
    $minAge = (Get-Date).AddDays(-14)
    $mine = '__NAME__'
    $suffix = '-__SKETCH__'
    $workRoot = '__WORK__'
    $objRoot = '__OBJ__'
    $bare = '__REPO__'
    $used = @{}
    foreach ($d in Get-ChildItem -LiteralPath $workRoot -Directory -ErrorAction SilentlyContinue) {
        $w = Join-Path $d.FullName '__SKETCH__'
        if (-not (Test-Path -LiteralPath $w)) { continue }
        $m = Join-Path $w '.last-build'
        $t = (Get-Item -LiteralPath $(if (Test-Path -LiteralPath $m) { $m } else { $w })).LastWriteTime
        if (-not $used.ContainsKey($d.Name) -or $used[$d.Name] -lt $t) { $used[$d.Name] = $t }
    }
    foreach ($d in Get-ChildItem -LiteralPath $objRoot -Directory -ErrorAction SilentlyContinue) {
        if (-not $d.Name.EndsWith($suffix)) { continue }
        $n = $d.Name.Substring(0, $d.Name.Length - $suffix.Length)
        if (-not $used.ContainsKey($n) -or $used[$n] -lt $d.LastWriteTime) { $used[$n] = $d.LastWriteTime }
    }
    $used[$mine] = Get-Date
    $order = @($used.Keys | Sort-Object { $used[$_] } -Descending)
    $pruned = 0
    for ($i = $keepNewest; $i -lt $order.Count; $i++) {
        $n = $order[$i]
        if ($n -eq $mine -or $used[$n] -ge $minAge) { continue }
        Remove-Item -LiteralPath (Join-Path (Join-Path $workRoot $n) '__SKETCH__') -Recurse -Force -ErrorAction SilentlyContinue
        $parent = Join-Path $workRoot $n
        if ((Test-Path -LiteralPath $parent) -and -not (Get-ChildItem -LiteralPath $parent -Force)) { Remove-Item -LiteralPath $parent -Force }
        Remove-Item -LiteralPath (Join-Path $objRoot ($n + $suffix)) -Recurse -Force -ErrorAction SilentlyContinue
        git -C $bare update-ref -d "refs/heads/build/$n" 2>$null
        $pruned++
    }
    Write-Host "remote-build: pruned $pruned old build(s); $($order.Count - $pruned) kept"
} catch { Write-Host "remote-build: prune skipped: $($_.Exception.Message)" }
'@
    $pruneCmd = $pruneTemplate.Replace('__NAME__', $name.Replace("'", "''")).Replace('__SKETCH__', $sketch).Replace('__WORK__', $RemoteWork).Replace('__OBJ__', (Join-Path (Split-Path -Parent $RemoteWork) 'obj')).Replace('__REPO__', ($RemoteRepo -replace '/', '\'))

    # Runs the build on one host. Returns the remote exit code (3: the lock stayed busy) and the remote work folder.
    function Invoke-RemoteBuild($BuildHost, [int]$WaitSeconds) {
        $dataDir = $BuildHost.DataDir
        $setData = "`$env:ARDUINO_DIRECTORIES_DATA = '$dataDir'"
        # Runs in the build PC's SSH shell (Windows PowerShell 5.1 is enough). File locks, not mutexes: they hold
        # across Windows sessions (SSH and desktop).
        $remoteCmd = @"
`$ErrorActionPreference = 'Stop'
$setData
function Open-Lock([string]`$Path, [datetime]`$Until) {
    while (`$true) {
        try { return [IO.File]::Open(`$Path, 'OpenOrCreate', 'ReadWrite', 'None') } catch { }
        if ((Get-Date) -ge `$Until) { return `$null }
        Start-Sleep -Seconds 10
    }
}
`$env:ARDUINO_DIRECTORIES_USER = '$base\arduino-user'
New-Item -ItemType Directory -Force '$base\arduino-user', '$base\obj' | Out-Null
`$lock = Open-Lock '$base\$sketch.lock' (Get-Date).AddSeconds($WaitSeconds)
if (-not `$lock) { Write-Host "remote-build: `$env:COMPUTERNAME is busy (another Simple build)"; exit 3 }
`$install = `$null
try {
    # Installs into the data folder (indexes, core) run under $base\install.lock, which every Hue switch firmware's
    # script takes. This profile counts as installed once a build with it passed (the marker); until then the whole
    # build holds the lock.
    `$mark = '$dataDir\hue-profiles-installed\$profileMark'
    if (-not (Test-Path `$mark) -or -not (Test-Path '$dataDir\package_index.json')) {
        Write-Host 'remote-build: the core may not be installed in $dataDir yet; taking $base\install.lock'
        `$install = Open-Lock '$base\install.lock' (Get-Date).AddMinutes(60)
        if (-not `$install) { Write-Host 'remote-build: gave up waiting 60 min for $base\install.lock'; exit 1 }
    }
    if (-not (Test-Path '$dataDir\package_index.json')) {
        # A new Arduino data folder: the profile install needs the package and library indexes.
        arduino-cli core update-index; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
        arduino-cli lib update-index; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
    }
    `$dir = '$RemoteWork\$name\$sketch'
    Write-Host "remote-build-dir: `$dir"
    Write-Host "remote-build: `$env:COMPUTERNAME, `$dir"
    if (-not (Test-Path '$bareWin')) { throw 'remote-build: $bareWin missing' }
    if (-not (Test-Path "`$dir\.git")) { git clone -q '$bareWin' `$dir; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE } }
    Set-Location `$dir
    git fetch -q origin '+${ref}:refs/remotes/origin/build-$name'; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
    git checkout -q -f --detach '$commit'; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
    git clean -q -fd -e build/; if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
    [IO.File]::WriteAllText("`$dir\config.h", "#pragma once`n// Written by remote-build.ps1.`n#define SERIAL_DEBUG $SerialDebug`n")
    `$ps = if (Get-Command pwsh -ErrorAction SilentlyContinue) { 'pwsh' } else { 'powershell' }
    & `$ps -NoProfile -ExecutionPolicy Bypass -File scripts\build-firmware.ps1 $($buildArgs -join ' ')
    if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }
    New-Item -ItemType Directory -Force '$dataDir\hue-profiles-installed' | Out-Null
    New-Item -ItemType File -Force `$mark | Out-Null
    New-Item -ItemType File -Force "`$dir\.last-build" | Out-Null
    (Get-Item "`$dir\.last-build").LastWriteTime = Get-Date
    $pruneCmd
} finally {
    if (`$install) { `$install.Dispose() }
    `$lock.Dispose()
}
"@
        $remoteDir = $null
        $ErrorActionPreference = 'Continue'
        & $ssh -o BatchMode=yes -o ConnectTimeout=5 -o ServerAliveInterval=30 $BuildHost.Alias $remoteCmd 2>&1 | ForEach-Object {
            $line = "$_"
            if ($line -match '^remote-build-dir: (.+)$') { $remoteDir = $Matches[1].Trim() }
            elseif ($line -notmatch 'post-quantum|store now, decrypt later|openssh.com/pq|Pseudo-terminal') { Write-Host $line }
        }
        $code = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        [pscustomobject]@{ Code = $code; Dir = $remoteDir }
    }

    $hosts = if ($HostAlias) {
        foreach ($h in $HostAlias) {
            $known = $BuildHosts | Where-Object Alias -eq $h
            if ($known) { $known } else { [pscustomobject]@{ Alias = $h; DataDir = 'D:\a15h' } }
        }
    } else { $BuildHosts }

    # Reachable hosts get the commit; then the first with a free slot builds.
    $env:GIT_SSH_COMMAND = "$($ssh -replace '\\', '/') -o BatchMode=yes -o ConnectTimeout=5"
    $reachable = @()
    $start = Get-Date
    $result = $null
    $builtOn = $null
    foreach ($h in $hosts) {
        Write-Host "remote-build: sending $short ($name, SERIAL_DEBUG $SerialDebug) to $($h.Alias)"
        # Creates the bare repo on first use; also the reachability check (5 s).
        $ErrorActionPreference = 'Continue'
        & $ssh -o BatchMode=yes -o ConnectTimeout=5 $h.Alias "if (-not (Test-Path '$bareWin')) { git init -q --bare '$bareWin' }" 2>&1 |
            Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|openssh.com/pq|Pseudo-terminal' } | ForEach-Object { Write-Host "$_" }
        $ok = $LASTEXITCODE -eq 0
        $ErrorActionPreference = 'Stop'
        if ($ok) { git push -q -f "$($h.Alias):$RemoteRepo" "${commit}:$ref" 2>&1 | Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|openssh.com/pq' } | ForEach-Object { Write-Host "$_" }; $ok = $LASTEXITCODE -eq 0 }
        if (-not $ok) { Write-Host "remote-build: $($h.Alias) not reachable; skipped"; continue }
        $reachable += $h
        Write-Host "remote-build: building on $($h.Alias) if its slot is free"
        $r = Invoke-RemoteBuild $h 0
        if ($r.Code -eq 3) { continue }
        $result = $r; $builtOn = $h; break
    }
    if (-not $result) {
        if (-not $reachable) { Write-Host 'remote-build: no build PC reachable'; exit 4 }
        if ($NoWait) { Write-Host 'remote-build: every build PC is busy'; exit 3 }
        $builtOn = $reachable[0]
        Write-Host "remote-build: every build PC is busy; waiting for the slot on $($builtOn.Alias)"
        $result = Invoke-RemoteBuild $builtOn 7200
        if ($result.Code -eq 3) { exit 3 }
    }
    if ($result.Code -ne 0) { throw "remote-build: the build on $($builtOn.Alias) failed (exit $($result.Code))" }
    if (-not $result.Dir) { throw "remote-build: $($builtOn.Alias) did not say its work folder" }

    $local = Join-Path $root $rel
    New-Item -ItemType Directory -Force $local | Out-Null
    Get-ChildItem -LiteralPath $local -File | Remove-Item -Force
    $remoteOut = ("$($result.Dir)\$rel" -replace '\\', '/')
    foreach ($file in $outputs) {
        & $scp -q -o BatchMode=yes "$($builtOn.Alias):$remoteOut/$file" (Join-Path $local $file) 2>&1 |
            Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|openssh.com/pq' } | ForEach-Object { Write-Host "$_" }
        if ($LASTEXITCODE -ne 0 -and $file -eq 'hue-simple-switch.ino.bin') { throw "remote-build: could not copy $file back" }
    }
    $secs = [int]((Get-Date) - $start).TotalSeconds
    Write-Host "remote-build: OK on $($builtOn.Alias) ($short, $secs s) -> $local"
}
finally {
    Remove-Item Env:GIT_SSH_COMMAND -ErrorAction SilentlyContinue
    Pop-Location
}
