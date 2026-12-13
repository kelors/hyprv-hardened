// HyprV Hardnd CI - HyprV guest tools over a real Hyper-V socket (loopback).
//
// The runner has no VM with an operating system, so each side is tested
// against a raw peer written here, on HV_GUID_LOOPBACK:
//   A. the real guest agent (hyprv-guest-agent.exe --loopback) vs a raw host
//   B. the real host bridge (GuestBridge.cpp, as linked in the app) vs a raw agent
// Usage: guest_channel_test.exe <path to hyprv-guest-agent.exe>
#include "GuestChannel.h"   // winsock2.h + windows.h first
#include <initguid.h>         // define the HV_GUID_* constants of hvsocket.h here
#include <hvsocket.h>
#include "GuestBridge.h"
#include "PureHelpers.h"

#include <atomic>
#include <cstdio>
#include <string>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")

using namespace hyprv::guest;
namespace hg = hyprv::app::guest;

static int g_fail = 0;
#define CHECK(c, what) do { if (c) std::printf("  ok: %s\n", what); else { std::printf("  FAIL: %s\n", what); ++g_fail; } } while (0)

static HWND g_wnd;

static std::wstring Clip()
{
    std::wstring t;
    GetClipboardText(g_wnd, t);
    return t;
}

static bool WaitClip(std::wstring const& expected, int ms)
{
    for (int i = 0; i < ms / 100; ++i) { if (Clip() == expected) return true; Sleep(100); }
    return false;
}

static SOCKET ListenLoopbackRaw()
{
    SOCKET l = socket(kAfHyperV, SOCK_STREAM, kHvProtocolRaw);
    SockAddrHv a{};
    a.Family = kAfHyperV;
    a.VmId = kGuidWildcard;
    a.ServiceId = kServiceId;
    if (l == INVALID_SOCKET || bind(l, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(l, 4) != 0)
    {
        std::printf("  raw listen failed: %d\n", WSAGetLastError());
        if (l != INVALID_SOCKET) closesocket(l);
        return INVALID_SOCKET;
    }
    return l;
}

static SOCKET AcceptWithin(SOCKET l, int ms)
{
    fd_set fs;
    FD_ZERO(&fs);
    FD_SET(l, &fs);
    timeval tv{ ms / 1000, (ms % 1000) * 1000 };
    if (select(0, &fs, nullptr, nullptr, &tv) <= 0) return INVALID_SOCKET;
    return accept(l, nullptr, nullptr);
}

static SOCKET ConnectLoopbackRaw()
{
    SOCKET s = socket(kAfHyperV, SOCK_STREAM, kHvProtocolRaw);
    SockAddrHv a{};
    a.Family = kAfHyperV;
    a.VmId = kGuidLoopback;
    a.ServiceId = kServiceId;
    if (s == INVALID_SOCKET || connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0)
    {
        if (s != INVALID_SOCKET) closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

static bool Readable(SOCKET s, int ms)
{
    fd_set fs;
    FD_ZERO(&fs);
    FD_SET(s, &fs);
    timeval tv{ ms / 1000, (ms % 1000) * 1000 };
    return select(0, &fs, nullptr, nullptr, &tv) > 0;
}

static bool RecvText(SOCKET s, std::wstring& out, MsgType want = MsgType::ClipText, int ms = 10000)
{
    if (!Readable(s, ms)) return false;
    MsgType t{};
    std::vector<uint8_t> p;
    if (!RecvFrame(s, t, p) || t != want) return false;
    return PayloadToText(p, out);
}

// Like RecvText, but skips frames of other types until `want` arrives or time runs out.
static bool RecvTyped(SOCKET s, std::wstring& out, MsgType want, int ms)
{
    const ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end)
    {
        if (!Readable(s, static_cast<int>(end - GetTickCount64()))) return false;
        MsgType t{};
        std::vector<uint8_t> p;
        if (!RecvFrame(s, t, p)) return false;
        if (t == want) return PayloadToText(p, out);
    }
    return false;
}

static bool SendRawType(SOCKET s, uint16_t type, std::wstring const& text)
{
    FrameHeader h{ kMagic, kVersion, type, static_cast<uint32_t>(text.size() * sizeof(wchar_t)) };
    return SendAll(s, &h, sizeof(h)) && SendAll(s, text.data(), text.size() * sizeof(wchar_t));
}

static bool PeerClosed(SOCKET s)
{
    if (!Readable(s, 5000)) return false;
    char b;
    return recv(s, &b, 1, 0) <= 0;
}

static std::atomic<bool> g_sharing{ true };

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { std::printf("usage: guest_channel_test <agent exe> | --listen-check <out file>\n"); return 2; }
    // Can this (possibly non-elevated) process listen on the service?
    if (std::wstring(argv[1]) == L"--listen-check" && argc >= 3)
    {
        WSADATA w{};
        WSAStartup(MAKEWORD(2, 2), &w);
        SOCKET t = socket(kAfHyperV, SOCK_STREAM, kHvProtocolRaw);
        int err = t == INVALID_SOCKET ? WSAGetLastError() : 0;
        if (!err)
        {
            SockAddrHv a{};
            a.Family = kAfHyperV;
            a.VmId = kGuidWildcard;
            a.ServiceId = kServiceId;
            if (bind(t, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(t, 4) != 0) err = WSAGetLastError();
        }
        HANDLE tok = nullptr;
        TOKEN_ELEVATION e{};
        DWORD n = 0;
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok);
        GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n);
        FILE* f = nullptr;
        _wfopen_s(&f, argv[2], L"w");
        if (f) { std::fprintf(f, "elevated=%lu listen=%s err=%d\n", e.TokenIsElevated, err ? "FAIL" : "OK", err); std::fclose(f); }
        return err ? 1 : 0;
    }
    std::wstring agentExe = argv[1];
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GuestChannelTest";
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);

    std::printf("Constants vs the Windows SDK (hvsocket.h)\n");
    CHECK(kAfHyperV == AF_HYPERV, "AF_HYPERV");
    CHECK(kHvProtocolRaw == HV_PROTOCOL_RAW, "HV_PROTOCOL_RAW");
    CHECK(IsEqualGUID(kGuidParent, HV_GUID_PARENT), "HV_GUID_PARENT");
    CHECK(IsEqualGUID(kGuidLoopback, HV_GUID_LOOPBACK), "HV_GUID_LOOPBACK");
    CHECK(IsEqualGUID(kGuidWildcard, HV_GUID_WILDCARD), "HV_GUID_WILDCARD");
    CHECK(sizeof(SockAddrHv) == sizeof(SOCKADDR_HV), "SOCKADDR_HV size");

    std::printf("Service registration\n");
    std::wstring err;
    CHECK(hg::GuestBridge::EnsureServiceRegistered(&err), "service id registered on the host");

    // ---------------- Compatibility: an already installed (older) agent ----------------
    // guest_channel_test --old-agent <exe>: the real bridge (this version) with
    // a real agent from an earlier release, which drops the connection on any
    // message type it doesn't know. It must stay connected (no reconnect loop)
    // and simply not be asked for the OS info.
    if (agentExe == L"--old-agent" && argc >= 3)
    {
        const std::wstring oldExe = argv[2];
        std::printf("C. host bridge (this version) vs an older real agent\n");
        static std::atomic<int> connects{ 0 };
        hg::BridgeOptions copt;
        copt.log = [](std::wstring const& m) {
            if (m.find(L"connected: ") != std::wstring::npos && m.find(L"disconnected") == std::wstring::npos) ++connects;
            std::wprintf(L"    log: %s\n", m.c_str());
        };
        copt.sharingEnabled = [](std::wstring const&) { return true; };
        copt.acceptLoopback = true;
        auto& cb = hg::GuestBridge::Instance();
        cb.SetActiveVmOverride(L"loopback");
        CHECK(cb.Start(copt), "bridge listens");
        std::wstring cmdOld = L"\"" + oldExe + L"\" --loopback";
        STARTUPINFOW osi{ sizeof(osi) };
        PROCESS_INFORMATION opi{};
        CHECK(CreateProcessW(oldExe.c_str(), cmdOld.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &osi, &opi) != FALSE,
              "older agent started");
        bool up = false;
        for (int i = 0; i < 40 && !up; ++i) { Sleep(500); up = cb.IsConnected(L"loopback"); }
        CHECK(up, "older agent connected");
        std::wprintf(L"  older agent version: %s\n", cb.AgentVersion(L"loopback").c_str());
        const bool knowsOsInfo = hyprv::pure::AgentAtLeast(cb.AgentVersion(L"loopback"), 1, 1);
        bool stayed = true;
        for (int i = 0; i < 16; ++i) { Sleep(500); if (!cb.IsConnected(L"loopback")) stayed = false; }
        CHECK(stayed && connects.load() == 1, "published agent stays connected (no reconnect loop)");
        if (knowsOsInfo)
            CHECK(!hyprv::pure::InfoValue(cb.GuestOsInfo(L"loopback"), L"name").empty(), "agent 1.1+: OS info received");
        else
            CHECK(cb.GuestOsInfo(L"loopback").empty(), "agent 1.0: not asked for OS info (the panel uses Hyper-V's data)");
        TerminateProcess(opi.hProcess, 0);
        WaitForSingleObject(opi.hProcess, 5000);
        CloseHandle(opi.hProcess);
        CloseHandle(opi.hThread);
        cb.Stop();
        std::printf("%s (%d failure(s))\n", g_fail ? "OLD AGENT TESTS FAILED" : "OLD AGENT TESTS OK", g_fail);
        return g_fail ? 1 : 0;
    }

    // ---------------- A. real agent vs raw host ----------------
    std::printf("A. guest agent (real exe) vs raw host\n");
    SOCKET l = ListenLoopbackRaw();
    CHECK(l != INVALID_SOCKET, "raw host listens");
    std::wstring cmd = L"\"" + agentExe + L"\" --loopback";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(agentExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) != FALSE,
          "agent started");
    SOCKET a = AcceptWithin(l, 20000);
    CHECK(a != INVALID_SOCKET, "agent connected");
    if (a != INVALID_SOCKET)
    {
        std::wstring hello;
        CHECK(RecvText(a, hello, MsgType::Hello) && !hello.empty(), "agent says Hello");
        // The agent may offer its current clipboard right after connecting: drain it.
        { std::wstring x; RecvText(a, x, MsgType::ClipText, 1500); }

        CHECK(hyprv::pure::AgentAtLeast(hello, 1, 1), "agent announces 1.1 or later");
        std::wprintf(L"  agent version: %s\n", hello.c_str());

        // OS identity: only when the host asks for it.
        CHECK(SendText(a, MsgType::HostInfo, L"features=something-else\n"), "host sends HostInfo without osinfo");
        { std::wstring x; CHECK(!RecvTyped(a, x, MsgType::OsInfo, 2500), "agent sends no OS info when not asked"); }
        CHECK(SendText(a, MsgType::HostInfo, L"features=osinfo\n"), "host asks for the OS info");
        std::wstring osInfo;
        CHECK(RecvTyped(a, osInfo, MsgType::OsInfo, 15000), "agent sends its OS info");
        const std::wstring osName = hyprv::pure::InfoValue(osInfo, L"name");
        std::wprintf(L"  OSINFO name='%s' build='%s' ubr='%s' displayVersion='%s'\n", osName.c_str(),
                     hyprv::pure::InfoValue(osInfo, L"build").c_str(), hyprv::pure::InfoValue(osInfo, L"ubr").c_str(),
                     hyprv::pure::InfoValue(osInfo, L"displayVersion").c_str());
        CHECK(osName.find(L"Windows") != std::wstring::npos, "OS name read by WMI inside the guest");
        CHECK(!hyprv::pure::InfoValue(osInfo, L"build").empty(), "OS build read inside the guest");

        // A message type from a newer host must not break the connection.
        CHECK(SendRawType(a, 77, L"from the future"), "host sends an unknown message type");

        const std::wstring fromHost = L"FROM-HOST éè ✓ " + std::to_wstring(GetTickCount());
        CHECK(SendText(a, MsgType::ClipText, fromHost), "host sends text");
        CHECK(WaitClip(fromHost, 5000), "agent put the host text in the clipboard (accents and symbols kept, still connected after the unknown type)");

        const std::wstring fromGuest = L"FROM-GUEST " + std::to_wstring(GetTickCount());
        SetClipboardText(g_wnd, fromGuest);
        std::wstring got;
        CHECK(RecvText(a, got) && got == fromGuest, "agent sends a new clipboard text to the host");

        // Malformed frame: the agent must drop the connection and reconnect.
        const char junk[16] = { 'X', 'X', 'X', 'X' };
        SendAll(a, junk, sizeof(junk));
        CHECK(PeerClosed(a), "agent drops a connection that sends garbage");
        closesocket(a);
        SOCKET a2 = AcceptWithin(l, 15000);
        CHECK(a2 != INVALID_SOCKET, "agent reconnects afterwards");
        if (a2 != INVALID_SOCKET)
        {
            std::wstring h2;
            CHECK(RecvText(a2, h2, MsgType::Hello), "Hello again after reconnecting");
            // Oversized declared length: dropped too.
            FrameHeader big{ kMagic, kVersion, 2, kMaxPayload + 1 };
            SendAll(a2, &big, sizeof(big));
            CHECK(PeerClosed(a2), "agent drops an oversized frame");
            closesocket(a2);
        }
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    closesocket(l);
    Sleep(500);

    // ---------------- B. real bridge vs raw agent ----------------
    std::printf("B. host bridge (app code) vs raw agent\n");
    hg::BridgeOptions opt;
    opt.log = [](std::wstring const& m) { std::wprintf(L"    log: %s\n", m.c_str()); };
    opt.sharingEnabled = [](std::wstring const&) { return g_sharing.load(); };
    opt.acceptLoopback = true;
    auto& bridge = hg::GuestBridge::Instance();
    bridge.SetActiveVmOverride(L"loopback");
    CHECK(bridge.Start(opt), "bridge listens");

    const std::wstring hostClip = L"HOST-CLIP " + std::to_wstring(GetTickCount());
    SetClipboardText(g_wnd, hostClip);
    Sleep(500);

    // A client that doesn't start with Hello is rejected.
    SOCKET bad = ConnectLoopbackRaw();
    CHECK(bad != INVALID_SOCKET, "raw client connects");
    if (bad != INVALID_SOCKET)
    {
        SendText(bad, MsgType::ClipText, L"no hello");
        CHECK(PeerClosed(bad), "bridge rejects a client without Hello");
        closesocket(bad);
    }

    SOCKET c = ConnectLoopbackRaw();
    CHECK(c != INVALID_SOCKET, "raw agent connects");
    if (c != INVALID_SOCKET)
    {
        SendText(c, MsgType::Hello, L"test");
        std::wstring got;
        CHECK(RecvText(c, got) && got == hostClip, "bridge sends the host clipboard to the VM in use on connect");
        CHECK(bridge.IsConnected(L"loopback"), "bridge reports the agent as connected");

        const std::wstring hostClip2 = L"HOST-CLIP-2 " + std::to_wstring(GetTickCount());
        SetClipboardText(g_wnd, hostClip2);
        CHECK(RecvText(c, got) && got == hostClip2, "a new host copy is sent to the VM in use");

        const std::wstring guestClip = L"GUEST-CLIP " + std::to_wstring(GetTickCount());
        SendText(c, MsgType::ClipText, guestClip);
        CHECK(WaitClip(guestClip, 5000), "text from the VM in use reaches the host clipboard");

        bridge.SetActiveVmOverride(L"another-vm");
        Sleep(500);
        SendText(c, MsgType::ClipText, L"MUST-BE-IGNORED-1");
        Sleep(1500);
        CHECK(Clip() == guestClip, "text from a VM that isn't in use is ignored");
        const std::wstring hostClip3 = L"HOST-CLIP-3 " + std::to_wstring(GetTickCount());
        SetClipboardText(g_wnd, hostClip3);
        CHECK(!RecvText(c, got, MsgType::ClipText, 2000), "the host clipboard isn't sent to a VM that isn't in use");
        closesocket(c);

        // Sharing turned off for the VM: nothing either way.
        bridge.SetActiveVmOverride(L"loopback");
        g_sharing = false;
        SOCKET c2 = ConnectLoopbackRaw();
        if (c2 != INVALID_SOCKET)
        {
            SendText(c2, MsgType::Hello, L"test");
            CHECK(!RecvText(c2, got, MsgType::ClipText, 2000), "sharing off: host clipboard not sent");
            SendText(c2, MsgType::ClipText, L"MUST-BE-IGNORED-2");
            Sleep(1500);
            CHECK(Clip() == hostClip3, "sharing off: VM text ignored");
            // Oversized frame from the "VM": connection dropped.
            FrameHeader big{ kMagic, kVersion, 2, kMaxPayload + 1 };
            SendAll(c2, &big, sizeof(big));
            CHECK(PeerClosed(c2), "bridge drops an oversized frame");
            closesocket(c2);
        }
        else CHECK(false, "raw agent reconnects");
    }
    // An agent 1.1+ is asked for its OS info; unknown types are ignored.
    {
        bridge.SetActiveVmOverride(L"loopback");
        g_sharing = true;
        SOCKET c3 = ConnectLoopbackRaw();
        CHECK(c3 != INVALID_SOCKET, "raw agent 1.1 connects");
        if (c3 != INVALID_SOCKET)
        {
            SendText(c3, MsgType::Hello, L"1.1");
            std::wstring hostInfo;
            CHECK(RecvTyped(c3, hostInfo, MsgType::HostInfo, 5000) &&
                  hyprv::pure::ListHas(hyprv::pure::InfoValue(hostInfo, L"features"), kFeatureOsInfo),
                  "bridge asks an agent 1.1 for its OS info");
            SendText(c3, MsgType::OsInfo, L"name=Test OS 99 Pro\nbuild=12345\nfuture=ignored\n");
            Sleep(1000);
            CHECK(hyprv::pure::InfoValue(bridge.GuestOsInfo(L"loopback"), L"name") == L"Test OS 99 Pro",
                  "bridge keeps the OS info for the VM");
            SendRawType(c3, 77, L"from the future");
            Sleep(1000);
            CHECK(bridge.IsConnected(L"loopback"), "bridge ignores an unknown message type (still connected)");
            const std::wstring guestClip4 = L"GUEST-CLIP-4 " + std::to_wstring(GetTickCount());
            SendText(c3, MsgType::ClipText, guestClip4);
            CHECK(WaitClip(guestClip4, 5000), "clipboard still works after the unknown type");
            closesocket(c3);
            Sleep(1000);
            CHECK(bridge.GuestOsInfo(L"loopback").empty(), "OS info dropped when the agent disconnects");
        }
    }
    bridge.Stop();

    std::printf("%s (%d failure(s))\n", g_fail ? "GUEST CHANNEL TESTS FAILED" : "GUEST CHANNEL TESTS OK", g_fail);
    return g_fail ? 1 : 0;
}
