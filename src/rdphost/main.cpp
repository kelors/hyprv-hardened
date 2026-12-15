// hyprv-rdphost: out-of-process host for the MsTscAx.MsTscAx.9 ActiveX control.
//
// Spawned by hyprv.exe with `--pipe=<guid>`. Connects to that pipe, completes the
// Hello handshake, creates the frameless top-level window + ATL ActiveX host,
// sends HwndReady so the parent can SetParent + AttachThreadInput, then dispatches
// inbound IPC commands (Connect/Disconnect/Resize/UpdateSessionDisplaySettings/...)
// to the RdpHost helper that wraps the ActiveX.

#include <windows.h>
#include <atlbase.h>
#include <atlcom.h>
#include <atlhost.h>

#include <ole2.h>   // OleInitialize (clipboard redirection)
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

#include "RdpIpc.h"
#include "IpcClient.h"
#include "RdpHost.h"

// rdphost logging now travels back to the parent over IPC so we end up with
// one unified hyprv.log instead of two separate files. The parent prefixes
// each line with "[rdphost pid=N]" before writing.
//
// Set g_ipcLogger after the IPC handshake completes — anything that logs
// before that (or after Stop()) falls back to OutputDebugStringW so dev-
// build diagnostics aren't lost. Concurrency: Send() inside IpcClient is
// already mutex-protected, but we still guard the format buffer with our
// own lock so two threads can't interleave wide → utf8 conversion buffers.
static hyprv::rdphost::IpcClient* g_ipcLogger = nullptr;
static std::mutex                 g_logMutex;
void HyprvLog(const wchar_t* fmt, ...)
{
    std::lock_guard<std::mutex> lk(g_logMutex);
    wchar_t buf[1024];
    va_list ap; va_start(ap, fmt);
    int wlen = _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (wlen <= 0) return;

    if (g_ipcLogger)
    {
        // UTF-16 → UTF-8 for the wire — keeps payload bytes small and matches
        // the rest of our string traffic.
        int nb = WideCharToMultiByte(CP_UTF8, 0, buf, wlen,
                                     nullptr, 0, nullptr, nullptr);
        if (nb <= 0) return;
        std::vector<uint8_t> payload(sizeof(hyprv::ipc::LogLine) + nb);
        auto* hdr = reinterpret_cast<hyprv::ipc::LogLine*>(payload.data());
        hdr->level    = 1;   // info — we don't categorize yet
        hdr->byteLen  = static_cast<uint32_t>(nb);
        WideCharToMultiByte(CP_UTF8, 0, buf, wlen,
            reinterpret_cast<char*>(payload.data() + sizeof(hyprv::ipc::LogLine)),
            nb, nullptr, nullptr);
        g_ipcLogger->Send(hyprv::ipc::C2P::LogLine,
            payload.data(), static_cast<uint32_t>(payload.size()));
    }
    else
    {
        // Pre-handshake / post-disconnect — debugger gets the message via
        // OutputDebugString, the user's hyprv.log gets nothing for this
        // window. The window is tiny (a few startup lines only).
        OutputDebugStringW(buf);
        OutputDebugStringW(L"\n");
    }
}

// Static-linked ATL needs a module instance for AtlAxWinInit() to work.
class CHyprvRdphostModule : public ATL::CAtlExeModuleT<CHyprvRdphostModule> {};
static CHyprvRdphostModule _AtlModule;

using hyprv::rdphost::IpcClient;
using hyprv::rdphost::IpcMessage;
using hyprv::rdphost::RdpHost;
namespace ipc = hyprv::ipc;

namespace
{
    // Private window messages used to marshal IPC events onto the UI thread.
    constexpr UINT WM_HYPRV_IPC_RECEIVED      = WM_USER + 100;
    constexpr UINT WM_HYPRV_PIPE_DISCONNECTED = WM_USER + 101;

    HWND     g_top  = nullptr;
    RdpHost* g_host = nullptr;

    // Hardening: received IPC messages are queued here and the window
    // message only says "queue non-empty". Previously the message's WPARAM
    // carried a raw IpcMessage* that the handler deleted, so any process on
    // the desktop could post WM_USER+100 with an arbitrary pointer and make
    // us free it.
    std::mutex                               g_ipcQueueLock;
    std::deque<std::unique_ptr<IpcMessage>>  g_ipcQueue;

    // Decode the trailing UTF-8 server/domain/username bytes that follow an
    // RdpOptions payload (in that order). username is v3 — absent (userByteLen=0)
    // for VM-console connections, present for generic Remote Host connections.
    void ExtractRdpStrings(const ipc::RdpOptions& opt, const uint8_t* extra, size_t extraLen,
                           std::string& outServer, std::string& outDomain, std::string& outUser)
    {
        const auto need = static_cast<size_t>(opt.serverByteLen) + opt.domainByteLen
                        + opt.userByteLen;
        if (need > extraLen) return;
        outServer.assign(reinterpret_cast<const char*>(extra), opt.serverByteLen);
        outDomain.assign(reinterpret_cast<const char*>(extra + opt.serverByteLen),
                         opt.domainByteLen);
        outUser.assign(reinterpret_cast<const char*>(
            extra + opt.serverByteLen + opt.domainByteLen), opt.userByteLen);
    }

    void DispatchIpcMessage(IpcMessage& msg)
    {
        if (!g_host) return;
        const auto* payload = msg.payload.data();
        const auto  size    = msg.payload.size();

        switch (static_cast<ipc::P2C>(msg.header.type))
        {
        case ipc::P2C::Connect:
        {
            if (size < sizeof(ipc::Connect)) break;
            ipc::Connect cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            std::string server, domain, user;
            ExtractRdpStrings(cmd.options, payload + sizeof(cmd), size - sizeof(cmd),
                              server, domain, user);
            g_host->OnConnect(cmd, server, domain, user);
            break;
        }
        case ipc::P2C::ConnectLocalVm:
        {
            if (size < sizeof(ipc::ConnectLocalVm)) break;
            ipc::ConnectLocalVm cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            std::string server, domain, user;
            ExtractRdpStrings(cmd.options, payload + sizeof(cmd), size - sizeof(cmd),
                              server, domain, user);
            g_host->OnConnectLocalVm(cmd, server, domain);
            break;
        }
        case ipc::P2C::Disconnect:
            g_host->OnDisconnect();
            break;
        case ipc::P2C::Shutdown:
            PostQuitMessage(0);
            break;
        case ipc::P2C::UpdateSessionDisplaySettings:
        {
            if (size < sizeof(ipc::UpdateSessionDisplaySettings)) break;
            ipc::UpdateSessionDisplaySettings cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            g_host->OnUpdateSessionDisplaySettings(cmd);
            break;
        }
        case ipc::P2C::SetEnhanced:
        {
            if (size < sizeof(ipc::SetEnhanced)) break;
            ipc::SetEnhanced cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            g_host->OnSetEnhanced(cmd.enabled != 0);
            break;
        }
        case ipc::P2C::SendCtrlAltDel:
            g_host->OnSendCtrlAltDel();
            break;
        case ipc::P2C::Resize:
            // No-op when in enhanced session — parent will also send
            // UpdateSessionDisplaySettings. For non-enhanced sessions this is just
            // a hint; the AtlAxWin gets resized by WndProc's WM_SIZE handler anyway.
            break;
        case ipc::P2C::SetSmartSizing:
        {
            if (size < sizeof(ipc::SetSmartSizing)) break;
            ipc::SetSmartSizing cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            g_host->OnSetSmartSizing(cmd.enabled != 0);
            break;
        }
        case ipc::P2C::SetFullScreen:
        {
            if (size < sizeof(ipc::SetFullScreen)) break;
            ipc::SetFullScreen cmd{};
            memcpy(&cmd, payload, sizeof(cmd));
            std::wstring title;
            if (cmd.titleByteLen && cmd.titleByteLen <= size - sizeof(cmd) && cmd.titleByteLen < 4096)
            {
                const char* t = reinterpret_cast<const char*>(payload + sizeof(cmd));
                const int n = MultiByteToWideChar(CP_UTF8, 0, t, static_cast<int>(cmd.titleByteLen), nullptr, 0);
                if (n > 0)
                {
                    title.resize(static_cast<size_t>(n));
                    MultiByteToWideChar(CP_UTF8, 0, t, static_cast<int>(cmd.titleByteLen), title.data(), n);
                }
            }
            g_host->OnSetFullScreen(cmd.enabled != 0, title);
            break;
        }
        case ipc::P2C::TypeText:
            // Parent handles TypeText directly via WMI (IMsvm_Keyboard). The control
            // doesn't expose a string-input API, and we don't pull WMI into rdphost.
            break;
        default:
            break;
        }
    }

    LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
    {
        switch (m)
        {
        case WM_SIZE:
        {
            const int newW = LOWORD(l);
            const int newH = HIWORD(l);
            HWND ax = GetWindow(h, GW_CHILD);
            HyprvLog(L"[wnd] WM_SIZE popup=%dx%d ax=%p", newW, newH, ax);
            if (ax)
            {
                MoveWindow(ax, 0, 0, newW, newH, TRUE);
                RECT axr{};
                GetWindowRect(ax, &axr);
                HyprvLog(L"[wnd]   AtlAxWin moved -> %dx%d (rect %d,%d-%d,%d)",
                    newW, newH, axr.left, axr.top, axr.right, axr.bottom);
            }
            return 0;
        }

        case WM_SETFOCUS:
            if (HWND ax = GetWindow(h, GW_CHILD)) SetFocus(ax);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_ACTIVATE;

        case WM_HYPRV_IPC_RECEIVED:
        {
            // Drain the queue; WPARAM/LPARAM are ignored (see g_ipcQueue).
            for (;;)
            {
                std::unique_ptr<IpcMessage> msg;
                {
                    std::lock_guard<std::mutex> lk(g_ipcQueueLock);
                    if (g_ipcQueue.empty()) break;
                    msg = std::move(g_ipcQueue.front());
                    g_ipcQueue.pop_front();
                }
                DispatchIpcMessage(*msg);
            }
            return 0;
        }

        case WM_HYPRV_PIPE_DISCONNECTED:
            HyprvLog(L"[main] WM_HYPRV_PIPE_DISCONNECTED — PostQuitMessage(1)");
            PostQuitMessage(1);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

    std::wstring ParsePipeArg(PCWSTR cmdLine)
    {
        if (!cmdLine) return {};
        std::wstring s = cmdLine;
        const auto p = s.find(L"--pipe=");
        if (p == std::wstring::npos) return {};
        const auto start = p + 7;
        const auto end = s.find(L' ', start);
        return (end == std::wstring::npos) ? s.substr(start) : s.substr(start, end - start);
    }
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR cmdLine, int)
{
    // No local log file — logging is forwarded over IPC to the parent's
    // unified hyprv.log after the handshake completes (set g_ipcLogger
    // below). Pre-handshake messages route to OutputDebugString.
    HyprvLog(L"[main] pid=%lu starting", GetCurrentProcessId());

    // HyprV Hardnd: OleInitialize, not just CoInitializeEx(STA). mstscax's
    // clipboard redirection uses the OLE clipboard (OleSetClipboard /
    // OleGetClipboard), which returns CO_E_NOTINITIALIZED on a thread that
    // only called CoInitializeEx — copy/paste between the host and the VM
    // then fails in both directions. Microsoft: "Applications that use the
    // following functionality must call OleInitialize: Clipboard, Drag and
    // Drop, OLE, In-place activation". WinForms/WPF hosts of mstscax (e.g.
    // VMPlex) get this for free; this plain Win32 host has to do it itself.
    // OleInitialize also makes the thread a single-threaded apartment.
    {
        const HRESULT oleHr = OleInitialize(nullptr);
        HyprvLog(L"[main] OleInitialize hr=0x%08lx", oleHr);
        if (FAILED(oleHr)) return 1;
    }
    if (!AtlAxWinInit()) return 2;

    const auto pipeId = ParsePipeArg(cmdLine);
    if (pipeId.empty())
    {
        HyprvLog(L"[main] missing --pipe=<id>");
        return 3;
    }

    IpcClient ipc(std::wstring(ipc::kPipeNamePrefix) + pipeId);
    if (!ipc.Connect(5000))   { HyprvLog(L"[main] pipe connect failed"); return 4; }
    if (!ipc.Handshake())     { HyprvLog(L"[main] handshake failed");    return 5; }
    // NOTE: don't set g_ipcLogger yet. The parent runs SpawnAndHandshake
    // SYNCHRONOUSLY — it reads HelloAck (just sent), then keeps reading
    // until HwndReady arrives. If we start sending LogLine frames between
    // those two messages, the parent's blocking ReadExact swallows them
    // as if they were HwndReady, sees a type mismatch, and bails with
    // "ConnectLocalVm setup failed". g_ipcLogger gets set below, AFTER
    // HwndReady has been sent and the parent has switched to its async
    // rx thread which knows how to dispatch LogLine.
    HyprvLog(L"[main] pipe connected, handshake ok");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = L"HyprvRdphostHost";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);

    g_top = CreateWindowExW(0, wc.lpszClassName, L"hyprv-rdphost",
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0, 1024, 768, nullptr, nullptr, hInstance, nullptr);
    if (!g_top) return 6;
    {
        RECT pr{};
        GetWindowRect(g_top, &pr);
        HyprvLog(L"[main] popup created hwnd=%p rect=%d,%d-%d,%d (%dx%d)",
            g_top, pr.left, pr.top, pr.right, pr.bottom,
            pr.right - pr.left, pr.bottom - pr.top);
    }

    RdpHost host(ipc);
    // Create AtlAxWin at the popup's actual client size — not the legacy
    // hardcoded 800x600. mstscax renders into the AtlAxWin's client area,
    // so AtlAxWin size IS the visible session render area. The popup was
    // just created at 1024x768 (or whatever the popup defaults to); the
    // parent's EmbedInto will only fire WM_SIZE if it changes the SIZE,
    // and the first EmbedInto typically preserves the popup size (same
    // 1024x768, just at a different screen position). Without matching
    // sizes here, AtlAxWin stays at 800x600 while popup is 1024x768 —
    // the "wonky offset" the user has been hitting.
    RECT clientRect{};
    GetClientRect(g_top, &clientRect);
    const int popupClientW = clientRect.right  - clientRect.left;
    const int popupClientH = clientRect.bottom - clientRect.top;
    HyprvLog(L"[main] activating AtlAxWin at popup client size %dx%d",
        popupClientW, popupClientH);
    if (!host.Activate(g_top, popupClientW, popupClientH))
    {
        HyprvLog(L"[main] RdpHost activation failed");
        return 7;
    }
    {
        // AtlAxWin is the first child of g_top after Activate.
        HWND ax = GetWindow(g_top, GW_CHILD);
        RECT axr{};
        if (ax) GetWindowRect(ax, &axr);
        HyprvLog(L"[main] AtlAxWin created hwnd=%p rect=%d,%d-%d,%d (%dx%d)",
            ax, axr.left, axr.top, axr.right, axr.bottom,
            axr.right - axr.left, axr.bottom - axr.top);
    }
    g_host = &host;
    HyprvLog(L"[main] RdpHost activated; sending HwndReady");

    // Do NOT ShowWindow here. The parent (hyprv.exe / test harness) re-parents
    // the popup into its own visible host and then calls ShowWindow itself. If
    // we show first, the WS_POPUP→WS_CHILD style flip mid-lifecycle has been
    // observed to confuse mstscax — events fire 27, 12, then stall.
    ipc::HwndReady ready{ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g_top)) };
    ipc.Send(ipc::C2P::HwndReady, &ready, sizeof(ready));

    ipc.StartReceiveLoop(
        [](IpcMessage* msg)
        {
            {
                std::lock_guard<std::mutex> lk(g_ipcQueueLock);
                g_ipcQueue.emplace_back(msg);
            }
            PostMessageW(g_top, WM_HYPRV_IPC_RECEIVED, 0, 0);
        },
        []                  { PostMessageW(g_top, WM_HYPRV_PIPE_DISCONNECTED, 0, 0); });

    // Parent has completed SpawnAndHandshake (because it consumed HwndReady)
    // and its rx thread is now running, so it can dispatch LogLine frames.
    // Safe to flip logging over IPC from this point.
    g_ipcLogger = &ipc;

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Stop logging via IPC BEFORE we tear the pipe down — otherwise late
    // log calls during shutdown would dereference a half-destroyed IpcClient.
    // From here on logs route to OutputDebugStringW.
    g_ipcLogger = nullptr;
    ipc.Stop();
    g_host = nullptr;
    if (g_top) { DestroyWindow(g_top); g_top = nullptr; }
    OleUninitialize();
    return 0;
}
