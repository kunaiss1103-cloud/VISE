// no_vignette_patch.cpp  --  VISE C++20 plugin (.asi) for GTA VI 1.0.2.1
//
// Port of Darner's "no vignette when aiming or moving fast" title patch.
// Darner flips two conditional jumps (jne rel8 -> jmp rel8, 0x75 -> 0xEB) in the
// game's timecycle-modifier stack function (VISE doc: "TC stack applicator 0x00496970").
//
//   Site 1  RVA 0x496AB6   cmp byte [0x147B97AC],1 ; jne skip   (skips modifier 0x1791BD90)
//   Site 2  RVA 0x496B51   test cl,1 ; jne skip                 (skips bit-6 modifiers 0x929AF883 / 0xF2B6FE6C)
//
// Rather than trust a base address, this plugin finds both sites by byte signature
// (each is unique in the 1.0.2.1 exe), flips the byte, and restores it on shutdown.
//
// UNTESTED: written against the VISE README example API, not compiled here.
// Build with the repo's scaffold:  vise-manage new-mod --lang cpp   then replace main.cpp.

#include <vise_game.hpp>

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

vise::Host g_host(nullptr);

struct Site {
    const char*    name;
    const uint8_t* bytes;
    const char*    mask;         // 'x' = must match, '?' = wildcard
    size_t         len;
    size_t         patch_index;  // index of the 0x75 (jne rel8) inside the signature
    uint8_t*       addr;         // resolved address of the byte to flip
    int            matches;
    bool           patched;
};

// 80 3D ?? ?? ?? ?? 01 | 75 27 | 48 8D 0D ?? ?? ?? ?? | BA 90 BD 91 17
constexpr uint8_t kSite1Bytes[] = {0x80, 0x3D, 0, 0, 0, 0, 0x01, 0x75, 0x27, 0x48, 0x8D,
                                   0x0D, 0,    0, 0, 0, 0xBA, 0x90, 0xBD, 0x91, 0x17};
constexpr char kSite1Mask[] = "xx????xxxxxx????xxxxx";

// A8 40 0F 94 C1 08 D9 F6 C1 01 | 75 43 | B9 A7 75 D7 7A 31 D2
constexpr uint8_t kSite2Bytes[] = {0xA8, 0x40, 0x0F, 0x94, 0xC1, 0x08, 0xD9, 0xF6, 0xC1, 0x01,
                                   0x75, 0x43, 0xB9, 0xA7, 0x75, 0xD7, 0x7A, 0x31, 0xD2};
constexpr char kSite2Mask[] = "xxxxxxxxxxxxxxxxxxx";

Site g_sites[] = {
    {"timecycle gate A (0x496AB6)", kSite1Bytes, kSite1Mask, sizeof(kSite1Bytes), 7, nullptr, 0, false},
    {"timecycle gate B (0x496B51)", kSite2Bytes, kSite2Mask, sizeof(kSite2Bytes), 10, nullptr, 0, false},
};
constexpr size_t kSiteCount = sizeof(g_sites) / sizeof(g_sites[0]);

void logf(const char* fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_host.log(VISE_LOG_INFO, buf);
}

bool match_at(const uint8_t* p, const Site& s)
{
    for (size_t i = 0; i < s.len; ++i) {
        if (s.mask[i] == 'x' && p[i] != s.bytes[i])
            return false;
    }
    return true;
}

// Scans one readable region. Kept free of C++ objects so __try is legal.
void scan_region(const uint8_t* base, size_t size)
{
    __try {
        for (size_t k = 0; k < kSiteCount; ++k) {
            Site& s = g_sites[k];
            if (size < s.len)
                continue;
            const size_t last = size - s.len;
            for (size_t i = 0; i <= last; ++i) {
                if (base[i] == s.bytes[0] && match_at(base + i, s)) {
                    if (s.matches == 0)
                        s.addr = const_cast<uint8_t*>(base) + i + s.patch_index;
                    ++s.matches;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Region became unreadable mid-scan; ignore it.
    }
}

bool region_wanted(const MEMORY_BASIC_INFORMATION& mbi, bool exec_only)
{
    if (mbi.State != MEM_COMMIT)
        return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
        return false;
    switch (mbi.Protect & 0xFF) {
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
        return !exec_only;
    default:
        return false;
    }
}

bool all_found()
{
    for (const Site& s : g_sites)
        if (s.matches == 0)
            return false;
    return true;
}

void scan_process(bool exec_only, const uint8_t* self_lo, const uint8_t* self_hi)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uint8_t* addr = static_cast<const uint8_t*>(si.lpMinimumApplicationAddress);
    const uint8_t* end = static_cast<const uint8_t*>(si.lpMaximumApplicationAddress);

    MEMORY_BASIC_INFORMATION mbi;
    while (addr < end && VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uint8_t* base = static_cast<const uint8_t*>(mbi.BaseAddress);
        const size_t size = mbi.RegionSize;
        const bool is_self = base < self_hi && base + size > self_lo;
        if (!is_self && region_wanted(mbi, exec_only))
            scan_region(base, size);
        if (base + size <= addr)
            break;
        addr = base + size;
    }
}

bool write_byte(uint8_t* a, uint8_t v)
{
    DWORD old = 0;
    if (!VirtualProtect(a, 1, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *a = v;
    FlushInstructionCache(GetCurrentProcess(), a, 1);
    DWORD tmp = 0;
    VirtualProtect(a, 1, old, &tmp);
    return true;
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    const vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK)
        return status;
    if (const auto status = vise::fill_info(info, "no-vignette-patch", "0.1.0", "community");
        status != VISE_OK)
        return status;
    g_host = api;

    // Exclude this plugin's own image so our signature tables cannot match themselves.
    const uint8_t* self_lo = nullptr;
    const uint8_t* self_hi = nullptr;
    HMODULE self = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&kSite1Bytes), &self)) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            reinterpret_cast<const uint8_t*>(self) + dos->e_lfanew);
        self_lo = reinterpret_cast<const uint8_t*>(self);
        self_hi = self_lo + nt->OptionalHeader.SizeOfImage;
    }

    scan_process(/*exec_only=*/true, self_lo, self_hi);
    if (!all_found())
        scan_process(/*exec_only=*/false, self_lo, self_hi); // fallback: game mapped as non-exec

    int applied = 0;
    for (Site& s : g_sites) {
        if (s.matches == 0) {
            logf("no-vignette: %s NOT FOUND (different game build?)", s.name);
            continue;
        }
        if (s.matches > 1)
            logf("no-vignette: %s matched %d times, using the first", s.name, s.matches);
        if (*s.addr != 0x75) {
            logf("no-vignette: %s unexpected byte 0x%02X, skipped", s.name, *s.addr);
            continue;
        }
        if (write_byte(s.addr, 0xEB)) {
            s.patched = true;
            ++applied;
            logf("no-vignette: %s patched at %p", s.name, static_cast<void*>(s.addr));
        } else {
            logf("no-vignette: %s VirtualProtect failed", s.name);
        }
    }
    logf("no-vignette: %d of %zu patches applied", applied, kSiteCount);
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (g_host.get() != host)
        return;
    for (Site& s : g_sites) {
        if (s.patched && s.addr != nullptr)
            write_byte(s.addr, 0x75);
        s.patched = false;
    }
    g_host = vise::Host(nullptr);
}
