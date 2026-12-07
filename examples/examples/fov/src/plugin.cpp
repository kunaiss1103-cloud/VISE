// fov_plugin.cpp  --  VISE C++20 plugin (.asi) for GTA VI 1.0.2.1
//
// F1 lowers the FOV by 5, F2 raises it by 5 (range -40..+70 around the game's own value).
//
// How it works (found by reading the game exe, NOT yet confirmed in-game):
//   * CAMERA::GET_GAMEPLAY_CAM_FOV just reads  float at  (*(void**)(base + 0x99FECE8)) + 0x1D0.
//   * Every tick this plugin remembers the game's FOV and writes  game_fov + offset  there.
//   * If the game rewrites the value each frame, the offset is re-applied each frame; if the
//     game leaves it alone, the plugin leaves its own value alone (no accumulation).
//
// EXPERIMENT: whether the game still overwrites the value AFTER this runs (so nothing changes
// on screen) depends on camera update order, which I can't see. After each key press the
// plugin logs the next ~30 ticks (game value / base / target) so vise.log shows what happens.
//
// The image base is found by signature (the same unique code the no-vignette plugin uses), so
// no base address is hardcoded. Writes are SEH-guarded; FOV is clamped to 10..120.
//
// Keys can be changed below. F2 is also Mouse Look in vise-mnk.

#include <vise_game.hpp>

#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

// ---- config ---------------------------------------------------------------------------
constexpr int   kKeyDecrease = VK_F1;
constexpr int   kKeyIncrease = VK_F2;
constexpr float kStep = 5.0f;
constexpr float kMinOffset = -40.0f;
constexpr float kMaxOffset = 70.0f;
constexpr float kMinFov = 10.0f;
constexpr float kMaxFov = 120.0f;

// ---- game addresses (build 1.0.2.1) -----------------------------------------------------
constexpr uintptr_t kAnchorRva = 0x496AAF;     // start of the unique signature below
constexpr uintptr_t kCamGlobalRva = 0x99FECE8; // pointer to the object that holds the FOV
constexpr uintptr_t kFovOffset = 0x1D0;

// 80 3D ?? ?? ?? ?? 01 75 27 48 8D 0D ?? ?? ?? ?? BA 90 BD 91 17
constexpr uint8_t kAnchorBytes[] = {0x80, 0x3D, 0, 0, 0, 0, 0x01, 0x75, 0x27, 0x48, 0x8D,
                                    0x0D, 0,    0, 0, 0, 0xBA, 0x90, 0xBD, 0x91, 0x17};
constexpr char kAnchorMask[] = "xx????xxxxxx????xxxxx";
constexpr size_t kAnchorLen = sizeof(kAnchorBytes);

// ---- state --------------------------------------------------------------------------------
vise::Host    g_host(nullptr);
vise_handle_t g_tick{};
bool          g_tick_registered = false;

uint8_t* g_base = nullptr;
float    g_offset = 0.0f;
float    g_base_fov = 0.0f;
float    g_last_written = 0.0f;
bool     g_have_written = false;
int      g_trace = 0;
bool     g_prev[2] = {false, false};
uint8_t* g_found = nullptr;
int      g_found_count = 0;

void logf(const char* fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_host.log(VISE_LOG_INFO, buf);
}

// ---- signature scan (same approach as the no-vignette plugin) -------------------------------
bool match_at(const uint8_t* p)
{
    for (size_t i = 0; i < kAnchorLen; ++i) {
        if (kAnchorMask[i] == 'x' && p[i] != kAnchorBytes[i])
            return false;
    }
    return true;
}

void scan_region(const uint8_t* base, size_t size)
{
    __try {
        if (size < kAnchorLen)
            return;
        const size_t last = size - kAnchorLen;
        for (size_t i = 0; i <= last; ++i) {
            if (base[i] == kAnchorBytes[0] && match_at(base + i)) {
                if (g_found_count == 0)
                    g_found = const_cast<uint8_t*>(base) + i;
                ++g_found_count;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool region_wanted(const MEMORY_BASIC_INFORMATION& mbi, bool exec_only)
{
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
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

// ---- FOV access (SEH-guarded, no C++ objects in these functions) -------------------------------
bool read_fov(float* out, float** addr_out)
{
    __try {
        void* obj = *reinterpret_cast<void**>(g_base + kCamGlobalRva);
        if (obj == nullptr)
            return false;
        float* a = reinterpret_cast<float*>(static_cast<uint8_t*>(obj) + kFovOffset);
        *out = *a;
        *addr_out = a;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool write_fov(float* a, float v)
{
    __try {
        *a = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void apply_fov()
{
    float cur = 0.0f;
    float* addr = nullptr;
    if (!read_fov(&cur, &addr))
        return;
    if (!std::isfinite(cur) || cur < 1.0f || cur > 179.0f)
        return; // not a sane FOV; leave it alone

    if (g_offset == 0.0f) {
        // Back to normal: restore the remembered value once, only if nobody else changed it.
        if (g_have_written && cur == g_last_written)
            write_fov(addr, g_base_fov);
        g_have_written = false;
        return;
    }

    // A value we did not write means the game produced a fresh FOV: take it as the new base.
    if (!g_have_written || cur != g_last_written)
        g_base_fov = cur;

    const float target = clampf(g_base_fov + g_offset, kMinFov, kMaxFov);
    if (cur != target)
        write_fov(addr, target);

    if (g_trace > 0) {
        --g_trace;
        logf("fov: tick trace: game=%.2f base=%.2f target=%.2f offset=%+.0f", cur, g_base_fov, target, g_offset);
    }
    g_last_written = target;
    g_have_written = true;
}

bool game_focused()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool edge(int idx, int vk)
{
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool e = down && !g_prev[idx];
    g_prev[idx] = down;
    return e;
}

void VISE_CALL on_tick(void*, double)
{
    if (game_focused()) {
        if (edge(0, kKeyDecrease)) {
            g_offset = clampf(g_offset - kStep, kMinOffset, kMaxOffset);
            g_trace = 30;
            logf("fov: offset now %+.0f", g_offset);
        }
        if (edge(1, kKeyIncrease)) {
            g_offset = clampf(g_offset + kStep, kMinOffset, kMaxOffset);
            g_trace = 30;
            logf("fov: offset now %+.0f", g_offset);
        }
    } else {
        g_prev[0] = g_prev[1] = false;
    }
    apply_fov();
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    const vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK)
        return status;
    if (const auto status = vise::fill_info(info, "fov-offset", "0.1.0", "community"); status != VISE_OK)
        return status;
    g_host = api;

    const uint8_t* self_lo = nullptr;
    const uint8_t* self_hi = nullptr;
    HMODULE self = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&kAnchorBytes), &self)) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            reinterpret_cast<const uint8_t*>(self) + dos->e_lfanew);
        self_lo = reinterpret_cast<const uint8_t*>(self);
        self_hi = self_lo + nt->OptionalHeader.SizeOfImage;
    }

    scan_process(/*exec_only=*/true, self_lo, self_hi);
    if (g_found_count == 0)
        scan_process(/*exec_only=*/false, self_lo, self_hi);

    if (g_found_count == 0) {
        logf("fov: anchor signature NOT FOUND (different game build?); plugin idle");
        return VISE_OK;
    }
    if (g_found_count > 1)
        logf("fov: anchor matched %d times, using the first", g_found_count);

    g_base = g_found - kAnchorRva;
    logf("fov: image base resolved to %p", static_cast<void*>(g_base));

    if (!api.has_capability("script_tick")) {
        logf("fov: host has no script_tick capability; plugin idle");
        return VISE_OK;
    }
    if (api.register_tick(&on_tick, nullptr, &g_tick) == VISE_OK) {
        g_tick_registered = true;
        logf("fov: ready (F1 = -%.0f, F2 = +%.0f)", kStep, kStep);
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

    // Put the game's own value back if our write is still in place.
    if (g_base != nullptr && g_have_written) {
        float cur = 0.0f;
        float* addr = nullptr;
        if (read_fov(&cur, &addr) && cur == g_last_written)
            write_fov(addr, g_base_fov);
    }
    g_host = vise::Host(nullptr);
}
