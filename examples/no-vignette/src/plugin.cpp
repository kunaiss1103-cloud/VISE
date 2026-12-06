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
// v2: also adds 7 EXTRA timecycle gates in the same function, all OFF by default, for finding
// the DRIVING vignette. Hotkeys (only while the game window is focused):
//   F9   cycle: enable ONE extra gate at a time (1..7), then none. Watch the vignette; read vise.log.
//   F10  all extra gates back to normal
//   F11  toggle ALL extra gates at once (quick test: does any of them remove it?)
// Extra gates skip a whole modifier block (je/jns/jne -> jmp short, 0xEB). Reversible.
//
// Built against the VISE README example API (compiles in CI).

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


// Extra gates in the same function. delta is relative to site 1 (RVA 0x496AB6).
struct Gate {
    const char* name;
    int         delta;
    uint8_t     op;      // expected opcode (0x74 je / 0x79 jns / 0x75 jne)
    uint8_t     rel;     // expected rel8
    uint8_t*    addr;
    bool        skipped;
};

Gate g_gates[] = {
    {"flag bit2   -> modifier 0xC4219162",             -0x74, 0x74, 0x2D, nullptr, false},
    {"flag bit3   -> modifier 0x89FC4A95/0xFF48E16D",  -0x43, 0x74, 0x3A, nullptr, false},
    {"flag bit4   -> modifier 0x8F0A3CB0",              0x62, 0x74, 0x2D, nullptr, false},
    {"flag bit5   -> modifier 0x9B84EB48",              0xE2, 0x74, 0x27, nullptr, false},
    {"flag bit7   -> modifier 0x4D8B4F4A",              0x31, 0x79, 0x2D, nullptr, false},
    {"byte 0x147B97AD -> modifier 0x7D4EA216",         -0x108, 0x75, 0x32, nullptr, false},
    {"flag 0x14AB5CDB2 -> modifier 0xCBD8C42D",        -0xA5, 0x74, 0x27, nullptr, false},
};
constexpr int kGateCount = static_cast<int>(sizeof(g_gates) / sizeof(g_gates[0]));

vise_handle_t g_tick{};
bool          g_tick_registered = false;
int           g_cycle = -1;   // -1 = none, else index of the single gate currently skipped
bool          g_all = false;
bool          g_prev[3] = {false, false, false};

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

void apply_gates()
{
    for (int i = 0; i < kGateCount; ++i) {
        Gate& g = g_gates[i];
        if (g.addr == nullptr)
            continue;
        const bool want_skip = g_all || (i == g_cycle);
        if (want_skip != g.skipped && write_byte(g.addr, want_skip ? 0xEB : g.op))
            g.skipped = want_skip;
    }
}

bool key_pressed_edge(int idx, int vk)
{
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !g_prev[idx];
    g_prev[idx] = down;
    return edge;
}

bool game_focused()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void VISE_CALL on_tick(void*, double)
{
    if (!game_focused()) {
        g_prev[0] = g_prev[1] = g_prev[2] = false;
        return;
    }
    bool changed = false;
    if (key_pressed_edge(0, VK_F9)) {
        g_all = false;
        g_cycle = (g_cycle + 1 >= kGateCount) ? -1 : g_cycle + 1;
        if (g_cycle >= 0)
            logf("no-vignette: F9 -> skipping gate %d/%d: %s", g_cycle + 1, kGateCount, g_gates[g_cycle].name);
        else
            logf("no-vignette: F9 -> no extra gate skipped");
        changed = true;
    }
    if (key_pressed_edge(1, VK_F10)) {
        g_all = false;
        g_cycle = -1;
        logf("no-vignette: F10 -> all extra gates restored");
        changed = true;
    }
    if (key_pressed_edge(2, VK_F11)) {
        g_all = !g_all;
        g_cycle = -1;
        logf("no-vignette: F11 -> ALL extra gates %s", g_all ? "SKIPPED" : "restored");
        changed = true;
    }
    if (changed)
        apply_gates();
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

    // Resolve the extra gates relative to site 1 and verify their bytes first.
    if (g_sites[0].patched) {
        for (Gate& g : g_gates) {
            uint8_t* a = g_sites[0].addr + g.delta;
            if (a[0] == g.op && a[1] == g.rel) {
                g.addr = a;
            } else {
                logf("no-vignette: extra gate '%s' bytes differ (%02X %02X), disabled", g.name, a[0], a[1]);
            }
        }
        if (api.has_capability("script_tick")) {
            if (api.register_tick(&on_tick, nullptr, &g_tick) == VISE_OK) {
                g_tick_registered = true;
                logf("no-vignette: hotkeys ready (F9 cycle gates, F10 reset, F11 all)");
            }
        }
    }
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (g_host.get() != host)
        return;
    if (g_tick_registered)
        g_host.unregister_tick(g_tick);
    g_tick_registered = false;
    for (Gate& g : g_gates) {
        if (g.skipped && g.addr != nullptr)
            write_byte(g.addr, g.op);
        g.skipped = false;
    }
    for (Site& s : g_sites) {
        if (s.patched && s.addr != nullptr)
            write_byte(s.addr, 0x75);
        s.patched = false;
    }
    g_host = vise::Host(nullptr);
}
