// SPDX-License-Identifier: GPL-3.0-only
#include "core.h"

#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cwchar>

namespace ed::driver_setup {
namespace {

bool equalsNoCase(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

std::string escapeXml(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        default: out += c;
        }
    }
    return out;
}

} // namespace

Options parseArguments(const std::vector<std::wstring>& args) {
    Options o;
    auto fail = [&o](std::wstring text) {
        if (o.error.empty()) o.error = std::move(text);
    };
    bool installOption = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        auto value = [&](std::wstring& into) {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with(L"--")) {
                fail(a + L" needs a value");
                return false;
            }
            into = args[++i];
            return true;
        };
        auto command = [&](Command c) {
            if (o.command != Command::None) fail(L"more than one command");
            o.command = c;
        };
        std::wstring text;
        if (a == L"install" || a == L"repair") command(Command::Install);
        else if (a == L"uninstall") command(Command::Uninstall);
        else if (a == L"restart") command(Command::Restart);
        else if (a == L"status") command(Command::Status);
        else if (a == L"--dry-run") o.dryRun = true;
        else if (a == L"--force") o.force = true;
        else if (a == L"--help" || a == L"-h" || a == L"/?") o.help = true;
        else if (a == L"--log") value(o.logFile);
        else if (a == L"--package") value(o.packageDir);
        else if (a == L"--gpu") {
            installOption = true;
            if (value(text)) {
                const bool control = std::any_of(text.begin(), text.end(), [](wchar_t c) { return c < 0x20; });
                if (control || text.size() > 127) fail(L"--gpu is not an adapter name");
                else o.gpu = text;
            }
        } else {
            fail(L"unknown argument: " + a);
        }
    }
    if (!o.help && o.command == Command::None) fail(L"no command");
    if (installOption && o.command != Command::Install) fail(L"--gpu belongs to install");
    return o;
}

const char* commandName(Command command) {
    switch (command) {
    case Command::Install: return "install";
    case Command::Uninstall: return "uninstall";
    case Command::Restart: return "restart";
    case Command::Status: return "status";
    default: return "";
    }
}

std::wstring usageText() {
    return L"wifidisplay-driver-setup - installs the virtual screen component (driver MttVDD and its service)\n"
           L"\n"
           L"  wifidisplay-driver-setup install [--gpu auto|default|<adapter name>]   (also: repair, update)\n"
           L"  wifidisplay-driver-setup uninstall [--force]\n"
           L"  wifidisplay-driver-setup restart [--force]\n"
           L"  wifidisplay-driver-setup status\n"
           L"\n"
           L"--gpu: the graphics adapter that renders the virtual screens (DXGI description). auto (default)\n"
           L"keeps the configured one, else lets the driver choose (the one with most memory).\n"
           L"\n"
           L"Options for every command:\n"
           L"  --dry-run        print what would be done and change nothing\n"
           L"  --log <file>     write the result to <file> as one JSON line\n"
           L"  --package <dir>  driver package folder (default: <exe folder>\\driver)\n"
           L"--force: act on a driver that another program installed.\n"
           L"\n"
           L"Exit codes:\n"
           L"  0     success\n"
           L"  1     unexpected failure\n"
           L"  2     invalid arguments\n"
           L"  3     driver package or service program rejected (hash or signature)\n"
           L"  4     the driver was installed by another program; nothing changed\n"
           L"  5     administrator rights required\n"
           L"  6     configuration or registry could not be written\n"
           L"  7     installation failed\n"
           L"  8     removal or restart failed\n"
           L"  10    done, but the previous display arrangement could not be restored\n"
           L"  11    not installed\n"
           L"  12    installed, but no virtual screen appeared through the service\n"
           L"  3010  done, a reboot is required\n";
}

std::string generateSettingsXml(int monitors, std::wstring_view gpu) {
    // The first mode is the preferred one (PreferredMonitorModeIdx = 0 in the driver).
    static constexpr int kSizes[][2] = {{1920, 1080}, {1280, 720},  {1366, 768},  {1600, 900},
                                        {1920, 1200}, {2560, 1440}, {2560, 1600}, {3840, 2160}};
    std::string modes;
    for (const auto& size : kSizes) {
        for (const int rate : {60, 75, 30}) {  // 75: see kModes
            modes += "        <resolution><width>" + std::to_string(size[0]) + "</width><height>" +
                     std::to_string(size[1]) + "</height><refresh_rate>" + std::to_string(rate) +
                     "</refresh_rate></resolution>\n";
        }
    }

    // The driver looks settings up by element name alone and takes the first match (every "enabled" reads
    // the first one), so the section order follows the sample file and all of them stay false.
    std::string xml = "<?xml version='1.0' encoding='utf-8'?>\n"
                      "<!-- Written by wifidisplay-driver-setup (Extended Display). -->\n"
                      "<vdd_settings>\n"
                      "    <monitors>\n"
                      "        <count>" + std::to_string(monitors) + "</count>\n"
                      "    </monitors>\n"
                      "    <gpu>\n"
                      "        <friendlyname>" + escapeXml(toUtf8(gpu)) + "</friendlyname>\n"
                      "    </gpu>\n"
                      "    <global>\n"
                      "    </global>\n"
                      "    <resolutions>\n" + modes +
                      "    </resolutions>\n";
    xml += R"(    <logging>
        <SendLogsThroughPipe>false</SendLogsThroughPipe>
        <logging>false</logging>
        <debuglogging>false</debuglogging>
    </logging>
    <colour>
        <SDR10bit>false</SDR10bit>
        <HDRPlus>false</HDRPlus>
        <ColourFormat>RGB</ColourFormat>
    </colour>
    <cursor>
        <HardwareCursor>true</HardwareCursor>
        <CursorMaxX>128</CursorMaxX>
        <CursorMaxY>128</CursorMaxY>
        <AlphaCursorSupport>true</AlphaCursorSupport>
        <XorCursorSupportLevel>2</XorCursorSupportLevel>
    </cursor>
    <edid>
        <CustomEdid>false</CustomEdid>
        <CustomDisplayId>false</CustomDisplayId>
        <PreventSpoof>false</PreventSpoof>
        <EdidCeaOverride>false</EdidCeaOverride>
    </edid>
    <iddcx>
        <D3D12SwapChain>true</D3D12SwapChain>
        <VirtualI2c>false</VirtualI2c>
        <StaticDesktopReencodeFrameCount>0</StaticDesktopReencodeFrameCount>
    </iddcx>
    <edid_integration>
        <enabled>false</enabled>
        <auto_configure_from_edid>false</auto_configure_from_edid>
        <edid_profile_path>EDID/monitor_profile.xml</edid_profile_path>
        <override_manual_settings>false</override_manual_settings>
        <fallback_on_error>true</fallback_on_error>
    </edid_integration>
    <hdr_advanced>
        <hdr10_static_metadata>
            <enabled>false</enabled>
            <max_display_mastering_luminance>1000.0</max_display_mastering_luminance>
            <min_display_mastering_luminance>0.05</min_display_mastering_luminance>
            <max_content_light_level>1000</max_content_light_level>
            <max_frame_avg_light_level>400</max_frame_avg_light_level>
        </hdr10_static_metadata>
        <color_primaries>
            <enabled>false</enabled>
            <red_x>0.640</red_x>
            <red_y>0.330</red_y>
            <green_x>0.300</green_x>
            <green_y>0.600</green_y>
            <blue_x>0.150</blue_x>
            <blue_y>0.060</blue_y>
            <white_x>0.3127</white_x>
            <white_y>0.3290</white_y>
        </color_primaries>
        <color_space>
            <enabled>false</enabled>
            <gamma_correction>2.2</gamma_correction>
            <primary_color_space>sRGB</primary_color_space>
            <enable_matrix_transform>false</enable_matrix_transform>
        </color_space>
    </hdr_advanced>
    <auto_resolutions>
        <enabled>false</enabled>
        <source_priority>manual</source_priority>
        <edid_mode_filtering>
            <min_refresh_rate>24</min_refresh_rate>
            <max_refresh_rate>240</max_refresh_rate>
            <exclude_fractional_rates>false</exclude_fractional_rates>
            <min_resolution_width>640</min_resolution_width>
            <min_resolution_height>480</min_resolution_height>
            <max_resolution_width>7680</max_resolution_width>
            <max_resolution_height>4320</max_resolution_height>
        </edid_mode_filtering>
        <preferred_mode>
            <use_edid_preferred>false</use_edid_preferred>
            <fallback_width>1920</fallback_width>
            <fallback_height>1080</fallback_height>
            <fallback_refresh>60</fallback_refresh>
        </preferred_mode>
    </auto_resolutions>
    <color_advanced>
        <bit_depth_management>
            <auto_select_from_color_space>false</auto_select_from_color_space>
            <force_bit_depth>8</force_bit_depth>
            <fp16_surface_support>true</fp16_surface_support>
        </bit_depth_management>
        <color_format_extended>
            <sdr_white_level>80.0</sdr_white_level>
        </color_format_extended>
    </color_advanced>
</vdd_settings>
)";
    return xml;
}

bool multiSzContains(const wchar_t* multiSz, size_t chars, std::wstring_view id) {
    size_t start = 0;
    while (start < chars && multiSz[start] != L'\0') {
        const size_t length = wcsnlen(multiSz + start, chars - start);
        if (equalsNoCase({multiSz + start, length}, id)) return true;
        start += length + 1;
    }
    return false;
}

const std::array<PackageFile, 3> kPackageFiles{{
    {L"MttVDD.inf", "550d211fe481e74dfe3f9d724ed78be48b3a9113405965d683d9373e8d672f5d"},
    {L"MttVDD.cat", "08a0093fc9b2e32b287a6f8a77ca4de0a31830d29fc33d2b13a918dc859468f6"},
    {L"MttVDD.dll", "c9ca837f57a98fbd43bc416a7f535a95843626e7759eaf85cf0cd7ce334dbb05"},
}};

std::optional<std::string> sha256Of(HANDLE file) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return std::nullopt;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) < 0) return std::nullopt;
    std::vector<unsigned char> buffer(64 * 1024);
    unsigned char digest[32]{};
    bool ok = true;
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) ok = false;
        if (!ok || read == 0) break;
        ok = BCryptHashData(hash, buffer.data(), read, 0) >= 0;
    }
    ok = ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    BCryptDestroyHash(hash);
    if (!ok) return std::nullopt;
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (const unsigned char b : digest) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

PackageLock::~PackageLock() {
    for (HANDLE file : files_) CloseHandle(file);
}

bool PackageLock::open(const std::wstring& dir, std::wstring& error) {
    for (const PackageFile& entry : kPackageFiles) {
        const std::wstring path = dir + L"\\" + entry.name;
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            error = L"cannot open " + path + L" (error " + std::to_wstring(GetLastError()) + L")";
            return false;
        }
        files_.push_back(file);
        const auto hash = sha256Of(file);
        if (!hash || *hash != entry.sha256) {
            error = L"SHA-256 mismatch: " + path;
            return false;
        }
    }
    return true;
}

std::optional<std::wstring> resolveRenderGpu(std::wstring_view requested, const std::vector<std::wstring>& adapters,
                                             std::wstring_view configured) {
    auto find = [&adapters](std::wstring_view name) -> std::optional<std::wstring> {
        for (const auto& adapter : adapters) {
            if (equalsNoCase(adapter, name)) return adapter;
        }
        return std::nullopt;
    };
    if (equalsNoCase(requested, L"default")) return L"default";
    if (equalsNoCase(requested, L"auto")) return find(configured).value_or(L"default");
    return find(requested);
}

std::wstring friendlyNameOf(std::wstring_view xml) {
    constexpr std::wstring_view kOpen = L"<friendlyname>";
    const size_t start = xml.find(kOpen);
    const size_t end = xml.find(L"</friendlyname>");
    if (start == std::wstring_view::npos || end == std::wstring_view::npos || end < start + kOpen.size()) return {};
    std::wstring name(xml.substr(start + kOpen.size(), end - start - kOpen.size()));
    for (const auto& [entity, c] : {std::pair{L"&lt;", L"<"}, {L"&gt;", L">"}, {L"&amp;", L"&"}}) {
        for (size_t at = name.find(entity); at != std::wstring::npos; at = name.find(entity, at + 1)) {
            name.replace(at, wcslen(entity), c);
        }
    }
    return name;
}

std::wstring serviceProgram(std::wstring_view imagePath, std::wstring_view directory) {
    for (const wchar_t* name : {kServiceExe, kOldServiceExe}) {
        const std::wstring program = std::wstring(directory) + L"\\" + name;
        if (equalsNoCase(imagePath, L"\"" + program + L"\"")) return std::wstring(imagePath.substr(1, program.size()));
    }
    return {};
}

host::DriverState classify(const InstallFacts& f) {
    using host::DriverState;
    if (!f.marker) return DriverState::NotInstalled;
    if (f.design == 0u) return DriverState::Broken;
    if (f.design != kDesign || f.driverVersion != kDriverVersion) return DriverState::UpdateNeeded;
    if (!f.packagePresent || !f.serviceExists || f.serviceDisabled || !f.serviceImagePresent) {
        return DriverState::Broken;
    }
    return DriverState::Installed;
}

bool updateAvailable(const InstallFacts& f) {
    return classify(f) == host::DriverState::Installed && f.modes.value_or(0) < kModes;
}

SetupPlan planInstall(const SetupFacts& f) {
    SetupPlan p;
    if (f.rootDevices > 0 && !f.install.marker) {
        p.refuse = true;
        return p;
    }
    p.removeRootDevices = f.rootDevices > 0;
    p.removePackages = !f.oldPackages.empty();
    p.stagePackage = !f.install.packagePresent;
    p.writeSettings = f.settingsChanged;
    p.copyService = !f.serviceFileCurrent;
    p.configureService = !f.install.serviceExists || f.install.serviceDisabled || !f.serviceConfigured;
    // A running service holds the screens and the file; it starts again on demand.
    p.stopService = f.serviceRunning && (p.removeRootDevices || p.removePackages || p.stagePackage ||
                                         p.writeSettings || p.copyService || p.configureService);
    p.writeMarker = !f.install.marker || f.install.design != kDesign || f.install.driverVersion != kDriverVersion ||
                    f.install.modes.value_or(0) < kModes || p.stagePackage;
    return p;
}

std::optional<DWORD> designAfterCheck(std::optional<DWORD> current, bool passed, bool rebootRequired) {
    if (current != 0u && current != kDesign) return std::nullopt;
    const DWORD design = passed || rebootRequired ? kDesign : 0;
    if (design == *current) return std::nullopt;
    return design;
}

bool isVddInf(std::string_view bytes) {
    std::string text;
    if (bytes.size() >= 2 && bytes[0] == '\xff' && bytes[1] == '\xfe') {
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) text += bytes[i + 1] ? '?' : bytes[i];
    } else {
        text = bytes;
    }
    for (char& c : text) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return text.find("root\\mttvdd") != std::string::npos && text.find("mttvdd.cat") != std::string::npos;
}

bool isPublishedInfName(std::wstring_view name) {
    if (name.size() < 8 || !equalsNoCase(name.substr(0, 3), L"oem") ||
        !equalsNoCase(name.substr(name.size() - 4), L".inf")) {
        return false;
    }
    const auto digits = name.substr(3, name.size() - 7);
    return std::all_of(digits.begin(), digits.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

bool isScreenDeviceId(std::wstring_view id) {
    constexpr std::wstring_view kPrefix = L"SWD\\ExtendedDisplay\\";
    return id.size() > kPrefix.size() && equalsNoCase(id.substr(0, kPrefix.size()), kPrefix);
}

std::string toUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

std::string toJsonLine(const Result& r) {
    nlohmann::ordered_json j;
    j["command"] = commandName(r.command);
    j["ok"] = r.exitCode == kOk || r.exitCode == kRebootRequired;
    j["exitCode"] = r.exitCode;
    j["dryRun"] = r.dryRun;
    j["rebootRequired"] = r.rebootRequired;
    j["message"] = toUtf8(r.message);
    j["state"] = r.state;
    j["updateAvailable"] = r.updateAvailable;
    j["driverVersion"] = toUtf8(r.driverVersion);
    j["serviceRunning"] = r.serviceRunning;
    j["installedByUs"] = r.installedByUs;
    j["monitors"] = r.monitors;
    return j.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
}

} // namespace ed::driver_setup
