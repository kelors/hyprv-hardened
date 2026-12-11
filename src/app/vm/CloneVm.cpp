#include "CloneVm.h"

#include <windows.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Json.h>

#include <string>
#include <vector>

extern void HyprvAppLog(const wchar_t* fmt, ...);

namespace hyprv::app::vm
{
    namespace
    {
        constexpr int kCloneScriptResource = 201;   // see hyprv.rc

        std::string LoadScript()
        {
            HMODULE mod = GetModuleHandleW(nullptr);
            HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(kCloneScriptResource), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
            if (!res) return {};
            HGLOBAL h = LoadResource(mod, res);
            DWORD size = SizeofResource(mod, res);
            auto* p = h ? static_cast<const char*>(LockResource(h)) : nullptr;
            return p ? std::string(p, size) : std::string{};
        }

        std::wstring Base64(std::vector<unsigned char> const& in)
        {
            static const wchar_t* k = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::wstring out;
            size_t i = 0;
            for (; i + 2 < in.size(); i += 3)
            {
                unsigned v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
                out += k[(v >> 18) & 63]; out += k[(v >> 12) & 63]; out += k[(v >> 6) & 63]; out += k[v & 63];
            }
            if (i + 1 == in.size())
            {
                unsigned v = in[i] << 16;
                out += k[(v >> 18) & 63]; out += k[(v >> 12) & 63]; out += L"==";
            }
            else if (i + 2 == in.size())
            {
                unsigned v = (in[i] << 16) | (in[i + 1] << 8);
                out += k[(v >> 18) & 63]; out += k[(v >> 12) & 63]; out += k[(v >> 6) & 63]; out += L'=';
            }
            return out;
        }

        // -EncodedCommand payload: UTF-16LE, base64. The bootstrap reads the real
        // script from stdin and makes stdout UTF-8 (Hyper-V messages are localized).
        std::wstring EncodedBootstrap()
        {
            const std::wstring boot =
                L"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
                L"$s=[Console]::In.ReadToEnd(); & ([scriptblock]::Create($s))";
            std::vector<unsigned char> bytes;
            for (wchar_t c : boot) { bytes.push_back(static_cast<unsigned char>(c & 0xFF)); bytes.push_back(static_cast<unsigned char>(c >> 8)); }
            return Base64(bytes);
        }

        std::wstring Utf8ToWide(std::string const& s)
        {
            if (s.empty()) return {};
            int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
            return w;
        }

        std::wstring RequestJson(CloneRequest const& r)
        {
            using namespace winrt::Windows::Data::Json;
            JsonObject o;
            o.SetNamedValue(L"sourceId", JsonValue::CreateStringValue(r.sourceGuid));
            if (!r.snapshotGuid.empty())
                o.SetNamedValue(L"snapshotId", JsonValue::CreateStringValue(r.snapshotGuid));
            o.SetNamedValue(L"name", JsonValue::CreateStringValue(r.name));
            o.SetNamedValue(L"destination", JsonValue::CreateStringValue(r.destination));
            o.SetNamedValue(L"linked", JsonValue::CreateBooleanValue(r.linked));
            o.SetNamedValue(L"includeSnapshots", JsonValue::CreateBooleanValue(r.includeSnapshots));
            o.SetNamedValue(L"newMacs", JsonValue::CreateBooleanValue(r.newMacs));
            o.SetNamedValue(L"start", JsonValue::CreateBooleanValue(r.start));
            return std::wstring{ o.Stringify() };
        }

        // Current environment + HYPRV_CLONE=<json> (data, never code).
        std::vector<wchar_t> BuildEnvironment(std::wstring const& json)
        {
            std::vector<wchar_t> env;
            if (wchar_t* block = GetEnvironmentStringsW())
            {
                for (const wchar_t* p = block; *p; p += wcslen(p) + 1)
                {
                    if (_wcsnicmp(p, L"HYPRV_CLONE=", 12) == 0) continue;
                    env.insert(env.end(), p, p + wcslen(p) + 1);
                }
                FreeEnvironmentStringsW(block);
            }
            std::wstring var = L"HYPRV_CLONE=" + json;
            env.insert(env.end(), var.begin(), var.end());
            env.push_back(L'\0');
            env.push_back(L'\0');
            return env;
        }

        struct Handle
        {
            HANDLE h = nullptr;
            ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
            void reset() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = nullptr; }
        };
    }

    CloneResult RunClone(CloneRequest const& req,
                         std::function<void(int, std::wstring const&)> const& progress)
    {
        CloneResult result;
        const std::string script = LoadScript();
        if (script.empty()) { result.error = L"Clone script missing from the executable."; return result; }

        wchar_t sysRoot[MAX_PATH] = {};
        if (!GetSystemWindowsDirectoryW(sysRoot, MAX_PATH)) { result.error = L"Windows folder not found."; return result; }
        const std::wstring ps = std::wstring{ sysRoot } + L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        std::wstring cmd = L"\"" + ps + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " +
                           EncodedBootstrap();

        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        Handle inRead, inWrite, outRead, outWrite;
        if (!CreatePipe(&inRead.h, &inWrite.h, &sa, 1 << 16) || !CreatePipe(&outRead.h, &outWrite.h, &sa, 1 << 16))
        { result.error = L"Couldn't create pipes."; return result; }
        SetHandleInformation(inWrite.h, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outRead.h, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{ sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inRead.h;
        si.hStdOutput = outWrite.h;
        si.hStdError = outWrite.h;
        PROCESS_INFORMATION pi{};
        auto env = BuildEnvironment(RequestJson(req));
        if (!CreateProcessW(ps.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, env.data(), nullptr, &si, &pi))
        {
            result.error = L"Couldn't start PowerShell (error " + std::to_wstring(GetLastError()) + L").";
            return result;
        }
        Handle proc{ pi.hProcess }, thread{ pi.hThread };
        inRead.reset();
        outWrite.reset();

        // Feed the script, then close stdin so ReadToEnd() returns.
        DWORD written = 0;
        WriteFile(inWrite.h, script.data(), static_cast<DWORD>(script.size()), &written, nullptr);
        inWrite.reset();

        std::vector<std::wstring> otherLines;
        std::string pending;
        auto handleLine = [&](std::string const& raw)
        {
            std::wstring line = Utf8ToWide(raw);
            while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
            if (line.empty()) return;
            if (line.rfind(L"@@PROGRESS ", 0) == 0)
            {
                std::wstring rest = line.substr(11);
                size_t sp = rest.find(L' ');
                int pct = _wtoi(rest.substr(0, sp).c_str());
                std::wstring stage = sp == std::wstring::npos ? L"" : rest.substr(sp + 1);
                if (progress) progress(pct, stage);
            }
            else if (line.rfind(L"@@WARN ", 0) == 0)   result.warnings.push_back(line.substr(7));
            else if (line.rfind(L"@@OK ", 0) == 0)     { result.ok = true; result.newGuid = line.substr(5); }
            else if (line.rfind(L"@@ERROR ", 0) == 0)  result.error = line.substr(8);
            else if (otherLines.size() < 20)          otherLines.push_back(line);
        };
        char buf[4096];
        DWORD got = 0;
        while (ReadFile(outRead.h, buf, sizeof(buf), &got, nullptr) && got > 0)
        {
            pending.append(buf, got);
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos)
            {
                handleLine(pending.substr(0, nl));
                pending.erase(0, nl + 1);
            }
        }
        if (!pending.empty()) handleLine(pending);
        WaitForSingleObject(proc.h, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(proc.h, &code);

        if (!result.ok && result.error.empty())
        {
            result.error = L"PowerShell exited with code " + std::to_wstring(code) + L".";
            for (auto const& l : otherLines) result.error += L"\n" + l;
        }
        HyprvAppLog(L"[clone] %s -> ok=%d id=%s err=%s", req.name.c_str(), result.ok ? 1 : 0,
                    result.newGuid.c_str(), result.error.c_str());
        return result;
    }
}
