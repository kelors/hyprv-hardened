#pragma once
// hyprv-hardened: small pure helpers (no Windows / WinRT / WMI dependency) so
// they can be unit-tested in CI (tests/pure_tests.cpp) and shared by the app.

#include <algorithm>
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

    // Normalise a file path for comparison: '/' -> '\', lower-case.
    inline std::wstring NormPath(std::wstring p)
    {
        std::replace(p.begin(), p.end(), L'/', L'\\');
        return ToLower(std::move(p));
    }
}
