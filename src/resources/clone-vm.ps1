# HyprV Hardnd - clone a Hyper-V virtual machine.
# Embedded in the executable (RCDATA) and fed to powershell.exe on stdin, so no
# script file sits next to the app. KEEP THIS FILE ASCII-ONLY.
#
# Input : environment variable HYPRV_CLONE, JSON:
#   sourceId          VM id (GUID)
#   snapshotId        optional checkpoint id (GUID): clone that checkpoint's state
#   name              clone name
#   linked            true = linked clone (differencing disks), false = full copy
#   includeSnapshots  full clone of the current state only: keep the checkpoints
#   newMacs           give every network adapter a new MAC address
#   destination       optional root folder (empty = Hyper-V host defaults)
#   start             start the clone at the end
# Output: lines on stdout
#   @@PROGRESS <percent> <STAGE>
#   @@WARN <CODE> [detail]
#   @@OK <new VM id>
#   @@ERROR <CODE or message>

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$WarningPreference = 'SilentlyContinue'

function Say([string]$line) { [Console]::Out.WriteLine($line); [Console]::Out.Flush() }
function Progress([int]$pct, [string]$stage) { Say "@@PROGRESS $pct $stage" }
function OneLine([string]$s) { return (($s -replace "[\r\n]+", ' ').Trim()) }

$clone = $null; $createdDir = $null; $baseSnap = $null; $tmp = $null
try {
    if (-not $env:HYPRV_CLONE) { throw 'NO_INPUT' }
    $o = $env:HYPRV_CLONE | ConvertFrom-Json
    try { Import-Module Hyper-V -ErrorAction Stop } catch { throw 'HYPERV_MODULE_MISSING' }

    $src = Get-VM -Id ([guid]$o.sourceId)
    $name = ([string]$o.name).Trim()
    if (-not $name) { throw 'NAME_EMPTY' }
    # Exact comparison: Get-VM -Name treats * ? [ ] as wildcards.
    if (@(Get-VM | Where-Object { $_.Name -eq $name }).Count -gt 0) { throw 'NAME_EXISTS' }

    $snap = $null
    if ($o.snapshotId) {
        $snap = Get-VMSnapshot -VM $src | Where-Object { $_.Id -eq [guid]$o.snapshotId }
        if (-not $snap) { throw 'SNAPSHOT_NOT_FOUND' }
    }

    # ---- Folders: one folder per clone (like VMware / VirtualBox) ----------
    $vmHost = Get-VMHost
    $safe = (($name -replace '[\\/:*?"<>|]', '_').Trim()).TrimEnd('.')
    if (-not $safe) { $safe = 'Clone' }
    if ($o.destination) {
        $cfgRoot = [string]$o.destination
        $dir = Join-Path $cfgRoot $safe
        $vhdDir = Join-Path $dir 'Disks'   # same layout as the New VM dialog
    } else {
        $cfgRoot = $vmHost.VirtualMachinePath
        $dir = Join-Path $vmHost.VirtualHardDiskPath $safe
        $vhdDir = $dir
    }
    if (Test-Path -LiteralPath $dir) { throw 'FOLDER_EXISTS' }
    New-Item -ItemType Directory -Path $vhdDir -Force | Out-Null
    $createdDir = $dir

    if (-not $o.linked) {
        # ---- Full clone: export, then import as a copy with a new id -------
        $tmp = Join-Path $dir '_export'
        Progress 5 'EXPORT'
        if ($snap) {
            Export-VMSnapshot -VMSnapshot $snap -Path $tmp | Out-Null
        } else {
            $p = @{ VM = $src; Path = $tmp }
            # Running source: export a crash-consistent disk state, without the
            # memory (a clone should boot fresh, not resume the source's session).
            if ($src.State -ne 'Off' -and (Get-Command Export-VM).Parameters.ContainsKey('CaptureLiveState')) {
                $p.CaptureLiveState = 'CaptureCrashConsistentState'
            }
            Export-VM @p | Out-Null
        }
        $vmcx = Get-ChildItem -LiteralPath $tmp -Recurse -Filter '*.vmcx' |
                Where-Object { $_.Directory.Name -eq 'Virtual Machines' } | Select-Object -First 1
        if (-not $vmcx) { throw 'EXPORT_NOT_FOUND' }

        Progress 50 'IMPORT'
        $cfgDir = if ($o.destination) { $dir } else { $cfgRoot }
        $clone = Import-VM -Path $vmcx.FullName -Copy -GenerateNewId `
                    -VirtualMachinePath $cfgDir -SnapshotFilePath $cfgDir `
                    -SmartPagingFilePath $cfgDir -VhdDestinationPath $vhdDir
        Rename-VM -VM $clone -NewName $name
        $clone = Get-VM -Id $clone.Id

        if (-not $snap -and -not $o.includeSnapshots) {
            $snaps = @(Get-VMSnapshot -VM $clone)
            if ($snaps.Count -gt 0) {
                Progress 75 'MERGE'
                $snaps | Remove-VMSnapshot
                # Disk merges run in the background: wait until only base disks remain.
                $deadline = (Get-Date).AddHours(2)
                while ((Get-VMHardDiskDrive -VM $clone | Where-Object { $_.Path -match '\.avhdx?$' }) -and (Get-Date) -lt $deadline) {
                    Start-Sleep -Seconds 2
                }
            }
        }
        $clone = Get-VM -Id $clone.Id
        # A clone never resumes someone else's memory.
        if ($clone.State -eq 'Saved') { Remove-VMSavedState -VM $clone }

        Progress 90 'CLEANUP'
        try { Remove-Item -LiteralPath $tmp -Recurse -Force } catch { Say "@@WARN TEMP_LEFT $tmp" }
        $tmp = $null
    } else {
        # ---- Linked clone: new VM, same main settings, child disks -----------
        if (-not $snap) {
            Progress 5 'BASE'
            $snap = Checkpoint-VM -VM $src -SnapshotName ('Linked clone base - ' + $name) -Passthru
            $baseSnap = $snap
        }
        Progress 20 'CREATE'
        $nv = @{ Name = $name; Generation = $src.Generation; MemoryStartupBytes = $snap.MemoryStartup; NoVHD = $true }
        if ($o.destination) { $nv.Path = $o.destination }
        try { $nv.Version = $src.Version } catch {}
        $clone = New-VM @nv

        Set-VMProcessor -VM $clone -Count $snap.ProcessorCount
        if ($snap.DynamicMemoryEnabled) {
            Set-VMMemory -VM $clone -DynamicMemoryEnabled $true -MinimumBytes $snap.MemoryMinimum `
                         -MaximumBytes $snap.MemoryMaximum -StartupBytes $snap.MemoryStartup
        } else {
            Set-VMMemory -VM $clone -DynamicMemoryEnabled $false
        }
        Set-VM -VM $clone -CheckpointType $src.CheckpointType -AutomaticStartAction $src.AutomaticStartAction `
               -AutomaticStopAction $src.AutomaticStopAction

        # Remove the default devices New-VM adds, then mirror the snapshot's.
        Get-VMNetworkAdapter -VM $clone | Remove-VMNetworkAdapter
        Get-VMDvdDrive -VM $clone | Remove-VMDvdDrive

        Progress 40 'DISKS'
        $first = $null
        foreach ($hd in @($snap.HardDrives)) {
            if (-not $hd.Path) { Say "@@WARN PASSTHROUGH_SKIPPED"; continue }
            $ext = if ($hd.Path -match '\.a?vhd$') { '.vhd' } else { '.vhdx' }
            $base = [IO.Path]::GetFileNameWithoutExtension($hd.Path)
            $child = Join-Path $vhdDir ($base + $ext)
            $i = 1
            while (Test-Path -LiteralPath $child) { $child = Join-Path $vhdDir ($base + "-$i" + $ext); $i++ }
            $parent = $hd.Path
            if ($parent -match '\.avhdx?$') {
                # Hyper-V won't accept a checkpoint file (.avhdx) as a parent:
                # give it a .vhdx name through a hard link (same file, same drive).
                $link = Join-Path $vhdDir ($base + '-base' + $ext)
                try { New-Item -ItemType HardLink -Path $link -Target $parent | Out-Null }
                catch { throw 'LINKED_NEEDS_SAME_DRIVE' }
                $parent = $link
            }
            New-VHD -Path $child -ParentPath $parent -Differencing | Out-Null
            if ($hd.ControllerType -eq 'SCSI') {
                while (@(Get-VMScsiController -VM $clone).Count -le $hd.ControllerNumber) { Add-VMScsiController -VM $clone }
            }
            $d = Add-VMHardDiskDrive -VM $clone -ControllerType $hd.ControllerType -ControllerNumber $hd.ControllerNumber `
                     -ControllerLocation $hd.ControllerLocation -Path $child -Passthru
            if (-not $first) { $first = $d }
        }
        foreach ($dvd in @($snap.DVDDrives)) {
            $a = @{ VM = $clone; ControllerNumber = $dvd.ControllerNumber; ControllerLocation = $dvd.ControllerLocation }
            if ($dvd.Path) { $a.Path = $dvd.Path }
            if ($clone.Generation -eq 2) {
                while (@(Get-VMScsiController -VM $clone).Count -le $dvd.ControllerNumber) { Add-VMScsiController -VM $clone }
            }
            Add-VMDvdDrive @a
        }

        Progress 70 'NETWORK'
        foreach ($na in @($snap.NetworkAdapters)) {
            $a = @{ VM = $clone; Name = $na.Name; Passthru = $true }
            if ($na.SwitchName) { $a.SwitchName = $na.SwitchName }
            # "Keep MAC addresses": reuse the source's current address (as a static one).
            if (-not $o.newMacs -and $na.MacAddress -and $na.MacAddress -ne '000000000000') { $a.StaticMacAddress = $na.MacAddress }
            $new = Add-VMNetworkAdapter @a
            try {
                $v = $na.VlanSetting
                if ($v -and $v.OperationMode -eq 'Access' -and $v.AccessVlanId) {
                    Set-VMNetworkAdapterVlan -VMNetworkAdapter $new -Access -VlanId $v.AccessVlanId
                }
            } catch { Say "@@WARN VLAN_NOT_COPIED" }
        }

        if ($clone.Generation -eq 2) {
            $fw = Get-VMFirmware -VM $src
            $fa = @{ VM = $clone; EnableSecureBoot = $fw.SecureBoot }
            if ($fw.SecureBoot -eq 'On' -and $fw.SecureBootTemplate) { $fa.SecureBootTemplate = $fw.SecureBootTemplate }
            if ($first) { $fa.FirstBootDevice = $first }
            Set-VMFirmware @fa
            if ((Get-VMSecurity -VM $src).TpmEnabled) {
                try { Set-VMKeyProtector -VM $clone -NewLocalKeyProtector; Enable-VMTPM -VM $clone }
                catch { Say "@@WARN TPM_NOT_ENABLED" }
            }
        }
        $clone = Get-VM -Id $clone.Id
    }

    # ---- Common: notes, MAC addresses, start ---------------------------------
    $origin = if ($snap) { "$($src.Name) / $($snap.Name)" } else { $src.Name }
    $kind = if ($o.linked) { 'Linked clone' } else { 'Clone' }
    $notes = "$kind of $origin ($(Get-Date -Format 'yyyy-MM-dd HH:mm'))."
    if ($clone.Notes) { $notes = $notes + "`r`n" + $clone.Notes }
    Set-VM -VM $clone -Notes $notes

    if ($o.newMacs) {
        Progress 95 'MAC'
        # Dynamic adapters: the import with a new id / the new adapter already
        # gets a fresh address from Hyper-V. Static ones get a new address taken
        # from this host's MAC pool (like VirtualBox's "generate new MACs").
        $used = @(Get-VM | Get-VMNetworkAdapter | ForEach-Object { $_.MacAddress })
        $lo = [Convert]::ToUInt64($vmHost.MacAddressMinimum, 16)
        $hi = [Convert]::ToUInt64($vmHost.MacAddressMaximum, 16)
        $rnd = New-Object System.Random
        foreach ($na in @(Get-VMNetworkAdapter -VM $clone)) {
            if ($na.DynamicMacAddressEnabled) { continue }
            for ($try = 0; $try -lt 1000; $try++) {
                $span = [double]($hi - $lo + 1)
                $mac = '{0:X12}' -f ($lo + [UInt64]([Math]::Floor($rnd.NextDouble() * $span)))
                if ($used -notcontains $mac) { break }
            }
            Set-VMNetworkAdapter -VMNetworkAdapter $na -StaticMacAddress $mac
            $used += $mac
        }
    }

    if ($o.start) {
        Progress 98 'START'
        try { Start-VM -VM $clone } catch { Say ('@@WARN START_FAILED ' + (OneLine $_.Exception.Message)) }
    }
    Say ('@@OK ' + $clone.Id)
    exit 0
}
catch {
    $msg = OneLine ([string]$_.Exception.Message)
    # Roll back what this run created (never anything of the source VM).
    try { if ($clone) { Stop-VM -VM $clone -TurnOff -Force -ErrorAction SilentlyContinue; Remove-VM -VM $clone -Force } } catch {}
    try { if ($createdDir -and (Test-Path -LiteralPath $createdDir)) { Remove-Item -LiteralPath $createdDir -Recurse -Force } } catch {}
    try { if ($baseSnap) { Remove-VMSnapshot -VMSnapshot $baseSnap } } catch {}
    Say ('@@ERROR ' + $msg)
    exit 1
}
