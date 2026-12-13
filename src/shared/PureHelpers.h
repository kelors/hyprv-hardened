#pragma once
// hyprv-hardened: small pure helpers (no Windows / WinRT / WMI dependency) so
// they can be unit-tested in CI (tests/pure_tests.cpp) and shared by the app.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <limits>
#include <string>
#include <vector>

namespace hyprv::pure
{
    // A cleared NumberBox returns NaN, and casting NaN (or an out-of-range
    // double) to an integer is undefined behaviour. Keep `fallback` instead.
    template <typename T>
    T NumOr(double v, T fallback) noexcept
    {
        if (std::isnan(v) || v < 0.0 ||
            v >= static_cast<double>((std::numeric_limits<T>::max)()))
            return fallback;
        return static_cast<T>(v);
    }

    // Parse a trunk "Allowed VLANs" string: comma/semicolon separated tokens,
    // each an id ("20") or an inclusive range ("1-50"). Out-of-range / garbage
    // tokens are skipped. Ranges are clamped to 1..4094 BEFORE looping (a range
    // like 1-2147483647 used to overflow and spin forever).
    inline std::vector<uint16_t> ParseVlanList(std::wstring const& text)
    {
        std::vector<uint16_t> out;
        std::wstring tok;
        auto flush = [&](std::wstring t) {
            size_t a = t.find_first_not_of(L" \t");
            if (a == std::wstring::npos) return;
            size_t b = t.find_last_not_of(L" \t");
            t = t.substr(a, b - a + 1);
            try
            {
                auto dash = t.find(L'-');
                if (dash != std::wstring::npos)
                {
                    int lo = std::stoi(t.substr(0, dash));
                    int hi = std::stoi(t.substr(dash + 1));
                    if (lo > hi) std::swap(lo, hi);
                    lo = (std::max)(lo, 1);
                    hi = (std::min)(hi, 4094);
                    for (int x = lo; x <= hi; ++x)
                        out.push_back(static_cast<uint16_t>(x));
                }
                else
                {
                    int x = std::stoi(t);
                    if (x >= 1 && x <= 4094) out.push_back(static_cast<uint16_t>(x));
                }
            }
            catch (...) { /* skip non-numeric / overflowing token */ }
        };
        for (wchar_t c : text)
        {
            if (c == L',' || c == L';') { flush(tok); tok.clear(); }
            else tok += c;
        }
        flush(tok);
        return out;
    }

    inline std::wstring ToLower(std::wstring s)
    {
        for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
        return s;
    }

    // WMI object paths come as a full __PATH ("\\HOST\root\ns:Class.Key=...")
    // or a RELPATH ("Class.Key=..."). Compare them on the relative part,
    // case-insensitively.
    inline std::wstring WmiRelPathLower(std::wstring path)
    {
        if (path.rfind(L"\\\\", 0) == 0)
        {
            auto colon = path.find(L':');
            if (colon != std::wstring::npos) path = path.substr(colon + 1);
        }
        return ToLower(std::move(path));
    }

    // Hyper-V setting-data InstanceIDs look like "Microsoft:<SYSTEM-ID>\...".
    // Returns "<system-id>" lower-cased, or "" when the format doesn't match.
    inline std::wstring SystemIdFromInstanceId(std::wstring const& iid)
    {
        static const std::wstring kPrefix = L"microsoft:";
        std::wstring low = ToLower(iid);
        if (low.rfind(kPrefix, 0) != 0) return {};
        auto rest = low.substr(kPrefix.size());
        auto sep = rest.find_first_of(L"\\/");
        return sep == std::wstring::npos ? rest : rest.substr(0, sep);
    }

    // Decode the few XML entities WMI's CIM-XML uses.
    inline std::wstring XmlUnescape(std::wstring s)
    {
        struct E { const wchar_t* from; wchar_t to; };
        static const E kEntities[] = {
            { L"&lt;", L'<' }, { L"&gt;", L'>' }, { L"&quot;", L'"' },
            { L"&apos;", L'\'' }, { L"&amp;", L'&' } };
        for (auto const& e : kEntities)
        {
            const std::wstring from = e.from;
            size_t pos = 0;
            while ((pos = s.find(from, pos)) != std::wstring::npos)
            {
                s.replace(pos, from.size(), 1, e.to);
                pos += 1;
            }
        }
        return s;
    }

    // Read a string <PROPERTY NAME="name"><VALUE>...</VALUE></PROPERTY> from a
    // CIM-XML embedded instance (e.g. Msvm_VirtualHardDiskSettingData returned
    // by GetVirtualHardDiskSettingData). Returns "" when absent or NULL.
    inline std::wstring CimXmlStringProperty(std::wstring const& xml, std::wstring const& name)
    {
        const std::wstring needle = L"NAME=\"" + name + L"\"";
        size_t p = xml.find(needle);
        while (p != std::wstring::npos)
        {
            size_t tagStart = xml.rfind(L'<', p);
            if (tagStart != std::wstring::npos &&
                xml.compare(tagStart, 9, L"<PROPERTY") == 0)
            {
                size_t propEnd = xml.find(L"</PROPERTY>", p);
                size_t v = xml.find(L"<VALUE>", p);
                if (v == std::wstring::npos || (propEnd != std::wstring::npos && v > propEnd))
                    return {};
                v += 7;
                size_t ve = xml.find(L"</VALUE>", v);
                if (ve == std::wstring::npos) return {};
                return XmlUnescape(xml.substr(v, ve - v));
            }
            p = xml.find(needle, p + needle.size());
        }
        return {};
    }

    // Contents of a WQL string literal ('...'): backslash is the escape
    // character, so \ and ' must be escaped. Used for user-chosen names
    // (e.g. a virtual switch called "David's switch" broke the query).
    inline std::wstring WqlStringContent(std::wstring const& s)
    {
        std::wstring out;
        out.reserve(s.size() + 4);
        for (wchar_t c : s)
        {
            if (c == L'\\' || c == L'\'') out += L'\\';
            out += c;
        }
        return out;
    }

    // Normalise a file path for comparison: '/' -> '\', lower-case.
    inline std::wstring NormPath(std::wstring p)
    {
        std::replace(p.begin(), p.end(), L'/', L'\\');
        return ToLower(std::move(p));
    }

    // "v1.4.0-hardened" / "1.4.0.0" -> {1,4,0,0}. Missing parts are 0; a
    // non-numeric suffix after the numbers is ignored. False if no number.
    inline bool ParseVersionTag(std::wstring tag, std::array<int, 4>& out)
    {
        out = { 0, 0, 0, 0 };
        size_t i = 0;
        if (i < tag.size() && (tag[i] == L'v' || tag[i] == L'V')) ++i;
        int part = 0;
        bool any = false;
        while (i < tag.size() && part < 4)
        {
            if (tag[i] < L'0' || tag[i] > L'9') break;
            long long v = 0;
            while (i < tag.size() && tag[i] >= L'0' && tag[i] <= L'9')
            {
                v = v * 10 + (tag[i] - L'0');
                if (v > 1000000) return false;
                ++i;
            }
            out[part++] = static_cast<int>(v);
            any = true;
            if (i < tag.size() && tag[i] == L'.') ++i; else break;
        }
        return any;
    }

    // <0 if a<b, 0 if equal, >0 if a>b.
    inline int CompareVersions(std::array<int, 4> const& a, std::array<int, 4> const& b)
    {
        for (size_t i = 0; i < 4; ++i)
            if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        return 0;
    }

    // Find the SHA-256 for `fileName` in a "HASH  name" sums file (as written by
    // CI). Returns the lower-case hex hash, or "" if absent / malformed.
    inline std::wstring Sha256ForFile(std::wstring const& sums, std::wstring const& fileName)
    {
        size_t pos = 0;
        while (pos < sums.size())
        {
            size_t eol = sums.find_first_of(L"\r\n", pos);
            std::wstring line = sums.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
            pos = (eol == std::wstring::npos) ? sums.size() : eol + 1;
            size_t sp = line.find_first_of(L" \t");
            if (sp != 64) continue;
            std::wstring hash = line.substr(0, 64);
            size_t nameStart = line.find_first_not_of(L" \t*", sp);
            if (nameStart == std::wstring::npos) continue;
            std::wstring name = line.substr(nameStart);
            while (!name.empty() && (name.back() == L' ' || name.back() == L'\t')) name.pop_back();
            if (ToLower(name) != ToLower(fileName)) continue;
            bool hex = true;
            for (wchar_t c : hash)
                if (!std::iswxdigit(c)) { hex = false; break; }
            if (hex) return ToLower(hash);
        }
        return {};
    }

    // Guest OS line for the details panel, from what the guest itself reports
    // to Hyper-V (KVP GuestIntrinsicExchangeItems). Nothing is guessed:
    //  - Windows: Windows 11 still calls itself "Windows 10 <edition>" (kept by
    //    Microsoft for app compatibility); only the build tells them apart
    //    (22000 and later = Windows 11), so the name is corrected from it.
    //    -> "Windows 11 Home (build 26100)"
    //  - Linux (hv_kvp_daemon) and other systems: OSName is os-release NAME,
    //    OSMajorVersion is os-release VERSION_ID and OSBuildNumber is the
    //    kernel release, so it is labelled as such.
    //    -> "Ubuntu 24.04 (kernel 6.8.0-45-generic)"
    //  - Nothing from KVP: Hyper-V's own summary name if it has one, otherwise
    //    `notReported`.
    inline std::wstring FormatGuestOs(std::wstring const& name, std::wstring const& majorVersion,
                                      std::wstring const& buildNumber, std::wstring const& summaryName,
                                      std::wstring const& buildLabel, std::wstring const& kernelLabel,
                                      std::wstring const& notReported)
    {
        auto trim = [](std::wstring v) {
            size_t a = v.find_first_not_of(L" \t\r\n");
            if (a == std::wstring::npos) return std::wstring{};
            size_t b = v.find_last_not_of(L" \t\r\n");
            return v.substr(a, b - a + 1);
        };
        std::wstring n = trim(name), major = trim(majorVersion), build = trim(buildNumber);
        if (n.empty())
        {
            std::wstring summary = trim(summaryName);
            return summary.empty() ? notReported : summary;
        }
        if (n.rfind(L"Windows", 0) == 0)
        {
            // All-digit build only; anything else is shown as reported.
            bool digits = !build.empty() && build.size() <= 9 &&
                std::all_of(build.begin(), build.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
            if (digits && std::stoul(build) >= 22000 && n.rfind(L"Windows 10", 0) == 0 &&
                (n.size() == 10 || n[10] == L' '))
                n = L"Windows 11" + n.substr(10);
            return build.empty() ? n : n + L" (" + buildLabel + L" " + build + L")";
        }
        std::wstring out = n;
        if (!major.empty() && n.find(major) == std::wstring::npos)
            out += L" " + major;
        if (!build.empty())
            out += L" (" + kernelLabel + L" " + build + L")";
        return out;
    }

    // Value of `key` in "key=value" lines (as sent by the guest tools agent).
    // Unknown keys are ignored, so either side can add keys later. The value
    // comes from inside the VM (untrusted): control characters are dropped,
    // it is trimmed and capped at 200 characters.
    inline std::wstring InfoValue(std::wstring const& info, std::wstring const& key)
    {
        size_t pos = 0;
        while (pos <= info.size())
        {
            size_t eol = info.find(L'\n', pos);
            std::wstring line = info.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
            pos = (eol == std::wstring::npos) ? info.size() + 1 : eol + 1;
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos || line.substr(0, eq) != key) continue;
            std::wstring v;
            for (wchar_t c : line.substr(eq + 1))
                if (c >= 0x20 && c != 0x7F) v += c;
            size_t a = v.find_first_not_of(L' ');
            if (a == std::wstring::npos) return {};
            v = v.substr(a, v.find_last_not_of(L' ') - a + 1);
            if (v.size() > 200) v.resize(200);
            return v;
        }
        return {};
    }

    // True if the comma-separated `list` contains `item` exactly.
    inline bool ListHas(std::wstring const& list, std::wstring const& item)
    {
        size_t pos = 0;
        while (pos <= list.size())
        {
            size_t c = list.find(L',', pos);
            std::wstring tok = list.substr(pos, c == std::wstring::npos ? std::wstring::npos : c - pos);
            while (!tok.empty() && tok.front() == L' ') tok.erase(tok.begin());
            while (!tok.empty() && tok.back() == L' ') tok.pop_back();
            if (tok == item) return true;
            if (c == std::wstring::npos) break;
            pos = c + 1;
        }
        return false;
    }

    // Guest OS line from the guest tools agent: the name Windows gives itself
    // (WMI Win32_OperatingSystem.Caption, the source Microsoft recommends),
    // so a future Windows shows its own name with no rule to update here.
    //   -> "Microsoft Windows 11 Home (version 24H2, build 26100.2605)"
    // Empty if the agent sent no name (the caller then uses FormatGuestOs).
    inline std::wstring FormatAgentOs(std::wstring const& info, std::wstring const& versionLabel,
                                      std::wstring const& buildLabel)
    {
        std::wstring name = InfoValue(info, L"name");
        if (name.empty()) return {};
        std::wstring display = InfoValue(info, L"displayVersion");
        std::wstring build = InfoValue(info, L"build");
        std::wstring ubr = InfoValue(info, L"ubr");
        std::wstring details;
        if (!display.empty()) details = versionLabel + L" " + display;
        if (!build.empty())
        {
            if (!details.empty()) details += L", ";
            details += buildLabel + L" " + build + (ubr.empty() ? L"" : L"." + ubr);
        }
        return details.empty() ? name : name + L" (" + details + L")";
    }

    // Agent versions are "major.minor"; true if `version` is at least major.minor.
    inline bool AgentAtLeast(std::wstring const& version, int major, int minor)
    {
        std::array<int, 4> v{};
        if (!ParseVersionTag(version, v)) return false;
        return v[0] > major || (v[0] == major && v[1] >= minor);
    }
}
