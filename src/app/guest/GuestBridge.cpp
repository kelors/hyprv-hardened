// HyprV Hardnd - host side of the HyprV guest tools. See GuestBridge.h.
#include "GuestChannel.h"   // first: winsock2.h before windows.h
#include "GuestBridge.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

using namespace hyprv::guest;

namespace hyprv::app::guest
{
    std::wstring NormalizeGuid(std::wstring guid)
    {
        guid.erase(std::remove_if(guid.begin(), guid.end(),
                                  [](wchar_t c) { return c == L'{' || c == L'}' || c == L' '; }),
                   guid.end());
        for (auto& c : guid) c = static_cast<wchar_t>(std::towlower(c));
        return guid;
    }

    namespace
    {
        constexpr UINT WM_APP_GUEST_TEXT = WM_APP + 10;   // lParam: GuestText*
        constexpr UINT_PTR kTimerId = 1;
        constexpr size_t kMaxConnections = 64;

        struct GuestText { std::wstring vm; std::wstring text; };

        struct Connection
        {
            SOCKET sock = INVALID_SOCKET;
            std::wstring vm;
            std::wstring version;
            std::mutex sendLock;
        };

        struct State
        {
            BridgeOptions opt;
            std::atomic<bool> running{ false };
            SOCKET listener = INVALID_SOCKET;
            std::thread acceptThread;
            std::thread uiThread;
            HWND wnd = nullptr;
            DWORD uiThreadId = 0;

            mutable std::mutex lock;   // guards everything below
            std::map<std::wstring, std::shared_ptr<Connection>> byVm;
            std::map<HWND, std::wstring> windowVm;
            std::wstring overrideVm;
            bool useOverride = false;

            // clipboard thread only
            std::wstring activeVm;
            DWORD ownSeq = 0;
            std::map<std::wstring, std::wstring> lastSentTo;   // vm -> text
        };

        State& S() { static State s; return s; }

        void Log(std::wstring const& m)
        {
            if (S().opt.log) S().opt.log(L"[guest] " + m);
        }

        bool Sharing(std::wstring const& vm)
        {
            return !vm.empty() && (!S().opt.sharingEnabled || S().opt.sharingEnabled(vm));
        }

        std::shared_ptr<Connection> ConnFor(std::wstring const& vm)
        {
            std::lock_guard<std::mutex> lk(S().lock);
            auto it = S().byVm.find(vm);
            return it == S().byVm.end() ? nullptr : it->second;
        }

        // Which VM is the user working with right now (clipboard thread).
        std::wstring ComputeActiveVm()
        {
            std::lock_guard<std::mutex> lk(S().lock);
            if (S().useOverride) return S().overrideVm;
            HWND fg = GetForegroundWindow();
            if (!fg) return {};
            HWND root = GetAncestor(fg, GA_ROOTOWNER);
            for (HWND h : { root, fg })
            {
                auto it = S().windowVm.find(h);
                if (it != S().windowVm.end()) return it->second;
            }
            return {};
        }

        void PushHostClipboardTo(std::wstring const& vm, bool force)
        {
            if (!Sharing(vm)) return;
            auto c = ConnFor(vm);
            if (!c) return;
            std::wstring text;
            if (!GetClipboardText(S().wnd, text) || text.empty()) return;
            if (!force && S().lastSentTo[vm] == text) return;
            {
                std::lock_guard<std::mutex> lk(c->sendLock);
                if (!SendText(c->sock, MsgType::ClipText, text)) { shutdown(c->sock, SD_BOTH); return; }
            }
            S().lastSentTo[vm] = text;
            Log(L"host -> " + vm + L": " + std::to_wstring(text.size()) + L" chars");
        }

        void RefreshActiveVm()
        {
            const std::wstring vm = ComputeActiveVm();
            if (vm == S().activeVm) return;
            S().activeVm = vm;
            if (!vm.empty()) PushHostClipboardTo(vm, false);
        }

        LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
        {
            switch (msg)
            {
            case WM_TIMER:
                RefreshActiveVm();
                return 0;
            case WM_CLIPBOARDUPDATE:
            {
                if (GetClipboardSequenceNumber() == S().ownSeq) return 0;   // our own write
                RefreshActiveVm();
                if (!S().activeVm.empty()) PushHostClipboardTo(S().activeVm, false);
                return 0;
            }
            case WM_APP_GUEST_TEXT:
            {
                std::unique_ptr<GuestText> g(reinterpret_cast<GuestText*>(lp));
                RefreshActiveVm();
                if (g->vm != S().activeVm || !Sharing(g->vm))
                {
                    Log(L"ignored text from " + g->vm + L" (not the VM in use)");
                    return 0;
                }
                std::wstring current;
                GetClipboardText(hwnd, current);
                if (current == g->text) { S().lastSentTo[g->vm] = g->text; return 0; }
                if (SetClipboardText(hwnd, g->text))
                {
                    S().ownSeq = GetClipboardSequenceNumber();
                    S().lastSentTo[g->vm] = g->text;   // don't send it back
                    Log(g->vm + L" -> host: " + std::to_wstring(g->text.size()) + L" chars");
                }
                return 0;
            }
            case WM_APP + 11:   // new agent connected: offer the host clipboard if it's the VM in use
            {
                std::unique_ptr<std::wstring> vm(reinterpret_cast<std::wstring*>(lp));
                S().lastSentTo.erase(*vm);   // a new agent instance has seen nothing yet
                RefreshActiveVm();           // may already push to it
                if (*vm == S().activeVm) PushHostClipboardTo(*vm, false);
                return 0;
            }
            case WM_DESTROY:
                RemoveClipboardFormatListener(hwnd);
                KillTimer(hwnd, kTimerId);
                PostQuitMessage(0);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        void UiThreadMain(HANDLE ready)
        {
            WNDCLASSW wc{};
            wc.lpfnWndProc = WndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"HyprVGuestBridge";
            RegisterClassW(&wc);
            S().wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
            S().uiThreadId = GetCurrentThreadId();
            if (S().wnd)
            {
                AddClipboardFormatListener(S().wnd);
                SetTimer(S().wnd, kTimerId, 300, nullptr);
            }
            SetEvent(ready);
            if (!S().wnd) return;
            MSG m;
            while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
        }

        void ConnectionMain(std::shared_ptr<Connection> c)
        {
            // Handshake: the first frame must be Hello, within 10 s.
            DWORD tmo = 10000;
            setsockopt(c->sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
            MsgType type{};
            std::vector<uint8_t> payload;
            if (!RecvFrame(c->sock, type, payload) || type != MsgType::Hello ||
                payload.size() > 64 || !PayloadToText(payload, c->version))
            {
                Log(L"rejected a connection from " + c->vm + L" (bad handshake)");
                closesocket(c->sock);
                return;
            }
            tmo = 0;   // then no timeout (idle connections are normal)
            setsockopt(c->sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));

            std::shared_ptr<Connection> old;
            {
                std::lock_guard<std::mutex> lk(S().lock);
                auto& slot = S().byVm[c->vm];
                old = slot;   // one agent per VM: the newest wins
                slot = c;
            }
            if (old) shutdown(old->sock, SD_BOTH);
            Log(L"agent " + c->version + L" connected: " + c->vm);
            if (S().wnd) PostMessageW(S().wnd, WM_APP + 11, 0, reinterpret_cast<LPARAM>(new std::wstring(c->vm)));

            while (S().running && RecvFrame(c->sock, type, payload))
            {
                if (type == MsgType::ClipText)
                {
                    auto g = std::make_unique<GuestText>();
                    g->vm = c->vm;
                    if (!PayloadToText(payload, g->text)) break;
                    if (g->text.empty()) continue;
                    if (S().wnd && PostMessageW(S().wnd, WM_APP_GUEST_TEXT, 0, reinterpret_cast<LPARAM>(g.get())))
                        g.release();
                }
                else if (type == MsgType::Ping)
                {
                    std::lock_guard<std::mutex> lk(c->sendLock);
                    SendFrame(c->sock, MsgType::Ping, nullptr, 0);
                }
                else break;   // a second Hello is a protocol error
            }
            {
                std::lock_guard<std::mutex> lk(S().lock);
                auto it = S().byVm.find(c->vm);
                if (it != S().byVm.end() && it->second == c) S().byVm.erase(it);
            }
            closesocket(c->sock);
            Log(L"agent disconnected: " + c->vm);
        }

        void AcceptMain()
        {
            while (S().running)
            {
                SockAddrHv peer{};
                int len = sizeof(peer);
                SOCKET s = accept(S().listener, reinterpret_cast<sockaddr*>(&peer), &len);
                if (s == INVALID_SOCKET)
                {
                    if (!S().running) break;
                    Sleep(200);
                    continue;
                }
                const bool loop = IsEqualGUID(peer.VmId, kGuidLoopback) != FALSE;
                if ((loop && !S().opt.acceptLoopback) || IsEqualGUID(peer.VmId, kGuidWildcard))
                {
                    closesocket(s);
                    continue;
                }
                size_t count = 0;
                {
                    std::lock_guard<std::mutex> lk(S().lock);
                    count = S().byVm.size();
                }
                if (count >= kMaxConnections) { closesocket(s); continue; }
                auto c = std::make_shared<Connection>();
                c->sock = s;
                c->vm = loop ? std::wstring(L"loopback") : NormalizeGuid(GuidToString(peer.VmId));
                std::thread(ConnectionMain, c).detach();
            }
        }
    }

    GuestBridge& GuestBridge::Instance()
    {
        static GuestBridge b;
        return b;
    }

    std::wstring GuestBridge::GuestToolsIsoPath()
    {
        wchar_t exe[MAX_PATH * 2]{};
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (n == 0 || n >= std::size(exe)) return {};
        std::wstring p(exe, n);
        const size_t cut = p.find_last_of(L"\\/");
        if (cut == std::wstring::npos) return {};
        p = p.substr(0, cut + 1) + L"HyprV-Guest-Tools.iso";
        const DWORD a = GetFileAttributesW(p.c_str());
        return (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) ? p : std::wstring{};
    }

    bool GuestBridge::IsServiceRegistered()
    {
        const std::wstring key = std::wstring(kServiceRegistryParent) + L"\\" + kServiceIdString;
        HKEY h = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return false;
        RegCloseKey(h);
        return true;
    }

    bool GuestBridge::EnsureServiceRegistered(std::wstring* error)
    {
        if (IsServiceRegistered()) return true;
        const std::wstring key = std::wstring(kServiceRegistryParent) + L"\\" + kServiceIdString;
        HKEY h = nullptr;
        const LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr);
        if (st != ERROR_SUCCESS)
        {
            if (error) *error = L"RegCreateKeyEx failed: " + std::to_wstring(st);
            return false;
        }
        const wchar_t name[] = L"HyprV Hardnd guest tools";
        RegSetValueExW(h, L"ElementName", 0, REG_SZ, reinterpret_cast<const BYTE*>(name), sizeof(name));
        RegCloseKey(h);
        return true;
    }

    bool GuestBridge::Start(BridgeOptions options)
    {
        if (S().running) return true;
        S().opt = std::move(options);
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;

        SOCKET l = socket(kAfHyperV, SOCK_STREAM, kHvProtocolRaw);
        if (l == INVALID_SOCKET)
        {
            Log(L"Hyper-V sockets unavailable (error " + std::to_wstring(WSAGetLastError()) + L")");
            return false;
        }
        SockAddrHv addr{};
        addr.Family = kAfHyperV;
        addr.VmId = kGuidWildcard;
        addr.ServiceId = kServiceId;
        if (bind(l, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(l, 16) != 0)
        {
            Log(L"can't listen on the guest tools service (error " + std::to_wstring(WSAGetLastError()) +
                L"); registered=" + std::to_wstring(IsServiceRegistered() ? 1 : 0));
            closesocket(l);
            return false;
        }
        S().listener = l;
        S().running = true;

        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        S().uiThread = std::thread(UiThreadMain, ready);
        WaitForSingleObject(ready, 5000);
        CloseHandle(ready);
        S().acceptThread = std::thread(AcceptMain);
        Log(L"listening for HyprV guest tools");
        return true;
    }

    void GuestBridge::Stop()
    {
        if (!S().running.exchange(false)) return;
        closesocket(S().listener);
        S().listener = INVALID_SOCKET;
        {
            std::lock_guard<std::mutex> lk(S().lock);
            for (auto& [vm, c] : S().byVm) shutdown(c->sock, SD_BOTH);
        }
        if (S().wnd) PostMessageW(S().wnd, WM_CLOSE, 0, 0);
        if (S().acceptThread.joinable()) S().acceptThread.join();
        if (S().uiThread.joinable()) S().uiThread.join();
        S().wnd = nullptr;
    }

    void GuestBridge::SetWindowVm(HWND window, std::wstring const& vmGuid)
    {
        std::lock_guard<std::mutex> lk(S().lock);
        S().windowVm[window] = NormalizeGuid(vmGuid);
    }

    void GuestBridge::ForgetWindow(HWND window)
    {
        std::lock_guard<std::mutex> lk(S().lock);
        S().windowVm.erase(window);
    }

    void GuestBridge::SetActiveVmOverride(std::wstring const& vmGuid)
    {
        std::lock_guard<std::mutex> lk(S().lock);
        S().useOverride = true;
        S().overrideVm = vmGuid;
    }

    bool GuestBridge::IsConnected(std::wstring const& vmGuid) const
    {
        return ConnFor(NormalizeGuid(vmGuid)) != nullptr;
    }

    std::wstring GuestBridge::AgentVersion(std::wstring const& vmGuid) const
    {
        auto c = ConnFor(NormalizeGuid(vmGuid));
        return c ? c->version : std::wstring{};
    }
}
