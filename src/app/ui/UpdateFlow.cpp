#include "UpdateFlow.h"
#include <windows.h>
#undef GetCurrentTime   // clashes with Storyboard::GetCurrentTime (see pch.h)

#include "../MainWindow.xaml.h"
#include "../settings/Settings.h"
#include "../update/Updater.h"
#include "../vm/VMManager.h"
#include "ConfirmDialog.h"
#include "PopupBackdrop.h"
#include "PureHelpers.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <atomic>
#include <optional>
#include <string>
#include <thread>
#include "../i18n/I18n.h"

extern void HyprvAppLog(const wchar_t* fmt, ...);

namespace
{
    using WeakWin = winrt::weak_ref<winrt::hyprv_app::implementation::MainWindow>;
    using hyprv::app::update::ReleaseInfo;
    namespace upd = hyprv::app::update;

    // One check/download at a time (startup check vs. a click in Settings).
    std::atomic<bool> g_busy{ false };

    constexpr wchar_t kJobKey[] = L"hyprv-hardnd-update";

    void Post(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& q, std::function<void()> fn)
    {
        // Queue gone = app shutting down: nothing left to update on screen.
        if (!q || !q.TryEnqueue([fn = std::move(fn)] { fn(); }))
            g_busy = false;
    }

    void Info(WeakWin const& w, std::wstring title, std::wstring body)
    {
        hyprv::app::ui::ShowErrorDialog(w, std::move(title), std::move(body));
    }

    // Download + verify on a worker thread, then launch the installer and quit.
    void StartDownload(WeakWin weakWin, ReleaseInfo rel, std::optional<bool> addToHyperVAdmins)
    {
        auto queue = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        auto& vmm = hyprv::app::vm::VMManager::Instance();
        const std::wstring caption = TR(L"Downloading HyprV Hardnd ") + upd::VersionString(rel.version);
        vmm.UpdateBackgroundJob(kJobKey, caption, 0);
        std::thread([weakWin, rel, queue, caption, addToHyperVAdmins]
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            std::wstring error;
            int lastPct = -1;
            auto path = upd::DownloadVerifiedInstaller(rel, error, [&](int pct) {
                if (pct != lastPct)
                {
                    lastPct = pct;
                    hyprv::app::vm::VMManager::Instance().UpdateBackgroundJob(
                        kJobKey, caption, static_cast<uint16_t>(pct > 100 ? 100 : pct));
                }
            });
            hyprv::app::vm::VMManager::Instance().UpdateBackgroundJob(kJobKey, L"", 101);
            Post(queue, [weakWin, path, error, rel, addToHyperVAdmins]
            {
                g_busy = false;
                if (!path)
                {
                    HyprvAppLog(L"[update] download failed: %s", error.c_str());
                    Info(weakWin, TR(L"Update failed"),
                         error + TR(L"\n\nYou can still download it from the release page:\n") + rel.pageUrl);
                    return;
                }
                if (!upd::LaunchInstaller(*path, addToHyperVAdmins))
                {
                    // Typically: the user said No to the installer's UAC prompt.
                    HyprvAppLog(L"[update] installer not started (err %lu)", GetLastError());
                    Info(weakWin, TR(L"Update not installed"),
                         TR(L"The installer didn't start (administrator permission refused?). "
                         L"Nothing was changed."));
                    return;
                }
                HyprvAppLog(L"[update] installer started, exiting");
                // The installer replaces the files of this running app: quit now
                // (for real — not "hide in the notification area").
                winrt::hyprv_app::implementation::MainWindow::QuitApplication();
            });
        }).detach();
    }

    using hyprv::app::ui::UpdateCheckState;
    using hyprv::app::ui::UpdateStatusFn;

    void Report(UpdateStatusFn const& fn, UpdateCheckState st, std::wstring const& text)
    {
        if (fn) { try { fn(st, text); } catch (...) {} }
    }

    winrt::fire_and_forget ShowUpdateCoro(
        winrt::com_ptr<winrt::hyprv_app::implementation::MainWindow> win,
        WeakWin weakWin,
        ReleaseInfo rel,
        std::array<int, 4> current,
        bool manual,
        UpdateStatusFn status)
    {
        using namespace winrt::Microsoft::UI::Xaml;
        using namespace winrt::Microsoft::UI::Xaml::Controls;
        const bool installed = upd::IsInstalledCopy();
        const bool canInstall = installed && !rel.setupUrl.empty() && !rel.sumsUrl.empty();

        StackPanel panel;
        panel.Spacing(8);
        TextBlock msg;
        msg.TextWrapping(TextWrapping::Wrap);
        std::wstring text = TR(L"Version ") + upd::VersionString(rel.version) +
            TR(L" is available (you have ") + upd::VersionString(current) + L").";
        if (canInstall)
            text += TR(L"\n\nHyprV Hardnd will download the update, check its SHA-256 checksum, "
                    L"then close and update itself: the previous version's files are removed and "
                    L"replaced (only a progress bar is shown; Windows asks for administrator "
                    L"permission), and the app starts again. Your settings are kept. "
                    L"Open VM windows are closed (the VMs themselves keep running).");
        else if (!installed)
            text += TR(L"\n\nThis copy isn't installed in Program Files (portable copy), "
                    L"so it can't update itself: download the new version from the release page.");
        else
            text += TR(L"\n\nThe installer isn't attached to this release yet; try again in a few minutes "
                    L"or use the release page.");
        msg.Text(winrt::hstring{ text });
        panel.Children().Append(msg);
        HyperlinkButton link;
        link.Content(winrt::box_value(TR(L"See what's new (release page)")));
        link.Padding({ 0, 0, 0, 0 });
        link.Click([url = rel.pageUrl](winrt::Windows::Foundation::IInspectable const&, RoutedEventArgs const&) { upd::OpenUrl(url); });
        panel.Children().Append(link);

        // The installer's "Hyper-V access" option, which a silent update never
        // shows: explained here, ticked by default, can be unticked.
        CheckBox hvAdmins{ nullptr };
        if (canInstall && upd::ShouldOfferHyperVAdmins())
        {
            TextBlock hvText;
            hvText.TextWrapping(TextWrapping::Wrap);
            hvText.Margin({ 0, 8, 0, 0 });
            hvText.Text(TR(L"Start without an administrator prompt: the update can add your Windows account "
                           L"to the \"Hyper-V Administrators\" group, which can manage Hyper-V without "
                           L"administrator rights (moving tabs then works too). Sign out of Windows and back "
                           L"in once afterwards. Your account is taken out of the group if you uninstall "
                           L"HyprV Hardnd."));
            panel.Children().Append(hvText);
            hvAdmins = CheckBox{};
            hvAdmins.Content(winrt::box_value(TR(L"Add my account to the \"Hyper-V Administrators\" group")));
            hvAdmins.IsChecked(true);
            panel.Children().Append(hvAdmins);
        }

        ContentDialog dlg;
        dlg.Title(winrt::box_value(TR(L"Update available")));
        dlg.Content(panel);
        dlg.PrimaryButtonText(canInstall ? TR(L"Download and install") : TR(L"Open release page"));
        if (!manual) dlg.SecondaryButtonText(TR(L"Skip this version"));
        dlg.CloseButtonText(TR(L"Later"));
        dlg.DefaultButton(ContentDialogButton::Close);
        dlg.XamlRoot(win->Content() ? win->Content().XamlRoot() : nullptr);
        if (auto fe = win->Content().try_as<FrameworkElement>())
            dlg.RequestedTheme(fe.ActualTheme());

        ContentDialogResult result = ContentDialogResult::None;
        {
            winrt::hyprv_app::implementation::PopupSuppressionScope suppress(win.get());
            try { result = co_await dlg.ShowAsync(); }
            catch (...)
            {
                HyprvAppLog(L"[update] dialog couldn't open (another dialog open?)");
                g_busy = false;
                Report(status, UpdateCheckState::Finished, L"");
                co_return;
            }
        }
        if (result == ContentDialogResult::Primary)
        {
            if (canInstall)
            {
                Report(status, UpdateCheckState::Finished,
                       TR(L"Downloading version ") + upd::VersionString(rel.version) +
                       TR(L"\u2026 (progress in the title bar)"));
                std::optional<bool> addToHyperVAdmins;
                if (hvAdmins)
                {
                    auto v = hvAdmins.IsChecked();
                    addToHyperVAdmins = v && v.Value();
                }
                StartDownload(weakWin, rel, addToHyperVAdmins);   // keeps g_busy
                co_return;
            }
            upd::OpenUrl(rel.pageUrl);
        }
        else if (result == ContentDialogResult::Secondary)
        {
            hyprv::app::settings::Settings::Instance().SetSkippedUpdateTag(rel.tag);
            HyprvAppLog(L"[update] user skipped %s", rel.tag.c_str());
        }
        g_busy = false;
        Report(status, UpdateCheckState::Finished, L"");
    }
}

namespace hyprv::app::ui
{
    void StartUpdateCheck(WeakWin const& weakWindow, bool manual, UpdateStatusFn status)
    {
        if (!weakWindow.get())
        {
            // Never leave the caller's spinner running without an answer.
            Report(status, UpdateCheckState::Failed, TR(L"Internal error: no main window."));
            HyprvAppLog(L"[update] StartUpdateCheck without a window");
            return;
        }
        if (g_busy.exchange(true))
        {
            Report(status, UpdateCheckState::Failed,
                   TR(L"An update check or download is already running."));
            return;
        }
        Report(status, UpdateCheckState::Checking, TR(L"Checking GitHub\u2026"));
        auto queue = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        std::thread([weakWindow, manual, queue, status]
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            std::wstring error;
            auto rel = upd::FetchLatestRelease(error);
            auto current = upd::CurrentVersion();
            Post(queue, [weakWindow, manual, rel, error, current, status]
            {
                auto win = weakWindow.get();
                if (!win)
                {
                    g_busy = false;
                    Report(status, UpdateCheckState::Failed, TR(L"The window was closed."));
                    return;
                }
                if (!rel)
                {
                    g_busy = false;
                    HyprvAppLog(L"[update] check failed: %s", error.c_str());
                    Report(status, UpdateCheckState::Failed, TR(L"Couldn't check: ") + error);
                    if (manual && !status) Info(weakWindow, TR(L"Couldn't check for updates"), error);
                    return;
                }
                const bool newer = hyprv::pure::CompareVersions(rel->version, current) > 0;
                HyprvAppLog(L"[update] latest %s, current %s",
                            rel->tag.c_str(), upd::VersionString(current).c_str());
                if (!newer)
                {
                    g_busy = false;
                    const std::wstring msg = TR(L"You're up to date (HyprV Hardnd ") +
                        upd::VersionString(current) + TR(L", latest release ") + rel->tag + L").";
                    Report(status, UpdateCheckState::UpToDate, msg);
                    if (manual && !status) Info(weakWindow, TR(L"No update"), msg);
                    return;
                }
                if (!manual &&
                    hyprv::app::settings::Settings::Instance().SkippedUpdateTag() == rel->tag)
                {
                    g_busy = false;
                    Report(status, UpdateCheckState::Finished, L"");
                    return;
                }
                Report(status, UpdateCheckState::Available,
                       TR(L"Version ") + upd::VersionString(rel->version) + TR(L" is available."));
                ShowUpdateCoro(win, weakWindow, *rel, current, manual, status);
            });
        }).detach();
    }
}
