// Fov - VISE C++20 Native Mod (ABI 1.1)
// Author: kunaiss
//
// Demonstrates:
//   - ABI 1.1 lifecycle via <vise_game.hpp> (VISE_PLUGIN_ENTRY / VISE_PLUGIN_SHUTDOWN)
//   - High-level GTA VI 1.0.2.1 SDK wrappers:
//       vise::game::NativeInvoker, vise::game::Player, vise::game::World
//   - Wave 2 <vise_game.hpp> helpers ready to use:
//       vise::game::Protagonist (Jason/Lucia PersChar swap)
//       vise::game::Vehicle     (Mod Shop hash-addressed items, e.g. NITROUS_BOOST_BASIC)
//       vise::game::Fire        (7-cell packed-Vec3 ADD_EXPLOSION & renumbered ExplosionTag)
//       vise::game::Audio       (JOAAT32 radio control & RadioGenre helpers)
//       vise::game::Object      (CREATE_OBJECT +0x28 padding & 16B DELETE_OBJECT buffer)
//       vise::game::Graphics    (AnimPostFX & JOAAT32 timecycle modifiers)
//   - Safe offline guard when the host does not expose the "natives" capability
//
// Hotkey (live runtime):
//   F4 : Log current game clock, player coordinates, heading, and vehicle status

#include <vise_game.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr int kVkF4 = 0x73;

struct ModState {
    vise::Host host{nullptr};
    vise::game::NativeInvoker inv{};
    vise_handle_t tick_handle{};
    bool logged_initial_status = false;
    bool f4_was_down = false;
};

ModState g_state{};

bool is_key_down(int vk) noexcept
{
#ifdef _WIN32
    using GetAsyncKeyStateFn = SHORT(WINAPI*)(int);
    const HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (!user32)
        return false;
    const auto fn =
        reinterpret_cast<GetAsyncKeyStateFn>(::GetProcAddress(user32, "GetAsyncKeyState"));
    return fn != nullptr && (fn(vk) & 0x8000) != 0;
#else
    (void)vk;
    return false;
#endif
}

bool key_just_pressed(int vk, bool& was_down) noexcept
{
    const bool down = is_key_down(vk);
    const bool edge = down && !was_down;
    was_down = down;
    return edge;
}

void log_live_snapshot(const vise::game::NativeInvoker& inv) noexcept
{
    const vise::game::World world(inv);
    const auto player = vise::game::Player::local(inv);

    const auto clock = world.clock_time();
    const auto ped = player.ped();
    const bool has_ped = ped.exists();

    std::array<char, 224> buf{};
    int written = 0;
    if (has_ped) {
        const vise::Vec3 pos = ped.coords();
        const float hdg_deg = ped.heading_deg();
        const bool in_vehicle = player.current_vehicle().exists();
        written = std::snprintf(
            buf.data(), buf.size(),
            "Fov: clock=%02d:%02d | pos=(%.2f, %.2f, %.2f) | hdg=%.0f deg%s",
            clock.hours, clock.minutes, pos.x, pos.y, pos.z, hdg_deg,
            in_vehicle ? " [vehicle]" : "");
    } else {
        written = std::snprintf(
            buf.data(), buf.size(),
            "Fov: clock=%02d:%02d | player ped not ready",
            clock.hours, clock.minutes);
    }

    if (written > 0) {
        const auto len = static_cast<std::size_t>(written) < buf.size()
                             ? static_cast<std::size_t>(written)
                             : buf.size() - 1u;
        inv.host().log(VISE_LOG_INFO, std::string_view(buf.data(), len));
    }
}

void VISE_CALL on_tick(void* /*user*/, double dt_seconds)
{
    if (dt_seconds <= 0.0)
        return;

    if (!g_state.inv.ready()) {
        if (!g_state.logged_initial_status) {
            g_state.logged_initial_status = true;
            g_state.host.log(VISE_LOG_INFO,
                             "Fov: tick active (offline mode, natives unavailable)");
        }
        return;
    }

    if (!g_state.logged_initial_status) {
        g_state.logged_initial_status = true;
        log_live_snapshot(g_state.inv);
    }

    if (key_just_pressed(kVkF4, g_state.f4_was_down))
        log_live_snapshot(g_state.inv);
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    const vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK)
        return status;
    if (g_state.host)
        return VISE_ERR_ALREADY_REGISTERED;
    if (!api.has_capability("script_tick"))
        return VISE_ERR_NOT_SUPPORTED;
    if (const auto status = vise::fill_info(info, "Fov", "0.1.0", "kunaiss");
        status != VISE_OK) {
        return status;
    }

    vise_handle_t handle{};
    if (const auto status = api.register_tick(&on_tick, nullptr, &handle); status != VISE_OK)
        return status;

    g_state.host = api;
    g_state.inv.bind(api);
    g_state.tick_handle = handle;
    g_state.logged_initial_status = false;
    g_state.f4_was_down = false;

    std::array<char, 160> init_msg{};
    const int written = std::snprintf(
        init_msg.data(), init_msg.size(),
        "Fov: initialized (catalog %s, %zu natives)",
        vise::natives::kBuild, vise::natives::kNativeCount);
    if (written > 0) {
        const auto len = static_cast<std::size_t>(written) < init_msg.size()
                             ? static_cast<std::size_t>(written)
                             : init_msg.size() - 1u;
        api.log(VISE_LOG_INFO, std::string_view(init_msg.data(), len));
    }
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (!g_state.host || g_state.host.get() != host)
        return;

    if (vise_handle_valid(g_state.tick_handle) &&
        g_state.host.unregister_tick(g_state.tick_handle) == VISE_OK) {
        g_state.host.log(VISE_LOG_INFO, "Fov: shutdown complete");
    }

    g_state = ModState{};
}
