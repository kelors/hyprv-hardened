<div align="center">

<img src="src/resources/hyprv.png" alt="HyprV Hardnd" width="128" height="128" />

# HyprV Hardnd

**A security- and reliability-hardened fork of [hyprv](https://github.com/jxy-s/hyprv),
a modern tabbed Hyper-V Manager &amp; Remote Desktop client for Windows.**

[![Download installer](https://img.shields.io/badge/Download-Installer%20(x64)-0078D6?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-Setup-x64.exe)
[![Download portable](https://img.shields.io/badge/Download-Portable%20zip-5C6BC0?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-x64.zip)
[![Build](https://img.shields.io/github/actions/workflow/status/kelors/hyprv-hardened/build.yml?branch=main&style=for-the-badge&label=build)](https://github.com/kelors/hyprv-hardened/actions/workflows/build.yml)
[![License](https://img.shields.io/badge/license-MIT-blue.svg?style=for-the-badge)](LICENSE)

[English](#english) · [Français](#français)

<br />

<img src="docs/screenshots/main-window.png" alt="HyprV Hardnd in dark theme: the VM list on the left, the home tab with a sample VM in the middle, its details on the right" width="860" />

<sub>Dark theme, with a sample VM that has no operating system installed (screenshot taken automatically by the CI build).</sub>

</div>

---

## English

### What is it?

**hyprv** (by [Johnny Shaw / jxy-s](https://github.com/jxy-s/hyprv)) is an alternative to Hyper-V
Manager: every VM opens as a **tab with a real RDP session** (enhanced mode, clipboard, dynamic
resize, DPI), with a hardware editor, checkpoints, tear-away tabs and more.

**HyprV Hardnd** (repository `hyprv-hardened`) is a fork of hyprv that fixes the security flaws, hangs and bugs found
during a full review of the code. See the [CHANGELOG](CHANGELOG.md) for details. In short:

- **Security:** remote RDP server identity verification, confirmations that can no longer be
  bypassed, shared disks never deleted, locked-down IPC channel.
- **Non-English Windows:** VMs no longer all show "Not running".
- **Reliability:** failed Hyper-V operations are reported, no more freezes or crashes in the
  identified cases, the settings dialog no longer replays changes.
- **Copy and paste with any Windows VM (HyprV guest tools):** like VMware Tools or VirtualBox
  Guest Additions, a small agent in the VM shares the clipboard (text) with the host, both ways,
  over a Hyper-V socket (no network). Works in basic sessions too; Windows 10 / Server 2016 or
  later guests (Microsoft lists no edition restriction for Hyper-V sockets). Ticked by default
  when creating a VM, which inserts the `HYPRV_TOOLS` disc; run `HyprV-Guest-Tools-Setup.exe`
  from it once in the VM. The host clipboard only goes to the VM whose tab you are using.
  Text only for now.
- **Added:** French interface, VM cloning (full or linked, VMware / VirtualBox style),
  automatic folders for new VMs (`<location>\<name>\Disks`), keep running in the
  notification area, in-app updates (installed version).
- **Distribution:** an installer (recommended) or a portable zip, with SHA-256 sums.

### Download and run

**Installer (recommended)**
1. Download **[HyprV-Hardnd-Setup-x64.exe](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-Setup-x64.exe)**.
2. *(Recommended)* Check its hash against the release's `SHA256SUMS.txt`:
   `Get-FileHash .\HyprV-Hardnd-Setup-x64.exe`
3. Run it (Windows may show a SmartScreen warning once, see below). It installs into
   `C:\Program Files\HyprV Hardnd` with a Start-menu shortcut and an uninstaller.
   Installed files don't carry the "downloaded from the Internet" mark, so there is no
   security prompt at each launch.

**Portable zip**
1. Download **[HyprV-Hardnd-x64.zip](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-x64.zip)**.
2. Right-click the zip → **Properties** → tick **Unblock** → OK, then extract it.
3. Run `HyprV Hardnd.exe`.
4. *(For clipboard sharing with VMs)* run it once as administrator: it registers the Hyper-V
   socket service the guest tools use (the installer does this for you).

If your account isn't in "Hyper-V Administrators", hyprv asks for administrator rights (UAC).
The installer offers to add it (option ticked by default; sign out and back in once afterwards).

**Language:** English or French, following the Windows display language; change it in
**App settings → General → Language** (applied after a restart).

**Updates (from v1.5.0):** at startup the app asks GitHub (`api.github.com`) whether a newer
release exists; if so it offers to download it. With the installed version, "Download and
install" downloads the installer, checks its SHA-256 against the release's `SHA256SUMS.txt`,
then closes the app and runs the installer (UAC prompt). The portable version only opens the
release page. Nothing is downloaded without your click. The update removes the previous
version's files, installs the new ones (progress bar only) and restarts the app; settings are
kept. Turn the startup check off, or check
manually, in **App settings → General**. Note: the checksum comes from the same GitHub release,
so it catches a corrupted download, not a compromised GitHub account. Versions before 1.5.0
don't have this feature: install 1.5.0 manually once.

### Before you use it

- **Largely AI-generated code.** The upstream author describes hyprv as "~100% AI-generated"
  and mostly unreviewed. This fork was fully reviewed and fixed, also with the help of an AI
  (Claude). Each build runs automated tests on a real Hyper-V host (startup in English and
  French, creating and cloning VMs, tabs, clipboard over RDP and over the guest tools channel,
  installer upgrade), but no automated test replaces real-world use, and the guest tools
  haven't been tested inside a real guest by the CI. **Try it on unimportant VMs first.**
- **Unsigned:** Windows SmartScreen may warn ("Windows protected your PC" / "Unknown
  publisher"). Check the SHA-256 hash before running it.
- **Administrator rights:** Hyper-V's WMI API only answers administrators and members of
  "Hyper-V Administrators". **Recommended:** add your account to that group (the installer's
  "Hyper-V access" option does it, or elevated PowerShell: `Add-LocalGroupMember -SID "S-1-5-32-578" -Member $env:USERNAME`, then sign out
  and back in): hyprv then runs without UAC, which is safer. Otherwise it asks for UAC at launch;
  in that case keep its folder somewhere only administrators can modify (e.g.
  `C:\Program Files\HyprV Hardnd`).
- **Requirements:** Windows 11 x64 (same as upstream), Hyper-V enabled for VMs (Remote Desktop
  hosts work without it).
- Provided "AS IS", without warranty (MIT license).

### Building

GitHub Actions builds every push ([workflow](.github/workflows/build.yml)): Visual Studio 2026,
`msbuild hyprv.slnx -p:Configuration=Release -p:Platform=x64 -p:WindowsPackageType=None
-p:WindowsAppSDKSelfContained=true`. Publishing a GitHub Release (tag `v*`) builds the installer and the zip and attaches them with
their SHA-256 sums.

---

## Français

### C'est quoi ?

**hyprv** (par [Johnny Shaw / jxy-s](https://github.com/jxy-s/hyprv)) remplace le Gestionnaire
Hyper-V : chaque VM s'ouvre dans un **onglet avec une vraie session RDP** (mode étendu,
presse-papiers, redimensionnement, DPI), avec un éditeur de matériel, les points de contrôle,
le détachement d'onglets en fenêtres, etc.

**HyprV Hardnd** (dépôt `hyprv-hardened`) est un fork de hyprv qui corrige les failles de sécurité, les blocages et
les bugs trouvés lors d'une relecture complète du code. Le détail est dans le
[CHANGELOG](CHANGELOG.md). En résumé :

- **Sécurité :** vérification de l'identité des serveurs RDP distants, confirmations qui ne
  sont plus contournées, disques partagés jamais supprimés, canal IPC verrouillé.
- **Windows en français (ou toute langue non anglaise) :** les VM n'apparaissent plus toutes
  « Not running ».
- **Fiabilité :** les échecs d'opérations Hyper-V sont signalés, plus de gel ni de plantage
  dans les cas identifiés, la fenêtre de paramètres ne rejoue plus des modifications.
- **Copier-coller avec n'importe quelle VM Windows (outils invité HyprV) :** comme les VMware
  Tools ou les Additions invité VirtualBox, un petit agent dans la VM partage le presse-papiers
  (texte) avec l'hôte, dans les deux sens, par un socket Hyper-V (sans réseau). Fonctionne aussi
  en session de base, avec les invités Windows 10 / Server 2016 ou plus récents (Microsoft
  n'indique pas de restriction d'édition pour les sockets Hyper-V). Coché par défaut à la
  création d'une VM, ce qui insère le disque `HYPRV_TOOLS` : lancez-y une fois
  `HyprV-Guest-Tools-Setup.exe` dans la VM. Le presse-papiers de l'hôte ne va qu'à la VM dont
  l'onglet est utilisé. Texte seulement pour l'instant.
- **Ajouts :** interface en français, clonage de VM (complet ou lié, comme VMware /
  VirtualBox), dossiers automatiques pour les nouvelles VM (`<emplacement>\<nom>\Disks`),
  fonctionnement en arrière-plan dans la zone de notification, mises à jour depuis l'appli
  (version installée).
- **Distribution :** un installeur (recommandé) ou un zip portable, avec les sommes SHA-256.

### Télécharger et lancer

**Installeur (recommandé)**
1. Télécharge **[HyprV-Hardnd-Setup-x64.exe](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-Setup-x64.exe)**.
2. *(Recommandé)* Vérifie l'empreinte avec le `SHA256SUMS.txt` de la release :
   `Get-FileHash .\HyprV-Hardnd-Setup-x64.exe`
3. Lance-le (SmartScreen peut avertir une fois, voir plus bas). Il installe dans
   `C:\Program Files\HyprV Hardnd`, avec un raccourci dans le menu Démarrer et un
   désinstalleur. Les fichiers installés ne portent pas la marque « téléchargé depuis
   Internet » : plus d'avertissement de sécurité à chaque lancement.

**Version portable (zip)**
1. Télécharge **[HyprV-Hardnd-x64.zip](https://github.com/kelors/hyprv-hardened/releases/latest/download/HyprV-Hardnd-x64.zip)**.
2. Clic droit sur le zip → **Propriétés** → coche **Débloquer** → OK, puis décompresse-le.
3. Lance `HyprV Hardnd.exe`.
4. *(Pour le copier-coller avec les VM)* lance-le une fois en administrateur : il enregistre le
   service de socket Hyper-V utilisé par les outils invité (l'installeur le fait pour toi).

Si ton compte n'est pas dans « Administrateurs Hyper-V », hyprv demande les droits
administrateur (UAC). L'installeur propose de l'y ajouter (option cochée par défaut ; il faut
ensuite se déconnecter puis se reconnecter une fois).

**Langue :** français ou anglais, selon la langue d'affichage de Windows ; modifiable dans
**App settings → General → Language** (« Paramètres → Général → Langue » en français),
appliqué après un redémarrage.

**Mises à jour (depuis la v1.5.0) :** au démarrage, l'appli demande à GitHub (`api.github.com`)
s'il existe une version plus récente ; si oui, elle propose de la télécharger. Avec la version
installée, « Download and install » télécharge l'installeur, vérifie son SHA-256 avec le
`SHA256SUMS.txt` de la release, puis ferme l'appli et lance l'installeur (demande UAC). La
version portable ouvre seulement la page de la release. Rien n'est téléchargé sans ton clic.
La mise à jour supprime les fichiers de l'ancienne version, installe les nouveaux (barre de
progression seulement) et relance l'appli ; les réglages sont conservés.
Désactive la vérification au démarrage, ou vérifie à la main, dans **App settings → General**.
À noter : l'empreinte vient de la même release GitHub ; elle détecte un téléchargement
corrompu, pas un compte GitHub compromis. Les versions avant la 1.5.0 n'ont pas cette
fonction : installe la 1.5.0 à la main une fois.

### À savoir avant de l'utiliser

- **Code en grande partie généré par IA.** Le projet d'origine est, selon son auteur,
  « ~100 % généré par IA » et en majorité non relu. Ce fork a été relu en entier et corrigé,
  également avec l'aide d'une IA (Claude). Chaque compilation passe des tests automatiques sur
  un vrai hôte Hyper-V (démarrage en anglais et en français, création et clonage de VM,
  onglets, presse-papiers par RDP et par le canal des outils invité, mise à jour par
  l'installeur), mais aucun test automatique ne remplace l'usage réel, et les outils invité
  n'ont pas été testés dans un vrai invité par le CI. **Teste-le d'abord sur des VM sans
  importance.**
- **Non signé :** Windows SmartScreen peut afficher « Windows a protégé votre ordinateur » ou
  « Éditeur inconnu ». Vérifie l'empreinte SHA-256 avant de l'exécuter.
- **Droits administrateur :** l'API Hyper-V (WMI) ne répond qu'aux administrateurs et aux
  membres du groupe « Administrateurs Hyper-V ». **Recommandé :** ajoute ton compte à ce
  groupe (option « Accès à Hyper-V » de l'installeur, ou PowerShell admin : `Add-LocalGroupMember -SID "S-1-5-32-578" -Member $env:USERNAME`,
  puis déconnexion/reconnexion) : hyprv tourne alors sans UAC, ce qui est plus sûr. Sinon il
  demande l'UAC au lancement ; dans ce cas, place son dossier dans un emplacement que seuls
  les administrateurs peuvent modifier (ex. `C:\Program Files\HyprV Hardnd`).
- **Prérequis :** Windows 11 x64 (comme le projet d'origine), Hyper-V activé pour les VM (les hôtes
  Bureau à distance fonctionnent sans).
- Fourni « TEL QUEL », sans garantie (licence MIT).

---

## Credits &amp; license

- Original project: **[hyprv](https://github.com/jxy-s/hyprv)** by Johnny Shaw (jxy-s), MIT.
- Hardening fork: **kelors**.

Licensed under the **[MIT License](LICENSE)**. Copyright © 2026 jxy-s; modifications © 2026 kelors.
