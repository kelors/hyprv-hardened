#include "pch.h"
#include "NewVmDialog.xaml.h"
#include "guest/GuestBridge.h"
#if __has_include("NewVmDialog.g.cpp")
#include "NewVmDialog.g.cpp"
#endif

#include "settings/Settings.h"
#include "vm/VMManager.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <atlbase.h>
#include <shobjidl.h>
#include <shlobj.h>   // SHCreateDirectoryExW

#include <chrono>
#include <cmath>
#include <coroutine>
#include <cwctype>
#include <optional>
#include <string>
#include <vector>
#include "i18n/I18n.h"

extern void HyprvAppLog(const wchar_t* fmt, ...);

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;

namespace
{
    // "(Not connected)" sentinel in the switch combo -> empty switchName.
    constexpr wchar_t const* kNotConnected = L"(Not connected)";

    // co_await this to hop back onto a WinUI 3 DispatcherQueue (see the
    // identical helper in VmSettingsDialog — resume_foreground only covers the
    // older Windows::System::DispatcherQueue).
    struct ResumeOnDispatcher
    {
        Microsoft::UI::Dispatching::DispatcherQueue dq;
        bool await_ready() const noexcept { return dq && dq.HasThreadAccess(); }
        void await_suspend(std::coroutine_handle<> h) const
        {
            if (!dq) { h.resume(); return; }
            dq.TryEnqueue([h] { h.resume(); });
        }
        void await_resume() const noexcept {}
    };

    std::wstring Trim(std::wstring s)
    {
        size_t a = s.find_first_not_of(L" \t\r\n");
        if (a == std::wstring::npos) return {};
        size_t b = s.find_last_not_of(L" \t\r\n");
        return s.substr(a, b - a + 1);
    }

    bool FileExists(std::wstring const& path)
    {
        if (path.empty()) return false;
        return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    // Strip characters Windows won't allow in a filename so an auto-derived
    // "<dir>\<name>.vhdx" is always valid.
    std::wstring SanitizeFileName(std::wstring const& in)
    {
        std::wstring out;
        out.reserve(in.size());
        for (wchar_t c : in)
        {
            if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' ||
                c == L'"'  || c == L'<' || c == L'>' || c == L'|')
                continue;
            out.push_back(c);
        }
        return Trim(out);
    }

    // Join a directory + "<name>.vhdx" with a single separator.
    std::wstring JoinVhdPath(std::wstring dir, std::wstring const& name)
    {
        std::wstring file = SanitizeFileName(name);
        if (file.empty() || dir.empty()) return {};
        if (dir.back() != L'\\' && dir.back() != L'/') dir.push_back(L'\\');
        return dir + file + L".vhdx";
    }

    // Modal Common Item Dialogs owned by the active top-level window (the
    // ContentDialog is an in-app popup over the main window, so GetActiveWindow
    // is the right owner). Same pattern as VmSettingsDialog's pickers.
    std::optional<std::wstring> PickOpenFile(
        wchar_t const* title, wchar_t const* label, wchar_t const* pattern)
    {
        CComPtr<IFileOpenDialog> dlg;
        if (FAILED(dlg.CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER)))
            return std::nullopt;
        COMDLG_FILTERSPEC filters[] = {
            { label,              pattern },
            { TR(L"All files (*.*)"), L"*.*"  },
        };
        dlg->SetFileTypes(ARRAYSIZE(filters), filters);
        dlg->SetTitle(title);
        if (FAILED(dlg->Show(GetActiveWindow()))) return std::nullopt;
        CComPtr<IShellItem> item;
        if (FAILED(dlg->GetResult(&item)) || !item) return std::nullopt;
        PWSTR p = nullptr;
        std::optional<std::wstring> result;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p)
            result = std::wstring(p);
        if (p) CoTaskMemFree(p);
        return result;
    }

    std::optional<std::wstring> PickSaveVhd(std::wstring const& suggestedName)
    {
        CComPtr<IFileSaveDialog> dlg;
        if (FAILED(dlg.CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER)))
            return std::nullopt;
        COMDLG_FILTERSPEC filters[] = {
            { TR(L"Virtual hard disk (*.vhdx)"), L"*.vhdx" },
        };
        dlg->SetFileTypes(ARRAYSIZE(filters), filters);
        dlg->SetDefaultExtension(L"vhdx");
        dlg->SetTitle(TR(L"Create a virtual hard disk"));
        if (!suggestedName.empty())
            dlg->SetFileName(suggestedName.c_str());
        if (FAILED(dlg->Show(GetActiveWindow()))) return std::nullopt;
        CComPtr<IShellItem> item;
        if (FAILED(dlg->GetResult(&item)) || !item) return std::nullopt;
        PWSTR p = nullptr;
        std::optional<std::wstring> result;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p)
            result = std::wstring(p);
        if (p) CoTaskMemFree(p);
        return result;
    }

    std::optional<std::wstring> PickFolder(wchar_t const* title)
    {
        CComPtr<IFileOpenDialog> dlg;
        if (FAILED(dlg.CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER)))
            return std::nullopt;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS);
        dlg->SetTitle(title);
        if (FAILED(dlg->Show(GetActiveWindow()))) return std::nullopt;
        CComPtr<IShellItem> item;
        if (FAILED(dlg->GetResult(&item)) || !item) return std::nullopt;
        PWSTR p = nullptr;
        std::optional<std::wstring> result;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p)
            result = std::wstring(p);
        if (p) CoTaskMemFree(p);
        return result;
    }

    bool CheckBoxOn(Microsoft::UI::Xaml::Controls::CheckBox const& cb)
    {
        if (!cb) return false;
        auto r = cb.IsChecked();
        return r ? r.Value() : false;
    }
}

namespace winrt::hyprv_app::implementation
{
    NewVmDialog::NewVmDialog()
    {
        // Idempotent (the generated InitializeComponent guards on _contentLoaded);
        // called explicitly so the named elements are loaded before
        // PopulateDefaults touches them.
        InitializeComponent();
        hyprv::i18n::TranslateTree(*this);   // HyprV Hardnd: French UI
        this->PrimaryButtonClick({ this, &NewVmDialog::OnPrimaryButtonClick });
        PopulateDefaults();
    }

    void NewVmDialog::PopulateDefaults()
    {
        // Switch combo: "(Not connected)" + every host virtual switch. Default
        // to the "Default Switch" if present, else the first switch, else
        // "(Not connected)". WMI runs on this (UI) thread; GetVirtualSwitches
        // swallows its own exceptions.
        if (auto combo = switchCombo())
        {
            combo.Items().Clear();
            combo.Items().Append(winrt::box_value(winrt::hstring{ kNotConnected }));
            std::vector<std::wstring> switches;
            try { switches = hyprv::app::vm::VMManager::Instance().GetVirtualSwitches(); }
            catch (...) {}
            int preferred = 0, idx = 1;
            for (auto const& s : switches)
            {
                combo.Items().Append(winrt::box_value(winrt::hstring{ s }));
                if (preferred == 0 && _wcsicmp(s.c_str(), L"Default Switch") == 0)
                    preferred = idx;
                ++idx;
            }
            if (preferred == 0 && !switches.empty()) preferred = 1;
            combo.SelectedIndex(preferred);
        }

        // Default virtual processors to the host's logical-processor count
        // (what the user asked for), which is also Hyper-V's own ceiling for
        // a VM on this host: no fixed number that a bigger host would exceed.
        // Memory has no fixed ceiling either; Hyper-V validates it.
        if (auto box = cpuBox())
        {
            DWORD lps = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
            if (lps == 0) lps = 1;
            box.Maximum(static_cast<double>(lps));
            box.Value(static_cast<double>(lps));
        }

        try { m_defaultVhdDir = hyprv::app::vm::VMManager::Instance().GetDefaultVhdDirectory(); }
        catch (...) {}

        // HyprV Hardnd: start from the location used last time (if it still
        // exists); empty = Hyper-V's default folders, as before.
        std::wstring lastLoc = hyprv::app::settings::Settings::Instance().NewVmLocation();
        DWORD la = lastLoc.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(lastLoc.c_str());
        if (auto box = vmParentBox(); box && la != INVALID_FILE_ATTRIBUTES && (la & FILE_ATTRIBUTE_DIRECTORY))
            SetBoxText(box, lastLoc);

        RefreshAutoDiskPath();
        UpdateDiskPanels();
    }

    std::wstring NewVmDialog::EffectiveName()
    {
        std::wstring n = nameBox() ? Trim(std::wstring{ nameBox().Text() }) : std::wstring{};
        if (n.empty() && nameBox()) n = Trim(std::wstring{ nameBox().PlaceholderText() });
        return n;
    }

    void NewVmDialog::SetBoxText(Microsoft::UI::Xaml::Controls::TextBox const& box, std::wstring const& text)
    {
        if (!box) return;
        if (box == vmLocationBox()) m_autoVmFolder = text;
        else if (box == diskPathBox()) m_autoDiskPath = text;
        if (std::wstring{ box.Text() } != text) box.Text(winrt::hstring{ text });
    }

    void NewVmDialog::OnParentChanged(Windows::Foundation::IInspectable const&,
                                      Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        RefreshAutoDiskPath();
    }

    void NewVmDialog::OnVmFolderChanged(Windows::Foundation::IInspectable const&,
                                        Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        // A hand edit pins the folder; clearing it goes back to automatic.
        if (vmLocationBox())
        {
            std::wstring t = Trim(std::wstring{ vmLocationBox().Text() });
            m_userSetVmFolder = !t.empty() && t != m_autoVmFolder;
        }
        RefreshAutoDiskPath();
    }

    void NewVmDialog::OnDiskPathChanged(Windows::Foundation::IInspectable const&,
                                        Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        if (diskPathBox())
        {
            std::wstring t = Trim(std::wstring{ diskPathBox().Text() });
            m_userSetDiskPath = !t.empty() && t != m_autoDiskPath;
        }
    }

    void NewVmDialog::OnBrowseVmLocation(Windows::Foundation::IInspectable const&,
                                         Microsoft::UI::Xaml::RoutedEventArgs const&)
    {
        if (auto p = PickFolder(TR(L"Choose where to store the virtual machine")))
            if (auto box = vmParentBox()) box.Text(winrt::hstring{ *p });
    }

    void NewVmDialog::UpdateDiskPanels()
    {
        int mode = diskModeCombo() ? diskModeCombo().SelectedIndex() : 0;
        if (auto p = createDiskPanel())
            p.Visibility(mode == 0 ? Visibility::Visible : Visibility::Collapsed);
        if (auto p = existingDiskPanel())
            p.Visibility(mode == 1 ? Visibility::Visible : Visibility::Collapsed);
    }

    // HyprV Hardnd: <location>\<name> for the VM, <VM folder>\Disks\<name>.vhdx
    // for its disk. No location = Hyper-V's default folders (as before). A path
    // the user edited (or browsed to) stops following; clearing it resumes.
    void NewVmDialog::RefreshAutoDiskPath()
    {
        const std::wstring name = EffectiveName();
        const std::wstring file = SanitizeFileName(name);
        if (!m_userSetVmFolder)
        {
            std::wstring parent = vmParentBox() ? Trim(std::wstring{ vmParentBox().Text() }) : std::wstring{};
            std::wstring folder;
            if (!parent.empty() && !file.empty())
            {
                if (parent.back() != L'\\' && parent.back() != L'/') parent.push_back(L'\\');
                folder = parent + file;
            }
            SetBoxText(vmLocationBox(), folder);
        }
        if (!m_userSetDiskPath)
        {
            std::wstring folder = vmLocationBox() ? Trim(std::wstring{ vmLocationBox().Text() }) : std::wstring{};
            std::wstring path;
            if (!folder.empty())
            {
                if (folder.back() != L'\\' && folder.back() != L'/') folder.push_back(L'\\');
                path = JoinVhdPath(folder + L"Disks", name);
            }
            else if (!m_defaultVhdDir.empty())
                path = JoinVhdPath(m_defaultVhdDir, name);
            SetBoxText(diskPathBox(), path);
        }
    }

    void NewVmDialog::ShowError(std::wstring const& message)
    {
        if (auto bar = errorBar())
        {
            bar.Title(TR(L"Can't create the VM"));
            bar.Message(winrt::hstring{ message });
            bar.IsOpen(true);
        }
    }

    void NewVmDialog::OnNameChanged(Windows::Foundation::IInspectable const&,
                                    Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        RefreshAutoDiskPath();
    }

    void NewVmDialog::OnMemoryPresetChanged(
        Windows::Foundation::IInspectable const& sender,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        auto combo = sender.try_as<Microsoft::UI::Xaml::Controls::ComboBox>();
        if (!combo) return;
        auto item = combo.SelectedItem()
            .try_as<Microsoft::UI::Xaml::Controls::ComboBoxItem>();
        if (!item) return;
        // Tag carries the MB amount as a string (XAML literal).
        if (auto tag = item.Tag().try_as<winrt::hstring>())
        {
            double mb = _wtof(tag->c_str());
            if (mb > 0 && memBox()) memBox().Value(mb);
        }
    }

    // hyprv-hardened: the virtual TPM is Generation 2 only — disable (and
    // untick) the checkbox when Generation 1 is picked.
    void NewVmDialog::OnGenerationChanged(
        Windows::Foundation::IInspectable const&,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        const bool gen2 = !(genCombo() && genCombo().SelectedIndex() == 1);
        if (auto cb = tpmCheck())
        {
            if (!gen2) cb.IsChecked(false);
            cb.IsEnabled(gen2);
        }
    }

    void NewVmDialog::OnDiskModeChanged(
        Windows::Foundation::IInspectable const&,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        UpdateDiskPanels();
        // Switching back into create mode should re-derive the auto path.
        RefreshAutoDiskPath();
    }

    void NewVmDialog::OnBrowseNewDisk(Windows::Foundation::IInspectable const&,
                                      Microsoft::UI::Xaml::RoutedEventArgs const&)
    {
        std::wstring suggested =
            nameBox() ? SanitizeFileName(std::wstring{ nameBox().Text() }) : std::wstring{};
        if (!suggested.empty()) suggested += L".vhdx";
        if (auto p = PickSaveVhd(suggested))
        {
            m_userSetDiskPath = true;
            if (auto box = diskPathBox()) box.Text(winrt::hstring{ *p });
        }
    }

    void NewVmDialog::OnBrowseExistingDisk(Windows::Foundation::IInspectable const&,
                                           Microsoft::UI::Xaml::RoutedEventArgs const&)
    {
        if (auto p = PickOpenFile(TR(L"Select a virtual hard disk"),
                                  TR(L"Virtual hard disk (*.vhdx;*.vhd)"), L"*.vhdx;*.vhd"))
            if (auto box = existingDiskBox()) box.Text(winrt::hstring{ *p });
    }

    void NewVmDialog::OnBrowseIso(Windows::Foundation::IInspectable const&,
                                  Microsoft::UI::Xaml::RoutedEventArgs const&)
    {
        if (auto p = PickOpenFile(TR(L"Select a disc image"),
                                  TR(L"Disc image (*.iso)"), L"*.iso"))
            if (auto box = isoBox()) box.Text(winrt::hstring{ *p });
    }

    winrt::fire_and_forget NewVmDialog::OnPrimaryButtonClick(
        Microsoft::UI::Xaml::Controls::ContentDialog const&,
        Microsoft::UI::Xaml::Controls::ContentDialogButtonClickEventArgs const& argsRef)
    {
        // Copy args into the coroutine frame before any co_await (the const&
        // dangles after the first suspend — same hazard as VmSettingsDialog).
        auto args     = argsRef;
        auto deferral = args.GetDeferral();
        auto strong   = get_strong();
        auto dq       = strong->DispatcherQueue();

        if (auto bar = errorBar()) bar.IsOpen(false);

        // ---- Snapshot every input on the UI thread up front. ----
        std::wstring name = EffectiveName();   // empty box = the placeholder name
        int generation = (genCombo() && genCombo().SelectedIndex() == 1) ? 1 : 2;

        double memv = memBox() ? memBox().Value() : 2048.0;
        uint64_t startupMb = std::isnan(memv) ? 2048ull : static_cast<uint64_t>(memv);

        double cpuv = cpuBox() ? cpuBox().Value() : 2.0;
        uint32_t cpuCount = std::isnan(cpuv) ? 1u : static_cast<uint32_t>(cpuv);

        int diskMode = diskModeCombo() ? diskModeCombo().SelectedIndex() : 0;

        std::wstring switchName;
        if (switchCombo())
            if (auto sel = switchCombo().SelectedItem())
            {
                auto s = winrt::unbox_value_or<winrt::hstring>(sel, winrt::hstring{});
                if (!s.empty() && _wcsicmp(s.c_str(), kNotConnected) != 0)
                    switchName = std::wstring{ s };
            }

        std::wstring isoPath = isoBox() ? Trim(std::wstring{ isoBox().Text() }) : std::wstring{};

        // Custom VM location — only when the checkbox is on.
        // HyprV Hardnd: the VM folder (automatic "<location>\<name>", or edited);
        // empty = Hyper-V's default folder.
        std::wstring vmStoragePath = vmLocationBox() ? Trim(std::wstring{ vmLocationBox().Text() }) : std::wstring{};

        hyprv::app::vm::VMManager::NewVmConfig cfg;
        cfg.name            = name;
        cfg.generation      = generation;
        cfg.startupMemoryMb = startupMb;
        cfg.dynamicMemory   = CheckBoxOn(dynamicMemCheck());
        cfg.cpuCount        = cpuCount;
        cfg.switchName      = switchName;
        cfg.isoPath         = isoPath;
        cfg.vmStoragePath   = vmStoragePath;
        cfg.enableTpm       = CheckBoxOn(tpmCheck());

        // ---- Validate. ----
        std::wstring err;
        if (cfg.enableTpm && generation != 2)
            err = TR(L"A virtual TPM requires a Generation 2 virtual machine.");
        if (name.empty())
            err = TR(L"Enter a name for the virtual machine.");

        if (err.empty())
        {
            if (diskMode == 0)   // create new
            {
                cfg.diskMode = hyprv::app::vm::VMManager::NewVmConfig::Disk::CreateNew;
                double gv = diskSizeBox() ? diskSizeBox().Value() : std::nan("");
                // HyprV Hardnd: empty box = the 128 GB shown as placeholder. (Hyper-V
                // Manager's 127 GB comes from Virtual Server's IDE limit; Hyper-V
                // boots Gen 1 from up to 2 TB and Gen 2 from up to 64 TB.)
                uint64_t gb = std::isnan(gv) ? 128ull : static_cast<uint64_t>(gv);
                cfg.newVhdSizeBytes = gb * 1024ull * 1024ull * 1024ull;
                cfg.dynamicVhd = CheckBoxOn(diskDynamicCheck());
                std::wstring p = diskPathBox() ? Trim(std::wstring{ diskPathBox().Text() })
                                               : std::wstring{};
                if (p.empty()) p = JoinVhdPath(m_defaultVhdDir, name);
                cfg.vhdPath = p;
                if (gb == 0)        err = TR(L"Enter a maximum size for the new virtual hard disk.");
                else if (p.empty()) err = TR(L"Choose a location for the new virtual hard disk.");
                else if (FileExists(p))
                    err = TR(L"A file already exists at the chosen disk location. Pick another name.");
            }
            else if (diskMode == 1)   // use existing
            {
                cfg.diskMode = hyprv::app::vm::VMManager::NewVmConfig::Disk::UseExisting;
                std::wstring p = existingDiskBox() ? Trim(std::wstring{ existingDiskBox().Text() })
                                                   : std::wstring{};
                cfg.vhdPath = p;
                if (p.empty())            err = TR(L"Select an existing virtual hard disk.");
                else if (!FileExists(p))  err = TR(L"The selected virtual hard disk wasn't found.");
            }
            else
            {
                cfg.diskMode = hyprv::app::vm::VMManager::NewVmConfig::Disk::None;
            }
        }

        if (err.empty() && !isoPath.empty() && !FileExists(isoPath))
            err = TR(L"The selected ISO image wasn't found.");

        if (!err.empty())
        {
            ShowError(err);
            args.Cancel(true);        // keep the dialog open
            deferral.Complete();
            co_return;
        }

        // ---- Run the create behind the overlay. ----
        if (auto ov = creatingOverlay()) ov.Visibility(Visibility::Visible);
        // Let the overlay paint before the (UI-thread) WMI batch blocks.
        co_await winrt::resume_after(std::chrono::milliseconds(150));
        co_await ResumeOnDispatcher{ dq };

        // CreateVM uses m_scope (UI STA), so it must run on this thread.
        // HyprV Hardnd: guest tools disc (clipboard sharing), if asked for.
        const bool guestTools = CheckBoxOn(guestToolsCheck());
        if (guestTools)
        {
            cfg.guestToolsIso = hyprv::app::guest::GuestBridge::GuestToolsIsoPath();
            if (cfg.guestToolsIso.empty())
                HyprvAppLog(L"[newvm-dlg] HyprV-Guest-Tools.iso not found next to the app; no disc inserted");
        }

        // HyprV Hardnd: create the VM folder and the disk's folder ("...\Disks").
        std::vector<std::wstring> createdDirs;
        auto ensureDir = [&createdDirs](std::wstring dir) {
            while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
            if (dir.empty() || GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return;
            if (SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) == ERROR_SUCCESS) createdDirs.push_back(dir);
        };
        if (!cfg.vmStoragePath.empty()) ensureDir(cfg.vmStoragePath);
        if (cfg.diskMode == hyprv::app::vm::VMManager::NewVmConfig::Disk::CreateNew && !cfg.vhdPath.empty())
        {
            size_t cut = cfg.vhdPath.find_last_of(L"\\/");
            if (cut != std::wstring::npos) ensureDir(cfg.vhdPath.substr(0, cut));
        }

        std::wstring guid = hyprv::app::vm::VMManager::Instance().CreateVM(cfg);

        // Wait for a poll cycle off the UI thread so the new VM is in the cache
        // by the time we open a tab for it.
        co_await winrt::resume_background();
        if (!guid.empty())
            hyprv::app::vm::VMManager::Instance().KickPollAndWait(15000);
        co_await ResumeOnDispatcher{ dq };

        if (auto ov = creatingOverlay()) ov.Visibility(Visibility::Collapsed);

        if (guid.empty())
        {
            // Remove the folders this attempt created, if they stayed empty.
            for (auto it = createdDirs.rbegin(); it != createdDirs.rend(); ++it) RemoveDirectoryW(it->c_str());
            // Unelevated (account in "Hyper-V Administrators"), Windows refuses
            // new folders inside some system folders, such as Hyper-V's own
            // C:\ProgramData\Microsoft\Windows\Hyper-V: say so and what to do.
            std::wstring msg = TR(L"Couldn't create the virtual machine. See the log for details.");
            bool elevated = false;
            HANDLE tok = nullptr;
            if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
            {
                TOKEN_ELEVATION el{};
                DWORD len = 0;
                if (GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &len)) elevated = el.TokenIsElevated != 0;
                CloseHandle(tok);
            }
            if (!elevated && !cfg.vmStoragePath.empty())
                msg += TR(L"\n\nHyprV Hardnd is running without administrator rights, and Windows lets only "
                          L"administrators create folders in some places (such as Hyper-V's own folder under "
                          L"C:\\ProgramData). Choose another location (for example C:\\Hyper-V\\VMs), or "
                          L"leave the location empty to use Hyper-V's default.");
            ShowError(msg);
            args.Cancel(true);
            deferral.Complete();
            co_return;
        }

        HyprvAppLog(L"[newvm-dlg] created guid=%s name=%s", guid.c_str(), name.c_str());
        hyprv::app::settings::Settings::Instance().SetClipboardSharingPref(guid, guestTools);
        if (vmParentBox())   // remembered for the next new VM
            hyprv::app::settings::Settings::Instance().SetNewVmLocation(Trim(std::wstring{ vmParentBox().Text() }));
        m_createdGuid = guid;
        m_createdName = name;
        if (cfg.enableTpm)
        {
            auto sec = hyprv::app::vm::VMManager::Instance().GetVmSecurity(guid);
            m_tpmWarning = !(sec.tpmEnabled && *sec.tpmEnabled);
        }
        deferral.Complete();   // closes the dialog with a Primary result
    }
}
