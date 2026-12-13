// HyprV Hardnd - host side of the HyprV guest tools (clipboard sharing).
//
// Listens on the Hyper-V socket service (src/shared/GuestChannel.h) for the
// agents running inside the VMs and syncs the clipboard (text):
//   host -> VM : only to the VM whose tab is shown in the foreground HyprV
//                window (so a password copied on the host isn't sent to every
//                running VM), when its tab becomes active and on each copy.
//   VM -> host : accepted only from that same VM (the one being used).
// Both need the per-VM "clipboard sharing" preference to be on.
//
// No UI dependency (the app and the CI test program both link it): the app
// passes a logger and a preference lookup, and reports which VM each of its
// windows is showing.
#pragma once

#include <windows.h>   // HWND only (no Winsock here: this header is included by app code)
#include <functional>
#include <string>

namespace hyprv::app::guest
{
    struct BridgeOptions
    {
        std::function<void(std::wstring const&)> log;              // may be empty
        std::function<bool(std::wstring const&)> sharingEnabled;   // vm guid (lower-case) -> on?
        bool acceptLoopback = false;   // tests only: treat this machine as a "VM"
    };

    class GuestBridge
    {
    public:
        static GuestBridge& Instance();

        // Starts the listener and the clipboard thread. False if the Hyper-V
        // socket can't be opened (no Hyper-V, service not registered, ...).
        bool Start(BridgeOptions options);
        void Stop();

        // The app reports, per top-level window, which VM tab is selected
        // (empty = none). The rdphost window is owned by that window, so the
        // foreground window's root owner tells which VM is being used.
        void SetWindowVm(HWND window, std::wstring const& vmGuid);
        void ForgetWindow(HWND window);
        // Tests: force the active VM instead of looking at the foreground window.
        void SetActiveVmOverride(std::wstring const& vmGuid);

        bool IsConnected(std::wstring const& vmGuid) const;
        std::wstring AgentVersion(std::wstring const& vmGuid) const;
        // "key=value" lines the agent read inside the VM (name, version, build,
        // ubr, displayVersion); empty if no agent 1.1+ is connected for the VM.
        std::wstring GuestOsInfo(std::wstring const& vmGuid) const;

        // HKLM registration of the service id (needs elevation; the installer
        // does it). True if present after the call.
        static bool EnsureServiceRegistered(std::wstring* error = nullptr);
        static bool IsServiceRegistered();

        // The HyprV guest tools disc shipped next to the app
        // (HyprV-Guest-Tools.iso); empty if it isn't there.
        static std::wstring GuestToolsIsoPath();

    private:
        GuestBridge() = default;
    };

    std::wstring NormalizeGuid(std::wstring guid);
}
