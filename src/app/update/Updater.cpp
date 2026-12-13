#include "Updater.h"
#include "PureHelpers.h"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "version.lib")

extern void HyprvAppLog(const wchar_t* fmt, ...);

namespace hyprv::app::update
{
    namespace
    {
        constexpr wchar_t kApiLatest[] =
            L"https://api.github.com/repos/kelors/hyprv-hardened/releases/latest";
        // Assets must come from this repository's releases (GitHub then
        // redirects to its download CDN over HTTPS, which WinHTTP follows).
        constexpr wchar_t kAssetPrefix[] =
            L"https://github.com/kelors/hyprv-hardened/releases/download/";
        constexpr wchar_t kSetupName[] = L"HyprV-Hardnd-Setup-x64.exe";
        constexpr wchar_t kSumsName[]  = L"SHA256SUMS.txt";
        constexpr size_t  kMaxApiBytes   = 2u * 1024u * 1024u;
        constexpr size_t  kMaxSumsBytes  = 64u * 1024u;
        constexpr size_t  kMaxSetupBytes = 300u * 1024u * 1024u;

        struct HInternetDeleter { void operator()(void* h) const { if (h) WinHttpCloseHandle(h); } };
        using HInternet = std::unique_ptr<void, HInternetDeleter>;

        // HTTPS GET. Writes the body to `sink` chunk by chunk. Only https://.
        bool HttpGet(std::wstring const& url, size_t maxBytes,
                     std::function<bool(const char*, size_t)> const& sink,
                     std::function<void(uint64_t, uint64_t)> const& onProgress,
                     std::wstring& error)
        {
            URL_COMPONENTS uc{ sizeof(uc) };
            wchar_t host[256]{}, path[2048]{};
            uc.lpszHostName = host; uc.dwHostNameLength = ARRAYSIZE(host);
            uc.lpszUrlPath  = path; uc.dwUrlPathLength  = ARRAYSIZE(path);
            wchar_t extra[2048]{};
            uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = ARRAYSIZE(extra);
            if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
            {
                error = L"Invalid update URL.";
                return false;
            }
            HInternet session(WinHttpOpen(L"HyprV-Hardnd-Updater",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session) { error = L"Network initialisation failed."; return false; }
            // Resolve / connect / send / receive (per read): fail in seconds,
            // not minutes, when the network or a proxy doesn't answer.
            WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
            // Never follow a redirect from HTTPS to plain HTTP.
            DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
            WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
            HInternet conn(WinHttpConnect(session.get(), host, uc.nPort, 0));
            if (!conn) { error = L"Couldn't reach GitHub."; return false; }
            std::wstring fullPath = std::wstring(path) + extra;
            HInternet req(WinHttpOpenRequest(conn.get(), L"GET", fullPath.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
            if (!req) { error = L"Couldn't reach GitHub."; return false; }
            const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
            if (!WinHttpSendRequest(req.get(), headers, static_cast<DWORD>(-1L),
                                    WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(req.get(), nullptr))
            {
                error = L"Couldn't reach GitHub (no Internet connection?).";
                return false;
            }
            DWORD status = 0, len = sizeof(status);
            WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
            if (status != 200)
            {
                error = L"GitHub answered HTTP " + std::to_wstring(status) + L".";
                return false;
            }
            uint64_t total = 0;
            {
                wchar_t buf[32]{}; DWORD bl = sizeof(buf);
                if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_CONTENT_LENGTH,
                                        WINHTTP_HEADER_NAME_BY_INDEX, buf, &bl, WINHTTP_NO_HEADER_INDEX))
                    total = _wcstoui64(buf, nullptr, 10);
            }
            uint64_t got = 0;
            std::vector<char> chunk(64 * 1024);
            for (;;)
            {
                DWORD read = 0;
                if (!WinHttpReadData(req.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &read))
                {
                    error = L"Download interrupted.";
                    return false;
                }
                if (read == 0) break;
                got += read;
                if (got > maxBytes) { error = L"Unexpectedly large download, aborted."; return false; }
                if (!sink(chunk.data(), read)) { error = L"Couldn't write the downloaded file."; return false; }
                if (onProgress) onProgress(got, total);
            }
            return true;
        }

        std::wstring Utf8ToWide(std::string const& s)
        {
            if (s.empty()) return {};
            int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
            return w;
        }

        // HyprV Hardnd: the verified installer stays open without write/delete
        // sharing from the hash until this process exits (it quits right after
        // starting the installer), so nothing can swap the file in the temp
        // folder between the checksum and the elevated launch — nor while the
        // installer reads its own data from it.
        HANDLE g_installerLock = INVALID_HANDLE_VALUE;
        void ReleaseInstallerLock()
        {
            if (g_installerLock != INVALID_HANDLE_VALUE) CloseHandle(g_installerLock);
            g_installerLock = INVALID_HANDLE_VALUE;
        }

        std::wstring Sha256OfHandle(HANDLE file)
        {
            BCRYPT_ALG_HANDLE alg = nullptr;
            BCRYPT_HASH_HANDLE hash = nullptr;
            std::wstring hex;
            LARGE_INTEGER zero{};
            if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return {};
            if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
            if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0)
            {
                std::vector<char> buf(1 << 16);
                bool ok = true;
                for (;;)
                {
                    DWORD n = 0;
                    if (!ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr)) { ok = false; break; }
                    if (n == 0) break;
                    if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), n, 0) != 0) { ok = false; break; }
                }
                UCHAR digest[32]{};
                if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0)
                {
                    static const wchar_t* kHex = L"0123456789abcdef";
                    for (UCHAR b : digest) { hex += kHex[b >> 4]; hex += kHex[b & 15]; }
                }
                BCryptDestroyHash(hash);
            }
            BCryptCloseAlgorithmProvider(alg, 0);
            return hex;
        }

        std::wstring ExePath()
        {
            std::wstring p(32768, L'\0');
            DWORD n = GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size()));
            p.resize(n < p.size() ? n : 0);
            return p;
        }
    }

    std::array<int, 4> CurrentVersion()
    {
        std::array<int, 4> v{ 0, 0, 0, 0 };
        const std::wstring exe = ExePath();
        DWORD dummy = 0;
        DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &dummy);
        if (!size) return v;
        std::vector<BYTE> data(size);
        if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data())) return v;
        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT len = 0;
        if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&ffi), &len) && ffi)
        {
            v[0] = HIWORD(ffi->dwFileVersionMS); v[1] = LOWORD(ffi->dwFileVersionMS);
            v[2] = HIWORD(ffi->dwFileVersionLS); v[3] = LOWORD(ffi->dwFileVersionLS);
        }
        return v;
    }

    std::wstring VersionString(std::array<int, 4> const& v)
    {
        std::wstring s = std::to_wstring(v[0]) + L"." + std::to_wstring(v[1]) + L"." + std::to_wstring(v[2]);
        if (v[3]) s += L"." + std::to_wstring(v[3]);
        return s;
    }

    std::optional<ReleaseInfo> FetchLatestRelease(std::wstring& error)
    {
        std::string body;
        if (!HttpGet(kApiLatest, kMaxApiBytes,
                [&](const char* d, size_t n) { body.append(d, n); return true; },
                nullptr, error))
            return std::nullopt;
        try
        {
            using namespace winrt::Windows::Data::Json;
            JsonObject root{ nullptr };
            if (!JsonObject::TryParse(winrt::hstring{ Utf8ToWide(body) }, root))
            {
                error = L"Unexpected answer from GitHub.";
                return std::nullopt;
            }
            ReleaseInfo r;
            r.tag     = std::wstring{ root.GetNamedString(L"tag_name", L"") };
            r.pageUrl = std::wstring{ root.GetNamedString(L"html_url", L"") };
            if (!hyprv::pure::ParseVersionTag(r.tag, r.version))
            {
                error = L"Couldn't read the latest version number.";
                return std::nullopt;
            }
            if (root.HasKey(L"assets"))
            {
                for (auto const& a : root.GetNamedArray(L"assets"))
                {
                    auto o = a.GetObject();
                    std::wstring name{ o.GetNamedString(L"name", L"") };
                    std::wstring url{ o.GetNamedString(L"browser_download_url", L"") };
                    if (url.rfind(kAssetPrefix, 0) != 0) continue;   // only this repo's releases
                    if (_wcsicmp(name.c_str(), kSetupName) == 0) r.setupUrl = url;
                    else if (_wcsicmp(name.c_str(), kSumsName) == 0) r.sumsUrl = url;
                }
            }
            return r;
        }
        catch (...)
        {
            error = L"Unexpected answer from GitHub.";
            return std::nullopt;
        }
    }

    bool IsInstalledCopy()
    {
        PWSTR pf = nullptr;
        bool installed = false;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)) && pf)
        {
            std::wstring prefix = hyprv::pure::NormPath(std::wstring(pf) + L"\\");
            installed = hyprv::pure::NormPath(ExePath()).rfind(prefix, 0) == 0;
        }
        if (pf) CoTaskMemFree(pf);
        return installed;
    }

    std::optional<std::wstring> DownloadVerifiedInstaller(
        ReleaseInfo const& rel, std::wstring& error,
        std::function<void(int)> const& progress)
    {
        if (rel.setupUrl.empty() || rel.sumsUrl.empty())
        {
            error = L"This release has no installer or checksum file (yet). Try again in a few minutes.";
            return std::nullopt;
        }
        // 1. Checksums.
        std::string sums;
        if (!HttpGet(rel.sumsUrl, kMaxSumsBytes,
                [&](const char* d, size_t n) { sums.append(d, n); return true; }, nullptr, error))
            return std::nullopt;
        const std::wstring expected = hyprv::pure::Sha256ForFile(Utf8ToWide(sums), kSetupName);
        if (expected.empty()) { error = L"The installer's checksum is missing from SHA256SUMS.txt."; return std::nullopt; }

        ReleaseInstallerLock();   // a previous attempt (e.g. UAC refused)
        // 2. Installer into a fresh temp folder.
        wchar_t tmp[MAX_PATH + 1]{};
        if (!GetTempPathW(MAX_PATH, tmp)) { error = L"No temporary folder."; return std::nullopt; }
        std::filesystem::path dir = std::filesystem::path(tmp) / L"HyprV-Hardnd-update";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        const std::filesystem::path target = dir / kSetupName;
        {
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            if (!out) { error = L"Couldn't create the download file."; return std::nullopt; }
            bool ok = HttpGet(rel.setupUrl, kMaxSetupBytes,
                [&](const char* d, size_t n) { out.write(d, static_cast<std::streamsize>(n)); return out.good(); },
                [&](uint64_t got, uint64_t total) {
                    if (progress && total) progress(static_cast<int>(got * 100 / total));
                }, error);
            if (!ok) return std::nullopt;
        }
        // 3. Verify — through a handle that denies writes/deletes to others,
        // kept open afterwards (see g_installerLock).
        HANDLE lockH = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const std::wstring actual = lockH != INVALID_HANDLE_VALUE ? Sha256OfHandle(lockH) : std::wstring{};
        if (actual.empty() || actual != expected)
        {
            if (lockH != INVALID_HANDLE_VALUE) CloseHandle(lockH);
            std::filesystem::remove(target, ec);
            error = L"The downloaded installer doesn't match its published SHA-256 checksum. "
                    L"It was deleted; nothing was installed.";
            HyprvAppLog(L"[update] hash mismatch expected=%s actual=%s", expected.c_str(), actual.c_str());
            return std::nullopt;
        }
        g_installerLock = lockH;
        HyprvAppLog(L"[update] installer verified: %s", target.c_str());
        return target.wstring();
    }

    bool ShouldOfferHyperVAdmins()
    {
        SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
        PSID sid = nullptr;
        if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, 578, 0, 0, 0, 0, 0, 0, &sid))
            return false;
        // The group exists only once Hyper-V is installed.
        wchar_t name[256], domain[256];
        DWORD cchName = 256, cchDomain = 256;
        SID_NAME_USE use{};
        const bool exists = LookupAccountSidW(nullptr, sid, name, &cchName, domain, &cchDomain, &use) != FALSE;
        BOOL member = FALSE;
        if (exists && !CheckTokenMembership(nullptr, sid, &member)) member = FALSE;
        FreeSid(sid);
        return exists && !member;
    }

    bool LaunchInstaller(std::wstring const& path, std::optional<bool> addToHyperVAdmins)
    {
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask  = SEE_MASK_NOASYNC;
        sei.lpVerb = L"open";
        sei.lpFile = path.c_str();
        // Update mode: no wizard pages (progress bar only), the installer
        // removes the old version's files first, then restarts the app
        // (/RELAUNCH is handled by the installer's [Run] section).
        std::wstring params = L"/SILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH";
        if (addToHyperVAdmins)   // task name "hvadmins": keep it in installer/hyprv-hardened.iss
            params += *addToHyperVAdmins ? L" /MERGETASKS=\"hvadmins\"" : L" /MERGETASKS=\"!hvadmins\"";
        sei.lpParameters = params.c_str();
        sei.nShow  = SW_SHOWNORMAL;
        return ShellExecuteExW(&sei) != FALSE;
    }

    void OpenUrl(std::wstring const& url)
    {
        if (url.rfind(L"https://", 0) == 0)
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}
