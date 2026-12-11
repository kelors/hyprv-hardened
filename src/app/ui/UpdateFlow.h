#pragma once
// HyprV Hardnd: in-app update flow (UI side). Call on the UI thread.

#include <winrt/Windows.Foundation.h>

namespace winrt::hyprv_app::implementation { struct MainWindow; }

namespace hyprv::app::ui
{
    // Look for a newer release on GitHub in the background, then ask the user.
    // `manual` = started from Settings: reports "up to date" and errors, and
    // ignores a version the user chose to skip. A startup check (manual=false)
    // stays silent unless a newer, non-skipped version exists.
    // Nothing is ever downloaded or installed without the user's click.
    void StartUpdateCheck(
        winrt::weak_ref<winrt::hyprv_app::implementation::MainWindow> const& weakWindow,
        bool manual);
}
