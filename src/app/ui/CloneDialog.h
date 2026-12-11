#pragma once
// HyprV Hardnd: "Clone virtual machine" dialog + background clone with
// progress in the title bar. Call on the UI thread.

#include <string>
#include <winrt/Windows.Foundation.h>

namespace winrt::hyprv_app::implementation { struct MainWindow; }

namespace hyprv::app::ui
{
    // snapshotPath: WMI path of a checkpoint to preselect as the clone source
    // (empty = the VM's current state).
    void ShowCloneDialog(
        winrt::weak_ref<winrt::hyprv_app::implementation::MainWindow> const& weakWindow,
        std::wstring vmGuid,
        std::wstring snapshotPath);
}
