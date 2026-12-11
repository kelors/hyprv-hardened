#include "CloneDialog.h"
#include <windows.h>
#undef GetCurrentTime
#include <shobjidl.h>

#include "../MainWindow.xaml.h"
#include "../i18n/I18n.h"
#include "../vm/CloneVm.h"
#include "../vm/VMManager.h"
#include "ConfirmDialog.h"
#include "PopupBackdrop.h"
#include "PureHelpers.h"

#include <microsoft.ui.xaml.window.h>   // IWindowNative
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>
#include <vector>

extern void HyprvAppLog(const wchar_t* fmt, ...);

namespace
{
    using WeakWin = winrt::weak_ref<winrt::hyprv_app::implementation::MainWindow>;
    using namespace winrt::Microsoft::UI::Xaml;
    using namespace winrt::Microsoft::UI::Xaml::Controls;

    std::atomic<bool> g_cloning{ false };

    std::wstring StageCaption(std::wstring const& stage)
    {
        if (stage == L"EXPORT")  return TR(L"Exporting");
        if (stage == L"IMPORT")  return TR(L"Copying the disks");
        if (stage == L"MERGE")   return TR(L"Merging checkpoints");
        if (stage == L"CLEANUP") return TR(L"Cleaning up");
        if (stage == L"BASE")    return TR(L"Creating the base checkpoint");
        if (stage == L"CREATE")  return TR(L"Creating the virtual machine");
        if (stage == L"DISKS")   return TR(L"Creating the linked disks");
        if (stage == L"NETWORK") return TR(L"Network adapters");
        if (stage == L"MAC")     return TR(L"New MAC addresses");
        if (stage == L"START")   return TR(L"Starting");
        return stage;
    }

    std::wstring ErrorText(std::wstring const& code)
    {
        if (code == L"NAME_EMPTY")              return TR(L"Enter a name for the clone.");
        if (code == L"NAME_EXISTS")             return TR(L"A virtual machine with this name already exists.");
        if (code == L"SNAPSHOT_NOT_FOUND")      return TR(L"The checkpoint no longer exists.");
        if (code == L"FOLDER_EXISTS")           return TR(L"A folder with the clone's name already exists at the destination. Choose another name or location.");
        if (code == L"HYPERV_MODULE_MISSING")   return TR(L"The Hyper-V PowerShell module is missing. Turn on \"Hyper-V Module for Windows PowerShell\" in Windows Features (Hyper-V > Hyper-V Management Tools).");
        if (code == L"LINKED_NEEDS_SAME_DRIVE") return TR(L"This linked clone must be stored on the same drive as the source VM's disks (the source has checkpoints). Choose a folder on that drive, or make a full clone.");
        if (code == L"EXPORT_NOT_FOUND")        return TR(L"The export of the source VM wasn't found.");
        return code;
    }

    std::wstring WarningText(std::wstring const& w)
    {
        if (w.rfind(L"TEMP_LEFT", 0) == 0)           return TR(L"A temporary export folder couldn't be deleted: ") + w.substr(w.find(L' ') == std::wstring::npos ? w.size() : w.find(L' ') + 1);
        if (w == L"PASSTHROUGH_SKIPPED")             return TR(L"Physical (pass-through) disks can't be cloned and were left out.");
        if (w == L"VLAN_NOT_COPIED")                 return TR(L"A VLAN setting couldn't be copied.");
        if (w == L"TPM_NOT_ENABLED")                 return TR(L"The virtual TPM couldn't be enabled on the clone.");
        if (w.rfind(L"START_FAILED", 0) == 0)        return TR(L"The clone was created but couldn't be started: ") + w.substr(std::min<size_t>(w.size(), 13));
        return w;
    }

    HWND WindowHwnd(winrt::com_ptr<winrt::hyprv_app::implementation::MainWindow> const& win)
    {
        HWND h = nullptr;
        if (auto native = win.try_as<::IWindowNative>()) native->get_WindowHandle(&h);
        return h;
    }

    std::wstring PickFolder(HWND owner, std::wstring const& title)
    {
        winrt::com_ptr<IFileOpenDialog> dlg;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dlg.put()))))
            return {};
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title.c_str());
        if (FAILED(dlg->Show(owner))) return {};
        winrt::com_ptr<IShellItem> item;
        if (FAILED(dlg->GetResult(item.put()))) return {};
        PWSTR path = nullptr;
        std::wstring out;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) { out = path; CoTaskMemFree(path); }
        return out;
    }

    TextBlock Label(std::wstring const& text, double top = 10)
    {
        TextBlock t;
        t.Text(winrt::hstring{ text });
        t.FontSize(12);
        t.Margin({ 0, top, 0, 4 });
        return t;
    }

    TextBlock Hint(std::wstring const& text)
    {
        TextBlock t;
        t.Text(winrt::hstring{ text });
        t.FontSize(11);
        t.Opacity(0.75);
        t.TextWrapping(TextWrapping::Wrap);
        t.Margin({ 0, 2, 0, 0 });
        return t;
    }

    void StartClone(WeakWin weakWin, hyprv::app::vm::CloneRequest req)
    {
        auto queue = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        const std::wstring jobKey = L"clone:" + req.name;
        const std::wstring caption = TR(L"Cloning") + std::wstring{ L" \"" } + req.name + L"\"";
        hyprv::app::vm::VMManager::Instance().UpdateBackgroundJob(jobKey, caption, 0);
        std::thread([weakWin, req, queue, jobKey, caption]
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto& vmm = hyprv::app::vm::VMManager::Instance();
            auto res = hyprv::app::vm::RunClone(req, [&](int pct, std::wstring const& stage) {
                vmm.UpdateBackgroundJob(jobKey, caption + L" \x2014 " + StageCaption(stage),
                                        static_cast<uint16_t>(std::clamp(pct, 0, 100)));
            });
            vmm.UpdateBackgroundJob(jobKey, L"", 101);
            g_cloning = false;
            if (!queue) return;
            queue.TryEnqueue([weakWin, res, name = req.name]
            {
                if (!res.ok)
                {
                    hyprv::app::ui::ShowErrorDialog(weakWin, TR(L"Clone failed"),
                        ErrorText(res.error) + TR(L"\n\nNothing was changed on the source VM, and the partial clone was removed."));
                    return;
                }
                if (!res.warnings.empty())
                {
                    std::wstring body = TR(L"The clone was created, with these remarks:");
                    for (auto const& w : res.warnings) body += L"\n\x2022 " + WarningText(w);
                    hyprv::app::ui::ShowErrorDialog(weakWin, std::wstring{ TR(L"Clone created") } + L": " + name, body);
                }
            });
        }).detach();
    }

    winrt::fire_and_forget ShowCloneCoro(
        winrt::com_ptr<winrt::hyprv_app::implementation::MainWindow> win,
        WeakWin weakWin,
        std::wstring vmGuid,
        std::wstring snapshotPath)
    {
        auto vmOpt = hyprv::app::vm::VMManager::Instance().GetByGuid(vmGuid);
        if (!vmOpt) co_return;
        auto vm = *vmOpt;

        // Checkpoints, newest first.
        auto snaps = vm.snapshots;
        std::sort(snaps.begin(), snaps.end(), [](auto const& a, auto const& b) {
            return a.creationTime.value_or(std::chrono::system_clock::time_point{}) >
                   b.creationTime.value_or(std::chrono::system_clock::time_point{});
        });

        StackPanel panel;
        panel.Spacing(0);
        panel.MinWidth(460);

        // Name
        panel.Children().Append(Label(TR(L"Name of the clone"), 0));
        TextBox nameBox;
        nameBox.Text(winrt::hstring{ vm.elementName + L" - Clone" });
        panel.Children().Append(nameBox);

        // Clone from
        panel.Children().Append(Label(TR(L"Clone from")));
        ComboBox from;
        from.HorizontalAlignment(HorizontalAlignment::Stretch);
        from.Items().Append(winrt::box_value(winrt::hstring{ TR(L"Current state") }));
        int preselect = 0;
        for (size_t i = 0; i < snaps.size(); ++i)
        {
            std::wstring label = TR(L"Checkpoint: ") + (snaps[i].elementName.empty() ? std::wstring{ L"?" } : snaps[i].elementName);
            from.Items().Append(winrt::box_value(winrt::hstring{ label }));
            if (!snapshotPath.empty() && snaps[i].path == snapshotPath) preselect = static_cast<int>(i) + 1;
        }
        from.SelectedIndex(preselect);
        panel.Children().Append(from);

        // Type
        panel.Children().Append(Label(TR(L"Clone type")));
        RadioButton full, linked;
        full.Content(winrt::box_value(winrt::hstring{ TR(L"Full clone \x2014 independent copy of the disks") }));
        linked.Content(winrt::box_value(winrt::hstring{ TR(L"Linked clone \x2014 shares the source's disks (fast, uses little space)") }));
        full.GroupName(L"cloneType");
        linked.GroupName(L"cloneType");
        full.IsChecked(true);
        panel.Children().Append(full);
        panel.Children().Append(linked);
        auto linkedHint = Hint(TR(L"A linked clone depends on the source: don't delete the source VM, its disks, or the checkpoint the clone is based on (from the current state, a checkpoint named \"Linked clone base - <name>\" is created on the source)."));
        linkedHint.Visibility(Visibility::Collapsed);
        panel.Children().Append(linkedHint);

        // Options
        panel.Children().Append(Label(TR(L"Options")));
        CheckBox includeSnaps;
        includeSnaps.Content(winrt::box_value(winrt::hstring{ TR(L"Include the source's checkpoints") }));
        includeSnaps.IsEnabled(!snaps.empty());
        panel.Children().Append(includeSnaps);
        CheckBox newMacs;
        newMacs.Content(winrt::box_value(winrt::hstring{ TR(L"Generate new MAC addresses (recommended)") }));
        newMacs.IsChecked(true);
        panel.Children().Append(newMacs);
        CheckBox startAfter;
        startAfter.Content(winrt::box_value(winrt::hstring{ TR(L"Start the clone when it's ready") }));
        panel.Children().Append(startAfter);

        // Location
        CheckBox otherPlace;
        otherPlace.Content(winrt::box_value(winrt::hstring{ TR(L"Store the clone in a different location") }));
        panel.Children().Append(otherPlace);
        Grid placeRow;
        placeRow.ColumnSpacing(6);
        placeRow.ColumnDefinitions().Append(ColumnDefinition{});
        ColumnDefinition auto2; auto2.Width(GridLengthHelper::Auto());
        placeRow.ColumnDefinitions().Append(auto2);
        TextBox placeBox;
        placeBox.PlaceholderText(TR(L"Folder (a subfolder named after the clone is created)"));
        Button browse;
        browse.Content(winrt::box_value(winrt::hstring{ TR(L"Browse...") }));
        Grid::SetColumn(browse, 1);
        placeRow.Children().Append(placeBox);
        placeRow.Children().Append(browse);
        placeRow.Visibility(Visibility::Collapsed);
        placeRow.Margin({ 0, 4, 0, 0 });
        panel.Children().Append(placeRow);

        // Warning about the guest's identity
        auto ident = Hint(TR(L"The clone contains the same guest system as the source (same computer name, same Windows identity). For Windows guests that share a network or a domain, generalize the source with Sysprep first. A full clone temporarily needs about twice the disk space of the source."));
        ident.Margin({ 0, 12, 0, 0 });
        panel.Children().Append(ident);

        TextBlock err;
        err.FontSize(12);
        err.TextWrapping(TextWrapping::Wrap);
        err.Margin({ 0, 8, 0, 0 });
        err.Foreground(Media::SolidColorBrush{ winrt::Windows::UI::ColorHelper::FromArgb(255, 232, 72, 85) });
        err.Visibility(Visibility::Collapsed);
        panel.Children().Append(err);

        // Dependencies between options
        auto refresh = [from, full, includeSnaps, linkedHint, otherPlace, placeRow]() {
            const bool currentState = from.SelectedIndex() <= 0;
            const bool isFull = full.IsChecked() && full.IsChecked().Value();
            includeSnaps.IsEnabled(isFull && currentState && from.Items().Size() > 1);
            if (!includeSnaps.IsEnabled()) includeSnaps.IsChecked(false);
            linkedHint.Visibility(isFull ? Visibility::Collapsed : Visibility::Visible);
            placeRow.Visibility(otherPlace.IsChecked() && otherPlace.IsChecked().Value() ? Visibility::Visible : Visibility::Collapsed);
        };
        from.SelectionChanged([refresh](auto&&, auto&&) { refresh(); });
        full.Checked([refresh](auto&&, auto&&) { refresh(); });
        linked.Checked([refresh](auto&&, auto&&) { refresh(); });
        otherPlace.Checked([refresh](auto&&, auto&&) { refresh(); });
        otherPlace.Unchecked([refresh](auto&&, auto&&) { refresh(); });
        refresh();

        HWND owner = WindowHwnd(win);
        browse.Click([placeBox, owner](auto&&, auto&&) {
            auto f = PickFolder(owner, TR(L"Choose where to store the clone"));
            if (!f.empty()) placeBox.Text(winrt::hstring{ f });
        });

        ScrollViewer scroll;
        scroll.Content(panel);
        scroll.MaxHeight(560);
        scroll.Padding({ 0, 0, 12, 0 });

        ContentDialog dlg;
        dlg.Title(winrt::box_value(winrt::hstring{ TR(L"Clone virtual machine") + std::wstring{ L" \x2014 " } + vm.elementName }));
        dlg.Content(scroll);
        dlg.PrimaryButtonText(TR(L"Clone"));
        dlg.CloseButtonText(TR(L"Cancel"));
        dlg.DefaultButton(ContentDialogButton::Primary);
        dlg.XamlRoot(win->Content() ? win->Content().XamlRoot() : nullptr);
        if (auto fe = win->Content().try_as<FrameworkElement>()) dlg.RequestedTheme(fe.ActualTheme());

        // Validate before closing (the dialog stays open with a message).
        dlg.PrimaryButtonClick([nameBox, otherPlace, placeBox, err](ContentDialog const&, ContentDialogButtonClickEventArgs const& args) {
            std::wstring problem;
            std::wstring n{ nameBox.Text() };
            while (!n.empty() && iswspace(n.back())) n.pop_back();
            while (!n.empty() && iswspace(n.front())) n.erase(n.begin());
            if (n.empty()) problem = TR(L"Enter a name for the clone.");
            else
            {
                for (auto const& other : hyprv::app::vm::VMManager::Instance().GetAll())
                    if (_wcsicmp(other.elementName.c_str(), n.c_str()) == 0) { problem = TR(L"A virtual machine with this name already exists."); break; }
            }
            if (problem.empty() && otherPlace.IsChecked() && otherPlace.IsChecked().Value())
            {
                std::wstring p{ placeBox.Text() };
                DWORD a = p.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(p.c_str());
                if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) problem = TR(L"Choose an existing folder for the clone.");
            }
            if (!problem.empty())
            {
                err.Text(winrt::hstring{ problem });
                err.Visibility(Visibility::Visible);
                args.Cancel(true);
            }
        });

        ContentDialogResult result = ContentDialogResult::None;
        {
            winrt::hyprv_app::implementation::PopupSuppressionScope suppress(win.get());
            try { result = co_await dlg.ShowAsync(); }
            catch (...) { HyprvAppLog(L"[clone] dialog couldn't open"); co_return; }
        }
        if (result != ContentDialogResult::Primary) co_return;

        hyprv::app::vm::CloneRequest req;
        req.sourceGuid = vm.guid;
        std::wstring n{ nameBox.Text() };
        while (!n.empty() && iswspace(n.back())) n.pop_back();
        while (!n.empty() && iswspace(n.front())) n.erase(n.begin());
        req.name = n;
        if (int idx = from.SelectedIndex(); idx > 0 && static_cast<size_t>(idx) <= snaps.size())
            req.snapshotGuid = hyprv::pure::SystemIdFromInstanceId(snaps[idx - 1].instanceId);
        req.linked = linked.IsChecked() && linked.IsChecked().Value();
        req.includeSnapshots = includeSnaps.IsChecked() && includeSnaps.IsChecked().Value();
        req.newMacs = newMacs.IsChecked() && newMacs.IsChecked().Value();
        req.start = startAfter.IsChecked() && startAfter.IsChecked().Value();
        if (otherPlace.IsChecked() && otherPlace.IsChecked().Value()) req.destination = std::wstring{ placeBox.Text() };

        if (g_cloning.exchange(true))
        {
            hyprv::app::ui::ShowErrorDialog(weakWin, TR(L"Clone virtual machine"), TR(L"A clone is already in progress. Wait for it to finish."));
            co_return;
        }
        HyprvAppLog(L"[clone] start src=%s snap=%s name=%s linked=%d", req.sourceGuid.c_str(),
                    req.snapshotGuid.c_str(), req.name.c_str(), req.linked ? 1 : 0);
        StartClone(weakWin, req);
    }
}

namespace hyprv::app::ui
{
    void ShowCloneDialog(WeakWin const& weakWindow, std::wstring vmGuid, std::wstring snapshotPath)
    {
        auto win = weakWindow.get();
        if (!win) return;
        ShowCloneCoro(win, weakWindow, std::move(vmGuid), std::move(snapshotPath));
    }
}
