// The in-game menu: Esc, or L3+R3 on a gamepad. It holds every player setting;
// host settings are saved to settings.ini; game audio levels use the game save. It
// pauses the game, or, as the settings say, stays over the running game.

#include "ui/ui.hpp"

#include "ui/bindings_editor.hpp"
#include "ui/controllers_screen.hpp"
#include "ui/font_menu.hpp"
#if defined(MHP3RD_DEBUG_MENU)
#include "debug/debug_tools.hpp"
#include "ui/debug_screen.hpp"
#endif
#include "ui/input_script.hpp"
#include "ui/layer.hpp"
#include "ui/layered_armor_screen.hpp"
#include "ui/mods_screen.hpp"
#include "ui/save_screen.hpp"
#include "ui/texture_pack_screen.hpp"
#include "ui/translation_screen.hpp"
#include "ui/text_input.hpp"
#include "ui/touch_editor.hpp"
#include "ui/hud_editor.hpp"
#include "ui/combat_overlay.hpp"
#include "ui/crash_havoc.hpp"
#include "ui/touch_overlay.hpp"
#include "ui/widgets.hpp"

#include "adhoc/client.hpp"
#include "adhoc/discovery.hpp"
#include "adhoc/session.hpp"
#include "audio/audio_sink.hpp"
#include "camera/free_camera.hpp"
#include "game/audio_settings.hpp"
#include "game/dynamic_weather.hpp"
#include "gpu/screenshot.hpp"
#include "gpu/game_hud.hpp"
#include "gpu/vulkan_renderer.hpp"
#include "hle/hle_common.hpp"
#include "input/bindings.hpp"
#include "install/game_identity.hpp"
#include "install/installer.hpp"
#include "install/user_data.hpp"
#include "kernel/fast_forward.hpp"
#include "platform/utf8_path.hpp"
#include "perf/frame_stats.hpp"
#include "save_data/save_transfer.hpp"
#include "settings/settings.hpp"
#include "text/translation.hpp"
#include "yakumo_version.hpp"
#if defined(MHP3RD_ANDROID_APP)
#include "platform/android_fatal.hpp"
#endif

#include "imgui.h"
#include "imgui_internal.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mhp3rd::ui {
namespace {

using Clock = std::chrono::steady_clock;

// Seconds the "how to open the menu" hint stays up at start, until the menu
// has been opened once.
constexpr double kHintSeconds = 12.0;
// The longest hunter name the game takes: its name buffer holds 12
// characters and a terminator.
constexpr std::size_t kHunterNameLength = 12u;
// Resolutions the menu offers. MHP3RD_INTERNAL_SCALE goes up to 8, but a
// setting that runs out of video memory would fail on every start.
constexpr int kMenuMaxInternalScale = 6;

std::string size_text(std::uint32_t scale) {
    return std::to_string(480u * scale) + "×" + std::to_string(272u * scale);
}

// Row options for the setting stored under `key`: when an environment
// variable decides it for this run, the row is shown but locked.
RowOptions options_for(const char *key, std::string description) {
    RowOptions options;
    options.description = std::move(description);
    if (const char *variable = settings::overridden_by(key)) {
        options.disabled = true;
        options.note = std::string("Set by ") + variable;
    }
    return options;
}

float font_gap() {
    return Layer::get().font_size() * 0.5f;
}

int cycle(int value, int delta, int count) {
    return ((value + delta) % count + count) % count;
}

constexpr const char *kTabs[] = {"Video", "Crash Havoc", "Weather & FX", "Audio", "Controls", "System", "Debug"};
constexpr int kTabCount = static_cast<int>(std::size(kTabs));

// Where the menu was when it last closed (#189): its page, how far that page
// was scrolled and which row had the focus. Opening the menu again goes back
// there. The page is also kept in settings.ini for the next start; the rest
// only for this session, as rows come and go between runs.
struct PagePlace {
    bool known{};
    float scroll{};
    ImGuiID focus{};
};
struct MenuPlace {
    int tab{};
    std::map<std::string, PagePlace> pages;
};
MenuPlace &menu_place() {
    static MenuPlace place = [] {
        MenuPlace p;
        const std::string &saved = settings::current().menu_tab;
        for (int i = 0; i < kTabCount; ++i)
            if (!saved.empty() &&
                std::equal(saved.begin(), saved.end(), kTabs[i], kTabs[i] + std::strlen(kTabs[i]), [](char a, char b) {
                    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                }))
                p.tab = i;
        return p;
    }();
    return place;
}

class Menu {
public:
    explicit Menu(bool paused) : paused_(paused), tab_(menu_place().tab) { enable_context_help(true); }
    ~Menu() {
        enable_context_help(false);
        // The page for the next start, in settings.ini, when it changed.
        std::string name = kTabs[menu_place().tab];
        std::transform(
            name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        settings::Settings &s = settings::current();
        if (s.menu_tab != name) {
            s.menu_tab = name;
            settings::save();
        }
    }
    Menu(const Menu &) = delete;
    Menu &operator=(const Menu &) = delete;
    // One frame; false once the menu closes.
    bool frame();
    [[nodiscard]] bool quit() const noexcept { return quit_; }

private:
    enum class Confirm { None, Quit, Setup, DeletePreset };

    std::string path() const;
    std::string previous_path_;
    void video();
    void crash_havoc_tab();
    void weather_fx();
    void audio();
    void controls();
    void preset_rows();
    void system();
    bool confirm_dialog();

    gpu::VulkanRenderer &renderer() { return Layer::get().renderer(); }

    bool paused_{}; // the game is paused behind the menu, rather than running
    int tab_{};
    bool first_frame_{true};
    bool close_{};
    bool quit_{};
    bool was_editing_{};
    bool back_{}; // the back button was pressed this frame
    Confirm confirm_{Confirm::None};
    bool confirm_opened_{};       // the confirmation was on screen last frame
    std::string preset_notice_;   // what the last preset change did, shown under Preset
    std::string screenshot_path_; // where Take a screenshot saved to
};

std::string Menu::path() const {
    std::string child;
    if ((tab_ == 0 || tab_ == 5) && texture_pack_screen_open())
        child = texture_pack_screen_path();
    else if (tab_ == 4)
        child = controllers_screen_path();
    else if (tab_ == 5)
        child = save_screen_path();
#if defined(MHP3RD_DEBUG_MENU)
    else if (tab_ == 6 && debug_screen_open())
        child = "Developer Tools";
#endif
    return std::string(kTabs[tab_]) + (child.empty() ? "" : " › " + child);
}

bool Menu::frame() {
    Layer &layer = Layer::get();
    // A text field's keyboard takes the whole screen until it closes.
    if (text_input_open()) {
        text_input_frame();
        return true;
    }
    // A texture pack copy keeps the menu open until it ends.
    texture_pack_import_tick();
    if (layer.take_menu_toggle() && !texture_pack_import_busy() && !mods_import_busy()) return false;
    bool back = layer.take_back();
    // The pad's back button closes the menu too, once nothing is being edited.
    const ImGuiKey cancel = layer.confirm_south() ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown;
    bool pad_back = ImGui::IsKeyPressed(cancel, false);
    if (context_help_open()) {
        if (back || pad_back) close_context_help();
        back = pad_back = false;
    }
    const bool start = ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
    // Back closes sub-screens before it closes the menu.
    bool subscreen_was_open = texture_pack_screen_open() || (tab_ == 4 && controllers_screen_open()) ||
        (tab_ == 5 && save_screen_open());
#if defined(MHP3RD_DEBUG_MENU)
    subscreen_was_open = subscreen_was_open || (tab_ == 6 && debug_screen_open());
#endif
    back_ = back || pad_back;

    // The touch layout's editor takes the whole screen until it is done.
    if (touch_editor_open()) {
        touch_editor_frame(back_);
        if (!touch_editor_open()) focus_next_row();
        return true;
    }

    begin_panel("##menu", "Ridge Racer 2", paused_ ? "Paused" : "Running", true, &close_, texture_pack_import_busy());
#if defined(MHP3RD_DEBUG_MENU)
    // The developer tools' page, in developer builds run with MHP3RD_DEBUG_MENU=1.
    const int tab_count = debug::enabled() ? 7 : 6;
#else
    const int tab_count = 6;
#endif
    // A page that is not there this run (Debug) gives way to the first.
    if (tab_ >= tab_count) tab_ = 0;
    const bool opening = first_frame_;
    const bool transfer = texture_pack_import_busy();
    ImGui::BeginDisabled(transfer);
    int requested_tab = tab_;
    tab_bar(kTabs, tab_count, requested_tab);
    ImGui::EndDisabled();
    const bool switched = (!transfer && requested_tab != tab_) || first_frame_;
    if (!transfer) tab_ = requested_tab;
    first_frame_ = false;
    const std::string current_path = path();
    if (current_path != kTabs[tab_]) {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * .8f);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(colors::kAccent), "%s", current_path.c_str());
        ImGui::PopFont();
    }
    const bool touch_footer = layer.input_device() == InputDevice::Touch;
    begin_content(touch_footer);
    MenuPlace &place = menu_place();
    PagePlace &page = place.pages[current_path];
    const bool changed_path = opening || current_path != previous_path_;
    if (changed_path) stop_scroll_motion();
    bool restoring = false;
    if (changed_path && page.known) {
        ImGui::SetScrollY(page.scroll);
        if (page.focus != 0u) {
            ImGui::SetFocusID(page.focus, ImGui::GetCurrentWindow());
            ImGui::GetCurrentContext()->NavCursorVisible = true;
            restoring = true;
        }
    } else if (changed_path || switched) {
        focus_next_row();
        ImGui::SetScrollY(0.0f);
    }
    keep_row_focus(restoring);
    switch (tab_) {
    case 0:
        video();
        break;
    case 1:
        crash_havoc_tab();
        break;
    case 2:
        weather_fx();
        break;
    case 3:
        audio();
        break;
    case 4:
        controls();
        break;
#if defined(MHP3RD_DEBUG_MENU)
    case 6:
        debug_page(back_);
        if (debug_page_resume()) close_ = true;
        break;
#endif
    default:
        system();
        break;
    }
    keep_row_focus(false);
    // The row that had the focus is gone (a row this platform or this state
    // does not have): the top of the page, as when the page is opened.
    if (restoring && !ImGui::GetCurrentContext()->NavIdIsAlive) {
        focus_next_row();
        ImGui::SetScrollY(0.0f);
    }
    // Each parent and child screen retains its own scroll and focused row.
    if (!restoring) {
        const ImGuiContext &g = *ImGui::GetCurrentContext();
        page.known = true;
        page.scroll = ImGui::GetScrollY();
        if (g.NavWindow == ImGui::GetCurrentWindow()) page.focus = g.NavId;
    }
    place.tab = tab_;
    previous_path_ = current_path;
    begin_footer();
    const BindingsFocus binding = tab_ == 4 ? bindings_focus() : BindingsFocus::None;
    if (touch_footer) {
        const float available = ImGui::GetContentRegionAvail().x;
        const bool nested = path() != kTabs[tab_];
        const char *label = nested ? "Back##touch_back_menu" : "Close Menu##touch_close_menu";
        const float width =
            std::min(available, ImGui::CalcTextSize(nested ? "Back" : "Close Menu").x + layer.font_size() * 2.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
        if (big_button(label, width, false, transfer)) {
            if (nested)
                layer.request_back();
            else
                close_ = true;
        }
    } else if (binding == BindingsFocus::Binding && bindings_focus_resettable())
        hints({{Control::Confirm, "Rebind"}, {Control::Clear, "Clear"}, {Control::Reset, "Reset action"},
            {Control::Back, "Back"}, {Control::Tabs, "Section"}});
    else if (binding == BindingsFocus::Binding)
        hints({{Control::Confirm, "Rebind"}, {Control::Clear, "Clear"}, {Control::Back, "Back"},
            {Control::Tabs, "Section"}, {Control::Menu, "Resume"}});
    else if (binding == BindingsFocus::Add)
        hints({{Control::Confirm, "Add"}, {Control::Back, "Back"}, {Control::Tabs, "Section"},
            {Control::Menu, "Resume"}});
    else if (binding == BindingsFocus::Reset)
        hints({{Control::Confirm, "Reset action"}, {Control::Back, "Back"}, {Control::Tabs, "Section"},
            {Control::Menu, "Resume"}});
    else if (tab_ >= 4 || binding == BindingsFocus::Fix)
        hints({{Control::Confirm, "Select"}, {Control::Back, "Back"}, {Control::Tabs, "Section"},
            {Control::Menu, "Resume"}});
    else
        hints({{Control::Confirm, "Select"}, {Control::Change, "Change"}, {Control::Back, "Back"},
            {Control::Tabs, "Section"}, {Control::Menu, "Resume"}});
    end_panel();
    bindings_capture_prompt();

    if (confirm_ != Confirm::None) {
        if ((back || pad_back) && confirm_opened_) confirm_ = Confirm::None;
    } else if (!subscreen_was_open && (((back || pad_back) && !was_editing_) || start)) {
        close_ = true;
    }
    if (close_ && !quit_ && texture_pack_import_busy()) close_ = false;
    if (!confirm_dialog()) return false;
    was_editing_ = ImGui::IsAnyItemActive();
    return !close_;
}

void Menu::video() {
    if (texture_pack_screen(back_)) return;
    settings::Settings &s = settings::current();
    section("Bonus Game Mode:");
    if (button_row("Play Crash Havoc Mode (F7)",
            {false, {},
                "Pick your Ridge Racer machine and dodge oncoming highway traffic! On a serious crash, time drops "
                "into slow-motion Impact Time following your ragdolling wreck causing chain-reaction havoc — your "
                "score is how far from the starting line your destroyed car comes to rest."})) {
        crash_havoc::open();
        close_ = true;
    }
    section("Display Settings:");
    {
        RowOptions o = options_for("video.internal_scale",
            "Auto draws the game at the window's own size and follows it (at most 1632 "
            "lines). ×1 to ×6 draw 272 lines per step, 480×272 times the step unless the "
            "aspect ratio is Fill. Higher is sharper and needs more from the GPU.");
        const std::array<std::uint32_t, 2> size = renderer().target_size();
        const std::string drawn = std::to_string(size[0]) + "×" + std::to_string(size[1]);
        const std::string value =
            (s.internal_scale == 0u ? std::string("Auto") : "×" + std::to_string(s.internal_scale)) + "   " + drawn;
        if (const int delta = choice_row("Resolution", value, o)) {
            // Auto, then ×1 up to the menu's largest (or a larger one a
            // variable once chose).
            const int limit = std::max<int>(kMenuMaxInternalScale, static_cast<int>(s.internal_scale));
            s.internal_scale = static_cast<std::uint32_t>(cycle(static_cast<int>(s.internal_scale), delta, limit + 1));
            renderer().set_internal_scale(s.internal_scale);
            settings::save();
        }
    }
#if !defined(__ANDROID__)
    // A phone is always full screen: no window to size.
    {
        const int delta = choice_row("Window Mode", s.fullscreen ? "Fullscreen" : "Window",
            options_for("video.fullscreen", "Fill the screen, or play in a window you can resize."));
        if (delta != 0) {
            s.fullscreen = !s.fullscreen;
            renderer().set_fullscreen(s.fullscreen);
            settings::save();
        }
    }
    {
        RowOptions o = options_for("video.window_scale", "The window's size, in multiples of the PSP's screen.");
        if (s.fullscreen) {
            o.disabled = true;
            o.note = "Fullscreen";
        }
        const std::string value = "×" + std::to_string(s.window_scale) + "   " + size_text(s.window_scale);
        if (const int delta = choice_row("Window Resolution", value, o)) {
            s.window_scale = static_cast<std::uint32_t>(
                cycle(static_cast<int>(s.window_scale) - 1, delta, static_cast<int>(settings::kMaxWindowScale)) + 1);
            renderer().set_window_scale(s.window_scale);
            settings::save();
        }
    }
#endif
    {
        static const char *const kAspects[] = {"Original", "Stretch", "Fill"};
        const int current = static_cast<int>(s.aspect);
        if (const int delta = choice_row("Aspect Ratio", kAspects[current],
                options_for("video.aspect",
                    "Original keeps the PSP's shape with black bars at the sides or top. "
                    "Stretch fills the window by stretching the picture. Fill widens (or "
                    "narrows) the game's view to the window's shape, keeping its height, "
                    "and keeps the interface in the PSP's proportions."))) {
            s.aspect = static_cast<settings::Aspect>(cycle(current, delta, 3));
            renderer().set_aspect(s.aspect);
            settings::save();
        }
    }
    if (choice_row("Scaling Filter", s.sharp_screen ? "Sharp" : "Smooth",
            options_for("video.sharp_screen",
                "How the finished picture is scaled to the window: smooth "
                "(bilinear) or sharp (nearest pixel)."))) {
        s.sharp_screen = !s.sharp_screen;
        renderer().set_sharp_screen(s.sharp_screen);
        settings::save();
    }
    section("Textures:");
    if (choice_row("Texture Filter", s.sharp_textures ? "Sharp" : "Smooth",
            options_for("video.sharp_textures",
                "How the game's textures are sampled: smooth (bilinear) or "
                "sharp (nearest texel)."))) {
        s.sharp_textures = !s.sharp_textures;
        renderer().set_sharp_textures(s.sharp_textures);
        settings::save();
    }
    {
        static const char *const kModes[] = {"Off", "Sharp", "Smooth HD"};
        const int current = static_cast<int>(s.ui_textures);
        if (const int delta = choice_row("Texture Upscaling", kModes[current],
                options_for("video.ui_textures",
                    "Above x1, how 2D HUD, logos, and menu textures are enhanced. Off: original PSP textures. "
                    "Sharp: crisp pixel-preserving scaling. Smooth HD: 2x Catmull-Rom + anti-ringing detail "
                    "upscaling for smooth high-resolution artwork."))) {
            s.ui_textures = static_cast<settings::UiTextures>(cycle(current, delta, 3));
            settings::save();
        }
    }
    {
        RowOptions o = options_for("video.texture_pack",
            "Draws an HD texture pack in PPSSPP's format from textures/UCES00422 in the data "
            "folder instead of the game's textures.");
        // The footer shows the note under the description: what is loaded,
        // or where the pack was looked for.
        if (o.note.empty()) {
            const std::string status = renderer().texture_pack_status();
            o.note = status == "Not installed" ? "No pack in " + renderer().texture_pack_folder() : status;
            // A pack used in place that has moved: its path is on the "Pack
            // used from" row below; the footer has room for its name only.
            if (status.rfind("Folder missing: ", 0) == 0)
                o.note = "Pack folder missing: " +
                    install::path_to_utf8(install::path_from_utf8(status.substr(16)).filename());
        }
        if (choice_row("Texture Pack", s.texture_pack ? "On" : "Off", o)) {
            s.texture_pack = !s.texture_pack;
            renderer().set_texture_pack(s.texture_pack);
            settings::save();
        }
    }
    texture_pack_rows();
    section("Framerate and Timings:");
    {
        struct Mode {
            settings::PresentMode mode;
            const char *name;
        };
        std::vector<Mode> modes{{settings::PresentMode::Fifo, "On"}};
        if (renderer().supports_present_mode(settings::PresentMode::Mailbox))
            modes.push_back({settings::PresentMode::Mailbox, "Off (mailbox)"});
        if (renderer().supports_present_mode(settings::PresentMode::Immediate))
            modes.push_back({settings::PresentMode::Immediate, "Off (immediate)"});
        int current = 0;
        for (std::size_t i = 0; i < modes.size(); ++i)
            if (modes[i].mode == s.present_mode) current = static_cast<int>(i);
        if (const int delta = choice_row("Vsync", modes[static_cast<std::size_t>(current)].name,
                options_for("video.present_mode",
                    "On waits for the display's refresh and never tears. Off shows "
                    "each frame at once; the game's speed is the same either way."))) {
            s.present_mode =
                modes[static_cast<std::size_t>(cycle(current, delta, static_cast<int>(modes.size())))].mode;
            renderer().set_present_mode(s.present_mode);
            settings::save();
        }
    }
    if (choice_row("Game Speed", s.unthrottled ? "Unlimited" : "Normal",
            options_for("video.unthrottled",
                "Normal holds the game to 60 FPS real time. Unlimited lets it run as "
                "fast as frames can be drawn, which also speeds up the game."))) {
        s.unthrottled = !s.unthrottled;
        settings::save();
    }
    {
        static const char *const kPerf[] = {
            "Off", "Overlay", "Overlay and Log", "Log Only", "Compact", "Compact and Log"};
        const int current = static_cast<int>(s.perf);
        if (const int delta = choice_row("Performance Overlay", kPerf[current],
                options_for("video.performance",
                    "Overlay shows frame times and speed in the top-left corner. Compact shows FPS, speed and "
                    "Vsync in the bottom-left corner. Log modes print a [perf] line per second on the console. "
                    "F3 shows or hides the selected overlay."))) {
            s.perf = static_cast<settings::PerfDisplay>(cycle(current, delta, static_cast<int>(std::size(kPerf))));
            renderer().set_perf_overlay(perf::options().overlay);
            settings::save();
        }
    }
    section("Hardware Settings:");
    {
        static const char *const kCompat[] = {"Auto", "On", "Off"};
        const int current = static_cast<int>(s.gpu_compat);
        RowOptions o = options_for("video.gpu_compat",
            "Helps with graphics problems on some GPU drivers. May lower FPS or cause stuttering by disabling "
            "renderer optimizations. Auto enables it only when the GPU self-test fails or a shader cannot be "
            "created. Changes apply after restarting. Active now: " +
                renderer().gpu_compat_status() + ".");
        if (const int delta = choice_row("GPU Compatibility (restart required)", kCompat[current], o)) {
            s.gpu_compat = static_cast<settings::GpuCompat>(cycle(current, delta, 3));
            settings::save();
        }
    }
    section("Reset to Defaults:");
    if (button_row("Restore Video Defaults", {false, {}, "Reset every setting on this page to defaults."})) {
        const settings::Settings &d = settings::defaults();
        const auto restore = [&](const char *key, auto &value, const auto &fallback) {
            if (settings::overridden_by(key) == nullptr) value = fallback;
        };
        restore("video.internal_scale", s.internal_scale, d.internal_scale);
        restore("video.fullscreen", s.fullscreen, d.fullscreen);
        restore("video.window_scale", s.window_scale, d.window_scale);
        restore("video.aspect", s.aspect, d.aspect);
        restore("video.sharp_screen", s.sharp_screen, d.sharp_screen);
        restore("video.sharp_textures", s.sharp_textures, d.sharp_textures);
        restore("video.ui_textures", s.ui_textures, d.ui_textures);
        restore("video.texture_pack", s.texture_pack, d.texture_pack);
        restore("video.gpu_compat", s.gpu_compat, d.gpu_compat);
        restore("video.present_mode", s.present_mode, d.present_mode);
        restore("video.unthrottled", s.unthrottled, d.unthrottled);
        restore("video.performance", s.perf, d.perf);
        renderer().set_internal_scale(s.internal_scale);
        renderer().set_fullscreen(s.fullscreen);
        renderer().set_window_scale(s.window_scale);
        renderer().set_aspect(s.aspect);
        renderer().set_sharp_screen(s.sharp_screen);
        renderer().set_sharp_textures(s.sharp_textures);
        renderer().set_texture_pack(s.texture_pack);
        renderer().set_present_mode(s.present_mode);
        renderer().set_perf_overlay(perf::options().overlay);
        settings::save();
    }
}

void Menu::audio() {
    settings::Settings &s = settings::current();
    audio::AudioSink &sink = audio::AudioSink::instance();
    const bool device = sink.has_device();
    const auto locked = [&](const char *key, const char *description) {
        RowOptions options = options_for(key, description);
        if (!device) {
            options.disabled = true;
            options.note = std::getenv("MHP3RD_NO_AUDIO") != nullptr ? "Off: MHP3RD_NO_AUDIO" : "No audio device";
        }
        return options;
    };
    section("Output:");
    int volume = static_cast<int>(s.volume);
    if (slider_row("Master Volume", volume, 0, 100, 5, "%d%%",
            locked("audio.volume", "Loudness of everything the game plays."))) {
        s.volume = static_cast<std::uint32_t>(volume);
        sink.refresh_settings();
        settings::save();
    }
    if (toggle_row("Mute", s.mute, locked("audio.mute", "Silence the game without losing the volume setting."))) {
        s.mute = !s.mute;
        sink.refresh_settings();
        settings::save();
    }
    if (toggle_row("Mute in Background", s.background_mute,
            locked("audio.background_mute", "Silence the game while it runs in the background."))) {
        s.background_mute = !s.background_mute;
        sink.refresh_settings();
        settings::save();
    }
    info_row(
        "Device", device ? (paused_ ? "44100 Hz stereo, paused while this menu is open" : "44100 Hz stereo") : "None");
    section("Reset to Defaults:");
    if (button_row("Restore Audio Defaults", {!device, {}, "Full master volume, not muted."})) {
        s.volume = settings::defaults().volume;
        s.mute = settings::defaults().mute;
        s.background_mute = settings::defaults().background_mute;
        sink.refresh_settings();
        settings::save();
    }
}

// A text field row. Returns true when an edit was committed; the new text is
// then in `value`. `id` keeps the field's state apart from other rows'.
// Activated with a gamepad, the field opens the on-screen keyboard; with a
// keyboard or mouse it is edited in place.
struct TextField {
    std::array<char, 132> buffer{};
    bool focused{};
    std::optional<std::string> entered; // from the on-screen keyboard
    bool refocus{};                     // the keyboard closed; focus the row again
};

bool text_row(const char *id, const char *label, std::string &value, std::size_t max_length, bool allow_empty,
    const std::function<bool(char32_t)> &allowed, const RowOptions &o) {
    static std::map<std::string, TextField> fields;
    TextField &field = fields[id];
    bool committed = false;
    if (field.entered) {
        if (allow_empty || !field.entered->empty()) {
            value = std::move(*field.entered);
            committed = true;
        }
        field.entered.reset();
    }
    if (!ImGui::IsAnyItemActive() || !field.focused)
        std::snprintf(field.buffer.data(), field.buffer.size(), "%s", value.c_str());
    const float row_height = std::max(
        std::round(Layer::get().font_size() * 1.9f), Layer::get().comfortable() ? Layer::get().touch_target() : 0.f);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float full_width = ImGui::GetContentRegionAvail().x;
    const float width = std::max(1.f, full_width - setting_help_width(o));
    ImDrawList *draw = ImGui::GetWindowDrawList();
    // Highlighted like the other rows; the field reports its focus only after
    // it is drawn, so last frame's state is used.
    if (field.focused)
        draw->AddRectFilled(
            start, {start.x + width, start.y + row_height}, colors::kRowFocus, std::round(6.0f * Layer::get().scale()));
    draw->AddText(
        {start.x + std::round(16.0f * Layer::get().scale()), start.y + (row_height - Layer::get().font_size()) * 0.5f},
        o.disabled ? colors::kTextDisabled : colors::kText, label);
    const float field_width = std::min(width * 0.45f, Layer::get().font_size() * 12.0f);
    ImGui::SetCursorScreenPos({start.x + width - field_width - std::round(16.0f * Layer::get().scale()),
        start.y + (row_height - ImGui::GetFrameHeight()) * 0.5f});
    ImGui::SetNextItemWidth(field_width);
    if (o.disabled) ImGui::BeginDisabled();
    const auto filter = [](ImGuiInputTextCallbackData *data) {
        const auto *accepts = static_cast<const std::function<bool(char32_t)> *>(data->UserData);
        return (*accepts)(static_cast<char32_t>(data->EventChar)) ? 0 : 1;
    };
    const std::string widget_id = std::string("##") + id;
    ImGui::InputText(widget_id.c_str(), field.buffer.data(), std::min(max_length + 1u, field.buffer.size()),
        ImGuiInputTextFlags_CallbackCharFilter, filter, const_cast<std::function<bool(char32_t)> *>(&allowed));
    if (ImGui::IsItemActivated() && Layer::get().input_device() == InputDevice::Gamepad) {
        ImGui::ClearActiveID();
        TextInputRequest request;
        request.title = label;
        request.prompt = o.description;
        request.initial = value;
        request.max_length = max_length;
        request.allowed = allowed;
        open_text_input(std::move(request), [key = std::string(id)](std::optional<std::string> text) {
            TextField &closed = fields[key];
            closed.refocus = true;
            if (text) closed.entered = std::move(*text);
        });
    }
    // The menu was not drawn while the keyboard was up, so its focus is lost.
    if (field.refocus && !text_input_open()) {
        field.refocus = false;
        ImGui::FocusItem();
    }
    field.focused = ImGui::IsItemFocused();
    if (ImGui::IsItemFocused() || ImGui::IsItemHovered()) {
        std::string description = o.description;
        if (!o.note.empty()) description += "\n" + o.note;
        Layer::get().set_description(description);
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && (allow_empty || field.buffer[0] != '\0')) {
        value = field.buffer.data();
        committed = true;
    }
    if (o.disabled) ImGui::EndDisabled();
    setting_help_button(label, o, start, {start.x + full_width, start.y + row_height});
    ImGui::SetCursorScreenPos({start.x, start.y + row_height});
    ImGui::Dummy({0.0f, 0.0f});
    return committed;
}

// Host names: printable ASCII without spaces.
bool host_character(char32_t c) {
    return c > 0x20u && c < 0x7Fu;
}

// What an address to join may hold: a host name or IPv4 address, a colon and
// a port, or an IPv6 address in brackets.
bool address_character(char32_t c) {
    return (c >= U'0' && c <= U'9') || (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || c == U'.' || c == U':' ||
        c == U'-' || c == U'[' || c == U']';
}

// An action's keys and pad buttons in one line, "F12 / PrintScreen; RS + D-pad
// Left", or a hint when neither device has any.
std::string binds_of(input::Action action) {
    std::string text = bindings_summary(action);
    return text.empty() ? "none: set it in Controls" : text;
}

// Characters a preset's name may hold: printable, without settings.ini's own.
bool preset_name_character(char32_t c) {
    return c >= 0x20u && c != 0x7Fu && c != U'=' && c != U'#';
}

void Menu::preset_rows() {
    settings::Settings &s = settings::current();
    section("Controls Preset:");
    const RowOptions locked = options_for("input.preset", "");
    // The shipped presets, then the player's.
    const int shipped = static_cast<int>(input::kPresets);
    const int count = shipped + static_cast<int>(s.user_presets.size());
    int current = 0;
    if (s.control_preset.shipped) {
        current = static_cast<int>(*s.control_preset.shipped);
    } else {
        for (std::size_t i = 0; i < s.user_presets.size(); ++i)
            if (s.user_presets[i].name == s.control_preset.user) current = shipped + static_cast<int>(i);
    }
    const std::string current_name = current < shipped
        ? input::info(static_cast<input::Preset>(current)).name
        : s.user_presets[static_cast<std::size_t>(current - shipped)].name + "  (yours)";
    {
        RowOptions o = locked;
        o.description = current < shipped
            ? std::string(input::info(static_cast<input::Preset>(current)).description) +
                "\nChanging a binding below saves the change as a preset of your own."
            : "Your own preset: the bindings below change it, and it is kept as you leave it.";
        if (const int delta = choice_row("Preset", current_name, o)) {
            const int next = cycle(current, delta, count);
            const input::PresetChoice choice = next < shipped
                ? input::PresetChoice{static_cast<input::Preset>(next), {}}
                : input::PresetChoice{std::nullopt, s.user_presets[static_cast<std::size_t>(next - shipped)].name};
            settings::choose_preset(s, choice);
            preset_notice_.clear();
            settings::save();
        }
    }
    if (!preset_notice_.empty()) info_row("Saved", preset_notice_);
    if (!s.control_preset.shipped) {
        std::string name = s.control_preset.user;
        RowOptions o = locked;
        o.description = "The name of this preset.";
        if (text_row("preset_name", "Name", name, input::kMaxPresetName, false, preset_name_character, o)) {
            const std::string cleaned = input::clean_preset_name(name);
            bool taken = cleaned.empty();
            for (const input::UserPreset &other : s.user_presets)
                taken = taken || (other.name != s.control_preset.user && other.name == cleaned);
            for (std::size_t i = 0; i < input::kPresets; ++i)
                taken = taken || cleaned == input::info(static_cast<input::Preset>(i)).name;
            if (input::UserPreset *preset = settings::find_user_preset(s, s.control_preset.user); preset && !taken) {
                preset->name = cleaned;
                s.control_preset.user = cleaned;
                preset_notice_.clear();
                settings::save();
            } else if (taken && !cleaned.empty()) {
                preset_notice_ = "Another preset is called " + cleaned + "; the name was kept.";
            }
        }
    }
    {
        RowOptions o = locked;
        o.description = "A new preset of your own with the bindings above, to change without losing these.";
        if (s.user_presets.size() >= input::kMaxUserPresets && !o.disabled) {
            o.disabled = true;
            o.note = "At most " + std::to_string(input::kMaxUserPresets) + " presets";
        }
        if (button_row("Save as a New Preset", o)) {
            const std::string base = s.control_preset.shipped ? std::string("Custom") : s.control_preset.user;
            const std::string name = input::unique_preset_name(s.user_presets, base);
            s.user_presets.push_back({name, s.controls, settings::base_preset(s)});
            s.control_preset = {std::nullopt, name};
            preset_notice_ = "The bindings are now also the preset " + name + ".";
            settings::save();
        }
    }
    if (!s.control_preset.shipped) {
        RowOptions o = locked;
        o.description = "Removes this preset for good and goes back to Default. Asks first.";
        if (button_row("Delete This Preset", o, colors::kDanger)) confirm_ = Confirm::DeletePreset;
    }
    // Clashes anywhere in the layout.
    const std::size_t clashes = bindings_conflicts();
    if (clashes != 0u)
        info_row("Conflicts",
            std::to_string(clashes) + (clashes == 1u ? " binding clashes" : " bindings clash") +
                " with another; each is marked in red below, with a fix");
}

void Menu::controls() {
    if (controllers_screen(back_)) return;
    settings::Settings &s = settings::current();
    controllers_rows();
    preset_rows();
    bindings_editor(preset_notice_);
    section("Gamepad:");
    {
        SDL_Gamepad *pad = renderer().gamepad();
        const char *name = pad != nullptr ? SDL_GetGamepadName(pad) : nullptr;
        info_row("Connected",
            pad == nullptr ? "No gamepad; keyboard drives the game"
                           : (name != nullptr ? name : "Gamepad"));
    }
    if (toggle_row("Gamepad in Background", s.background_gamepad,
            options_for("input.background_gamepad",
                "Allow this window to read the gamepad while unfocused. "
                "Other running games may also read the same controller."))) {
        s.background_gamepad = !s.background_gamepad;
        settings::save();
    }
    if (choice_row("Face Button Layout", s.confirm_south ? "Swapped (× / ○)" : "Standard PSP",
            options_for("input.confirm",
                "Swaps the bottom (×) and right (○) face buttons on gamepads."))) {
        s.confirm_south = !s.confirm_south;
        settings::save();
    }
    int dead_zone = static_cast<int>(std::lround(s.dead_zone * 100.0f));
    if (slider_row("Stick Dead Zone", dead_zone, 0, 50, 1, "%d%%",
            options_for("input.dead_zone",
                "How far the left stick moves before steering responds. Raise it if "
                "your car pulls to one side."))) {
        s.dead_zone = static_cast<float>(dead_zone) / 100.0f;
        settings::save();
    }
    int trigger = static_cast<int>(std::lround(s.trigger * 100.0f));
    if (slider_row("Trigger Point", trigger, 5, 100, 5, "%d%%",
            options_for("input.trigger", "How far LT/RT (L2/R2) travel before they press anything."))) {
        s.trigger = static_cast<float>(trigger) / 100.0f;
        settings::save();
    }

    section("Touch Screen:");
    {
        RowOptions o = options_for("input.touch_controls",
            "On-screen PSP controls drawn when the screen is touched, and hidden "
            "again when a gamepad or keyboard is used.");
        if (toggle_row("On-Screen Controls", s.touch_controls, o)) {
            s.touch_controls = !s.touch_controls;
            settings::save();
        }
        const auto off = [&](RowOptions options) {
            if (!s.touch_controls && !options.disabled) {
                options.disabled = true;
                options.note = "On-screen controls are off";
            }
            return options;
        };
        if (button_row("Edit the PSP Layout…",
                off({false, {},
                    "Move, resize, rebind and hide the on-screen PSP buttons over the game."}))) {
            s.touch_layout = settings::TouchLayout::Psp;
            open_touch_editor();
        }
        if (toggle_row("Haptic Feedback", s.touch_haptics,
                off(options_for("input.touch_haptics",
                    "A short vibration when an on-screen button is pressed, where supported.")))) {
            s.touch_haptics = !s.touch_haptics;
            settings::save();
        }
        int opacity = static_cast<int>(std::lround(s.touch_opacity * 100.0f));
        if (slider_row("Controls Opacity", opacity, 10, 100, 5, "%d%%",
                off(options_for("input.touch_opacity", "How strongly the on-screen controls are drawn.")))) {
            s.touch_opacity = static_cast<float>(opacity) / 100.0f;
            settings::save();
        }
        int size = static_cast<int>(std::lround(s.touch_size * 100.0f));
        if (slider_row("Controls Size", size, 60, 160, 5, "%d%%",
                off(options_for("input.touch_size", "The size of the on-screen controls.")))) {
            s.touch_size = static_cast<float>(size) / 100.0f;
            settings::save();
        }
    }
    section("Reset to Defaults:");
    if (button_row("Restore Control Defaults",
            {false, {},
                "Reset gamepad, keyboard, and touch settings to defaults with the Default preset. "
                "Your own presets are kept."})) {
        const settings::Settings &d = settings::defaults();
        const auto restore = [&](const char *key, auto &value, const auto &fallback) {
            if (settings::overridden_by(key) == nullptr) value = fallback;
        };
        restore("input.confirm", s.confirm_south, d.confirm_south);
        restore("input.dead_zone", s.dead_zone, d.dead_zone);
        restore("input.trigger", s.trigger, d.trigger);
        restore("input.background_gamepad", s.background_gamepad, d.background_gamepad);
        restore("input.touch_controls", s.touch_controls, d.touch_controls);
        restore("input.touch_dpad", s.touch_dpad, d.touch_dpad);
        s.touch_psp.at(input::touch::PspElement::DPad).shown = s.touch_dpad;
        restore("input.touch_opacity", s.touch_opacity, d.touch_opacity);
        restore("input.touch_size", s.touch_size, d.touch_size);
        restore("input.touch_layout", s.touch_layout, d.touch_layout);
        restore("input.touch_haptics", s.touch_haptics, d.touch_haptics);
        if (settings::overridden_by("input.preset") == nullptr) settings::choose_preset(s, d.control_preset);
        preset_notice_.clear();
        settings::save();
    }
}

void Menu::crash_havoc_tab() {
    section("Ridge Racer 2 — Crash Havoc Mode:");
    if (button_row("Start Crash Havoc — Pick Your Machine (F7)",
            {false, {},
                "Choose from 6 Ridge Racer machines (Kamata Fiera, Soldat Crinale, Gnade Esperanza, Assoluto Bisonte, "
                "Danver Hijack, Himmel E.O.) and hit the highway against oncoming traffic! Reuses Ridge Racer 2's live "
                "road and skybox textures. On impact, time slows down into Impact Time as your wreck tumbles and "
                "causes chain-reaction pile-ups — steer with A/D for Aftertouch! Your score is how far from the "
                "starting line your destroyed car comes to a stop."})) {
        crash_havoc::open();
        close_ = true;
    }
    section("Controls:");
    info_row("Steer / Aftertouch", "A / D or Arrow Keys");
    info_row("Gas & Nitrous", "W / Z to Accelerate  |  E / Shift for 3-Tank Nitrous");
    info_row("Machine & Retry", "C: Change Car  |  R / Enter: Retry  |  Esc / F7: Exit");
}

void Menu::weather_fx() {
    settings::Settings &s = settings::current();
    section("Reflections & Lighting:");
    if (toggle_row("Simulated Reflections", s.rr2_reflections,
            options_for("rr2.reflections",
                "Adds procedural sky, horizon, and city-light Fresnel reflections to glossy car paint, "
                "windows, chrome, and wet road surfaces."))) {
        s.rr2_reflections = !s.rr2_reflections;
        settings::save();
    }
    {
        RowOptions o = options_for("rr2.reflection_strength",
            "How strong the simulated reflections appear on cars and wet asphalt.");
        if (!s.rr2_reflections && !o.disabled) {
            o.disabled = true;
            o.note = "Simulated reflections are off";
        }
        int strength = static_cast<int>(std::lround(s.rr2_reflection_strength * 100.0f));
        if (slider_row("Reflection Intensity", strength, 0, 150, 5, "%d%%", o)) {
            s.rr2_reflection_strength = static_cast<float>(strength) / 100.0f;
            settings::save();
        }
    }
    if (toggle_row("Enhanced Car Lighting", s.rr2_lighting_boost,
            options_for("rr2.lighting_boost",
                "Upgrades per-pixel car shading with camera-accurate clearcoat highlights, "
                "sky/ground hemisphere ambient bounce, and sharper surface contrast."))) {
        s.rr2_lighting_boost = !s.rr2_lighting_boost;
        settings::save();
    }
    if (toggle_row("Sun Glint & Contrast", s.rr2_sun_glow,
            options_for("rr2.sun_glow",
                "Adds soft highlight roll-off, vivid daylight/sunset vibrance, and crisp 3D texture micro-detail."))) {
        s.rr2_sun_glow = !s.rr2_sun_glow;
        settings::save();
    }

    section("Weather & Wet Road:");
    {
        static const char *const kRain[] = {"Off", "Light Rain", "Heavy Rain", "Dynamic Weather"};
        const int current = static_cast<int>(s.rr2_rain);
        const weather::State live = weather::evaluate(s.rr2_rain, true);
        const std::string help = s.rr2_rain == settings::RainMode::Dynamic
            ? std::string("Continuously cycles through Clear, Light Rain, Heavy Storm, Clearing Puddles, and Drying Roads. Now: ") +
                  live.label
            : std::string("Simulates rain during races with falling rain streaks, overcast sky tint, darkened wet asphalt, "
                          "procedural road puddles, raindrop ripples, and mirror reflections.");
        if (const int delta = choice_row("Weather Mode", kRain[current], options_for("rr2.rain", help))) {
            s.rr2_rain = static_cast<settings::RainMode>(cycle(current, delta, 4));
            settings::save();
        }
    }
    {
        RowOptions o = options_for("rr2.slippery_rain",
            "Reduces tire traction when racing in rain: adds oversteer inertia, counter-steer carry, "
            "and high-speed cornering hydroplane pull.");
        if (s.rr2_rain == settings::RainMode::Off && !o.disabled) {
            o.disabled = true;
            o.note = "Rain weather is off";
        }
        if (toggle_row("Slippery Wet Road", s.rr2_slippery_rain, o)) {
            s.rr2_slippery_rain = !s.rr2_slippery_rain;
            settings::save();
        }
    }
    {
        RowOptions o = options_for("rr2.wet_grip",
            "Tire grip on wet asphalt. Lower values make the road more slippery with wider slides "
            "and stronger hydroplaning in Heavy Rain.");
        if ((s.rr2_rain == settings::RainMode::Off || !s.rr2_slippery_rain) && !o.disabled) {
            o.disabled = true;
            o.note = s.rr2_rain == settings::RainMode::Off ? "Rain weather is off" : "Slippery wet road is off";
        }
        int grip = static_cast<int>(std::lround(s.rr2_wet_grip * 100.0f));
        if (slider_row("Wet Road Grip", grip, 20, 100, 5, "%d%%", o)) {
            s.rr2_wet_grip = static_cast<float>(grip) / 100.0f;
            settings::save();
        }
    }

    section("Bonus Minigame:");
    if (button_row("Launch Crash Havoc Mode (F7)",
            {false, {},
                "Burnout-inspired bonus mode: dodge oncoming highway traffic at 350+ km/h. On a serious crash, "
                "time drops into slow-motion Impact Time following your ragdolling wreck causing chain-reaction havoc. "
                "Your score is how far from the starting line your destroyed car comes to rest."})) {
        crash_havoc::open();
        close_ = true;
    }

    section("Quality of Life:");
    {
        RowOptions o = options_for("video.fast_loading", "Speeds up loading screens and transitions.");
        if (s.unthrottled && !o.disabled) {
            o.disabled = true;
            o.note = "Game speed is Unlimited";
        }
        if (toggle_row("Fast Loading", s.fast_loading, o)) {
            s.fast_loading = !s.fast_loading;
            settings::save();
        }
    }
    {
        const auto guarded = [&](RowOptions o) {
            if (!o.disabled && s.unthrottled) {
                o.disabled = true;
                o.note = "Game speed is Unlimited";
            }
            return o;
        };
        static const char *const kModes[] = {"Hold", "Toggle", "Off"};
        const int current = static_cast<int>(s.fast_forward);
        const std::string key = input::format(s.controls.keys[static_cast<std::size_t>(input::Action::FastForward)]);
        const std::string help = "The game runs faster while its key (" +
            (key.empty() ? std::string("none: set it in Controls") : key) +
            ") is held, or from one press to the next, muted.";
        if (const int delta =
                choice_row("Fast-Forward", kModes[current], guarded(options_for("video.fast_forward", help)))) {
            s.fast_forward = static_cast<fast_forward::Mode>(cycle(current, delta, 3));
            settings::save();
        }
        RowOptions o = guarded(options_for("video.fast_forward_speed",
            "How many times faster than real time the game runs while it fast-forwards."));
        if (s.fast_forward == fast_forward::Mode::Off && !o.disabled) {
            o.disabled = true;
            o.note = "Fast-forward is off";
        }
        int speed = static_cast<int>(s.fast_forward_speed);
        if (slider_row("Fast-Forward Speed", speed, static_cast<int>(fast_forward::kMinSpeed),
                static_cast<int>(fast_forward::kMaxSpeed), 1, "%dx", o)) {
            s.fast_forward_speed = static_cast<std::uint32_t>(speed);
            settings::save();
        }
    }
    {
        RowOptions o = options_for("experimental.free_camera",
            "F6, or Back and R3 on a gamepad, detaches the view from the game's camera and flies it about. "
            "Press P or Start to freeze the race in Photo Mode.");
        if (toggle_row("Free Camera", s.free_camera, o)) {
            s.free_camera = !s.free_camera;
            settings::save();
        }
    }
    {
        RowOptions o = options_for("experimental.free_camera_speed",
            "How fast the free camera flies, in game units per second.");
        if (!s.free_camera && !o.disabled) {
            o.disabled = true;
            o.note = "Free camera is off";
        }
        int speed = static_cast<int>(std::lround(s.free_camera_speed));
        if (slider_row("Free Camera Speed", speed, 50, 5000, 50, "%d/s", o)) {
            s.free_camera_speed = static_cast<float>(speed);
            settings::save();
        }
    }
    section("Reset to Defaults:");
    if (button_row("Restore Weather & FX Defaults",
            {false, {}, "Reset reflections, lighting, rain weather, wet grip, and QoL settings to defaults."})) {
        const settings::Settings &d = settings::defaults();
        const auto restore = [&](const char *key, auto &value, const auto &fallback) {
            if (settings::overridden_by(key) == nullptr) value = fallback;
        };
        restore("rr2.reflections", s.rr2_reflections, d.rr2_reflections);
        restore("rr2.reflection_strength", s.rr2_reflection_strength, d.rr2_reflection_strength);
        restore("rr2.lighting_boost", s.rr2_lighting_boost, d.rr2_lighting_boost);
        restore("rr2.sun_glow", s.rr2_sun_glow, d.rr2_sun_glow);
        restore("rr2.rain", s.rr2_rain, d.rr2_rain);
        restore("rr2.slippery_rain", s.rr2_slippery_rain, d.rr2_slippery_rain);
        restore("rr2.wet_grip", s.rr2_wet_grip, d.rr2_wet_grip);
        restore("video.fast_loading", s.fast_loading, d.fast_loading);
        restore("video.fast_forward", s.fast_forward, d.fast_forward);
        restore("video.fast_forward_speed", s.fast_forward_speed, d.fast_forward_speed);
        restore("experimental.free_camera", s.free_camera, d.free_camera);
        restore("experimental.free_camera_speed", s.free_camera_speed, d.free_camera_speed);
        settings::save();
    }
}

void Menu::system() {
    if (texture_pack_screen(back_)) return;
    if (save_screen(back_)) {
        if (take_restart_request()) {
            install::request_restart_on_exit();
            quit_ = true;
            close_ = true;
        }
        return;
    }
    settings::Settings &s = settings::current();
    section("Driver Name:");
    {
        const bool keyboard = s.name_entry == settings::NameEntry::Keyboard;
        if (choice_row("When the Game Asks for a Name", keyboard ? "On-screen keyboard" : "Use the name below",
                options_for("input.name_entry",
                    "On-screen keyboard: type the name with the gamepad or the keyboard while the "
                    "game waits. Otherwise the name below is given at once."))) {
            s.name_entry = keyboard ? settings::NameEntry::Fixed : settings::NameEntry::Keyboard;
            settings::save();
        }
    }
    if (text_row("name", "Driver Name", s.name, kHunterNameLength, false, hunter_name_character,
            options_for("input.name",
                "Given when the game asks for a driver name and the on-screen keyboard is off. "
                "Letters, digits, spaces and simple punctuation.")))
        settings::save();

    std::string data_dir;
    try {
        data_dir = install::path_to_utf8(install::user_data_directory());
    } catch (const std::exception &e) {
        data_dir = e.what();
    }
    section("Game:");
    if (button_row("Resume", {false, {}, "Back to the game."})) close_ = true;
    if (button_row("Take a Screenshot",
            {false, {},
                "Saves the game's picture behind the menu, at the size it is drawn at, as a PNG in "
                "the screenshots folder. In play: " +
                    binds_of(input::Action::Screenshot) + "."})) {
        const std::string where = take_screenshot();
        screenshot_path_ = where.empty() ? "Not saved: no game picture yet" : where;
    }
    if (!screenshot_path_.empty()) info_row("Screenshot", screenshot_path_);
#if !defined(MHP3RD_ANDROID_APP)
    if (button_row("Open the Screenshots Folder", {false, {}, "Show the screenshots in the file manager."})) {
        try {
            std::error_code ec;
            const std::filesystem::path folder = screenshot::folder();
            std::filesystem::create_directories(folder, ec);
            if (!SDL_OpenURL(folder_url(folder).c_str()))
                std::cout << "[menu] cannot open " << path_to_utf8(folder) << ": " << SDL_GetError() << "\n";
        } catch (const std::exception &e) {
            std::cout << "[menu] cannot open the screenshots folder: " << e.what() << "\n";
        }
    }
#endif
    if (toggle_row("Pause the Game When the Menu Opens", s.menu_pause,
            options_for("ui.menu_pause",
                "On: the game stops while this menu is open. Off: it keeps running "
                "and playing sound behind the menu, which takes all input. Applies "
                "the next time the menu opens."))) {
        s.menu_pause = !s.menu_pause;
        settings::save();
    }

    if (button_row(
            "Quit Game", {false, {}, "Close Ridge Racer 2. Progress since your last save is lost."}, colors::kDanger))
        confirm_ = Confirm::Quit;

    section("Game Data:");
#if !defined(MHP3RD_ANDROID_APP)
    if (button_row("Open the Data Folder", {false, {}, "Show the Ridge Racer 2 data folder in the file manager."})) {
        if (!SDL_OpenURL(folder_url(path_from_utf8(data_dir)).c_str()))
            std::cout << "[menu] cannot open " << data_dir << ": " << SDL_GetError() << "\n";
    }
#endif
    if (button_row("Set Up Game Data Again…",
            {false, {}, "Choose the disc image again, for example after moving it. The game closes first."}))
        confirm_ = Confirm::Setup;
    texture_pack_data_rows();

    section("Saves:");
    save_rows();

    section("About:");
    info_row("Game", std::string(install::kGameTitle) + " (" + install::kDiscIdDisplay + ")");
    info_row("Runtime", "Native PSP Recomp (" + std::string(kYakumoVersion) + ")");
    {
        std::string where = data_dir;
        try {
            if (install::data_directory().source == install::DataSource::Portable) where += "  (portable)";
        } catch (const std::exception &) {
        }
        info_row("Data folder", where);
    }
    if (!savedata::memory_stick().empty())
        info_row("Saves folder", install::path_to_utf8(savedata::memory_stick() / "PSP" / "SAVEDATA"));
    info_row("Graphics", "Vulkan on " + renderer().device_name());
    info_row("Interface", std::string("Dear ImGui ") + IMGUI_VERSION);
}

// The quit and setup confirmations. False when the menu should close.
bool Menu::confirm_dialog() {
    if (confirm_ != Confirm::None && !ImGui::IsPopupOpen("##confirm")) ImGui::OpenPopup("##confirm");
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(io.DisplaySize.x * 0.9f, font * 26.0f), 0.0f}, ImGuiCond_Always);
    bool keep_open = true;
    confirm_opened_ = false;
    if (ImGui::BeginPopupModal(
            "##confirm", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings)) {
        if (confirm_ == Confirm::None) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return true;
        }
        confirm_opened_ = true;
        if (confirm_ == Confirm::DeletePreset) {
            settings::Settings &s = settings::current();
            heading("Delete the preset " + s.control_preset.user + "?");
            paragraph("Its bindings are lost, and the Default preset is chosen.", colors::kTextDim);
            ImGui::Dummy({0.0f, font * 0.6f});
            const float gap = font * 0.6f;
            const float width = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            if (big_button("Delete", width, true)) {
                std::erase_if(
                    s.user_presets, [&](const input::UserPreset &p) { return p.name == s.control_preset.user; });
                settings::choose_preset(s, {input::Preset::Default, {}});
                preset_notice_.clear();
                settings::save();
                confirm_ = Confirm::None;
            }
            ImGui::SameLine(0.0f, gap);
            if (big_button("Cancel", width)) confirm_ = Confirm::None;
            ImGui::SetItemDefaultFocus();
            ImGui::Dummy({0.0f, font * 0.2f});
            ImGui::Dummy({0.0f, 0.0f});
            hints({{Control::Confirm, "Select"}, {Control::Back, "Cancel"}});
            if (confirm_ == Confirm::None) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return true;
        }
        const bool quit = confirm_ == Confirm::Quit;
        heading(quit ? "Quit the game?" : "Set up game data again?");
        paragraph(quit ? "Progress since your last save is lost."
                       : "Ridge Racer 2 closes and opens the setup, where you choose the disc image again. "
                         "Progress since your last save is lost.",
            colors::kTextDim);
        ImGui::Dummy({0.0f, font * 0.6f});
        const float gap = font * 0.6f;
        const float width = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
        if (big_button(quit ? "Quit" : "Close and set up", width, true)) {
            if (!quit) install::request_setup_on_exit();
            quit_ = true;
            keep_open = false;
        }
        ImGui::SameLine(0.0f, gap);
        if (big_button("Cancel", width)) confirm_ = Confirm::None;
        // Cancel is the safe default.
        ImGui::SetItemDefaultFocus();
        ImGui::Dummy({0.0f, font * 0.2f});
        ImGui::Dummy({0.0f, 0.0f});
        hints({{Control::Confirm, "Select"}, {Control::Back, "Cancel"}});
        if (confirm_ == Confirm::None || !keep_open) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return keep_open;
}

// Seconds the menu hint has left, or a negative number once it is gone.
double hint_seconds_left() {
    static const Clock::time_point first_frame = Clock::now();
    return kHintSeconds - std::chrono::duration<double>(Clock::now() - first_frame).count();
}

// The hint shown over the game until the menu has been opened once.
void draw_hint(double seconds_left) {
    Layer &layer = Layer::get();
    const ImGuiIO &io = ImGui::GetIO();
    const float font = layer.font_size();
    const float alpha = static_cast<float>(std::clamp(seconds_left, 0.0, 1.0));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.8f, font * 0.5f});
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y - font}, ImGuiCond_Always, {0.5f, 1.0f});
    ImGui::Begin("##hint", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    hints({{Control::Menu, "Settings and pause"}});
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// Set once the menu has been opened with a GPU problem on screen: the
// player has seen it, and the menu is where the log is saved.
bool &gpu_problem_seen() {
    static bool seen = false;
    return seen;
}

// What the renderer found wrong with the GPU (VulkanRenderer::gpu_problem),
// at the top of the screen until the menu is opened: without it a player
// would see a black screen and nothing else.
void draw_gpu_problem(const std::string &problem) {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    const float width = std::min(io.DisplaySize.x - font * 2.0f, font * 34.0f);
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, font * 0.5f}, ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowSize({width, 0.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.8f, font * 0.5f});
    ImGui::Begin("##gpu_problem", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted("Graphics problem");
    ImGui::TextUnformatted(problem.c_str());
    ImGui::TextUnformatted("Please open the menu, choose System > Save the log..., and send the log to "
                           "github.com/TeamGDB/Yakumo/issues/169. Video > GPU compatibility may help. This note "
                           "closes when the menu opens.");
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopStyleVar();
}

// The free camera's indicator: one small line at the top while it flies.
// Left out of window captures, which are for pictures of the game; the game
// frame captures never have the interface in them.
void draw_free_camera_indicator(const camera::FreeCameraStatus &status) {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, font * 0.4f}, ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.5f, font * 0.2f});
    ImGui::Begin("##freecam", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(0.7f);
    char text[160];
    std::snprintf(text, sizeof(text), "Free camera%s  %.0f/s  %s", status.paused ? " (photo mode)" : "",
        static_cast<double>(status.speed),
        status.moved_draws == 0u && status.other_draws != 0u ? "- not the game's usual view here"
                                                             : "F6 or Back+R3 to leave");
    ImGui::TextUnformatted(text);
    ImGui::End();
    ImGui::PopStyleVar();
}

// While the game fast-forwards: two arrowheads and the speed, small, in the
// top-right corner. Drawn by the interface, so it is never part of the game's
// own frames (MHP3RD_SCREENSHOT_DIR).
void draw_fast_forward() {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    ImGui::SetNextWindowPos({io.DisplaySize.x - font * 0.5f, font * 0.5f}, ImGuiCond_Always, {1.0f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.4f, font * 0.2f});
    ImGui::Begin("##fast_forward", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(0.75f);
    const float height = ImGui::GetTextLineHeight();
    const float size = height * 0.6f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const float top = at.y + (height - size) * 0.5f;
    for (int i = 0; i < 2; ++i) {
        const float left = at.x + static_cast<float>(i) * size * 0.8f;
        draw->AddTriangleFilled({left, top}, {left + size * 0.8f, top + size * 0.5f}, {left, top + size}, ink);
    }
    ImGui::Dummy({size * 1.6f + height * 0.25f, height});
    ImGui::SameLine(0.0f, 0.0f);
    char text[16];
    std::snprintf(text, sizeof(text), "%.0fx", fast_forward::speed());
    ImGui::TextUnformatted(text);
    ImGui::End();
    ImGui::PopStyleVar();
}

// A note over the game (show_note): the text and when it goes.
struct Note {
    std::string text;
    Clock::time_point until{};
};
Note &note() {
    static Note value;
    return value;
}
constexpr std::chrono::milliseconds kNoteTime{3000};

struct GpuCompatNotice {
    std::optional<settings::GpuCompat> activation;
    Clock::time_point until{};
};
GpuCompatNotice &gpu_compat_notice() {
    static GpuCompatNotice value;
    return value;
}
constexpr std::chrono::seconds kGpuCompatNoticeTime{8};

void draw_gpu_compat_notice(const GpuCompatNotice &notice) {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    const float left = std::chrono::duration<float>(notice.until - Clock::now()).count();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y - font * 3.0f}, ImGuiCond_Always, {0.5f, 1.0f});
    ImGui::SetNextWindowSize({std::min(io.DisplaySize.x - font * 2.0f, font * 34.0f), 0.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(left * 2.0f, 0.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.8f, font * 0.5f});
    ImGui::Begin("##gpu_compat_notice", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(notice.activation == settings::GpuCompat::Auto
            ? "GPU Compatibility enabled automatically (Auto)"
            : "GPU Compatibility enabled (On)");
    ImGui::TextUnformatted("May reduce performance. Review this setting in Video > GPU Compatibility.");
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// The note, small, at the bottom of the window, fading out in its last half
// second.
void draw_note(const Note &n) {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    const float left = std::chrono::duration<float>(n.until - Clock::now()).count();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y - font * 0.6f}, ImGuiCond_Always, {0.5f, 1.0f});
    ImGui::SetNextWindowBgAlpha(0.7f * std::clamp(left * 2.0f, 0.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.5f, font * 0.25f});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(left * 2.0f, 0.0f, 1.0f));
    ImGui::Begin("##note", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(0.7f);
    ImGui::PushTextWrapPos(io.DisplaySize.x * 0.9f);
    ImGui::TextUnformatted(n.text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// For a moment after the HUD is hidden or shown (gpu/game_hud.hpp): a short
// line at the top, fading out. Left out of window captures, as the free
// camera's line is.
void draw_hud_note(double seconds_left, bool below_free_camera) {
    const ImGuiIO &io = ImGui::GetIO();
    const float font = Layer::get().font_size();
    const float alpha = static_cast<float>(std::clamp(seconds_left / 0.4, 0.0, 1.0));
    // Under the free camera's line when that is up.
    const float top = below_free_camera ? font * 1.9f : font * 0.5f;
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, top}, ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.5f * alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * 0.5f, font * 0.25f});
    ImGui::Begin("##hud_note", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(0.75f);
    const std::string key =
        input::format(settings::current().controls.keys[static_cast<std::size_t>(input::Action::HideHud)]);
    std::string text = gpu::hud::note_text();
    if (!key.empty()) text += " (" + key + ")";
    ImGui::TextUnformatted(text.c_str());
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// The menu while it is open over the running game, and a quit chosen in it.
std::optional<Menu> &menu_over_game_state() {
    static std::optional<Menu> menu;
    return menu;
}
bool &quit_requested() {
    static bool requested = false;
    return requested;
}
Clock::time_point &menu_opened_at() {
    static Clock::time_point opened;
    return opened;
}

void note_menu_opened(bool paused) {
    if (Layer::get().attached() && !Layer::get().renderer().gpu_problem().empty()) gpu_problem_seen() = true;
    settings::Settings &s = settings::current();
    if (!s.menu_hint_seen) {
        s.menu_hint_seen = true;
        settings::save();
    }
    std::cout << (paused ? "[menu] opened; the game is paused" : "[menu] opened; the game keeps running") << std::endl;
    menu_opened_at() = Clock::now();
}

void note_menu_closed(bool quit) {
    const double seconds = std::chrono::duration<double>(Clock::now() - menu_opened_at()).count();
    char text[64];
    std::snprintf(text, sizeof(text), "%.1f", seconds);
    std::cout << "[menu] closed after " << text << " s" << (quit ? "; quitting" : "") << std::endl;
}

} // namespace

bool attach(gpu::VulkanRenderer &renderer) {
    const bool attached = Layer::get().attach(renderer);
    if (attached) gpu_compat_notice() = {};
    return attached;
}

void show_note(const std::string &text) {
    note() = {text, Clock::now() + kNoteTime};
}

namespace {
std::optional<std::array<float, 2>> &lock_on_marker_at() {
    static std::optional<std::array<float, 2>> at;
    return at;
}

// Lock-on's marker (camera/lock_on.hpp): a small ring with four ticks over
// the locked monster, drawn by the interface, never into the game's frames.
void draw_lock_on_marker(const std::array<float, 2> &at) {
    const ImGuiIO &io = ImGui::GetIO();
    const std::array<float, 4> picture = Layer::get().renderer().game_picture();
    const ImVec2 centre{
        (picture[0] + at[0] * picture[2]) * io.DisplaySize.x, (picture[1] + at[1] * picture[3]) * io.DisplaySize.y};
    const float radius = Layer::get().font_size() * 0.55f;
    ImDrawList *draw = ImGui::GetForegroundDrawList();
    const ImU32 shadow = IM_COL32(0, 0, 0, 150);
    const ImU32 ink = IM_COL32(255, 96, 64, 230);
    for (const auto &[colour, width] : {std::pair{shadow, 4.0f}, std::pair{ink, 2.0f}}) {
        draw->AddCircle(centre, radius, colour, 24, width);
        for (int i = 0; i < 4; ++i) {
            const float dx = i == 0 ? 1.0f : i == 1 ? -1.0f : 0.0f;
            const float dy = i == 2 ? 1.0f : i == 3 ? -1.0f : 0.0f;
            draw->AddLine({centre.x + dx * radius * 0.55f, centre.y + dy * radius * 0.55f},
                {centre.x + dx * radius * 1.45f, centre.y + dy * radius * 1.45f}, colour, width);
        }
    }
}
} // namespace

void set_lock_on_marker(std::optional<std::array<float, 2>> at) {
    lock_on_marker_at() = at;
}

std::string take_screenshot() {
    Layer &layer = Layer::get();
    if (!layer.attached()) return {};
    std::vector<std::uint8_t> pixels;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    // The render target the game flipped to last. When the HUD is hidden
    // (#184) its draws never reach that target, so the picture has none.
    if (!layer.renderer().read_frame(pixels, width, height)) {
        std::cout << "[screenshot] no game picture to save yet" << std::endl;
        show_note("No game picture to save yet");
        return {};
    }
    std::filesystem::path path;
    try {
        path = screenshot::free_path(screenshot::folder(), std::chrono::system_clock::now());
    } catch (const std::exception &e) {
        std::cout << "[screenshot] not saved: " << e.what() << std::endl;
        show_note(std::string("Screenshot not saved: ") + e.what());
        return {};
    }
    const std::string where = install::path_to_utf8(path);
    std::cout << "[screenshot] taking " << width << "x" << height << " -> " << where << std::endl;
    screenshot::save_png_later(path, std::move(pixels), width, height);
    show_note("Screenshot saved to " + where);
    return where;
}

namespace {
struct AdaptiveWeaponNotice {
    std::optional<input::touch::AttackProfile> seen;
    bool open{}, owns_input{};
};
AdaptiveWeaponNotice &adaptive_weapon_notice() {
    static AdaptiveWeaponNotice notice;
    return notice;
}
void update_adaptive_weapon_notice(bool menu) {
    auto &notice = adaptive_weapon_notice();
    auto &layer = Layer::get();
    const auto &player = settings::current();
    const bool adaptive = player.touch_controls && player.touch_layout == settings::TouchLayout::Adaptive;
    const auto &controls = layer.renderer().adaptive_touch_controls();
    const auto profile = controls.weapon_profile();
    if (!adaptive || input::touch::weapon_profile(profile)) {
        notice.seen.reset();
        notice.open = false;
    } else if (profile == input::touch::AttackProfile::Off) {
        // Equipment can disappear briefly while loading. Keep a dismissed class
        // remembered so a scene transition cannot turn into another warning.
        notice.open = false;
    } else if (notice.seen != profile) {
        notice.seen = profile;
        notice.open = true;
    }
    const bool interactive = notice.open && !menu;
    if (interactive && !notice.owns_input) {
        layer.renderer().set_game_input(false);
        layer.set_interactive(true);
        notice.owns_input = true;
    } else if (!interactive && notice.owns_input) {
        if (!menu) {
            layer.set_interactive(false);
            layer.renderer().set_game_input(true);
        }
        notice.owns_input = false;
    }
}
void draw_adaptive_weapon_notice() {
    auto &notice = adaptive_weapon_notice();
    auto &layer = Layer::get();
    const auto &io = ImGui::GetIO();
    ImGui::SetNextWindowPos({io.DisplaySize.x * .5f, io.DisplaySize.y * .5f}, ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(io.DisplaySize.x * .9f, layer.font_size() * 25.f), 0}, ImGuiCond_Always);
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##adaptive_weapon_notice", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::TextUnformatted("Adaptive Controls");
    ImGui::Separator();
    ImGui::PushTextWrapPos();
    ImGui::Text("Adaptive does not support %s yet. Touch controls for this weapon are hidden during quests.",
        adaptive_profile_name(*notice.seen));
    ImGui::TextUnformatted("Choose a supported weapon, or switch to the PSP or Action touch layout in Controls.");
    ImGui::PopTextWrapPos();
    if (big_button("Close", ImGui::GetContentRegionAvail().x, true) || layer.take_back()) notice.open = false;
    ImGui::SetItemDefaultFocus();
    ImGui::End();
    if (!notice.open) {
        notice.owns_input = false;
        layer.set_interactive(false);
        layer.renderer().set_game_input(true);
    }
}
} // namespace

// Dynamic falling rain streaks, storm lightning shimmer, lens droplets, and weather
// transition indicator during 3D races.
void draw_rain_overlay(const settings::Settings &s, const gpu::VulkanRenderer &renderer) {
    const weather::State st = weather::evaluate(s.rr2_rain, true);
    if (st.rain_rate <= 0.01f && st.cloud_cover <= 0.01f && st.lightning_flash <= 0.01f) return;
    const ImGuiIO &io = ImGui::GetIO();
    const std::array<float, 4> pic = renderer.game_picture();
    const float x0 = pic[0] * io.DisplaySize.x;
    const float y0 = pic[1] * io.DisplaySize.y;
    const float w = pic[2] * io.DisplaySize.x;
    const float h = pic[3] * io.DisplaySize.y;
    if (w < 32.0f || h < 32.0f) return;

    const float intensity = st.rain_rate;
    const bool heavy = intensity > 0.72f;
    static const Clock::time_point t0 = Clock::now();
    const float time = std::chrono::duration<float>(Clock::now() - t0).count();
    const float steer = renderer.live_steer(); // [-1, 1]

    ImDrawList *draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect({x0, y0}, {x0 + w, y0 + h}, true);

    // Subtle overcast top-sky cool gradient + damp road spray glow at bottom.
    const ImU32 top_col = IM_COL32(24, 38, 56, static_cast<int>(42.0f * st.cloud_cover));
    const ImU32 mid_col = IM_COL32(24, 38, 56, 0);
    const ImU32 bot_col = IM_COL32(150, 178, 210, static_cast<int>(24.0f * st.road_wetness));
    draw->AddRectFilledMultiColor({x0, y0}, {x0 + w, y0 + h * 0.36f}, top_col, top_col, mid_col, mid_col);
    draw->AddRectFilledMultiColor({x0, y0 + h * 0.72f}, {x0 + w, y0 + h}, mid_col, mid_col, bot_col, bot_col);
    if (st.lightning_flash > 0.01f) {
        draw->AddRectFilled({x0, y0}, {x0 + w, y0 + h * 0.48f},
            IM_COL32(215, 232, 255, static_cast<int>(st.lightning_flash * 95.0f)));
    }

    // Three depth layers of crisp tapered angled rain streaks.
    const int count = static_cast<int>(std::lround(190.0f * intensity));
    const float base_wind = -0.14f - steer * 0.32f;
    for (int i = 0; i < count; ++i) {
        const std::uint32_t h1 = static_cast<std::uint32_t>(i) * 2654435761u ^ 0x9E3779B9u;
        const std::uint32_t h2 = (h1 ^ (h1 >> 15u)) * 2246822519u;
        const std::uint32_t h3 = (h2 ^ (h2 >> 13u)) * 3266489917u;
        const float rx = static_cast<float>(h1 & 0xFFFFu) / 65536.0f;
        const float ry = static_cast<float>(h2 & 0xFFFFu) / 65536.0f;
        const float depth = 0.35f + 0.65f * (static_cast<float>(h3 & 0xFFFFu) / 65536.0f);

        const float speed = (1.15f + depth * 1.45f) * (heavy ? 1.25f : 1.0f);
        const float phase = std::fmod(ry + time * speed, 1.18f) - 0.09f;
        // Slight radial spread from top-center to convey forward speed.
        const float wind = base_wind + (rx - 0.5f) * 0.22f;
        const float px = x0 + std::fmod(rx + time * speed * wind * 0.45f + 4.0f, 1.0f) * w;
        const float py = y0 + phase * h;

        const float len = h * (0.032f + depth * 0.052f) * (heavy ? 1.18f : 0.92f);
        const float dx = wind * len;
        const float dy = len;
        const float thick = (0.85f + depth * 1.15f) * (h / 720.0f);
        const int tail_alpha = static_cast<int>((26.0f + depth * 54.0f) * intensity);
        const int tip_alpha = static_cast<int>((52.0f + depth * 112.0f) * intensity);
        const ImU32 tail_col = IM_COL32(196, 220, 248, std::clamp(tail_alpha, 12, 110));
        const ImU32 tip_col = IM_COL32(226, 240, 255, std::clamp(tip_alpha, 24, 185));
        const float mx = px + dx * 0.58f;
        const float my = py + dy * 0.58f;
        draw->AddLine({px, py}, {mx, my}, tail_col, std::max(1.0f, thick * 0.78f));
        draw->AddLine({mx, my}, {px + dx, py + dy}, tip_col, std::max(1.0f, thick));
    }

    // Subtle translucent water droplets beading along the outer lens edges (clear center).
    const int drops = static_cast<int>(std::lround(22.0f * intensity));
    for (int i = 0; i < drops; ++i) {
        const std::uint32_t s1 = static_cast<std::uint32_t>(i + 901) * 2246822519u;
        const std::uint32_t s2 = (s1 ^ (s1 >> 13u)) * 3266489917u;
        const float u = static_cast<float>(s1 & 0xFFFFu) / 65536.0f;
        const float v = static_cast<float>(s2 & 0xFFFFu) / 65536.0f;
        const float life = std::fmod(v + time * (0.055f + (s1 & 7u) * 0.012f), 1.0f);
        // Keep droplets near the outer perimeter so the road & HUD stay crisp.
        const float edge_x = (i & 1) == 0 ? (0.04f + u * 0.22f) : (0.74f + u * 0.22f);
        const float drop_x = x0 + edge_x * w;
        const float drop_y = y0 + (0.08f + std::fmod(u * 0.65f + life * 0.28f, 0.82f)) * h;
        const float fade = std::sin(life * 3.1415926f);
        const float rad = h * (0.0045f + (s2 & 3u) * 0.0018f) * (heavy ? 1.15f : 0.9f);
        const int a_body = static_cast<int>(28.0f * fade * intensity);
        const int a_spec = static_cast<int>(82.0f * fade * intensity);
        if (a_body > 2) {
            draw->AddCircleFilled({drop_x, drop_y}, rad, IM_COL32(180, 212, 244, a_body), 10);
            draw->AddCircleFilled({drop_x - rad * 0.28f, drop_y - rad * 0.28f}, rad * 0.34f,
                IM_COL32(238, 248, 255, a_spec), 8);
        }
    }

    draw->PopClipRect();
}

void draw_over_game() {
    Layer &layer = Layer::get();
    if (!layer.attached()) return;
    script::tick();
    std::optional<Menu> &menu = menu_over_game_state();
    // F7 hotkey toggles the Burnout-style Crash Havoc bonus minigame anytime.
    {
        extern bool rr2_take_crash_havoc_toggle();
        if (rr2_take_crash_havoc_toggle() && !menu && !text_input_open()) {
            if (crash_havoc::active()) {
                crash_havoc::close();
                layer.set_interactive(false);
                layer.renderer().set_game_input(true);
            } else {
                crash_havoc::open();
                layer.set_interactive(true);
                layer.renderer().set_game_input(false);
            }
        }
    }
    if (crash_havoc::active() && !menu) {
        layer.set_interactive(true);
        layer.renderer().set_game_input(false);
        layer.begin_frame();
        const bool keep = crash_havoc::frame();
        layer.end_frame();
        if (!keep) {
            layer.set_interactive(false);
            layer.renderer().set_game_input(true);
        }
        return;
    }
    // The game's keyboard request: drawn over every game frame until done. A
    // keyboard opened from the menu over the running game is the menu's.
    if (text_input_open() && !menu) {
        layer.begin_frame();
        text_input_frame();
        layer.end_frame();
        return;
    }
    if (const auto activation = layer.renderer().take_gpu_compat_activation();
        activation && std::getenv("MHP3RD_NO_GPU_COMPAT_NOTICE") == nullptr)
        gpu_compat_notice() = {activation, Clock::now() + kGpuCompatNoticeTime};
    const bool compat_noted = gpu_compat_notice().activation && Clock::now() < gpu_compat_notice().until;
    const settings::Settings &s = settings::current();
    const bool rain = !menu && s.rr2_rain != settings::RainMode::Off && layer.renderer().race_visuals_active();
    const double hint_left = menu || s.menu_hint_seen ? -1.0 : hint_seconds_left();
    const bool touch = !menu && layer.renderer().touch_controls_visible();
    const std::string gpu_problem = menu || gpu_problem_seen() ? std::string() : layer.renderer().gpu_problem();
    const camera::FreeCameraStatus free_camera = camera::free_camera_status();
    const bool flying = free_camera.active && !menu && !layer.renderer().window_capture_pending();
    const bool fast = !menu && fast_forward::active();
    const bool noted =
        !note().text.empty() && Clock::now() < note().until && !layer.renderer().window_capture_pending();
    const double hud_note = menu || layer.renderer().window_capture_pending() ? 0.0 : gpu::hud::note_seconds_left();
    if (!rain && hint_left <= 0.0 && !menu && !touch && gpu_problem.empty() && !flying && !fast && !noted &&
        !compat_noted && hud_note <= 0.0)
        return;
    layer.begin_frame();
    if (rain) draw_rain_overlay(s, layer.renderer());
    if (noted) draw_note(note());
    if (compat_noted) draw_gpu_compat_notice(gpu_compat_notice());
    if (flying) draw_free_camera_indicator(free_camera);
    if (touch) {
        draw_touch_controls(layer.renderer().touch_controls(), s.touch_opacity);
    }
    if (hint_left > 0.0) draw_hint(hint_left);
    if (!gpu_problem.empty()) draw_gpu_problem(gpu_problem);
    if (fast) draw_fast_forward();
    if (hud_note > 0.0) draw_hud_note(hud_note, flying);
    if (menu && !menu->frame()) {
        const bool quit = menu->quit() || layer.window_closed();
        menu.reset();
        const bool havoc = crash_havoc::active();
        layer.set_interactive(havoc);
        layer.renderer().set_game_input(!havoc);
        note_menu_closed(quit);
        if (quit) quit_requested() = true;
    }
    layer.end_frame();
}

bool menu_pauses() {
    const settings::Settings &s = settings::current();
    return adhoc_session_active() ? s.menu_pause_multiplayer : s.menu_pause;
}

void open_menu_over_game() {
    std::optional<Menu> &menu = menu_over_game_state();
    if (menu) return;
    Layer &layer = Layer::get();
    note_menu_opened(false);
    layer.renderer().set_game_input(false);
    layer.set_interactive(true);
    menu.emplace(false);
}

bool menu_over_game() {
    return menu_over_game_state().has_value();
}

bool take_quit_request() {
    return std::exchange(quit_requested(), false);
}

bool menu_requested() {
    Layer &layer = Layer::get();
    if (!layer.attached() || text_input_open()) return false;
    if (adaptive_weapon_notice().open) {
        if (layer.take_menu_toggle() || layer.take_back()) adaptive_weapon_notice().open = false;
        return false;
    }
    // The on-screen menu button, then Esc or L3+R3.
    const bool touched = layer.renderer().take_touch_menu();
    return layer.take_menu_toggle() || touched;
}

bool run_menu(const std::function<void()> &refresh_game) {
    Layer &layer = Layer::get();
    note_menu_opened(true);
    layer.renderer().set_game_input(false);
    layer.set_interactive(true);
    Menu menu(true);
    const bool window_open = layer.run(
        [&] {
            const bool keep = menu.frame();
            if (refresh_game) refresh_game();
            return keep;
        },
        true);
    layer.set_interactive(false);
    layer.renderer().set_game_input(true);
    note_menu_closed(menu.quit());
    return window_open && !menu.quit();
}

} // namespace mhp3rd::ui
