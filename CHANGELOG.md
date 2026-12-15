# Changelog — HyprV Hardnd (hyprv-hardened)

All notable changes of this fork compared with upstream
[jxy-s/hyprv](https://github.com/jxy-s/hyprv) (based on upstream commit `26ffce7`).

## [v2.0.0-hardened] - 2026-12-15

### Added
- **VM display: "Fit to window" or "Actual size".** A VM is no longer shown zoomed with scroll
  bars when its screen is bigger than the tab. "Fit to window" (the default) shows the whole
  screen, scaled to the tab with its proportions kept; with an enhanced session the VM's
  resolution still follows the tab, so it is shown 1:1. "Actual size" shows it pixel for pixel
  (scroll bars when it is bigger). A button in the title bar switches between them; the choice
  is kept.
- **Full screen.** A title-bar button puts the VM in full screen, Remote Desktop's own: its bar
  at the top of the screen restores or minimizes it, Ctrl+Alt+Break toggles it. With an
  enhanced session the VM's resolution follows the screen.
- **First-launch presentation.** On the first start (and once after updating to this version),
  three short videos show what HyprV Hardnd adds: VMs in tabs and tearing a tab out into its
  own window, cloning a VM, and copy and paste with Windows VMs through the guest tools. Over
  the app, which stays visible blurred behind (in-app acrylic); up to 1040 px wide; Skip /
  Back / Next. The videos (H.264, embedded in the exe) are made from real screenshots, in
  English, with windows drawn as Windows 11 draws them (tools/onboarding/make_videos.py).
  With Windows' animation effects off they start paused (click to play); without a video
  decoder (Windows "N" editions) the slides keep their text.

### Fixed
- **Updating HyprV Hardnd while a VM has the guest tools disc in its drive.** The VM keeps the
  disc's file (HyprV-Guest-Tools.iso) open, so the update could not replace it without shutting
  the VM down. The installer now takes the disc out of every VM that has it (allowed while a VM
  runs, like ejecting a disc), installs, and puts the new disc back in the same drives.
  Uninstalling takes it out too.
- **Guest tools update failed in VMs that already had them** ("Installation failed or was
  cancelled."): the setup did not reliably replace an agent that was installed and running.
  Guest tools 1.2 waits for the old agent's file to be released, and if something still holds
  it, sets it aside (removed at the next install or restart) and copies the new one. A failure
  now says which step failed and why (Windows' own message, also written to
  %TEMP%\HyprV-Guest-Tools-Setup.log), and refusing the administrator prompt says so.
- **New VM without administrator rights.** Since 1.9.7 the app normally runs unelevated (account
  in "Hyper-V Administrators"). Windows then refuses new folders inside Hyper-V's own folder
  (C:\ProgramData\Microsoft\Windows\Hyper-V), so choosing it as a new VM's location failed
  with only "Couldn't create the virtual machine". The message now says why and what to do
  (another folder, or an empty location for Hyper-V's default, both of which work).

### Tests
- Display: the example VM's tab captured in "Fit to window" and "Actual size", full screen
  entered from the button and left with Ctrl+Alt+Break.
- Update with a running VM holding the guest tools disc: the disc is replaced and put back.
- A real non-admin member of "Hyper-V Administrators" does what the app does itself: create VM
  folders and VMs (Hyper-V's default folders and C:\Hyper-V\VMs), full and linked clones to
  both, delete VMs with their disks. Everything works except a folder inside Hyper-V's own
  folder, which is checked to stay the only exception.

### Changed
- French: "outils invités" (plural) in the guest tools menu items and option.
- **README picture kept current.** The screenshot on the repository page was only replaced by
  hand, so it lagged behind the app. Each release now commits the screenshot taken of the
  released build (docs/screenshots/main-window.png), only when it changed.

## [v1.9.8-hardened] - 2026-12-13

### Added
- **Update dialog: "Hyper-V Administrators" option.** An update from the app runs the installer
  without its pages, so its "Hyper-V access" option was never seen. The "Update available"
  dialog now explains it in a few lines with a box ticked by default that can be unticked
  (shown only if Hyper-V is installed and the account isn't in the group yet). The choice is
  passed to the installer with Inno Setup's `/MERGETASKS` switch.

### Tests
- The installer leaves the account out of the group when the option is unticked
  (`/MERGETASKS="!hvadmins"`).

## [v1.9.7-hardened] - 2026-12-13

### Added
- **Installer: "Hyper-V access" option (ticked by default).** It adds the account signed in to
  Windows to the built-in "Hyper-V Administrators" group (found by its SID, so in any Windows
  language). After signing out and back in once, HyprV Hardnd starts without an administrator
  prompt, like Steam or Discord after their installation, and runs unelevated, which is also
  safer. The account is taken out of the group on uninstall, only if the installer had put it
  there; an update keeps it. Only offered when Hyper-V is installed.

### Fixed
- **Moving and tearing out tabs.** Windows' drag-and-drop doesn't work in an elevated WinUI
  app (microsoft-ui-xaml issue #7690), so dragging a tab did nothing when HyprV Hardnd ran as
  administrator. Running unelevated (the option above) makes it work.

### Tests
- The installer adds the account to the group, an update keeps it, uninstalling removes it.
- A tab is dragged out of the tab strip like a hand would (it records that the drag can't start
  in the elevated CI session); the log now says why a tab drag is cancelled.
- The guest agents of the latest release and of v1.9.5 (agent 1.0) are run against this version.

## [v1.9.6-hardened] - 2026-12-13

### Fixed
- **Guest system in the details panel.** The line showed the guest's report as is, which was
  wrong in two cases:
  - Windows 11 reports itself as "Windows 10 <edition>" (Microsoft keeps that name for app
    compatibility). The build number tells them apart: from build 22000 the line now says
    Windows 11, e.g. "Windows 11 Home (build 26100)". Below 22000 it is shown as reported.
  - Linux (and other systems that run Hyper-V's KVP service): the distribution version was
    missing and the kernel release was labelled "build". Now e.g.
    "Ubuntu 24.04 (kernel 6.8.0-45-generic)".
  - A running VM that reports nothing now shows "Not reported by the VM" instead of "-".
    Nothing is guessed: Hyper-V only knows what the guest itself reports.

### Added
- **Guest tools 1.1: the exact system name.** The agent reads the name Windows gives itself
  (WMI `Win32_OperatingSystem`, the source Microsoft recommends) with its version (e.g. 24H2)
  and build, and sends it to HyprV, which shows it first, e.g.
  "Microsoft Windows 11 Home (version 24H2, build 26100.2605)". No name is mapped or guessed,
  so a future Windows shows its own name. Without the agent (or before anyone signs in to
  the VM) the line falls back to Hyper-V's data as above. To update the agent in a VM, run
  the setup again from the HYPRV_TOOLS disc.

### Made future-proof (nothing tied to today's versions)
- **No fixed ceilings on VM sizes.** The New VM wizard and VM settings capped vCPUs at 240 and
  memory at 256 GB (startup) / 1 TB (maximum), and NUMA values at today's limits. Hyper-V's
  limits grow with each release, and a capped box also silently lowered a larger stored value
  on Save. vCPUs now go up to the host's logical processors (Hyper-V's own rule; a VM that
  already has more keeps its count) and memory and NUMA values are validated by Hyper-V.
- **Unknown Secure Boot template kept.** A template the app doesn't know (Microsoft can add
  new ones) was shown as "Microsoft Windows" and could be replaced by it when Secure Boot was
  toggled; it now gets its own item and is written back unchanged.
- **Linked clones found from the disks.** Deleting a checkpoint warned only about clones whose
  notes still said "Linked clone of <source> / <checkpoint>" (so not after renaming the source
  or editing the notes, nor for clones made by other tools). The disks' real parent chains are
  now checked first; the notes remain a second source.
- **RDP control:** the ActiveX host window class now comes from the linked ATL instead of the
  hard-coded "AtlAxWin140", and if the versioned control "MsTscAx.MsTscAx.9" ever disappears
  the version-independent "MsTscAx.MsTscAx" is used.
- **Build:** the C++ toolset is the building Visual Studio's own (no list that a new Visual
  Studio outgrows), rdphost uses the newest installed Windows SDK like the app, and CI finds
  the Inno Setup compiler wherever it is installed.

### Compatibility
- Guest tools channel: both sides now ignore message types they don't know, instead of
  dropping the connection. New message types are only sent to a peer that announced them, so
  agents 1.0 keep working with this version and agent 1.1 keeps working with HyprV 1.9.0-1.9.5.

### Tests
- Unit tests for the guest system line (Windows 10/11, Windows Server, Linux, nothing reported)
  and for the agent's system name.
- Guest channel: the real agent sends its system name only when asked, and the bridge asks
  only agents 1.1+; unknown message types don't break the connection either way.
- Compatibility: the guest agent shipped with the published release (the one already installed
  in VMs) is run against this version's app: it must stay connected, with no reconnect loop.

## [v1.9.5-hardened] - 2026-12-13

### Fixed
- **Window icon.** The app never gave its windows an icon (already the case in the original
  hyprv): the taskbar button showed the logo, read from the exe, but the taskbar thumbnail
  header and Alt-Tab showed Windows' generic icon. Every window, including one made by
  dragging a tab out, now carries the app icon at the sizes its screen's DPI calls for,
  updated when it moves to a screen with a different DPI.

### CI
- New check: the main window's icons (big and small) are read back with `WM_GETICON`, on the
  published release and on the build.

## [v1.9.4-hardened] - 2026-12-12

A clean base before feedback-driven fixes: logo finished, full review, fixes below. (The
version number goes from 1.9.1 straight to 1.9.4.)

### Changed
- **Logo fills its square at every size.** It used about 88 % × 79 % of the icon at 24 px
  (taskbar, Start search results) and was off-centre, with an empty margin in the large sizes
  too. Every size of the icon file is now fitted to the full square and centred; same for the
  README image, the repository image and the profile picture.
- **Guest tools:** `HyprV-Guest-Tools-Setup.exe` (on the `HYPRV_TOOLS` disc) now has the app's
  icon and version information.

### Fixes (full review)
- **Guest tools, host side:** a connection's socket could be closed by its own thread while
  another thread was sending on it (a closed handle can be reused by Windows for another
  socket). Only the connection's thread closes it now; other threads send or shut it down under
  the same lock, after checking it's still open.
- **Guest tools, agent:** after a failed send the socket was closed twice (by the sender and by
  the reader thread), with the same handle-reuse risk. The sender now only shuts it down.
- **Guest tools, host side:** the 64-connection limit only counted agents that had finished
  their handshake; a VM could open many connections that never say Hello, each holding a
  thread for 10 s. Every connection thread counts now.
- **README:** corrected what is tested (the CI does much more than a startup test; the guest
  tools aren't tested inside a real guest), no unverified "Home edition included" claim, and
  the portable version's one-time administrator run for clipboard sharing.

## [v1.9.1-hardened] - 2026-12-12

### Changed
- **New logo, readable at small sizes:** stacked glass windows (several VMs) in graphite, with a
  white H and a lime status light on the front one, in the style of Windows 11 system icons. The
  previous logo's details turned into a blur in the taskbar and with small icons. The icon file
  has its own render for every size (16 to 256 px); at 32 px and below it keeps 2 windows instead
  of 3 and drops the light, so the H stays sharp. An original design.

## [v1.9.0-hardened] - 2026-12-12

### Added — copy and paste with the VMs (HyprV guest tools)
- **Clipboard sharing like VMware Tools / VirtualBox Guest Additions.** Hyper-V only shares the
  clipboard in an enhanced session (Remote Desktop in the guest: not on Windows Home, not during
  setup, not before sign-in). HyprV Hardnd now has its own guest tools: a small agent in the VM
  (`HyprV-Guest-Tools-Setup.exe`, on the `HYPRV_TOOLS` disc shipped with the app) exchanges the
  clipboard (text, both ways) with the app over a Hyper-V socket (AF_HYPERV, no network).
  Windows 10 / Windows Server 2016 or later guests, any edition. Text only for now.
- **New VM dialog:** new "Guest tools" card, "Share the clipboard with the host" **ticked by
  default**: inserts the `HYPRV_TOOLS` disc in a second DVD drive (the install disc stays the
  boot disc).
- **VM menu:** "Share the clipboard (guest tools)" (on by default) and "Insert the guest tools
  disc".
- **Security:** the host clipboard is only sent to the VM whose tab is in the foreground HyprV
  window (a password copied on the host doesn't go to every running VM), and text from a VM is
  only accepted from that same VM. Messages are size-limited (4 MiB) and checked; a malformed one
  closes the connection. In an enhanced session the agent stays idle (Remote Desktop already
  shares the clipboard).
- **Installer:** registers the Hyper-V socket service (HKLM, removed on uninstall). A portable
  copy registers it when run once as administrator.
- **CI:** the agent and the app's bridge are tested over a real Hyper-V socket (loopback): both
  directions, the "VM in use only" and "sharing off" rules, malformed and oversized messages,
  reconnection; the `HYPRV_TOOLS` disc is mounted and checked; a VM created by the app gets the
  disc. Not tested in CI: an agent inside a real guest (the runner has no VM with an OS).

### Changed
- **Memory graph** (right panel, Performance): fixed scale, like the CPU's 0-100 %: the memory
  given to the VM (its startup memory; with dynamic memory, the assigned memory if Hyper-V gave it
  more). It used to be the highest value of the curve, so the curve always touched the top and the
  scale never came back down.
- **Left panel:** one click on a VM (or a remote host) opens or shows its tab, like the tabs at the
  top; it took a double click. Moving through the list with the keyboard still only selects.
- **Left panel:** the "Virtual Machines" title becomes "VM" when the panel is too narrow for it.
- **Left panel:** on a host without VMs it now says "No virtual machines" instead of showing
  "Loading..." forever.

### Fixes
- A virtual switch whose name contains an apostrophe (e.g. "Lab's switch") couldn't be chosen
  for a new VM or a network adapter: its name broke the Hyper-V (WQL) query. Names are now
  escaped (CI creates such a switch and connects a new VM to it).
- rdphost initializes OLE (`OleInitialize`) instead of plain COM, as Microsoft requires for
  clipboard use. Note: CI showed copy/paste already worked over a normal RDP session without
  it; copy/paste with VMs outside an enhanced session comes from the guest tools above.

### Repository
- CI: new clipboard test over a real RDP session opened by the app (loopback to the runner,
  dedicated local user), both directions, run against the published release and the new build.
- CI: the third-party release action is pinned to a commit; README summary updated (installer,
  updates, French interface, cloning).

## [v1.8.2-hardened] - 2026-12-12

### Changed
- **The machine tab (the host's name) can no longer be closed** in the main window: no close
  button, it can't be dragged to another window, and opening a VM from it opens the VM in a new
  tab next to it. So closing the last VM tab no longer quits the app. Extra home tabs opened
  with **+** can still be closed. If a restored session only had VM tabs, the machine tab is
  added back in first position.

### Fixes
- Deleting a checkpoint that a linked clone was made from now warns and names the clones it
  would break (until now only the automatic "Linked clone base - …" checkpoints did). Detected
  from the notes HyprV Hardnd writes on its linked clones, so a renamed source VM or checkpoint
  isn't detected.
- Update: the downloaded installer is locked against changes from its SHA-256 check until the
  app quits, so it can't be swapped in the temporary folder before the elevated launch.
- Clone: a name containing `*`, `?`, `[` or `]` is compared exactly (it was treated as a
  wildcard pattern when checking for duplicates).
- French interface: "Generation 1" was not translated in the New VM dialog.

## [v1.8.1-hardened] - 2026-12-12

### Changed
- **Clone into a folder of your choice**: the clone's disks now go to `<folder>\<name>\Disks`
  (previously `<folder>\<name>\Virtual Hard Disks`), the same layout as the New VM dialog. The
  clone's other files stay in `<folder>\<name>`. Clones in Hyper-V's default folders are
  unchanged.

## [v1.8.0-hardened] - 2026-12-11

### Added
- **Clone a VM** (right-click a VM → *Clone…*, or right-click a checkpoint → *Clone from this
  checkpoint…*), with the options of VMware Workstation / VirtualBox adapted to Hyper-V:
  - **Clone from** the current state or any checkpoint.
  - **Full clone** (independent copy: Hyper-V export, then import as a copy with a new id) or
    **linked clone** (new VM with the same main settings and differencing disks on top of the
    source's disks: fast and small). A linked clone of the current state first creates a
    checkpoint "Linked clone base - <name>" on the source, like VMware and VirtualBox do;
    deleting that checkpoint now shows a specific warning, because it would break the clone.
  - **Include the source's checkpoints** (full clone of the current state).
  - **New MAC addresses** (default) or keep them.
  - **Location**: Hyper-V's default folders, or a folder of your choice (one subfolder per clone).
  - **Start the clone** when it's ready.
  - Progress in the title bar. If anything fails, what the clone created is removed; the source
    VM is never modified (except the base checkpoint of a linked clone).
  - A running source is exported without its memory: the clone boots fresh.
- The work is done by Hyper-V's own PowerShell cmdlets; the script is embedded in the executable
  (no editable file next to it). CI runs every variant on a real Hyper-V VM.
- Note: the clone keeps the same guest system (computer name, Windows identity); generalize
  Windows guests with Sysprep if clones share a network or a domain.

### Changed — New VM dialog
- **Folders from the VM name.** Choose where to store the VM (*Store in*); the dialog fills in
  *VM folder* = `<location>\<name>` (configuration, checkpoints) and the disk file
  `<location>\<name>\Disks\<name>.vhdx`. Both folders are created when you click *Create*
  (and removed again if creation fails while they're still empty). Both paths stay editable:
  a path you change stops following the name; clear it to go back to automatic. The location is
  remembered for the next VM; left empty, Hyper-V's default folders are used as before.
- Sections reordered (name → location → memory/processor → storage → network → install media)
  and shown as cards, like the home page, so they no longer blend together.
- Disk size: the default is a placeholder (greyed, replaced by what you type) instead of a
  pre-filled value, and it is now **128 GB** instead of Hyper-V Manager's 127 GB (a leftover of
  Virtual Server's IDE disk limit, which Hyper-V doesn't have). An empty name uses the
  placeholder name.

## [v1.7.0-hardened] - 2026-12-11

### Added
- **French interface.** HyprV Hardnd follows the Windows display language (French or English);
  **App settings → General → Language** forces one or the other (applied after a restart).
  About 640 texts are translated: windows, menus, dialogs, settings, error messages. Some
  technical names coming straight from Hyper-V (device names such as "Hard Drive (IDE)", WMI
  error texts) stay in English. The installer's language choice only affects the installer.
- CI now also starts the app with the French interface and takes screenshots.

### Fixes
- Settings: section names with accents are capitalised correctly in the left list.

## [v1.6.1-hardened] - 2026-12-11

### Changed
- **New logo:** a 3D "H" made of two servers, drawn in the style of the original hyprv icon, on
  a light-blue tile. Used for the executable, shortcuts, taskbar, notification-area icon,
  installer and README.

## [v1.6.0-hardened] - 2026-12-11

### Added
- **Close button:** the first time you close the window, HyprV Hardnd asks whether to quit or
  to keep running in the notification area (hidden icons of the taskbar). From there, click the
  icon to reopen the window, right-click → *Quit* to close it for good. The choice can be
  remembered and changed later in **App settings → General → "When I close the window"**.
  Launching HyprV Hardnd again while it's hidden brings the window back.

### Changed
- **Updates are now clean, in-place updates:** the installer first removes the previous version
  (with its own uninstaller, so files a new version no longer ships don't stay behind), then
  installs the new one. Started from the app, it runs with a progress bar only (no wizard pages)
  and restarts HyprV Hardnd when done. Settings are kept. CI now checks an upgrade from the
  latest published release leaves exactly the new version's files.
- **Hidden side panels** leave a thin strip with an arrow at the window edge: click it to bring
  the panel back (before, a hidden panel could only come back from the title-bar buttons).

### Fixes
- **"Check for updates now" spun forever** (and in v1.5.0 did nothing): the Settings page
  captured the main-window reference before it was set, so the check stopped silently. Every
  path now reports a result. The same bug kept backdrop / theme changes from applying live.

## [v1.5.2-hardened] - 2026-12-11

### Changed
- **Side panels:** each panel now has its own small "hide" button (chevron at the top of the
  VM list and next to the VM name in the details panel). The title-bar buttons (hamburger at
  the top left, (i) at the top right) still show / hide them; their tooltips now say so.
- **Home tab:** the Recent, All VMs and Remote hosts sections are drawn as bordered cards, so
  the content area is clearly delimited.

### Fixes
- **App settings:** the section list on the left now follows the scroll position (it only
  followed clicks before).
- **"Check for updates now"** shows a spinner while it checks and the result next to the button
  ("You're up to date…", "Version … is available", or the error). Network timeouts were added
  so a check can't hang for minutes.
- README: the upstream author's name is Johnny Shaw (was misspelled "John Shaw").

## [v1.5.1-hardened] - 2026-12-11

### Fixes
- **Window opening as a tiny bar:** the size of a minimized window (about 160×28 px) could be
  saved and restored at the next launch. A minimized window's size is no longer saved, and a
  saved size smaller than 480×320 is ignored (the window then opens at 80 % of the screen,
  centred).

## [v1.5.0-hardened] - 2026-12-11

### Added
- **In-app updates.** A few seconds after startup the app checks the latest release of
  `kelors/hyprv-hardened` on GitHub. If a newer version exists it shows a dialog: *Download and
  install* (installed copy: downloads `HyprV-Hardnd-Setup-x64.exe`, verifies its SHA-256 against
  the release's `SHA256SUMS.txt`, then closes the app and starts the installer), *Skip this
  version*, or *Later*. A portable copy only offers to open the release page. Download progress
  is shown in the title bar. Nothing is downloaded or installed without a click.
- **App settings → General:** "Check for updates at startup" (on by default), the current
  version, and a "Check for updates now" button.

## [v1.4.0-hardened] - 2026-12-11

### Changed
- **Renamed to "HyprV Hardnd"**: executable (`HyprV Hardnd.exe`), window title, Start-menu and
  desktop shortcuts, install folder (`Program Files\HyprV Hardnd`), file properties and release
  assets (`HyprV-Hardnd-Setup-x64.exe`, `HyprV-Hardnd-x64.zip`). The installer silently removes a
  previous "hyprv-hardened" install first; settings (`%LOCALAPPDATA%\hyprv`) are kept.

- **New VM dialog:** the virtual TPM option is now a regular form row ("Virtual TPM"), right
  under Generation, and is disabled when Generation 1 is selected.

### Fixes
- **Delete VM + disks** no longer deletes a shared parent disk ("golden image" / template): the
  parent chain is followed only through checkpoint disks (`.avhd/.avhdx`) and disks this VM or its
  checkpoints reference; a plain parent `.vhd/.vhdx` the VM never attached is listed as kept.
  Unreadable files and WMI enumeration errors now make the whole plan fail closed (nothing deleted)
  instead of silently dropping protections.
- **New VM with TPM:** if the TPM couldn't be enabled, a warning is now shown after the dialog
  closes (it was previously lost because the dialog was still open).
- **No UAC prompt when Hyper-V isn't installed** (remote-desktop-only use).
- **Settings backups:** an unparsable `settings.json` is copied to `settings.json.bad-<n>` and is
  no longer rotated into `.bak`, so the last good backups survive.
- **Exit:** background job watchers no longer touch the job manager while the app is shutting down.
- **"Restart now"** (App settings) works again with the single-instance guard: the new process
  waits for the old one to exit instead of just focusing it.
- **Window larger than the screen on first launch:** with no saved size, the window now opens at
  80 % of the monitor's work area, centred; a saved size/position that no longer fits (e.g. saved
  on a bigger monitor) is clamped to the work area.

## [v1.2.0-hardened] - 2026-12-11

### Added
- **Installer** (`hyprv-hardened-setup-x64.exe`, Inno Setup): installs into Program Files with a
  Start-menu shortcut (optional desktop one) and an uninstaller. Installed files don't carry the
  "downloaded from the Internet" mark, so Windows no longer shows a security prompt at each
  launch, and Program Files can only be modified by administrators. The portable zip remains.
- **New VM: "Enable a virtual TPM" checkbox** (Generation 2 only), e.g. for Windows 11 guests.
  If enabling the TPM fails, the VM is still created and an error explains how to enable it in
  Settings > Security.

## [v1.1.1-hardened] - 2026-12-11

### Fixes
- **Elevation on demand did not trigger:** when the account is not allowed to use Hyper-V, WMI
  doesn't raise an "access denied" error at query time; the query just returns nothing. hyprv
  now treats an empty answer from the Hyper-V management service as "access denied" and asks
  for administrator rights (UAC) as intended.
- The decision no longer depends on WMI alone: hyprv first checks, in its own security token,
  whether the account is in "Hyper-V Administrators" (`S-1-5-32-578`). Not a member and not
  elevated → UAC prompt.

## [v1.1.0-hardened] - 2026-12-11

### Added
- **Delete VM:** the confirmation lists exactly which disk files the "also delete" box would
  remove (attached disks **and their differencing-parent chain**) and which are always kept
  because another VM, or another VM's checkpoint / differencing child, uses them.
- **Background job indicator** in the title bar (operation name + percent) for Hyper-V jobs that
  take longer than ~8 s (e.g. creating a large fixed-size disk).
- **Rotating backups** of the last good `settings.json` (`.bak`, `.bak.1`, `.bak.2`).
- **Unit tests in CI** for the pure helpers (VLAN parsing, numeric guards, WMI path / InstanceID /
  CIM-XML parsing) in `tests/pure_tests.cpp`.

### Changed
- **Elevation on demand:** hyprv runs as the current user when the account can already use
  Hyper-V (member of "Hyper-V Administrators"); otherwise it relaunches itself elevated (UAC).
  Running unelevated is safer: an elevated process that writes to the user profile or runs from
  a user-writable folder can be abused by unelevated programs.
- **Single instance:** launching hyprv again brings the running window to the front.

## [v1.0.1-hardened] - 2026-12-11

First release of the hardened fork.

### Security
- **Remote Desktop hosts:** the server identity is now verified (`AuthenticationLevel` 2). If it
  can't be verified, Windows shows its usual certificate warning and you choose whether to continue.
  Upstream connected silently (`0`), which let a spoofed host collect the credentials you type.
  The local VM console (localhost) is unchanged.
- **Confirmations fail closed:** if the window that should ask for confirmation is gone, a
  destructive action (turn off, reset, revert, delete VM) is no longer run.
- **"Delete VM + disks"** no longer deletes a disk file still used by another VM or checkpoint.
  If that check fails, no file is deleted.
- **IPC pipe between hyprv and hyprv-rdphost:** owner-only DACL, remote clients rejected,
  first-instance only, the connecting process must be the spawned child, message size capped.
- **rdphost** no longer accepts a raw pointer in a window message (any desktop process could make
  it free an arbitrary address).
- **Debugger launcher** is refused while hyprv runs elevated: its command line comes from
  `settings.json`, which any non-elevated process of the user can rewrite.

### Fixes
- **"Not running" on non-English Windows:** WMI is now queried with en-US strings (`MS_409`) and
  the localized `Caption='Virtual Machine'` filter was removed.
- **Hyper-V jobs are really awaited:** WMI reference out-params (`Job`) were always read as empty,
  so failed operations reported success. Failures are now shown. To keep the UI responsive, a job
  still running after ~8 s on the UI thread is handed to a background watcher that reports a
  failure later.
- **Freezes:** bounded rdphost handshake (no more permanent UI hang), no settings deadlock when
  logging, closing tabs/windows no longer blocks the UI for up to 2 s per tab (300 ms grace period).
- **Crashes:** opening a dialog while another one is open no longer terminates the app;
  an invalid `settings.json` no longer prevents startup (a copy, `settings.json.bad-<n>`, is kept
  before hyprv rewrites it).
- **VM settings dialog:** a partly failed Save reloads the dialog from the VM's real state and
  lists every error (no more replayed additions / duplicate NICs); Add/Remove SCSI controller
  (applied immediately) is refused while other storage edits are unsaved; physical-disk
  pass-through shows a warning and never offers a disk already passed through or already queued;
  cleared number fields keep their value; VLAN ranges are clamped (no more endless loop).
- **RDP tabs:** callbacks from a torn-down session are ignored, no rdphost is respawned after a
  tab is closed, the window subclass is removed on destroy.

### Changed
- hyprv now **asks for administrator rights (UAC) at every launch** (Hyper-V's WMI API only
  answers administrators / members of "Hyper-V Administrators").
- Distributed as a **standalone zip** (unpackaged, self-contained Windows App SDK). The upstream
  MSIX / `.appinstaller` pipeline (silent auto-update from upstream releases) was removed.
- The upstream author's AI-agent configuration (`.claude/`) was removed from the repository.
