// hyprv-hardened: unit tests for src/shared/PureHelpers.h (no Windows/WinRT
// needed). Built and run by CI:  cl /std:c++20 /EHsc /W4 /I src\shared tests\pure_tests.cpp
#include "PureHelpers.h"

#include <cstdio>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

using namespace hyprv::pure;

static int g_failures = 0;
static int g_checks   = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) { ++g_failures;                                         \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); }    \
    } while (0)

static void TestNumOr()
{
    const double nan = std::nan("");
    CHECK(NumOr<uint32_t>(nan, 7u) == 7u);                       // cleared box
    CHECK(NumOr<uint32_t>(-1.0, 7u) == 7u);                      // negative
    CHECK(NumOr<uint32_t>(42.0, 7u) == 42u);
    CHECK(NumOr<uint16_t>(65535.0, 3) == 3);                     // == max -> fallback (>=)
    CHECK(NumOr<uint16_t>(65534.0, 3) == 65534);
    CHECK(NumOr<uint64_t>(18446744073709551616.0, 9ull) == 9ull); // 2^64 must not be cast
    CHECK(NumOr<uint64_t>(4096.0, 9ull) == 4096ull);
}

static void TestParseVlanList()
{
    CHECK(ParseVlanList(L"").empty());
    CHECK((ParseVlanList(L"10,20; 30") == std::vector<uint16_t>{ 10, 20, 30 }));
    CHECK((ParseVlanList(L"3-1") == std::vector<uint16_t>{ 1, 2, 3 }));      // reversed range
    CHECK((ParseVlanList(L"0,4095,5") == std::vector<uint16_t>{ 5 }));       // out of range skipped
    CHECK(ParseVlanList(L"abc, ,-").empty());                                // garbage skipped
    // Used to overflow `int` and spin forever: must clamp to 1..4094.
    auto big = ParseVlanList(L"1-2147483647");
    CHECK(big.size() == 4094 && big.front() == 1 && big.back() == 4094);
    CHECK(ParseVlanList(L"99999999999999").empty());                         // stoi overflow
    CHECK((ParseVlanList(L"4090-5000") == std::vector<uint16_t>{ 4090, 4091, 4092, 4093, 4094 }));
}

static void TestWmiPaths()
{
    CHECK(WmiRelPathLower(L"\\\\HOST\\root\\virtualization\\v2:Msvm_DiskDrive.DeviceID=\"X\"")
          == L"msvm_diskdrive.deviceid=\"x\"");
    CHECK(WmiRelPathLower(L"Msvm_DiskDrive.DeviceID=\"X\"") == L"msvm_diskdrive.deviceid=\"x\"");
    CHECK(WmiRelPathLower(L"\\\\HOST\\root\\virtualization\\v2:Msvm_DiskDrive.DeviceID=\"X\"")
          == WmiRelPathLower(L"Msvm_DiskDrive.DeviceID=\"x\""));
}

static void TestInstanceIds()
{
    CHECK(SystemIdFromInstanceId(L"Microsoft:ABCD-1234\\83F8638B\\0\\0\\D")
          == L"abcd-1234");
    CHECK(SystemIdFromInstanceId(L"Microsoft:ABCD-1234") == L"abcd-1234");
    CHECK(SystemIdFromInstanceId(L"Other:ABCD").empty());
    CHECK(SystemIdFromInstanceId(L"").empty());
}

static void TestCimXml()
{
    const std::wstring xml =
        L"<INSTANCE CLASSNAME=\"Msvm_VirtualHardDiskSettingData\">"
        L"<PROPERTY NAME=\"Path\" TYPE=\"string\"><VALUE>C:\\VMs\\child.avhdx</VALUE></PROPERTY>"
        L"<PROPERTY NAME=\"ParentPath\" TYPE=\"string\"><VALUE>C:\\VMs\\base &amp; co.vhdx</VALUE></PROPERTY>"
        L"<PROPERTY NAME=\"Empty\" TYPE=\"string\"></PROPERTY>"
        L"<PROPERTY NAME=\"Format\" TYPE=\"uint16\"><VALUE>3</VALUE></PROPERTY>"
        L"</INSTANCE>";
    CHECK(CimXmlStringProperty(xml, L"ParentPath") == L"C:\\VMs\\base & co.vhdx");
    CHECK(CimXmlStringProperty(xml, L"Path") == L"C:\\VMs\\child.avhdx");
    CHECK(CimXmlStringProperty(xml, L"Empty").empty());     // NULL value
    CHECK(CimXmlStringProperty(xml, L"Missing").empty());
    CHECK(XmlUnescape(L"&lt;a&gt; &quot;b&quot; &amp;amp;") == L"<a> \"b\" &amp;");
}

static void TestNormPath()
{
    CHECK(NormPath(L"C:/VMs/Disk.VHDX") == NormPath(L"c:\\vms\\disk.vhdx"));
}

static void TestWql()
{
    CHECK(WqlStringContent(L"Default Switch") == L"Default Switch");
    CHECK(WqlStringContent(L"David's switch") == L"David\\'s switch");
    CHECK(WqlStringContent(L"a\\b") == L"a\\\\b");
}

static void TestVersions()
{
    std::array<int, 4> v{};
    CHECK(ParseVersionTag(L"v1.4.0-hardened", v) && (v == std::array<int, 4>{ 1, 4, 0, 0 }));
    CHECK(ParseVersionTag(L"1.4.0.0", v) && (v == std::array<int, 4>{ 1, 4, 0, 0 }));
    CHECK(ParseVersionTag(L"v2", v) && (v == std::array<int, 4>{ 2, 0, 0, 0 }));
    CHECK(!ParseVersionTag(L"hardened", v));
    CHECK(!ParseVersionTag(L"", v));
    CHECK(CompareVersions({ 1, 4, 0, 0 }, { 1, 10, 0, 0 }) < 0);   // numeric, not lexical
    CHECK(CompareVersions({ 1, 4, 0, 0 }, { 1, 4, 0, 0 }) == 0);
    CHECK(CompareVersions({ 2, 0, 0, 0 }, { 1, 9, 9, 9 }) > 0);
}

static void TestSha256Sums()
{
    const std::wstring sums =
        L"313DA835F85366E083F4B353242926FDF5836FC5B6E16FB0ACA7C2F60EDD3CA6  HyprV-Hardnd-x64.zip\r\n"
        L"2E13617F041D45121994FFA4A1909E4BB3520D7C12120109CD0E1DFF8D69D9F1  HyprV-Hardnd-Setup-x64.exe\r\n"
        L"BADLINE\r\n";
    CHECK(Sha256ForFile(sums, L"HyprV-Hardnd-Setup-x64.exe")
          == L"2e13617f041d45121994ffa4a1909e4bb3520d7c12120109cd0e1dff8d69d9f1");
    CHECK(Sha256ForFile(sums, L"hyprv-hardnd-x64.zip").size() == 64);
    CHECK(Sha256ForFile(sums, L"missing.exe").empty());
    CHECK(Sha256ForFile(L"XYZ  a.exe", L"a.exe").empty());
}

static void TestGuestOs()
{
    auto f = [](wchar_t const* n, wchar_t const* m, wchar_t const* b, wchar_t const* sum = L"") {
        return FormatGuestOs(n, m, b, sum, L"build", L"kernel", L"Not reported by the VM");
    };
    CHECK(f(L"Windows 10 Home", L"10", L"26100") == L"Windows 11 Home (build 26100)");
    CHECK(f(L"Windows 10 Pro", L"10", L"22000") == L"Windows 11 Pro (build 22000)");
    CHECK(f(L"Windows 10 Pro", L"10", L"19045") == L"Windows 10 Pro (build 19045)");      // real Windows 10
    CHECK(f(L"Windows 10 Home", L"10", L"10011") == L"Windows 10 Home (build 10011)");    // shown as reported
    CHECK(f(L"Windows Server 2022 Datacenter", L"10", L"20348") == L"Windows Server 2022 Datacenter (build 20348)");
    CHECK(f(L"Windows 10 Enterprise", L"10", L"") == L"Windows 10 Enterprise");           // no build: no guess
    CHECK(f(L"Windows 100", L"10", L"26100") == L"Windows 100 (build 26100)");            // only "Windows 10" exactly
    CHECK(f(L"Ubuntu", L"24.04", L"6.8.0-45-generic") == L"Ubuntu 24.04 (kernel 6.8.0-45-generic)");
    CHECK(f(L"Debian GNU/Linux", L"12", L"6.1.0-26-amd64") == L"Debian GNU/Linux 12 (kernel 6.1.0-26-amd64)");
    CHECK(f(L"Linux", L"", L"6.6.1") == L"Linux (kernel 6.6.1)");                       // no os-release
    CHECK(f(L"", L"", L"", L"Windows 10 Pro") == L"Windows 10 Pro");                     // summary only
    CHECK(f(L"", L"", L"") == L"Not reported by the VM");
    CHECK(f(L"  Ubuntu ", L" 24.04 ", L" 6.8.0 ") == L"Ubuntu 24.04 (kernel 6.8.0)");
}

static void TestAgentInfo()
{
    const std::wstring info = L"name=Microsoft Windows 11 Home \nversion=10.0.26100\nbuild=26100\nubr=2605\ndisplayVersion=24H2\nfuture=x\n";
    CHECK(InfoValue(info, L"name") == L"Microsoft Windows 11 Home");
    CHECK(InfoValue(info, L"ubr") == L"2605");
    CHECK(InfoValue(info, L"missing").empty());
    CHECK(InfoValue(L"name=a\tb\x01" L"c", L"name") == L"abc");                 // control chars dropped
    CHECK(InfoValue(L"name=" + std::wstring(500, L'x'), L"name").size() == 200);
    CHECK(InfoValue(L"xname=1\nname=2", L"name") == L"2");                    // whole key only
    CHECK(FormatAgentOs(info, L"version", L"build") == L"Microsoft Windows 11 Home (version 24H2, build 26100.2605)");
    CHECK(FormatAgentOs(L"name=Microsoft Windows 12 Pro\nbuild=30000", L"version", L"build")
          == L"Microsoft Windows 12 Pro (build 30000)");                        // a future name, shown as given
    CHECK(FormatAgentOs(L"name=Microsoft Windows Server 2025 Standard", L"version", L"build")
          == L"Microsoft Windows Server 2025 Standard");
    CHECK(FormatAgentOs(L"build=26100", L"version", L"build").empty());        // no name: caller falls back
    CHECK(ListHas(L"osinfo", L"osinfo") && ListHas(L"a, osinfo ,b", L"osinfo"));
    CHECK(!ListHas(L"osinfo2", L"osinfo") && !ListHas(L"", L"osinfo"));
    CHECK(AgentAtLeast(L"1.1", 1, 1) && AgentAtLeast(L"1.10", 1, 1) && AgentAtLeast(L"2.0", 1, 1));
    CHECK(!AgentAtLeast(L"1.0", 1, 1) && !AgentAtLeast(L"test", 1, 1) && !AgentAtLeast(L"", 1, 1));
}

int main()
{
    TestNumOr();
    TestParseVlanList();
    TestWmiPaths();
    TestInstanceIds();
    TestCimXml();
    TestNormPath();
    TestWql();
    TestVersions();
    TestSha256Sums();
    TestGuestOs();
    TestAgentInfo();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
