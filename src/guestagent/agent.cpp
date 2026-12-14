// HyprV guest tools - agent running inside the VM (Windows 10 / Server 2016+).
//
// Shares the clipboard (text) with HyprV Hardnd on the host over a Hyper-V
// socket (see src/shared/GuestChannel.h), like VMware Tools / VirtualBox
// Guest Additions. One instance per user session, started at sign-in.
//
//   hyprv-guest-agent.exe               run the agent (normal mode)
//   hyprv-guest-agent.exe --install     install for all users (asks for elevation)
//   hyprv-guest-agent.exe --uninstall   remove it (asks for elevation)
//   hyprv-guest-agent.exe --loopback    connect to this machine (tests only)
//
// In a Remote Desktop session (including Hyper-V's enhanced session) the
// agent stays idle: RDP already shares the clipboard there.
//
// Build: cl /std:c++20 /EHsc /O2 /MT /DUNICODE /D_UNICODE /I src\shared agent.cpp
//        /link /SUBSYSTEM:WINDOWS ws2_32.lib user32.lib advapi32.lib shell32.lib
#include "GuestChannel.h"

#include <shellapi.h>
#include <shlobj.h>
#include <wbemidl.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwchar>
#include <atomic>
#include <cstdarg>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")

using namespace hyprv::guest;

namespace
{
    constexpr wchar_t kAgentVersion[] = L"1.2";   // 1.1: HostInfo / OsInfo (see GuestChannel.h); 1.2: setup replaces a running agent, clear errors
    constexpr wchar_t kProductName[] = L"HyprV Guest Tools";
    constexpr wchar_t kExeName[] = L"hyprv-guest-agent.exe";
    constexpr wchar_t kRunValue[] = L"HyprV Guest Agent";
    constexpr wchar_t kUninstallKey[] =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\HyprVGuestTools";
    constexpr UINT WM_APP_SET_CLIPBOARD = WM_APP + 1;

    HWND g_wnd = nullptr;
    bool g_loopback = false;
    std::mutex g_sockLock;
    SOCKET g_sock = INVALID_SOCKET;
    std::atomic<bool> g_stop{ false };
    DWORD g_ownSeq = 0;               // clipboard sequence after our own write
    std::wstring g_lastFromHost;      // last text received (echo suppression)
    std::wstring g_lastSent;          // last text sent

    void Log(const wchar_t* fmt, ...)
    {
        wchar_t buf[512];
        va_list ap;
        va_start(ap, fmt);
        _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
        va_end(ap);
        OutputDebugStringW(L"[hyprv-guest-agent] ");
        OutputDebugStringW(buf);
        OutputDebugStringW(L"\n");
    }

    bool InRemoteSession() { return GetSystemMetrics(SM_REMOTESESSION) != 0; }

    // ---- OS identity, read inside the guest ----
    // The name comes from WMI Win32_OperatingSystem.Caption: that is the name
    // Windows gives itself ("Microsoft Windows 11 Home"), the source Microsoft
    // recommends. The registry ProductName (what Hyper-V's KVP reports) still
    // says "Windows 10" on Windows 11, by design. Nothing is mapped here, so a
    // future Windows reports its own name. Anything that can't be read is
    // simply left out; the host then falls back to Hyper-V's data.
    std::wstring OneLine(std::wstring v)
    {
        for (auto& c : v) if (c < 0x20) c = L' ';
        size_t a = v.find_first_not_of(L' ');
        if (a == std::wstring::npos) return {};
        return v.substr(a, v.find_last_not_of(L' ') - a + 1);
    }

    void ReadWmiOs(std::wstring& caption, std::wstring& version, std::wstring& build)
    {
        HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWbemLocator* loc = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                       reinterpret_cast<void**>(&loc))))
        {
            BSTR ns = SysAllocString(L"ROOT\\CIMV2");
            IWbemServices* svc = nullptr;
            if (ns && SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc)))
            {
                CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                  RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
                BSTR lang = SysAllocString(L"WQL");
                BSTR query = SysAllocString(L"SELECT Caption, Version, BuildNumber FROM Win32_OperatingSystem");
                IEnumWbemClassObject* en = nullptr;
                if (lang && query && SUCCEEDED(svc->ExecQuery(lang, query,
                        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en)))
                {
                    IWbemClassObject* o = nullptr;
                    ULONG n = 0;
                    if (SUCCEEDED(en->Next(10000, 1, &o, &n)) && n == 1 && o)
                    {
                        auto get = [o](const wchar_t* prop) {
                            std::wstring r;
                            VARIANT v;
                            VariantInit(&v);
                            if (SUCCEEDED(o->Get(prop, 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                                r = v.bstrVal;
                            VariantClear(&v);
                            return r;
                        };
                        caption = OneLine(get(L"Caption"));
                        version = OneLine(get(L"Version"));
                        build   = OneLine(get(L"BuildNumber"));
                        o->Release();
                    }
                    en->Release();
                }
                SysFreeString(lang);
                SysFreeString(query);
                svc->Release();
            }
            SysFreeString(ns);
            loc->Release();
        }
        if (SUCCEEDED(init)) CoUninitialize();
    }

    std::wstring BuildOsInfo()
    {
        std::wstring caption, version, build;
        ReadWmiOs(caption, version, build);
        // Optional extras (present since Windows 10 20H2 / always): the
        // feature-update name ("24H2") and the update revision (UBR).
        constexpr wchar_t kCv[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
        std::wstring display;
        wchar_t buf[64]{};
        DWORD cb = sizeof(buf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, kCv, L"DisplayVersion", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                         nullptr, buf, &cb) == ERROR_SUCCESS)
            display = OneLine(buf);
        std::wstring ubr;
        DWORD ubrValue = 0;
        cb = sizeof(ubrValue);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, kCv, L"UBR", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
                         nullptr, &ubrValue, &cb) == ERROR_SUCCESS)
            ubr = std::to_wstring(ubrValue);

        std::wstring info;
        auto add = [&info](const wchar_t* k, std::wstring const& v) {
            if (!v.empty()) info += std::wstring(k) + L"=" + v.substr(0, 200) + L"\n";
        };
        add(L"name", caption);
        add(L"version", version);
        add(L"build", build);
        add(L"ubr", ubr);
        add(L"displayVersion", display);
        Log(L"os info: %s / %s / %s", caption.c_str(), build.c_str(), display.c_str());
        return info;
    }

    // Does a "key=value" HostInfo text list `feature` in its "features" line?
    bool HostAsks(std::wstring const& hostInfo, const wchar_t* feature)
    {
        size_t pos = 0;
        while (pos <= hostInfo.size())
        {
            size_t eol = hostInfo.find(L'\n', pos);
            std::wstring line = hostInfo.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
            pos = (eol == std::wstring::npos) ? hostInfo.size() + 1 : eol + 1;
            if (line.rfind(L"features=", 0) != 0) continue;
            std::wstring list = L"," + line.substr(9) + L",";
            list.erase(std::remove(list.begin(), list.end(), L' '), list.end());
            return list.find(L"," + std::wstring(feature) + L",") != std::wstring::npos;
        }
        return false;
    }

    void SendToHost(std::wstring const& text)
    {
        std::lock_guard<std::mutex> lk(g_sockLock);
        if (g_sock == INVALID_SOCKET) return;
        if (!SendText(g_sock, MsgType::ClipText, text))
            shutdown(g_sock, SD_BOTH);   // the reader thread notices, closes and reconnects
    }

    // Network thread: connect, say hello, read frames; reconnect on failure.
    void NetworkLoop()
    {
        while (!g_stop)
        {
            SOCKET s = socket(kAfHyperV, SOCK_STREAM, kHvProtocolRaw);
            if (s == INVALID_SOCKET) { Sleep(5000); continue; }
            SockAddrHv addr{};
            addr.Family = kAfHyperV;
            addr.VmId = g_loopback ? kGuidLoopback : kGuidParent;
            addr.ServiceId = kServiceId;
            if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
            {
                closesocket(s);
                Sleep(3000);
                continue;
            }
            Log(L"connected to the host");
            {
                std::lock_guard<std::mutex> lk(g_sockLock);
                g_sock = s;
                SendText(s, MsgType::Hello, kAgentVersion);
            }
            // Offer our current clipboard once (the host decides what to do).
            if (g_wnd) PostMessageW(g_wnd, WM_CLIPBOARDUPDATE, 0, 0);

            MsgType type{};
            std::vector<uint8_t> payload;
            while (!g_stop && RecvFrame(s, type, payload))
            {
                if (type == MsgType::ClipText)
                {
                    std::wstring text;
                    if (!PayloadToText(payload, text)) break;
                    if (InRemoteSession()) continue;   // RDP handles it
                    auto* heap = new std::wstring(std::move(text));
                    if (!g_wnd || !PostMessageW(g_wnd, WM_APP_SET_CLIPBOARD, 0, reinterpret_cast<LPARAM>(heap)))
                        delete heap;
                }
                else if (type == MsgType::Ping)
                {
                    std::lock_guard<std::mutex> lk(g_sockLock);
                    if (g_sock != INVALID_SOCKET) SendFrame(g_sock, MsgType::Ping, nullptr, 0);
                }
                else if (type == MsgType::HostInfo)
                {
                    std::wstring hostInfo;
                    if (payload.size() > kMaxInfoPayload || !PayloadToText(payload, hostInfo)) break;
                    if (HostAsks(hostInfo, kFeatureOsInfo))
                    {
                        std::wstring info = BuildOsInfo();   // outside the lock: WMI can take a moment
                        std::lock_guard<std::mutex> lk(g_sockLock);
                        if (g_sock != INVALID_SOCKET && !info.empty()) SendText(g_sock, MsgType::OsInfo, info);
                    }
                }
                // Any other type (a newer host's feature): ignored, never a reason to disconnect.
            }
            {
                std::lock_guard<std::mutex> lk(g_sockLock);
                if (g_sock == s) g_sock = INVALID_SOCKET;
            }
            closesocket(s);
            Log(L"disconnected");
            Sleep(2000);
        }
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_CLIPBOARDUPDATE:
        {
            if (InRemoteSession()) return 0;
            if (GetClipboardSequenceNumber() == g_ownSeq) return 0;   // our own write
            std::wstring text;
            if (!GetClipboardText(hwnd, text)) return 0;
            if (text.empty() || text == g_lastFromHost || text == g_lastSent) return 0;
            g_lastSent = text;
            SendToHost(text);
            return 0;
        }
        case WM_APP_SET_CLIPBOARD:
        {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
            std::wstring current;
            GetClipboardText(hwnd, current);
            if (current == *text) { g_lastFromHost = *text; return 0; }
            if (SetClipboardText(hwnd, *text))
            {
                g_ownSeq = GetClipboardSequenceNumber();
                g_lastFromHost = *text;
                g_lastSent.clear();
            }
            return 0;
        }
        case WM_DESTROY:
            RemoveClipboardFormatListener(hwnd);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    int RunAgent()
    {
        // One agent per session.
        HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\HyprVGuestAgent");
        if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;

        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

        WNDCLASSW wc{};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyprVGuestAgent";
        RegisterClassW(&wc);
        g_wnd = CreateWindowExW(0, wc.lpszClassName, L"HyprV Guest Agent", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        if (!g_wnd || !AddClipboardFormatListener(g_wnd)) return 1;

        std::thread net(NetworkLoop);
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        g_stop = true;
        {
            std::lock_guard<std::mutex> lk(g_sockLock);
            if (g_sock != INVALID_SOCKET) shutdown(g_sock, SD_BOTH);   // the network thread closes it
        }
        net.detach();
        WSACleanup();
        return 0;
    }

    // ---- install / uninstall ----------------------------------------------

    std::wstring SelfPath()
    {
        wchar_t buf[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        return buf;
    }

    std::wstring InstallDir()
    {
        PWSTR pf = nullptr;
        std::wstring dir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)))
            dir = std::wstring(pf) + L"\\" + kProductName;
        CoTaskMemFree(pf);
        return dir;
    }

    bool IsElevated()
    {
        HANDLE tok = nullptr;
        TOKEN_ELEVATION e{};
        DWORD n = 0;
        bool r = false;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        {
            if (GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n)) r = e.TokenIsElevated != 0;
            CloseHandle(tok);
        }
        return r;
    }

    DWORD g_startError = 0;   // why RunElevated could not start the elevated copy

    // Re-run this exe elevated with `args` and wait. Returns its exit code (or -1).
    int RunElevated(std::wstring const& args)
    {
        const std::wstring self = SelfPath();
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        sei.lpVerb = L"runas";
        sei.lpFile = self.c_str();
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei) || !sei.hProcess)
        {
            g_startError = GetLastError();
            if (g_startError == 0) g_startError = ERROR_CANCELLED;
            return -1;
        }
        WaitForSingleObject(sei.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
        return static_cast<int>(code);
    }

    // Ends every running agent (all sessions; needs elevation) except us.
    void StopRunningAgents()
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        PROCESSENTRY32W pe{ sizeof(pe) };
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        {
            if (_wcsicmp(pe.szExeFile, kExeName) != 0 || pe.th32ProcessID == GetCurrentProcessId()) continue;
            if (HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID))
            {
                TerminateProcess(p, 0);
                WaitForSingleObject(p, 3000);
                CloseHandle(p);
            }
        }
        CloseHandle(snap);
    }

    void SetRegString(HKEY key, const wchar_t* name, std::wstring const& v)
    {
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
                       static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
    }

    // Why an install step failed, for the message shown to the user.
    std::wstring SystemMessage(DWORD err)
    {
        wchar_t* buf = nullptr;
        std::wstring m;
        if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr, err, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr) && buf)
        {
            m = buf;
            while (!m.empty() && (m.back() == L'\r' || m.back() == L'\n' || m.back() == L' ')) m.pop_back();
        }
        if (buf) LocalFree(buf);
        wchar_t code[32];
        swprintf_s(code, L" (error %lu)", err);
        return m + code;
    }

    std::wstring g_installError;   // set by InstallElevated when it fails

    int InstallFail(int code, std::wstring const& step, DWORD err)
    {
        g_installError = step + L"\n" + SystemMessage(err);
        // Also kept in %TEMP%\HyprV-Guest-Tools-Setup.log (silent installs show nothing).
        wchar_t tmp[MAX_PATH + 1]{};
        if (GetTempPathW(MAX_PATH, tmp))
        {
            HANDLE f = CreateFileW((std::wstring(tmp) + L"HyprV-Guest-Tools-Setup.log").c_str(), FILE_APPEND_DATA,
                                   FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE)
            {
                std::wstring line = L"install failed (" + std::to_wstring(code) + L"): " + g_installError + L"\r\n";
                for (auto& c : line) if (c == L'\n' && &c != &line.back()) c = L' ';
                const int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
                std::string u(n, '\0');
                WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), u.data(), n, nullptr, nullptr);
                DWORD w = 0;
                WriteFile(f, u.data(), static_cast<DWORD>(u.size()), &w, nullptr);
                CloseHandle(f);
            }
        }
        return code;
    }

    // Copies the setup over the installed agent. The old agent was just ended, but
    // Windows can keep its file locked for a moment; and if something still holds
    // it, the file is renamed (allowed for a running exe) and removed at the next
    // install or restart.
    bool ReplaceAgentFile(std::wstring const& src, std::wstring const& target, DWORD& err)
    {
        for (int i = 0; i < 20; ++i)
        {
            if (CopyFileW(src.c_str(), target.c_str(), FALSE)) return true;
            err = GetLastError();
            if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED && err != ERROR_LOCK_VIOLATION &&
                err != ERROR_USER_MAPPED_FILE)
                return false;
            Sleep(250);
        }
        wchar_t suffix[32];
        swprintf_s(suffix, L".%lu.old", GetTickCount());
        const std::wstring aside = target + suffix;
        if (!MoveFileExW(target.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            err = GetLastError();
            return false;
        }
        MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        if (CopyFileW(src.c_str(), target.c_str(), FALSE)) return true;
        err = GetLastError();
        MoveFileExW(aside.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);   // put the old one back
        return false;
    }

    // Files set aside by an earlier install (see ReplaceAgentFile).
    void DeleteSetAsideFiles(std::wstring const& dir)
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\" + kExeName + L".*.old").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do { DeleteFileW((dir + L"\\" + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    int InstallElevated()
    {
        const std::wstring dir = InstallDir();
        if (dir.empty()) return InstallFail(2, L"Could not find the Program Files folder.", ERROR_PATH_NOT_FOUND);
        const std::wstring target = dir + L"\\" + kExeName;
        StopRunningAgents();
        const int mk = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        if (mk != ERROR_SUCCESS && mk != ERROR_ALREADY_EXISTS && mk != ERROR_FILE_EXISTS)
            return InstallFail(2, L"Could not create the folder " + dir + L".", static_cast<DWORD>(mk));
        DeleteSetAsideFiles(dir);
        DWORD err = 0;
        if (_wcsicmp(SelfPath().c_str(), target.c_str()) != 0 && !ReplaceAgentFile(SelfPath(), target, err))
            return InstallFail(3, L"Could not copy the agent to " + target + L".", err);
        HKEY run = nullptr;
        LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
                                     KEY_SET_VALUE, nullptr, &run, nullptr);
        if (st != ERROR_SUCCESS)
            return InstallFail(4, L"Could not register the agent to start at sign-in.", static_cast<DWORD>(st));
        SetRegString(run, kRunValue, L"\"" + target + L"\"");
        RegCloseKey(run);
        HKEY un = nullptr;
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &un, nullptr) == ERROR_SUCCESS)
        {
            SetRegString(un, L"DisplayName", kProductName);
            SetRegString(un, L"DisplayVersion", kAgentVersion);
            SetRegString(un, L"Publisher", L"HyprV Hardnd");
            SetRegString(un, L"DisplayIcon", target);
            SetRegString(un, L"UninstallString", L"\"" + target + L"\" --uninstall");
            DWORD one = 1;
            RegSetValueExW(un, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
            RegSetValueExW(un, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
            RegCloseKey(un);
        }
        return 0;
    }

    int UninstallElevated()
    {
        StopRunningAgents();
        HKEY run = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                          KEY_SET_VALUE, &run) == ERROR_SUCCESS)
        {
            RegDeleteValueW(run, kRunValue);
            RegCloseKey(run);
        }
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, kUninstallKey);
        // The exe may be this very process: delete the folder once we've exited.
        const std::wstring dir = InstallDir();
        if (!dir.empty())
        {
            wchar_t sys[MAX_PATH]{};
            GetSystemDirectoryW(sys, MAX_PATH);
            std::wstring cmd = L"\"" + std::wstring(sys) + L"\\cmd.exe\" /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";
            STARTUPINFOW si{ sizeof(si) };
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
        return 0;
    }

    void StartInstalledAgent()
    {
        std::wstring exe = InstallDir() + L"\\" + kExeName;
        std::wstring cmd = L"\"" + exe + L"\"";
        STARTUPINFOW si{ sizeof(si) };
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

static int AgentMain(std::wstring const& args)
{
    const bool quiet = args.find(L"--quiet") != std::wstring::npos;
    if (args.find(L"--install-elevated") != std::wstring::npos)
    {
        // The elevated half reports its own failure: it knows the step and the reason.
        const int r = InstallElevated();
        if (r != 0 && !quiet)
            MessageBoxW(nullptr, (L"Installation failed.\n\n" + g_installError).c_str(), kProductName, MB_ICONWARNING);
        return r;
    }
    if (args.find(L"--uninstall-elevated") != std::wstring::npos) return UninstallElevated();
    if (args.find(L"--install") != std::wstring::npos)
    {
        const bool elevated = IsElevated();
        const int r = elevated ? InstallElevated()
                               : RunElevated(quiet ? L"--install-elevated --quiet" : L"--install-elevated");
        const DWORD startErr = g_startError;
        if (r == 0)
        {
            StartInstalledAgent();   // in this (non-elevated) user session
            if (!quiet)
                MessageBoxW(nullptr,
                    L"HyprV Guest Tools is installed and running.\n\n"
                    L"The clipboard is now shared with HyprV Hardnd on the host (text). "
                    L"It starts automatically at every sign-in.",
                    kProductName, MB_ICONINFORMATION);
        }
        else if (!quiet && r == -1)
            MessageBoxW(nullptr, startErr == ERROR_CANCELLED
                            ? L"Installation cancelled: administrator rights are needed to install HyprV Guest Tools."
                            : (L"Installation failed: the setup could not start with administrator rights.\n\n" +
                               SystemMessage(startErr)).c_str(),
                        kProductName, MB_ICONWARNING);
        else if (!quiet && elevated)
            MessageBoxW(nullptr, (L"Installation failed.\n\n" + g_installError).c_str(), kProductName, MB_ICONWARNING);
        return r;
    }
    if (args.find(L"--uninstall") != std::wstring::npos)
    {
        const int r = IsElevated() ? UninstallElevated() : RunElevated(L"--uninstall-elevated");
        if (!quiet)
            MessageBoxW(nullptr, r == 0 ? L"HyprV Guest Tools has been removed." : L"Removal failed or was cancelled.",
                        kProductName, r == 0 ? MB_ICONINFORMATION : MB_ICONWARNING);
        return r;
    }
    g_loopback = args.find(L"--loopback") != std::wstring::npos;
    // Launched from the guest tools disc without arguments: install.
    if (!g_loopback)
    {
        const std::wstring self = SelfPath();
        const std::wstring installed = InstallDir() + L"\\" + kExeName;
        if (_wcsicmp(self.c_str(), installed.c_str()) != 0 && self.find(L"Setup") != std::wstring::npos)
            return AgentMain(L"--install");
    }
    return RunAgent();
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdLine, int)
{
    return AgentMain(cmdLine ? cmdLine : L"");
}
