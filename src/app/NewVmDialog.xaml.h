#pragma once

#include "NewVmDialog.g.h"

#include <string>

namespace winrt::hyprv_app::implementation
{
    // The welcome-page "New VM..." wizard (a modal ContentDialog). Single-column
    // form: name + generation, memory + processor, storage, network, install
    // media. On Create it validates the inputs, runs VMManager::CreateVM on the
    // UI thread behind a "Creating..." overlay, and stashes the new VM's GUID +
    // name. MainWindow::OpenNewVmDialog reads those back via CreatedVmGuid()/
    // CreatedVmName() after ShowAsync returns Primary and opens a tab for it.
    //
    // Lifecycle:
    //   1. Construct via winrt::make<NewVmDialog>() (or the projected ctor).
    //   2. dlg.XamlRoot(parentXamlRoot); dlg.RequestedTheme(parentTheme);
    //   3. co_await dlg.ShowAsync();
    //   4. If Primary AND CreatedVmGuid() non-empty -> open the VM tab.
    struct NewVmDialog : NewVmDialogT<NewVmDialog>
    {
        NewVmDialog();

        // Result of a successful create — read by MainWindow after ShowAsync.
        // Empty when the user cancelled or the create failed.
        std::wstring CreatedVmGuid() const { return m_createdGuid; }
        std::wstring CreatedVmName() const { return m_createdName; }
        // hyprv-hardened: the TPM was requested but isn't enabled on the new VM.
        bool TpmWarning() const { return m_tpmWarning; }

        // XAML event handlers — public so the generated .g.cpp can bind them.
        void OnDiskModeChanged(Windows::Foundation::IInspectable const&,
                               Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void OnGenerationChanged(Windows::Foundation::IInspectable const&,
                                 Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void OnNameChanged(Windows::Foundation::IInspectable const&,
                           Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&);
        // A "common amount" preset was picked — fill the startup-memory box
        // with that value (the ComboBoxItem's Tag carries the MB amount).
        void OnMemoryPresetChanged(Windows::Foundation::IInspectable const&,
                                   Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void OnBrowseNewDisk(Windows::Foundation::IInspectable const&,
                             Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnBrowseExistingDisk(Windows::Foundation::IInspectable const&,
                                  Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnBrowseIso(Windows::Foundation::IInspectable const&,
                         Microsoft::UI::Xaml::RoutedEventArgs const&);
        // HyprV Hardnd: location -> "<location>\<name>" + "...\Disks\<name>.vhdx",
        // filled automatically; a field the user edits stops following.
        void OnParentChanged(Windows::Foundation::IInspectable const&,
                             Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&);
        void OnVmFolderChanged(Windows::Foundation::IInspectable const&,
                               Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&);
        void OnDiskPathChanged(Windows::Foundation::IInspectable const&,
                               Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&);
        void OnBrowseVmLocation(Windows::Foundation::IInspectable const&,
                                Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        // Fill the switch combo + the default new-VHD directory; seed initial
        // control state. Runs once in the ctor (on the UI thread).
        void PopulateDefaults();
        // Show only the sub-panel matching the selected storage radio.
        void UpdateDiskPanels();
        // Rebuild the auto-derived new-VHD path from the current name (unless
        // the user has hand-edited / browsed for a path).
        void RefreshAutoDiskPath();
        // Surface a validation / create error in the InfoBar.
        void ShowError(std::wstring const& message);

        // Create handler (wired to ContentDialog::PrimaryButtonClick). Validates,
        // runs the create behind the overlay, and either closes (success) or
        // cancels the close + shows an error (failure).
        winrt::fire_and_forget OnPrimaryButtonClick(
            Microsoft::UI::Xaml::Controls::ContentDialog const&,
            Microsoft::UI::Xaml::Controls::ContentDialogButtonClickEventArgs const&);

        // Host default VHD directory (for the auto-derived new-disk path).
        std::wstring m_defaultVhdDir;
        // True once the user manually edits or browses the new-disk path — stops
        // the name->path auto-fill from clobbering their choice.
        bool m_userSetDiskPath = false;
        bool m_userSetVmFolder = false;
        // Last value the code wrote in each auto path box. TextChanged is raised
        // asynchronously in WinUI, so "is this a user edit?" = "does the box
        // differ from what we wrote?".
        std::wstring m_autoVmFolder;
        std::wstring m_autoDiskPath;
        // Name used for folders/files: the typed name, or the placeholder.
        std::wstring EffectiveName();
        void SetBoxText(Microsoft::UI::Xaml::Controls::TextBox const& box, std::wstring const& text);

        // Filled on a successful create.
        std::wstring m_createdGuid;
        std::wstring m_createdName;
        bool         m_tpmWarning = false;
    };
}

namespace winrt::hyprv_app::factory_implementation
{
    struct NewVmDialog : NewVmDialogT<NewVmDialog, implementation::NewVmDialog>
    {
    };
}
