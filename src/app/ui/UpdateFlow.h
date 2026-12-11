#pragma once
// HyprV Hardnd: in-app update flow (UI side). Call on the UI thread.

#include <winrt/Windows.Foundation.h>

#include <functional>
#include <string>

namespace winrt::hyprv_app::implementation { struct MainWindow; }

namespace hyprv::app::ui
{
    // Look for a newer release on GitHub in the background, then ask the user.
    // `manual` = started from Settings: reports "up to date" and errors, and
    // ignores a version the user chose to skip. A startup check (manual=false)
    // stays silent unless a newer, non-skipped version exists.
    // Nothing is ever downloaded or installed without the user's click.
    enum class UpdateCheckState { Checking, UpToDate, Available, Failed, Finished };
    // Optional progress report for an inline indicator, always called on the
    // UI thread: Checking first, then UpToDate / Available / Failed, and
    // Finished once the update dialog (if any) is closed.
    using UpdateStatusFn = std::function<void(UpdateCheckState, std::wstring const&)>;

    void StartUpdateCheck(
        winrt::weak_ref<winrt::hyprv_app::implementation::MainWindow> const& weakWindow,
        bool manual,
        UpdateStatusFn status = nullptr);
}
