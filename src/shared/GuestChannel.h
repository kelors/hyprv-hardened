// HyprV Hardnd - host <-> guest channel (HyprV guest tools).
//
// Like VMware Tools / VirtualBox Guest Additions: a small agent in the VM
// talks to the app on the host. The transport is a Hyper-V socket
// (AF_HYPERV, "HVSocket"): VMBus-backed, no network involved. Documented by
// Microsoft in "Make your own integration services" (Windows 10 / Server 2016
// and later, host and guest). The host must register the service id below
// under HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Virtualization\
// GuestCommunicationServices\{id} (done by the installer).
//
// Wire format, every message:
//   uint32 magic 'HVGT' | uint16 version | uint16 type | uint32 length | payload
// little-endian. Payload limit kMaxPayload; anything malformed closes the
// connection (the peer is untrusted in both directions).
//
// Header-only, Win32 + Winsock only: used by the app (host side) and by the
// guest agent (a separate, dependency-free exe).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace hyprv::guest
{
    // Service id of the HyprV guest tools channel (registered on the host).
    // {000eb2da-9836-46c9-bce2-53f5f7779785}
    inline constexpr GUID kServiceId =
        { 0x000eb2da, 0x9836, 0x46c9, { 0xbc, 0xe2, 0x53, 0xf5, 0xf7, 0x77, 0x97, 0x85 } };
    inline constexpr wchar_t kServiceIdString[] = L"000eb2da-9836-46c9-bce2-53f5f7779785";
    inline constexpr wchar_t kServiceRegistryParent[] =
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization\\GuestCommunicationServices";

    // From the Windows SDK's hvsocket.h (kept here so neither side needs
    // INITGUID tricks; CI checks they match the SDK).
    inline constexpr int    kAfHyperV       = 34;   // AF_HYPERV
    inline constexpr int    kHvProtocolRaw  = 1;    // HV_PROTOCOL_RAW
    // HV_GUID_PARENT: from a guest, the host partition.
    inline constexpr GUID kGuidParent   =
        { 0xa42e7cda, 0xd03f, 0x480c, { 0x9c, 0xc2, 0xa4, 0xde, 0x20, 0xab, 0xb8, 0x78 } };
    // HV_GUID_LOOPBACK: the same partition (used by the CI tests).
    inline constexpr GUID kGuidLoopback =
        { 0xe0e16197, 0xdd56, 0x4a10, { 0x91, 0x95, 0x5e, 0xe7, 0xa1, 0x55, 0xa8, 0x38 } };
    // HV_GUID_WILDCARD: listen for every partition.
    inline constexpr GUID kGuidWildcard = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };

    // SOCKADDR_HV (hvsocket.h).
    struct SockAddrHv
    {
        ADDRESS_FAMILY Family;
        USHORT         Reserved;
        GUID           VmId;
        GUID           ServiceId;
    };

    inline constexpr uint32_t kMagic      = 0x54475648u;   // "HVGT"
    inline constexpr uint16_t kVersion    = 1;
    inline constexpr uint32_t kMaxPayload = 4u * 1024u * 1024u;   // 4 MiB (2M UTF-16 chars)

    // Compatibility rules (so that no version breaks another):
    //  - The frame header never changes; kVersion is the header format and
    //    stays 1. New features are new message TYPES.
    //  - Since agent 1.1 / HyprV 1.9.6 both sides ignore message types they
    //    don't know. Older peers (agent 1.0, HyprV 1.9.0-1.9.5) drop the
    //    connection on an unknown type, so a new type is only ever sent to a
    //    peer that announced it: the host sends HostInfo only to agents whose
    //    Hello says 1.1 or later, and the agent sends OsInfo only when the
    //    host's HostInfo lists the "osinfo" feature.
    enum class MsgType : uint16_t
    {
        Hello    = 1,   // agent -> host: UTF-16 agent version ("1.1")
        ClipText = 2,   // both ways: UTF-16LE text, no terminator
        Ping     = 3,   // both ways: empty, keep-alive
        HostInfo = 4,   // host -> agent (agent >= 1.1): "key=value" lines, e.g. "features=osinfo"
        OsInfo   = 5,   // agent -> host, when asked: "key=value" lines (name, version,
                        // build, ubr, displayVersion), read inside the guest
    };
    inline constexpr uint32_t kMaxInfoPayload = 8u * 1024u;   // HostInfo / OsInfo
    inline constexpr wchar_t  kFeatureOsInfo[] = L"osinfo";

#pragma pack(push, 1)
    struct FrameHeader
    {
        uint32_t magic;
        uint16_t version;
        uint16_t type;
        uint32_t length;
    };
#pragma pack(pop)
    static_assert(sizeof(FrameHeader) == 12, "frame header layout");

    inline bool SendAll(SOCKET s, const void* data, size_t len)
    {
        const char* p = static_cast<const char*>(data);
        while (len > 0)
        {
            const int chunk = len > 0x10000 ? 0x10000 : static_cast<int>(len);
            const int n = ::send(s, p, chunk, 0);
            if (n <= 0) return false;
            p += n;
            len -= static_cast<size_t>(n);
        }
        return true;
    }

    inline bool RecvAll(SOCKET s, void* data, size_t len)
    {
        char* p = static_cast<char*>(data);
        while (len > 0)
        {
            const int chunk = len > 0x10000 ? 0x10000 : static_cast<int>(len);
            const int n = ::recv(s, p, chunk, 0);
            if (n <= 0) return false;
            p += n;
            len -= static_cast<size_t>(n);
        }
        return true;
    }

    inline bool SendFrame(SOCKET s, MsgType type, const void* payload, uint32_t length)
    {
        if (length > kMaxPayload) return false;
        FrameHeader h{ kMagic, kVersion, static_cast<uint16_t>(type), length };
        if (!SendAll(s, &h, sizeof(h))) return false;
        return length == 0 || SendAll(s, payload, length);
    }

    inline bool SendText(SOCKET s, MsgType type, std::wstring const& text)
    {
        const size_t bytes = text.size() * sizeof(wchar_t);
        if (bytes > kMaxPayload) return false;
        return SendFrame(s, type, text.data(), static_cast<uint32_t>(bytes));
    }

    // Reads one frame. False on any I/O error or malformed/oversized frame:
    // the caller then closes the connection.
    inline bool RecvFrame(SOCKET s, MsgType& type, std::vector<uint8_t>& payload)
    {
        FrameHeader h{};
        if (!RecvAll(s, &h, sizeof(h))) return false;
        if (h.magic != kMagic || h.version != kVersion) return false;
        if (h.length > kMaxPayload) return false;
        if (h.type == 0) return false;   // unknown non-zero types are returned; callers ignore them
        type = static_cast<MsgType>(h.type);
        payload.resize(h.length);
        return h.length == 0 || RecvAll(s, payload.data(), h.length);
    }

    // UTF-16 payload -> wstring. Odd lengths are malformed; embedded NULs
    // end the text (clipboard semantics).
    inline bool PayloadToText(std::vector<uint8_t> const& payload, std::wstring& out)
    {
        if (payload.size() % sizeof(wchar_t) != 0) return false;
        out.assign(reinterpret_cast<const wchar_t*>(payload.data()), payload.size() / sizeof(wchar_t));
        const size_t nul = out.find(L'\0');
        if (nul != std::wstring::npos) out.resize(nul);
        return true;
    }

    inline std::wstring GuidToString(GUID const& g)
    {
        wchar_t buf[40]{};
        swprintf_s(buf, L"%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x",
                   g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
                   g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return buf;
    }

    // Read/write the host clipboard text (CF_UNICODETEXT). OpenClipboard can
    // fail while another program holds it: retry briefly.
    inline bool OpenClipboardRetry(HWND owner)
    {
        for (int i = 0; i < 20; ++i)
        {
            if (::OpenClipboard(owner)) return true;
            ::Sleep(25);
        }
        return false;
    }

    inline bool GetClipboardText(HWND owner, std::wstring& out)
    {
        out.clear();
        if (!::IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
        if (!OpenClipboardRetry(owner)) return false;
        bool ok = false;
        if (HANDLE h = ::GetClipboardData(CF_UNICODETEXT))
        {
            const SIZE_T bytes = ::GlobalSize(h);
            if (const wchar_t* p = static_cast<const wchar_t*>(::GlobalLock(h)))
            {
                const size_t maxChars = bytes / sizeof(wchar_t);
                size_t n = 0;
                while (n < maxChars && p[n] != L'\0') ++n;
                if (n * sizeof(wchar_t) <= kMaxPayload)
                {
                    out.assign(p, n);
                    ok = true;
                }
                ::GlobalUnlock(h);
            }
        }
        ::CloseClipboard();
        return ok;
    }

    inline bool SetClipboardText(HWND owner, std::wstring const& text)
    {
        if (!OpenClipboardRetry(owner)) return false;
        bool ok = false;
        if (::EmptyClipboard())
        {
            const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL g = ::GlobalAlloc(GMEM_MOVEABLE, bytes))
            {
                if (void* p = ::GlobalLock(g))
                {
                    std::memcpy(p, text.c_str(), bytes);
                    ::GlobalUnlock(g);
                    if (::SetClipboardData(CF_UNICODETEXT, g)) ok = true;
                    else ::GlobalFree(g);
                }
                else ::GlobalFree(g);
            }
        }
        ::CloseClipboard();
        return ok;
    }
}
