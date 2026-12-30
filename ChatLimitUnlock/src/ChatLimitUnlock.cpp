#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <cwctype>
#include <winver.h>
#include <winternl.h>

#pragma comment(lib, "Version.lib")

namespace
{
    constexpr wchar_t kGameModuleName[] = L"Palworld-Win64-Shipping.exe";
    constexpr wchar_t kHelperModuleName[] = L"ChatLimitUnlock.dll";

    constexpr std::uint32_t kOriginalLimit = 128;
    constexpr std::uint32_t kMinimumConfiguredLimit = 1;
    constexpr std::uint32_t kMaximumConfiguredLimit = 65535;

    struct Config
    {
        std::uint32_t chatLimit = kOriginalLimit;
        bool nativeDiagnostics = false;
        bool chatDiagnostics = false;
        bool verboseLogging = false;
    };

    Config g_config{};
    std::uint32_t g_targetLimit = kOriginalLimit;
    bool g_nativeDetails = false;

    enum class State : int
    {
        Unchecked,
        Applied,
        Restored,
        Failed,
        AppliedWarning,
        RestoreWarning
    };

    std::mutex g_mutex;
    State g_state = State::Unchecked;
    std::uint8_t* g_moduleBase = nullptr;

    struct Signature
    {
        const char* name;
        const std::uint8_t* bytes;
        const char* mask;
        std::size_t length;
        std::size_t immediateOffset;
        std::uint32_t expectedPatternRva;
        std::uint32_t expectedInstructionRva;
        std::uint8_t* instruction;
        DWORD oldProtection;
        bool protectionCaptured;
    };

    // Branch displacements and the four-byte limit immediates are wildcarded.
    constexpr std::uint8_t kOutgoing1[] = {
        0xE9, 0x00, 0x00, 0x00, 0x00, 0x41, 0xB1, 0x01,
        0x41, 0xB8, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x8D, 0x55, 0xB7, 0x48, 0x8D, 0x4D, 0x7F
    };
    constexpr char kOutgoing1Mask[] = "x????xxxxx????xxxxxxxx";

    constexpr std::uint8_t kOutgoing2[] = {
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x41, 0xB1, 0x01,
        0x41, 0xB8, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x8D, 0x55, 0xB7, 0x48, 0x8D, 0x4D, 0x7F
    };
    constexpr char kOutgoing2Mask[] = "xx????xxxxx????xxxxxxxx";

    constexpr std::uint8_t kIncoming[] = {
        0x85, 0xC0, 0x41, 0x0F, 0x44, 0xCC,
        0x81, 0xF9, 0x00, 0x00, 0x00, 0x00,
        0x0F, 0x8F, 0x00, 0x00, 0x00, 0x00
    };
    constexpr char kIncomingMask[] = "xxxxxxxx????xx????";

    std::array<Signature, 3> g_sites{{
        {"outgoing-1", kOutgoing1, kOutgoing1Mask, sizeof(kOutgoing1), 10,
         0x03236A25, 0x03236A2D, nullptr, 0, false},
        {"outgoing-2", kOutgoing2, kOutgoing2Mask, sizeof(kOutgoing2), 11,
         0x03236A61, 0x03236A6A, nullptr, 0, false},
        {"incoming", kIncoming, kIncomingMask, sizeof(kIncoming), 8,
         0x02FC7337, 0x02FC733D, nullptr, 0, false}
    }};

    void log_line(const char* format, ...)
    {
        char body[1400]{};
        va_list args;
        va_start(args, format);
        vsnprintf_s(body, sizeof(body), _TRUNCATE, format, args);
        va_end(args);

        SYSTEMTIME st{};
        GetLocalTime(&st);
        char line[1600]{};
        sprintf_s(line, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] %s\r\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            st.wMilliseconds, body);
        OutputDebugStringA(line);

        HMODULE self = GetModuleHandleW(kHelperModuleName);
        wchar_t path[MAX_PATH]{};
        if (self && GetModuleFileNameW(self, path, MAX_PATH))
        {
            std::wstring logPath(path);
            const auto dot = logPath.find_last_of(L'.');
            if (dot != std::wstring::npos) logPath.resize(dot);
            logPath += L".native.log";

            HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                DWORD written{};
                WriteFile(file, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
                CloseHandle(file);
            }
        }
    }

    void log_detail(const char* format, ...)
    {
        if (!g_nativeDetails) return;

        char body[1400]{};
        va_list args;
        va_start(args, format);
        vsnprintf_s(body, sizeof(body), _TRUNCATE, format, args);
        va_end(args);
        log_line("%s", body);
    }

    bool parse_bool(const char* value, bool& result)
    {
        if (_stricmp(value, "true") == 0 || _stricmp(value, "1") == 0 ||
            _stricmp(value, "yes") == 0 || _stricmp(value, "on") == 0)
        {
            result = true;
            return true;
        }
        if (_stricmp(value, "false") == 0 || _stricmp(value, "0") == 0 ||
            _stricmp(value, "no") == 0 || _stricmp(value, "off") == 0)
        {
            result = false;
            return true;
        }
        return false;
    }

    bool load_configured_limit()
    {
        g_config = Config{};
        g_targetLimit = kOriginalLimit;

        wchar_t modulePath[MAX_PATH]{};
        HMODULE self = GetModuleHandleW(kHelperModuleName);
        if (!self || !GetModuleFileNameW(self, modulePath, MAX_PATH))
        {
            log_line("CONFIG: unable to resolve helper DLL path; using defaults (ChatLimit=%u)", g_targetLimit);
            return false;
        }

        std::wstring configPath(modulePath);
        const auto slash = configPath.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
        {
            log_line("CONFIG: invalid helper DLL path; using defaults (ChatLimit=%u)", g_targetLimit);
            return false;
        }
        configPath.resize(slash + 1);
        configPath += L"config.txt";

        HANDLE file = CreateFileW(configPath.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            log_line("CONFIG: config.txt unavailable; using defaults (ChatLimit=%u)", g_targetLimit);
            return false;
        }

        char buffer[8192]{};
        DWORD bytesRead{};
        const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &bytesRead, nullptr);
        CloseHandle(file);
        if (!ok)
        {
            log_line("CONFIG: read failed (%lu); using defaults", GetLastError());
            return false;
        }
        buffer[bytesRead] = '\0';

        bool seenLimit = false;
        bool seenNative = false;
        bool seenChat = false;
        bool seenVerbose = false;

        char* context = nullptr;
        for (char* line = strtok_s(buffer, "\r\n", &context);
             line != nullptr;
             line = strtok_s(nullptr, "\r\n", &context))
        {
            while (*line == ' ' || *line == '\t') ++line;
            if (*line == '\0' || *line == '#' || *line == ';') continue;

            char* equals = std::strchr(line, '=');
            if (!equals) continue;
            *equals = '\0';
            char* value = equals + 1;

            char* keyEnd = line + std::strlen(line);
            while (keyEnd > line && (keyEnd[-1] == ' ' || keyEnd[-1] == '\t')) *--keyEnd = '\0';
            while (*value == ' ' || *value == '\t') ++value;
            char* valueEnd = value + std::strlen(value);
            while (valueEnd > value && (valueEnd[-1] == ' ' || valueEnd[-1] == '\t')) *--valueEnd = '\0';
            char* comment = std::strpbrk(value, "#;");
            if (comment)
            {
                *comment = '\0';
                valueEnd = value + std::strlen(value);
                while (valueEnd > value && (valueEnd[-1] == ' ' || valueEnd[-1] == '\t')) *--valueEnd = '\0';
            }

            if (_stricmp(line, "ChatLimit") == 0)
            {
                if (seenLimit) { log_line("CONFIG: duplicate ChatLimit; using default 128"); g_config.chatLimit = 128; seenLimit = true; continue; }
                seenLimit = true;
                if (*value < '0' || *value > '9') { log_line("CONFIG: invalid ChatLimit; using default 128"); g_config.chatLimit = 128; continue; }
                unsigned long number = 0;
                for (const char* p = value; *p >= '0' && *p <= '9'; ++p)
                {
                    number = number * 10 + static_cast<unsigned long>(*p - '0');
                    if (number > kMaximumConfiguredLimit) break;
                }
                const char* tail = value;
                while (*tail >= '0' && *tail <= '9') ++tail;
                if (*tail != '\0' || number < kMinimumConfiguredLimit || number > kMaximumConfiguredLimit)
                {
                    log_line("CONFIG: ChatLimit must be 1..65535; using default 128");
                    g_config.chatLimit = 128;
                }
                else g_config.chatLimit = static_cast<std::uint32_t>(number);
            }
            else if (_stricmp(line, "NativeDiagnostics") == 0)
            {
                if (seenNative)
                {
                    g_config.nativeDiagnostics = false;
                    log_line("CONFIG: duplicate NativeDiagnostics; forcing false");
                }
                else if (!parse_bool(value, g_config.nativeDiagnostics))
                {
                    g_config.nativeDiagnostics = false;
                    log_line("CONFIG: invalid NativeDiagnostics; using false");
                }
                seenNative = true;
            }
            else if (_stricmp(line, "ChatDiagnostics") == 0)
            {
                if (seenChat)
                {
                    g_config.chatDiagnostics = false;
                    log_line("CONFIG: duplicate ChatDiagnostics; forcing false");
                }
                else if (!parse_bool(value, g_config.chatDiagnostics))
                {
                    g_config.chatDiagnostics = false;
                    log_line("CONFIG: invalid ChatDiagnostics; using false");
                }
                seenChat = true;
            }
            else if (_stricmp(line, "VerboseLogging") == 0)
            {
                if (seenVerbose)
                {
                    g_config.verboseLogging = false;
                    log_line("CONFIG: duplicate VerboseLogging; forcing false");
                }
                else if (!parse_bool(value, g_config.verboseLogging))
                {
                    g_config.verboseLogging = false;
                    log_line("CONFIG: invalid VerboseLogging; using false");
                }
                seenVerbose = true;
            }
        }

        g_targetLimit = g_config.chatLimit;
        g_nativeDetails = g_config.nativeDiagnostics || g_config.verboseLogging;
        log_line("CONFIG: ChatLimit=%u NativeDiagnostics=%s ChatDiagnostics=%s VerboseLogging=%s",
            g_config.chatLimit, g_config.nativeDiagnostics ? "true" : "false",
            g_config.chatDiagnostics ? "true" : "false",
            g_config.verboseLogging ? "true" : "false");
        return true;
    }

    bool get_text_section(std::uint8_t*& text, std::size_t& textSize,
                          std::uint8_t*& moduleBase)
    {
        moduleBase = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(kGameModuleName));
        if (!moduleBase)
        {
            log_detail("PE: game module not found; error=%lu", GetLastError());
            return false;
        }

        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
            dos->e_lfanew > 0x100000)
        {
            log_detail("PE: invalid DOS header");
            return false;
        }

        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt->OptionalHeader.SizeOfImage == 0)
        {
            log_detail("PE: invalid/non-x64 NT headers");
            return false;
        }

        const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>(moduleBase);
        const std::uintptr_t end = begin + nt->OptionalHeader.SizeOfImage;
        if (end < begin) return false;

        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        {
            if (std::memcmp(section->Name, ".text", 5) != 0) continue;
            const std::uintptr_t start = begin + section->VirtualAddress;
            const std::uintptr_t finish = start + section->Misc.VirtualSize;
            if (start < begin || finish < start || finish > end ||
                section->Misc.VirtualSize == 0) return false;

            text = reinterpret_cast<std::uint8_t*>(start);
            textSize = static_cast<std::size_t>(finish - start);
            log_detail("PE: base=%p imageSize=0x%08X .textRVA=0x%08X .textSize=0x%08X",
                moduleBase, nt->OptionalHeader.SizeOfImage,
                section->VirtualAddress, section->Misc.VirtualSize);
            return true;
        }

        log_detail("PE: .text section not found");
        return false;
    }

    bool signature_matches(const std::uint8_t* candidate, const Signature& sig)
    {
        for (std::size_t i = 0; i < sig.length; ++i)
            if (sig.mask[i] == 'x' && candidate[i] != sig.bytes[i]) return false;
        return true;
    }

    bool locate_unique(std::uint8_t* text, std::size_t textSize,
                       Signature& sig, std::uint8_t*& found)
    {
        unsigned count = 0;
        found = nullptr;
        if (sig.length > textSize) return false;

        for (std::size_t i = 0; i <= textSize - sig.length; ++i)
        {
            if (!signature_matches(text + i, sig)) continue;
            ++count;
            if (count == 1) found = text + i;
            if (count > 1) break;
        }

        const auto actualRva = found
            ? static_cast<std::uint32_t>(found - g_moduleBase) : 0;
        log_detail("SCAN %s: matches=%u patternRVA=0x%08X expectedInstructionRVA=0x%08X",
            sig.name, count, actualRva, sig.expectedInstructionRva);

        if (count != 1) return false;
        const auto instructionRva = actualRva +
            static_cast<std::uint32_t>(sig.immediateOffset - 2);
        log_detail("SCAN %s: instructionRVA=0x%08X (%s)",
            sig.name, instructionRva,
            instructionRva == sig.expectedInstructionRva ? "expected" : "DIFFERS");
        sig.instruction = found;
        return true;
    }

    std::uint32_t read_limit(const Signature& sig)
    {
        std::uint32_t value{};
        std::memcpy(&value, sig.instruction + sig.immediateOffset, sizeof(value));
        return value;
    }

    bool validate_all(std::uint32_t expected)
    {
        std::uint8_t* text{};
        std::size_t textSize{};
        if (!get_text_section(text, textSize, g_moduleBase)) return false;

        bool ok = true;
        for (auto& site : g_sites)
        {
            std::uint8_t* found{};
            if (!locate_unique(text, textSize, site, found))
            {
                log_detail("PREFLIGHT %s: signature missing or ambiguous", site.name);
                ok = false;
                continue;
            }

            // Validate every fixed byte, allowing only the immediate to vary.
            for (std::size_t i = 0; i < site.length; ++i)
            {
                if (site.mask[i] == 'x' &&
                    found[i] != site.bytes[i])
                {
                    log_detail("PREFLIGHT %s: fixed byte mismatch at +0x%llX",
                        site.name, static_cast<unsigned long long>(i));
                    ok = false;
                }
            }

            const auto value = read_limit(site);
            log_detail("PREFLIGHT %s: immediate=%u (0x%08X), expected=%u",
                site.name, value, value, expected);
            if (value != expected) ok = false;
        }
        return ok;
    }

    bool make_writable(Signature& site)
    {
        DWORD old{};
        if (!VirtualProtect(site.instruction + site.immediateOffset,
            sizeof(std::uint32_t), PAGE_EXECUTE_READWRITE, &old))
        {
            log_detail("PROTECT %s: FAILED error=%lu", site.name, GetLastError());
            return false;
        }
        site.oldProtection = old;
        site.protectionCaptured = true;
        log_detail("PROTECT %s: writable; previousProtection=0x%08X", site.name, old);
        return true;
    }

    bool restore_protection(Signature& site)
    {
        if (!site.protectionCaptured) return true;
        DWORD ignored{};
        const BOOL ok = VirtualProtect(site.instruction + site.immediateOffset,
            sizeof(std::uint32_t), site.oldProtection, &ignored);
        log_detail("PROTECT %s: restore=%s error=%lu", site.name,
            ok ? "PASS" : "FAIL", ok ? 0UL : GetLastError());
        if (ok) site.protectionCaptured = false;
        return ok != FALSE;
    }

    bool flush_all()
    {
        bool ok = true;
        for (const auto& site : g_sites)
        {
            const BOOL flushed = FlushInstructionCache(
                GetCurrentProcess(), site.instruction, site.length);
            log_detail("CACHE %s: %s", site.name, flushed ? "PASS" : "FAIL");
            ok = ok && flushed;
        }
        return ok;
    }

    void log_environment()
    {
        OSVERSIONINFOW os{};
        os.dwOSVersionInfoSize = sizeof(os);
        using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
        auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        if (rtlGetVersion && rtlGetVersion(reinterpret_cast<PRTL_OSVERSIONINFOW>(&os)) == 0)
            log_line("ENV: Windows %lu.%lu build %lu; process architecture=x64",
                os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber);
        else
            log_line("ENV: Windows version query unavailable; process architecture=x64");

        wchar_t exePath[MAX_PATH]{};
        if (!GetModuleFileNameW(GetModuleHandleW(kGameModuleName), exePath, MAX_PATH))
        {
            log_line("ENV: game executable path unavailable");
            return;
        }

        std::wstring lower(exePath);
        for (auto& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));
        const char* store = "unknown (path did not match known patterns)";
        if (lower.find(L"\\steamapps\\common\\") != std::wstring::npos)
            store = "likely Steam (path heuristic)";
        else if (lower.find(L"\\windowsapps\\") != std::wstring::npos)
            store = "likely Microsoft Store/Xbox app (path heuristic)";
        log_line("ENV: distribution=%s", store);

        DWORD ignored{};
        const DWORD size = GetFileVersionInfoSizeW(exePath, &ignored);
        if (!size)
        {
            log_line("ENV: game executable file version unavailable");
            return;
        }
        std::vector<std::uint8_t> versionData(size);
        if (!GetFileVersionInfoW(exePath, 0, size, versionData.data()))
        {
            log_line("ENV: game executable file version read failed");
            return;
        }
        VS_FIXEDFILEINFO* info{};
        UINT infoSize{};
        if (VerQueryValueW(versionData.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) &&
            info && infoSize >= sizeof(VS_FIXEDFILEINFO))
        {
            log_line("ENV: game executable file version=%u.%u.%u.%u",
                HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
        }
        else log_line("ENV: game executable file version resource not present");
    }

    bool apply_patch()
    {
        load_configured_limit();
        log_environment();
        log_line("========== apply requested: target limit=%u ==========", g_targetLimit);

        if (!validate_all(kOriginalLimit))
        {
            log_line("ABORT: preflight failed; no bytes have been written.");
            g_state = State::Failed;
            return false;
        }

        std::size_t writable = 0;
        for (auto& site : g_sites)
        {
            if (!make_writable(site))
            {
                for (std::size_t i = 0; i < writable; ++i)
                    restore_protection(g_sites[i]);
                log_line("ABORT: unable to make all sites writable; no bytes have been written.");
                g_state = State::Failed;
                return false;
            }
            ++writable;
        }

        // Recheck all values after acquiring protection and before the first write.
        for (const auto& site : g_sites)
        {
            if (read_limit(site) != kOriginalLimit)
            {
                for (auto& item : g_sites) restore_protection(item);
                log_line("ABORT: value changed during preflight; no bytes have been written.");
                g_state = State::Failed;
                return false;
            }
        }

        for (auto& site : g_sites)
        {
            std::memcpy(site.instruction + site.immediateOffset,
                &g_targetLimit, sizeof(g_targetLimit));
            log_detail("WRITE %s: immediate set to %u", site.name, g_targetLimit);
        }

        bool readback = true;
        for (const auto& site : g_sites)
        {
            const auto value = read_limit(site);
            const bool pass = value == g_targetLimit;
            log_detail("READBACK %s: %u (%s)", site.name, value, pass ? "PASS" : "FAIL");
            readback = readback && pass;
        }

        const bool cache = flush_all();
        bool protections = true;
        for (auto& site : g_sites)
            protections = restore_protection(site) && protections;

        if (!readback)
        {
            log_line("CRITICAL: readback mismatch after write. Do not continue testing.");
            g_state = State::Failed;
            return false;
        }

        g_state = (cache && protections) ? State::Applied : State::AppliedWarning;
        log_line("RESULT: %s; all three limits now read back as %u",
            g_state == State::Applied ? "PATCH SUCCESS" : "PATCH APPLIED WITH WARNING",
            g_targetLimit);
        return true;
    }

    bool restore_patch()
    {
        if (g_state != State::Applied && g_state != State::AppliedWarning)
            return false;

        std::uint8_t* text{};
        std::size_t textSize{};
        std::uint8_t* currentBase{};
        if (!get_text_section(text, textSize, currentBase) || currentBase != g_moduleBase)
        {
            log_line("RESTORE ABORT: game module changed or PE lookup failed");
            return false;
        }

        // Re-find all targets and require every value to still be ours.
        for (auto& site : g_sites)
        {
            std::uint8_t* found{};
            if (!locate_unique(text, textSize, site, found) ||
                read_limit(site) != g_targetLimit)
            {
                log_line("RESTORE ABORT: %s no longer matches our patch", site.name);
                return false;
            }
        }

        std::size_t writable = 0;
        for (auto& site : g_sites)
        {
            if (!make_writable(site))
            {
                for (std::size_t i = 0; i < writable; ++i)
                    restore_protection(g_sites[i]);
                return false;
            }
            ++writable;
        }

        for (auto& site : g_sites)
            std::memcpy(site.instruction + site.immediateOffset,
                &kOriginalLimit, sizeof(kOriginalLimit));

        bool readback = true;
        for (const auto& site : g_sites)
            readback = (read_limit(site) == kOriginalLimit) && readback;

        const bool cache = flush_all();
        bool protections = true;
        for (auto& site : g_sites)
            protections = restore_protection(site) && protections;

        g_state = (readback && cache && protections) ? State::Restored : State::RestoreWarning;
        log_line("RESTORE: readback=%s cache=%s protections=%s",
            readback ? "PASS" : "FAIL", cache ? "PASS" : "FAIL",
            protections ? "PASS" : "FAIL");
        return readback;
    }
}

struct lua_State;

// Lua C-function ABI: returning 1 returns the sentinel passed by main.lua.
extern "C" __declspec(dllexport) int chat_limit_apply(lua_State*)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state == State::Applied || g_state == State::AppliedWarning) return 1;
    return apply_patch() ? 1 : 0;
}

extern "C" __declspec(dllexport) int chat_limit_restore(lua_State*)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return restore_patch() ? 1 : 0;
}

extern "C" __declspec(dllexport) int chat_limit_status(lua_State*)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool active = (g_state == State::Applied || g_state == State::AppliedWarning);
    log_line("STATUS: state=%s configuredLimit=%u site1=%u site2=%u site3=%u",
        active ? "applied" : "not-applied", g_targetLimit,
        g_sites[0].instruction ? read_limit(g_sites[0]) : 0,
        g_sites[1].instruction ? read_limit(g_sites[1]) : 0,
        g_sites[2].instruction ? read_limit(g_sites[2]) : 0);
    return active ? 1 : 0;
}
