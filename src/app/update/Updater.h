#pragma once
// HyprV Hardnd: in-app update check / download (GitHub Releases of
// kelors/hyprv-hardened). Plain Win32 (WinHTTP, BCrypt): every function here
// BLOCKS — call it from a worker thread, never from the UI thread.

#include <array>
#include <functional>
#include <optional>
#include <string>

namespace hyprv::app::update
{
    struct ReleaseInfo
    {
        std::wstring         tag;        // e.g. "v1.5.0-hardened"
        std::array<int, 4>   version{};  // parsed from tag
        std::wstring         pageUrl;    // release page (html_url)
        std::wstring         setupUrl;   // installer asset download URL
        std::wstring         sumsUrl;    // SHA256SUMS.txt download URL
    };

    // Version of the running exe (from its VERSIONINFO resource).
    std::array<int, 4> CurrentVersion();
    std::wstring       VersionString(std::array<int, 4> const& v);

    // Latest published release. nullopt + `error` on failure.
    std::optional<ReleaseInfo> FetchLatestRelease(std::wstring& error);

    // True when this copy runs from Program Files (installed with the
    // installer) — only then can it update itself with the installer.
    bool IsInstalledCopy();

    // Download the installer + SHA256SUMS.txt into %TEMP%, verify the
    // installer's SHA-256 against the sums file. Returns the installer path,
    // or nullopt + `error`. `progress` (0..100) is called from this thread.
    std::optional<std::wstring> DownloadVerifiedInstaller(
        ReleaseInfo const& rel, std::wstring& error,
        std::function<void(int)> const& progress);

    // True when the update dialog should offer the installer's "hvadmins"
    // task: the built-in "Hyper-V Administrators" group exists (Hyper-V is
    // installed) and this account isn't in it yet.
    bool ShouldOfferHyperVAdmins();

    // Start the installer in update mode (/SILENT /RELAUNCH: progress window
    // only, old files removed, app restarted). It asks for UAC itself.
    // `addToHyperVAdmins`: the user's choice in the update dialog, passed as
    // /MERGETASKS="hvadmins" or "!hvadmins" (Inno Setup's switch to tick or
    // untick a task without showing the wizard); nullopt = installer default.
    bool LaunchInstaller(std::wstring const& path, std::optional<bool> addToHyperVAdmins = std::nullopt);

    // Open a URL in the default browser.
    void OpenUrl(std::wstring const& url);
}
