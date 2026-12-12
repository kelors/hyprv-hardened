#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"

#include "vm/VMManager.h"
#include "settings/Settings.h"
#include "i18n/I18n.h"
#include "guest/GuestBridge.h"

extern void HyprvAppLog(const wchar_t* fmt, ...);
#include "ui/WindowManager.h"
#include "wmi/WmiScope.h"

#include <microsoft.ui.xaml.window.h>   // IWindowNative
#include <sddl.h>
#include <shellapi.h>
#include <thread>

// ---------------------------------------------------------------------------
// hyprv-hardened startup helpers: single instance + elevation on demand.
// ---------------------------------------------------------------------------
namespace
{
    constexpr wchar_t kInstanceMutexName[] = L"Local\\hyprv-hardened-single-instance";
    constexpr wchar_t kHwndMappingName[]   = L"Local\\hyprv-hardened-main-hwnd";

    HANDLE g_instanceMutex = nullptr;
    HANDLE g_hwndMapping   = nullptr;

    bool IsElevated()
    {
        HANDLE tok = nullptr;
        TOKEN_ELEVATION el{};
        DWORD len = 0;
        bool elevated = false;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        {
            if (GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &len))
                elevated = el.TokenIsElevated != 0;
            CloseHandle(tok);
        }
        return elevated;
    }

    // Security attributes readable (not writable) by any integrity level, so a
    // non-elevated second launch can still see the objects of an elevated
    // first instance. Caller frees sa.lpSecurityDescriptor with LocalFree.
    SECURITY_ATTRIBUTES ReadableByAllSa()
    {
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, FALSE };
        PSECURITY_DESCRIPTOR sd = nullptr;
        // Owner/creator full access, Everyone read+synchronize, low mandatory label (no-write-up).
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GA;;;OW)(A;;0x80100000;;;WD)S:(ML;;NW;;;LW)", SDDL_REVISION_1, &sd, nullptr))
            sa.lpSecurityDescriptor = sd;
        return sa;
    }

    // Bring the window of the already-running instance to the front.
    void ActivateExistingInstance()
    {
        HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, kHwndMappingName);
        if (!map) return;
        if (auto* p = static_cast<const uint64_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(uint64_t))))
        {
            HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(*p));
            UnmapViewOfFile(p);
            if (hwnd && IsWindow(hwnd))
            {
                // HyprV Hardnd: the running instance may be hidden in the
                // notification area — ask it to show itself (it allows this
                // message through UIPI even when it runs elevated) and let it
                // take the foreground.
                AllowSetForegroundWindow(ASFW_ANY);
                if (UINT showMsg = RegisterWindowMessageW(L"HyprvHardnd.ShowMainWindow"))
                    PostMessageW(hwnd, showMsg, 0, 0);
                if (IsIconic(hwnd)) ShowWindowAsync(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
            }
        }
        CloseHandle(map);
    }

    // Try to become the single instance. False if another one holds the mutex.
    bool TryCreateInstanceMutex()
    {
        auto sa = ReadableByAllSa();
        HANDLE h = CreateMutexW(sa.lpSecurityDescriptor ? &sa : nullptr, FALSE, kInstanceMutexName);
        DWORD err = GetLastError();
        if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
        if (err == ERROR_ALREADY_EXISTS || (!h && err == ERROR_ACCESS_DENIED))
        {
            if (h) CloseHandle(h);
            return false;
        }
        g_instanceMutex = h;
        return true;
    }

    // Returns false if another instance is already running (it was activated).
    // Started by "Restart now" (--after-restart): wait up to 10 s for the
    // previous process to exit instead of activating it.
    bool AcquireSingleInstance()
    {
        const bool afterRestart = wcsstr(GetCommandLineW(), L"--after-restart") != nullptr;
        for (int i = 0; i < (afterRestart ? 50 : 1); ++i)
        {
            if (TryCreateInstanceMutex()) return true;
            if (afterRestart) Sleep(200);
        }
        ActivateExistingInstance();
        return false;
    }

    void ReleaseSingleInstance()
    {
        if (g_instanceMutex) { CloseHandle(g_instanceMutex); g_instanceMutex = nullptr; }
    }

    // Publish the main window handle for ActivateExistingInstance().
    void PublishMainHwnd(HWND hwnd)
    {
        auto sa = ReadableByAllSa();
        g_hwndMapping = CreateFileMappingW(INVALID_HANDLE_VALUE,
            sa.lpSecurityDescriptor ? &sa : nullptr, PAGE_READWRITE, 0, sizeof(uint64_t), kHwndMappingName);
        if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
        if (!g_hwndMapping) return;
        if (auto* p = static_cast<uint64_t*>(MapViewOfFile(g_hwndMapping, FILE_MAP_WRITE, 0, 0, sizeof(uint64_t))))
        {
            *p = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd));
            UnmapViewOfFile(p);
        }
    }

    // Deterministic check: is "Hyper-V Administrators" (S-1-5-32-578) enabled
    // in this process's token? (If Windows ever filtered it from a
    // non-elevated token, this returns false and we just ask for UAC: safe.)
    bool InHyperVAdministrators()
    {
        SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
        PSID sid = nullptr;
        BOOL member = FALSE;
        if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, 578,
                                     0, 0, 0, 0, 0, 0, &sid))
        {
            if (!CheckTokenMembership(nullptr, sid, &member)) member = FALSE;
            FreeSid(sid);
        }
        return member != FALSE;
    }

    // State of Hyper-V's WMI namespace for this (non-elevated) process.
    enum class HyperVAccess { NotInstalled, Denied, Ok };
    HyperVAccess ProbeHyperV()
    {
        HyperVAccess result = HyperVAccess::Ok;
        std::thread t([&result] {
            HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            try
            {
                hyprv::wmi::WmiScope scope(L"root\\virtualization\\v2");
                // An access denial does NOT throw with WmiScope::Query: the
                // error surfaces in the enumerator, which ends silently ->
                // empty result. The namespace exists (ConnectServer
                // succeeded) and a Hyper-V host always has exactly one
                // management service, so zero rows means we can't see it.
                if (scope.Query(L"SELECT Name FROM Msvm_VirtualSystemManagementService").empty())
                    result = HyperVAccess::Denied;
            }
            catch (hyprv::wmi::WmiException const& e)
            {
                result = (e.hr == WBEM_E_INVALID_NAMESPACE) ? HyperVAccess::NotInstalled
                                                            : HyperVAccess::Denied;
            }
            catch (...) { result = HyperVAccess::Denied; }
            if (SUCCEEDED(co)) CoUninitialize();
        });
        t.join();
        return result;
    }

    // Relaunch this exe elevated (UAC). Returns true if the elevated copy was
    // started (the caller then exits); false if the user declined.
    bool RelaunchElevated()
    {
        std::wstring exe(32768, L'\0');
        DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (n == 0 || n >= exe.size()) return false;
        exe.resize(n);
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask  = SEE_MASK_NOASYNC;
        sei.lpVerb = L"runas";
        sei.lpFile = exe.c_str();
        sei.nShow  = SW_SHOWNORMAL;
        return ShellExecuteExW(&sei) != FALSE;
    }
}

using namespace winrt;
using namespace Microsoft::UI::Xaml;

// To learn more about WinUI, the WinUI project structure,
// and more about our project templates, see: http://aka.ms/winui-project-info.

namespace winrt::hyprv_app::implementation
{
    /// <summary>
    /// Initializes the singleton application object.  This is the first line of authored code
    /// executed, and as such is the logical equivalent of main() or WinMain().
    /// </summary>
    App::App()
    {
        // Xaml objects should not call InitializeComponent during construction.
        // See https://github.com/microsoft/cppwinrt/tree/master/nuget#initializecomponent

#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            if (IsDebuggerPresent())
            {
                auto errorMessage = e.Message();
                __debugbreak();
            }
        });
#endif
    }

    /// <summary>
    /// Invoked when the application is launched.
    /// </summary>
    /// <param name="e">Details about the launch request and process.</param>
    void App::OnLaunched([[maybe_unused]] LaunchActivatedEventArgs const& e)
    {
        // hyprv-hardened: one instance at a time — a second launch brings the
        // running window to the front instead of opening another one.
        if (!AcquireSingleInstance())
        {
            ExitProcess(0);
        }
        // hyprv-hardened: elevation on demand. The exe no longer asks for UAC
        // at every launch: if this account can already use Hyper-V (member of
        // "Hyper-V Administrators"), it runs unelevated — safer, since an
        // elevated process writing to the user's profile / running from a
        // user-writable folder can be abused by unelevated programs.
        // Otherwise relaunch elevated; if the user declines, continue
        // unelevated (hyprv then explains it can't access Hyper-V).
        // Needs elevation when Hyper-V is installed and either the account
        // isn't in "Hyper-V Administrators" or the namespace refuses us.
        // Hyper-V not installed (remote-desktop use only): never elevate.
        HyperVAccess access = IsElevated() ? HyperVAccess::Ok : ProbeHyperV();
        if (access != HyperVAccess::NotInstalled && !IsElevated() &&
            (!InHyperVAdministrators() || access == HyperVAccess::Denied))
        {
            ReleaseSingleInstance();
            if (RelaunchElevated())
                ExitProcess(0);
            AcquireSingleInstance();
        }

        // Bring up Settings first — its ctor reads %LOCALAPPDATA%\hyprv\
        // settings.json and creates the directory if missing. HyprvAppLog
        // gates on Settings::LoggingEnabled() and looks up the log file path
        // via Settings::FilePath(), so anything that wants to log later
        // (including VMManager construction) needs Settings online first.
        hyprv::app::settings::Settings::Instance();
        // HyprV Hardnd: interface language (auto / English / French), fixed
        // for this run — changing it in Settings asks for a restart.
        hyprv::i18n::SetPreference(hyprv::app::settings::Settings::Instance().Language());

        // Kick the WMI poll thread BEFORE constructing MainWindow. VMManager's
        // ctor spawns the polling thread which immediately queries Hyper-V for
        // the full VM list — that takes 200-500ms. Doing it here means the
        // query runs in parallel with MainWindow's XAML markup + page-control
        // construction, so by the time MainWindow's first OnActivated fires
        // the rail's RenderRail call has fresh data instead of an empty list.
        hyprv::app::vm::VMManager::Instance();

        // HyprV Hardnd: clipboard sharing with the HyprV guest tools agents.
        // The installer registers the Hyper-V socket service; a portable copy
        // run elevated registers it here. Without it, the bridge just logs.
        {
            std::wstring regErr;
            if (!hyprv::app::guest::GuestBridge::EnsureServiceRegistered(&regErr))
                HyprvAppLog(L"[guest] service not registered (run the installer, or the app once as administrator): %s", regErr.c_str());
            hyprv::app::guest::BridgeOptions opt;
            opt.log = [](std::wstring const& m) { HyprvAppLog(L"%s", m.c_str()); };
            opt.sharingEnabled = [](std::wstring const& vm) {
                return hyprv::app::settings::Settings::Instance().ClipboardSharingPref(vm);
            };
            hyprv::app::guest::GuestBridge::Instance().Start(std::move(opt));
        }

        window = make<MainWindow>();
        // Track the primary in the window registry so tab tear-out can keep
        // secondary windows alive uniformly + resolve windows by id.
        hyprv::app::ui::WindowManager::Track(window);
        window.Activate();
        if (auto native = window.try_as<::IWindowNative>())
        {
            HWND hwnd = nullptr;
            if (SUCCEEDED(native->get_WindowHandle(&hwnd)) && hwnd)
                PublishMainHwnd(hwnd);
        }
    }
}
