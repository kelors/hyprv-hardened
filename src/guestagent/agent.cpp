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
#include <tlhelp32.h>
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

using namespace hyprv::guest;

namespace
{
    constexpr wchar_t kAgentVersion[] = L"1.0";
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

    void SendToHost(std::wstring const& text)
    {
        std::lock_guard<std::mutex> lk(g_sockLock);
        if (g_sock == INVALID_SOCKET) return;
        if (!SendText(g_sock, MsgType::ClipText, text))
        {
            closesocket(g_sock);   // the reader thread notices and reconnects
            g_sock = INVALID_SOCKET;
        }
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
                // Hello from the host is not expected; ignore other types.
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
            if (g_sock != INVALID_SOCKET) { shutdown(g_sock, SD_BOTH); closesocket(g_sock); g_sock = INVALID_SOCKET; }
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
        if (!ShellExecuteExW(&sei) || !sei.hProcess) return -1;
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

    int InstallElevated()
    {
        const std::wstring dir = InstallDir();
        if (dir.empty()) return 2;
        const std::wstring target = dir + L"\\" + kExeName;
        StopRunningAgents();
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        if (_wcsicmp(SelfPath().c_str(), target.c_str()) != 0 && !CopyFileW(SelfPath().c_str(), target.c_str(), FALSE))
            return 3;
        HKEY run = nullptr;
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
                            KEY_SET_VALUE, nullptr, &run, nullptr) != ERROR_SUCCESS) return 4;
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
    if (args.find(L"--install-elevated") != std::wstring::npos) return InstallElevated();
    if (args.find(L"--uninstall-elevated") != std::wstring::npos) return UninstallElevated();
    if (args.find(L"--install") != std::wstring::npos)
    {
        const int r = IsElevated() ? InstallElevated() : RunElevated(L"--install-elevated");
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
        else if (!quiet)
            MessageBoxW(nullptr, L"Installation failed or was cancelled.", kProductName, MB_ICONWARNING);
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
