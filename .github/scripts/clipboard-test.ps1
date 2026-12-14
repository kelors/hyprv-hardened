# HyprV Hardnd CI - clipboard redirection test over a real RDP session.
#
# The app opens a Remote host tab to this runner itself (loopback RDP, second
# session, dedicated local user), then:
#   host -> session : Set-Clipboard here, read it inside the session
#   session -> host : Set-Clipboard inside the session, read it here
# Both directions go through the same mstscax client code as a VM's enhanced
# session, so this checks the client side of clipboard redirection.
#
# Usage: clipboard-test.ps1 -AppExe <path to HyprV Hardnd.exe> -Label <name>
# Prints "CLIP <label> host->session=<OK|FAIL> session->host=<OK|FAIL>".
param(
    [Parameter(Mandatory = $true)][string]$AppExe,
    [Parameter(Mandatory = $true)][string]$Label
)
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms, UIAutomationClient, UIAutomationTypes
if (-not ('ClipW32' -as [type])) {
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class ClipW32 {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(int f, int x, int y, int d, int e);
}
"@
}

$user = 'hvclip'
$work = 'C:\HVClip'
$pwFile = Join-Path $work 'pw.txt'

function Shot([string]$name) {
    try {
        $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
        $ms = New-Object IO.MemoryStream
        $small = New-Object System.Drawing.Bitmap $bmp, ([int]($b.Width / 2)), ([int]($b.Height / 2))
        $small.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $b64 = [Convert]::ToBase64String($ms.ToArray())
        Write-Host "PNGBEGIN $name"
        for ($i = 0; $i -lt $b64.Length; $i += 4000) { Write-Host ("PNG " + $b64.Substring($i, [Math]::Min(4000, $b64.Length - $i))) }
        Write-Host "PNGEND $name"
        $g.Dispose(); $bmp.Dispose(); $small.Dispose()
    } catch { Write-Host "shot failed: $_" }
}

# ---- One-time machine setup (RDP on, test user, saved credentials) ----------
if (-not (Test-Path $pwFile)) {
    New-Item -ItemType Directory -Force $work | Out-Null
    icacls $work /grant 'Everyone:(OI)(CI)M' | Out-Null
    $pw = 'Hv1!' + [Guid]::NewGuid().ToString('N').Substring(0, 16)
    Set-Content -Path $pwFile -Value $pw
    net user $user $pw /add /y | Out-Null
    net localgroup 'Remote Desktop Users' $user /add | Out-Null
    Set-ItemProperty 'HKLM:\System\CurrentControlSet\Control\Terminal Server' -Name fDenyTSConnections -Value 0
    Set-ItemProperty 'HKLM:\System\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp' -Name UserAuthentication -Value 1
    Start-Service TermService -ErrorAction SilentlyContinue
    # Let mstscax use the saved credentials (local account = NTLM only).
    $cd = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\CredentialsDelegation'
    New-Item -Path "$cd\AllowSavedCredentialsWhenNTLMOnly" -Force | Out-Null
    New-Item -Path "$cd\AllowSavedCredentials" -Force | Out-Null
    Set-ItemProperty $cd -Name AllowSavedCredentialsWhenNTLMOnly -Value 1 -Type DWord
    Set-ItemProperty $cd -Name AllowSavedCredentials -Value 1 -Type DWord
    Set-ItemProperty $cd -Name ConcatenateDefaults_AllowSavedNTLMOnly -Value 1 -Type DWord
    Set-ItemProperty "$cd\AllowSavedCredentialsWhenNTLMOnly" -Name 1 -Value 'TERMSRV/*'
    Set-ItemProperty "$cd\AllowSavedCredentials" -Name 1 -Value 'TERMSRV/*'
    gpupdate /target:computer /force | Out-Null
    # Trust this machine's RDP certificate so no identity warning is shown.
    try {
        $c = Get-ChildItem 'Cert:\LocalMachine\Remote Desktop' | Select-Object -First 1
        if ($c) {
            $f = Join-Path $work 'rdp.cer'
            Export-Certificate -Cert $c -FilePath $f | Out-Null
            Import-Certificate -FilePath $f -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
            Write-Host "RDP cert trusted: $($c.Subject)"
        }
    } catch { Write-Host "cert trust skipped: $_" }
}
$pw = (Get-Content $pwFile -Raw).Trim()
$server = $env:COMPUTERNAME
cmdkey /generic:"TERMSRV/$server" /user:"$server\$user" /pass:"$pw" | Out-Null

# Small scripts run INSIDE the test user's session (scheduled task, /IT).
Set-Content "$work\get.ps1" "Get-Clipboard -Raw | Set-Content -Path '$work\from-host.txt' -Encoding utf8"
Set-Content "$work\put.ps1" "param([string]`$t) Set-Clipboard -Value `$t; 'done' | Set-Content -Path '$work\put-done.txt'"
function RunInSession([string]$taskName, [string]$arguments) {
    # "Run only when the user is logged on" (interactive token): runs inside the
    # test user's RDP session, no stored password (no batch-logon right needed).
    try {
        $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden $arguments"
        $prn = New-ScheduledTaskPrincipal -UserId "$server\$user" -LogonType Interactive -RunLevel Limited
        Register-ScheduledTask -TaskName $taskName -Action $act -Principal $prn -Force -ErrorAction Stop | Out-Null
        Start-ScheduledTask -TaskName $taskName -ErrorAction Stop
    } catch { Write-Host "CLIP task $taskName failed: $_" }
}
function TaskResult([string]$taskName) {
    try { $i = Get-ScheduledTaskInfo -TaskName $taskName -ErrorAction Stop; "lastResult=0x{0:X} lastRun={1}" -f $i.LastTaskResult, $i.LastRunTime } catch { "no info: $_" }
}

# ---- App settings: one Remote host tab to this machine ----------------------
$dir = "$env:LOCALAPPDATA\hyprv"
New-Item -ItemType Directory -Force $dir | Out-Null
Remove-Item "$dir\settings.json*", "$dir\hyprv.log" -Force -ErrorAction SilentlyContinue
$settings = @{
    general     = @{ language = 'en'; checkForUpdates = $false; onboardingShown = $true }
    diagnostics = @{ loggingEnabled = $true }
    remoteHosts = @(@{ name = 'clip-test'; address = $server; username = $user; port = 3389;
                       rdp = @{ redirectClipboard = $true; audioMode = 'mute' } })
    openTabs    = @(@{ type = 'welcome'; identifier = 'local' }, @{ type = 'rdp'; identifier = $server })
    selectedTabIndex = 1
} | ConvertTo-Json -Depth 6
Set-Content "$dir\settings.json" $settings -Encoding utf8

$hostToSession = 'FAIL'; $sessionToHost = 'FAIL'
$p = Start-Process -FilePath $AppExe -PassThru
try {
    # Wait for the session: answer a credential prompt / identity warning if one shows.
    $root = [System.Windows.Automation.AutomationElement]::RootElement
    # The restored Remote host tab waits for a click on "Connect".
    Start-Sleep -Seconds 12
    $appWin = $root.FindFirst([System.Windows.Automation.TreeScope]::Children,
        (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $p.Id)))
    $connect = $null
    if ($appWin) {
        # Any element named "Connect" (the button's text); click its centre.
        $all = $appWin.FindAll([System.Windows.Automation.TreeScope]::Descendants,
            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::NameProperty, 'Connect')))
        foreach ($e in $all) { if ($e.Current.BoundingRectangle.Width -gt 0) { $connect = $e } }
    }
    if ($connect) {
        $rc = $connect.Current.BoundingRectangle
        [ClipW32]::SetForegroundWindow([IntPtr]$appWin.Current.NativeWindowHandle) | Out-Null
        [ClipW32]::SetCursorPos([int]($rc.X + $rc.Width / 2), [int]($rc.Y + $rc.Height / 2)) | Out-Null
        [ClipW32]::mouse_event(0x0002, 0, 0, 0, 0); [ClipW32]::mouse_event(0x0004, 0, 0, 0, 0)
        Write-Host "CLIP $Label clicked Connect ($($connect.Current.ControlType.ProgrammaticName))"
    } else { Write-Host "CLIP $Label no Connect element found" }
    $deadline = (Get-Date).AddSeconds(150)
    $sessionUp = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 3
        $s = (quser 2>$null | Select-String -SimpleMatch $user)
        if ($s -and (Get-Process explorer -IncludeUserName -ErrorAction SilentlyContinue | Where-Object { $_.UserName -like "*\$user" })) { $sessionUp = $true; break }
        foreach ($w in $root.FindAll([System.Windows.Automation.TreeScope]::Children, [System.Windows.Automation.Condition]::TrueCondition)) {
            $n = $w.Current.Name
            if ($n -match 'Windows Security|Remote Desktop Connection|Enter your credentials') {
                $edits = $w.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                    (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Edit)))
                foreach ($e in $edits) {
                    $en = $e.Current.Name
                    try {
                        $vp = $e.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
                        if ($en -match 'Password') { $vp.SetValue($pw) }
                        elseif ($en -match 'User') { $vp.SetValue("$server\$user") }
                    } catch {}
                }
                foreach ($bn in 'OK', 'Yes', 'Connect') {
                    $b = $w.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
                        (New-Object System.Windows.Automation.AndCondition(
                            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::NameProperty, $bn)),
                            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)))))
                    if ($b) { Write-Host "CLIP $Label answered '$n' with $bn"; try { $b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke() } catch {} ; break }
                }
            }
        }
    }
    Write-Host "CLIP $Label session up=$sessionUp"
    quser 2>$null | ForEach-Object { Write-Host "  quser: $_" }
    $clipProc = Get-Process rdpclip -IncludeUserName -ErrorAction SilentlyContinue | Where-Object { $_.UserName -like "*\$user" }
    Write-Host "CLIP $Label rdpclip in the session: $([bool]$clipProc)"
    Shot "clip-$Label-session"
    if (-not $sessionUp) { throw 'no RDP session' }
    Start-Sleep -Seconds 10   # let the desktop and rdpclip settle

    # host -> session
    $t1 = "HOST-TO-SESSION-$Label-" + (Get-Random)
    Set-Clipboard -Value $t1
    Start-Sleep -Seconds 3
    Remove-Item "$work\from-host.txt" -Force -ErrorAction SilentlyContinue
    RunInSession 'hvclip-get' "-File $work\get.ps1"
    $d = (Get-Date).AddSeconds(30)
    while (-not (Test-Path "$work\from-host.txt") -and (Get-Date) -lt $d) { Start-Sleep -Seconds 1 }
    $got1 = if (Test-Path "$work\from-host.txt") { (Get-Content "$work\from-host.txt" -Raw).Trim() } else { '<no file>' }
    Write-Host "CLIP $Label host->session sent='$t1' read='$got1' ($(TaskResult 'hvclip-get'))"
    if ($got1 -eq $t1) { $hostToSession = 'OK' }

    # session -> host
    $t2 = "SESSION-TO-HOST-$Label-" + (Get-Random)
    Set-Clipboard -Value 'host-before'
    Remove-Item "$work\put-done.txt" -Force -ErrorAction SilentlyContinue
    RunInSession 'hvclip-put' "-File $work\put.ps1 -t $t2"
    $d = (Get-Date).AddSeconds(30)
    while (-not (Test-Path "$work\put-done.txt") -and (Get-Date) -lt $d) { Start-Sleep -Seconds 1 }
    Start-Sleep -Seconds 4
    $got2 = (Get-Clipboard -Raw)
    if ($got2) { $got2 = $got2.Trim() }
    Write-Host "CLIP $Label session->host sent='$t2' read='$got2' (put done: $(Test-Path "$work\put-done.txt"); $(TaskResult 'hvclip-put'))"
    if ($got2 -eq $t2) { $sessionToHost = 'OK' }
} catch {
    Write-Host "CLIP $Label error: $_"
} finally {
    Write-Host "CLIP $Label host->session=$hostToSession session->host=$sessionToHost"
    Get-Content "$dir\hyprv.log" -ErrorAction SilentlyContinue | Select-String 'OleInitialize|CoInitialize|RedirectClipboard|OnConnected|OnDisconnected|OnLoginComplete|Connect\(\)' | Select-Object -First 15 | ForEach-Object { Write-Host "  log: $($_.Line)" }
    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
    Get-Process hyprv-rdphost -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    # Log the test user off so the next run starts a fresh session.
    Start-Sleep -Seconds 2
    foreach ($line in (quser 2>$null)) {
        if ($line -match "^\s*>?$user\s+\S*\s+(\d+)\s") { logoff $Matches[1] 2>$null }
        elseif ($line -match "^\s*>?$user\s+(\d+)\s") { logoff $Matches[1] 2>$null }
    }
    Start-Sleep -Seconds 5
}
