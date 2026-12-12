HyprV Guest Tools
=================

FRANCAIS
--------
Outils invite de HyprV Hardnd (comme les VMware Tools ou les Additions invite
VirtualBox). Ils partagent le presse-papiers (texte) entre cette VM et l'hote,
dans les deux sens, par un socket Hyper-V (sans reseau).

Installation : lancez HyprV-Guest-Tools-Setup.exe (une seule fois, droits
administrateur demandes). L'agent demarre ensuite a chaque ouverture de session.
Desinstallation : Parametres > Applications > "HyprV Guest Tools".

- Windows 10 / Windows Server 2016 ou plus recent (toutes editions).
- Dans HyprV Hardnd, le partage est actif pour la VM dont l'onglet est utilise
  (menu de la VM : "Partager le presse-papiers (outils invite)").
- En session avancee (Bureau a distance), l'agent reste inactif : le Bureau a
  distance partage deja le presse-papiers.

ENGLISH
-------
HyprV Hardnd guest tools (like VMware Tools or VirtualBox Guest Additions).
They share the clipboard (text) between this VM and the host, both ways, over
a Hyper-V socket (no network).

Install: run HyprV-Guest-Tools-Setup.exe (once; asks for administrator
rights). The agent then starts at every sign-in.
Uninstall: Settings > Apps > "HyprV Guest Tools".

- Windows 10 / Windows Server 2016 or later (any edition).
- In HyprV Hardnd, sharing is active for the VM whose tab you are using
  (VM menu: "Share the clipboard (guest tools)").
- In an enhanced session (Remote Desktop) the agent stays idle: Remote Desktop
  already shares the clipboard.
