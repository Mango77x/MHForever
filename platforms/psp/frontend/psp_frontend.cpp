#include "psp_frontend.hpp"

#include "dialog_overlay.hpp"
#include "hall_chat.hpp"
#include "frame_pacing_report.hpp"
#include "gl_backend.hpp"
#include "host/action_player.hpp"
#include "host/action_menu.hpp"
#include "host/actions.hpp"
#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "host/sdl_host.hpp"
#include "overlay/menu.hpp"
#include "mod_options.hpp"
#if defined(MHF_HAS_VULKAN)
#include "vk_backend.hpp"
#endif
#include "mhf/psp/host_threads.hpp"
#include "mhf/psp/dialog.hpp"
#include "mhf/psp/host.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <deque>
#include <cstdio>
#include <cstdlib>

#include <algorithm>
#include <cstring>
#include <array>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace mhf::psp {

// The menu's keys from a gamepad: presses, with the repeat of a held direction.
struct MenuPad {
    bool up{}, down{}, left{}, right{}, accept{}, back{}, prev{}, next{};
    std::uint64_t repeat_at_ms[4]{};
};

// Where the hunting horn's songs go (overlay/song_panel.hpp): the point (x, y) of the 480x272 canvas that the card's
// point (ax, ay) sits on (0 left or top, 1 right or bottom). The places stay out of the HUD's way at its size
// (hud_layout.cpp, where its parts were measured at full size: the health and stamina bars down to y 26, the
// clock and the sharpness down to y 41, up to four name plates from y 54, the minimap's square from x 316, the item bar
// from y 196). Next to the sheet is under the bars, its top left corner right of the horn's note sheet (which ends at x
// 247): a longer language makes the card grow to the right, never over the sheet.
struct SongAnchor {
    float x, y, ax, ay;
};
SongAnchor song_anchor(const overlay::SongSpot &spot, int hud_size) {
    const float s = static_cast<float>(hud_size) / 100.0f;
    switch (spot.place) {
    case overlay::SongPlace::bottom_left: break;
    case overlay::SongPlace::under_names: return {6.0f, 136.0f * s + 6.0f, 0.0f, 0.0f};
    case overlay::SongPlace::top_middle: return {240.0f, 50.0f, 0.5f, 0.0f};
    case overlay::SongPlace::next_to_sheet: return {249.0f, 26.0f * s + 3.0f, 0.0f, 0.0f};
    case overlay::SongPlace::custom: return {static_cast<float>(spot.x), static_cast<float>(spot.y), 0.0f, 0.0f};
    }
    return {6.0f, 266.0f, 0.0f, 1.0f};
}

struct Frontend::Impl {
    host::SdlHost host;
    std::vector<std::uint32_t> frame = std::vector<std::uint32_t>(480 * 272);
    std::uint64_t last_vblank{};
    std::uint64_t last_audio_us{};
    double audio_owed{};        // frames of real time not yet handed to the device (keeps the fraction of a frame)
    bool audio_primed{};
    // MHF_AUDIO_LOG=1: how well the output device is fed (why the sound may click), printed every 5 s.
    struct AudioStats {
        std::uint64_t polls{}, empty{}, lost_us{}, longest_gap_us{}, dropped{}, min_queued{~0ull}, sum_queued{};
        std::uint64_t last_print_us{};
    } audio_stats;
    // The in-game menu (docs/07-launcher-ux.md section 3c): Escape (or the guide button) opens it over the running game.
    overlay::Menu menu;
    std::unique_ptr<overlay::MenuRenderer> menu_renderer; // worker thread (GL path) or the emulation thread (software)
    std::optional<overlay::MenuView> menu_pending;        // for the worker (guarded by dialog_mutex)
    int overlay_pixel_w{1920}, overlay_pixel_h{1088};    // the size the menu and the dialogs are shown at (dialog_mutex)
    std::atomic<bool> menu_open{false};
    bool menu_confirming_quit{};
    std::unique_ptr<overlay::MenuRenderer> menu_layouter; // the mouse needs to know where everything is drawn
    bool menu_requested{};
    bool guide_down{};
    // The open menu between polls (step_menu).
    std::chrono::steady_clock::time_point menu_started;
    overlay::MenuLayout menu_layout;
    std::uint64_t menu_layout_version{~0ull}, menu_shown_version{~0ull};
    bool menu_fullscreen = false; // the window, as the menu shows it: Alt+Enter and a slow window manager change it too
    int menu_dragging{-1}, menu_pointer_row{-1};
    // A finger on the menu: it acts when lifted where it landed, and scrolls the rows when it moves up or down first.
    struct MenuFinger {
        bool down{}, scrolling{};
        float y{}; // menu canvas units (272 high): where it landed, then where it last was
        overlay::MenuLayout::Hit hit;
        float speed{}; // units a second: the rows go on at it when the finger leaves, and slow down
        std::chrono::steady_clock::time_point at; // when `y` and `speed` were last brought up to date
    } menu_finger;
    MenuPad menu_pad;
    std::vector<std::uint32_t> soft_menu; // software path: the menu's picture, 480x272
    int music_volume{100}, sfx_volume{100};
    // play_sound(): the sounds playing over the game's own, and how far each is (sounds_mutex).
    struct HostSound {
        std::shared_ptr<const std::vector<std::int16_t>> samples;
        std::size_t at = 0; // in samples (two per frame)
    };
    std::mutex sounds_mutex;
    std::vector<HostSound> sounds;
    std::atomic<bool> any_sound{false};
    host::KeyBindings keys; // what the Controls tab edits; the host reads them on every poll
    host::PadBindings pad;
    int capture_id{};       // the Controls row waiting for a key or a button, 0 when none
    std::filesystem::path controls_file; // where a change is written for the launcher (empty: not at all)
    // Friends in the Online tab, as the launcher writes them (friends_file) and what the player does with them
    // (friend_actions_file); empty: no friends shown.
    struct Friend {
        bool invite{};       // an invite from this friend, else the friend and where they are
        std::string key, name, state, server, room;
    };
    std::filesystem::path friends_file, friend_actions_file;
    std::vector<Friend> friends;
    bool friends_expanded{}; // the Online tab shows every friend online, not five
    // The hall the game is in (Runtime::adhoc_hall), looked at once a second while the menu is open, and the player's name.
    Runtime::AdhocHall hall;
    std::string nickname;
    std::chrono::steady_clock::time_point hall_looked{};
    std::filesystem::file_time_type friends_time{};
    std::chrono::steady_clock::time_point friends_looked{};
    // The Online tab (docs/14-rooms-and-friends.md section 3.4): the private room, read from the runtime when the menu
    // opens. `last_room` brings a code back when the player returns to private halls.
    bool online{}, room_known{};
    bool net_up{}; // online, and the game's ad hoc network was up when the menu opened: it is not paused
    std::string room, last_room, room_note, server;
    std::string network_status, network_told; // the VPN of the server (watch_network): now, and what the last notice said
    std::chrono::steady_clock::time_point network_look{};
    // Whose room is whose, as far as this session knows: the codes the player made are theirs on any server (nobody
    // else has them); a friend's room is theirs only on the server it was joined on (room_key), as elsewhere the same
    // code is another room, without them.
    std::set<std::string> own_rooms;
    std::map<std::string, std::string> friend_rooms;
    // Joining a friend's room: the code as typed (keyboard) or picked (the code keyboard, for controllers).
    std::string code_typed;
    bool code_typing{}, code_keyboard{}; // the keyboard types into the code field; the on-screen one is up (controller)
    bool menu_pad_used{}; // the last key came from a controller: its hints, and the code keyboard for typing
    std::string title;
    LiveSettings live; // what the menu changes while the game runs
    std::string capture_settings, capture_copy_note;
    bool capture_copied_csv = false; // the note is about the diagnostics, not the results
    std::uint64_t last_poll_us = 0;
    std::optional<FramePacingReport> last_capture, previous_capture;
    enum class AutoCapture { Waiting, Running, Done } auto_capture{AutoCapture::Waiting}; // MHF_PACING_CAPTURE
    std::optional<FramePacingCapture::Clock::time_point> first_poll;
    bool capture_too_short{};
    bool open{};
    bool gpu{};
    bool vulkan{}; // the GPU renderer is Vulkan's (set_renderer), not OpenGL's
#if defined(MHF_HAS_VULKAN)
    // Vulkan's device and window (issue #216): the Vulkan renderer draws into them on the GE thread, or, where it cannot
    // start, the software renderer's picture is shown through them from here.
    std::unique_ptr<vk::Context> vk_context;
    std::unique_ptr<vk::Presenter> vk_presenter;
    bool vk_failed_logged{};
    // The window's size in pixels (width << 32 | height) for the presenter, which may ask from the GE thread: SDL wants
    // its window asked about from this one, so the poll keeps it up to date.
    std::atomic<std::uint64_t> vk_window_pixels{};
#endif
    int render_scale{4};
    TextureFilter texture_filter{TextureFilter::Auto};
    bool texture_filter_changed{}; // the player changed Texture filtering in the in-game menu: write it back to the launcher
    int target_fps{30};
    std::atomic<int> gpu_state{0};
    // System dialogs drawn over the game. Drawing one takes a few tens of milliseconds at 4x, so a worker thread
    // does it; the emulation thread only hands over the latest view.
    std::unique_ptr<DialogOverlay> dialogs;
    OverlayImage overlay;                    // GL path (GE thread reads it)
    std::mutex soft_mutex;
    std::vector<std::uint32_t> soft_overlay; // software path, 480x272
    std::vector<DialogOverlay::Target> dialog_targets; // what can be clicked in the dialog shown (dialog_mutex)
    std::atomic<bool> dialog_clicks{};                 // a dialog takes the mouse (read by Android's touch controls)
    std::uint64_t dialog_version{~0ull};
    bool dialog_visible{};
    bool dialog_input{}; // the dialog shown takes the player's input (a toast or the chat's messages do not)
    // The hall's chat (offer_hall_chat): the T key or the Online tab opens it; its messages share the dialogs' picture.
    HallChat chat;
    bool chat_offered{}, chat_on{};
    bool chat_came{};                // a message came in this poll: the open menu shows it
    bool chat_requested{};           // the Online tab's button: write once the menu is closed
    std::uint32_t chat_held{};       // buttons still down from writing: the game does not get them until released
    std::thread dialog_thread;
    std::mutex dialog_mutex;
    std::condition_variable dialog_cv;
    std::optional<DialogView> dialog_pending;
    // The top right corner over the game, drawn by the worker: a card (friends who came into the player's room or left
    // it, RetroAchievements) and a small indicator under it (an achievement's progress), either one or both; nothing
    // takes it down. Shown while no menu or system dialog is up.
    struct Indicator {
        std::string text, name;
        int icon_size = 0;
        std::vector<std::uint32_t> icon;
    };
    struct Notice {
        std::string title, detail;
        std::string eyebrow;             // with an eyebrow or a picture: the taller card (render_badge_notice)
        int icon_size = 0;
        std::vector<std::uint32_t> icon;
        int seconds = 5;
        std::optional<Indicator> indicator; // what the worker draws under the card
    };
    std::optional<Notice> notice_pending;
    std::deque<Notice> notice_queue; // post_notice(): cards waiting their turn (dialog_mutex)
    // set_indicator(): the latest indicator asked for, not shown yet (dialog_mutex)
    std::optional<std::optional<Indicator>> indicator_posted;
    // On the game's thread: what the corner shows.
    std::optional<Notice> card;               // its title is never empty
    std::chrono::steady_clock::time_point notice_until{};
    std::optional<Indicator> indicator;
    std::chrono::steady_clock::time_point indicator_until{}, indicator_drawn{};
    bool corner_dirty{};                      // the corner changed: draw it again
    bool notice_shown{};                      // the corner holds the overlay (a card or an indicator)
    std::vector<std::string> in_my_room; // the keys of the friends playing in the player's room, last time looked
    // The hunting horn's songs (set_song_panel), drawn by the worker at the player's place while the quest HUD is up.
    // Only the newest matters: `songs` from the host, `songs_shown` what the worker was last asked to show (std::nullopt:
    // nothing), `songs_pending` the worker's next job (an empty view takes them down).
    struct SongsView {
        overlay::SongPanel panel;
        overlay::SongSpot spot;
        int hud_size{}, width{}, height{};
        bool placing{};
        float aspect{}; // widescreen: the stretched picture's shape (0: the PSP's)
        bool operator==(const SongsView &) const = default;
    };
    std::optional<overlay::SongSpot> song_spot; // where the player wants them (std::nullopt: the songs are off)
    bool songs_offered{}; // offer_songs: the in-game menu turns them on and off
    bool songs_on{true};  // and they are on
    std::vector<Frontend::GameOption> game_options; // add_game_option: the game's options, and the mods' (add_mod_options)
    bool mod_options_added = false;
    std::function<bool()> mouse_look;               // set_mouse_look
    host::ActionPlayer actions;                     // set_actions
    host::ActionMenu action_menu;                   // and their rows in the Controls tab
    bool hud_size_changed{}; // the Video tab changed the HUD's size: the controls file keeps it
    bool widescreen_known{}; // widescreen came from the launcher or the Video tab changed it: the controls file keeps it
    bool smaa_known{}; // SMAA came from the launcher or the Video tab changed it: the controls file keeps it
    bool fps_counter_offered{}; // set_fps_counter: the Video tab turns it on and off, and the controls file keeps it
    bool pack_filter_changed{}; // the Video tab changed the texture pack's mipmaps or anisotropic filtering: kept too
    bool shadows_known{}; // the shadows' settings came from the launcher or the Video tab changed them: the controls file keeps them
    // The game supports them (it called set_widescreen / set_shadows: camera hooks, zones): only then does the Video tab
    // offer them. A game without them (Freedom) would get a stretched picture, or shadows that cost and show nothing.
    bool widescreen_offered{}, shadows_offered{};
    bool game_hint_input_latched = false;
    std::string game_hint;
    std::vector<overlay::HintSprite> game_hint_sprites;
    bool wishlist_offered{}, wishlist_on{}; // offer_wishlist, and its key: shown now
    overlay::SongPanel::Wishlist wishlist;
    std::optional<overlay::SongPanel> songs;
    std::optional<overlay::SongPanel> songs_seen; // the last songs the host gave, for moving them from the menu
    // Moving the songs (the in-game menu's "Move the songs anywhere"): where the card's top left corner is now, and the mouse's
    // grip on it while a button is held.
    bool song_placing{}, song_placing_requested{};
    float song_x{}, song_y{}, song_grip_x{}, song_grip_y{};
    bool song_dragging{};
    MenuPad song_pad;
    std::chrono::steady_clock::time_point song_placing_started;
    std::optional<SongsView> songs_shown;
    std::optional<std::optional<SongsView>> songs_pending; // dialog_mutex
    std::chrono::steady_clock::time_point quest_hud_seen{};
    // Whose picture the overlay holds (written with overlay.mutex held): the songs give way to everything else and only
    // ever take down their own picture.
    enum class OverlayOwner { none, menu, dialog, notice, songs };
    std::atomic<OverlayOwner> overlay_owner{OverlayOwner::none};
    bool dialog_stop{};
    std::filesystem::path font_directory;

    void dialog_worker() {
        use_cores(Cores::Any);
        for (;;) {
            DialogView view;
            std::optional<overlay::MenuView> menu_view;
            {
                std::unique_lock lock(dialog_mutex);
                dialog_cv.wait(lock, [&] {
                    return dialog_stop || dialog_pending.has_value() || menu_pending.has_value() || notice_pending.has_value() ||
                           songs_pending.has_value();
                });
                if (dialog_stop) return;
                if (notice_pending && !menu_pending && !dialog_pending) {
                    const Notice notice = std::move(*notice_pending);
                    notice_pending.reset();
                    const int width = overlay_pixel_w, height = overlay_pixel_h;
                    lock.unlock();
                    std::vector<std::uint32_t> pixels;
                    const bool down = notice.title.empty() && !notice.indicator;
                    if (!down) {
                        if (!menu_renderer) menu_renderer = std::make_unique<overlay::MenuRenderer>(font_directory);
                        overlay::MenuRenderer::CornerCard face;
                        face.eyebrow = notice.eyebrow;
                        face.title = notice.title;
                        face.detail = notice.detail;
                        face.icon = notice.icon_size > 0 ? notice.icon.data() : nullptr;
                        face.icon_size = notice.icon_size;
                        face.badge = !notice.eyebrow.empty() || notice.icon_size > 0;
                        overlay::MenuRenderer::CornerIndicator ind;
                        if (notice.indicator) {
                            ind.text = notice.indicator->text;
                            ind.name = notice.indicator->name;
                            ind.icon = notice.indicator->icon_size > 0 ? notice.indicator->icon.data() : nullptr;
                            ind.icon_size = notice.indicator->icon_size;
                        }
                        menu_renderer->render_corner(notice.title.empty() ? nullptr : &face, notice.indicator ? &ind : nullptr,
                                                     width, height, pixels);
                    }
                    std::lock_guard overlay_lock(overlay.mutex);
                    // A menu or a dialog that came meanwhile keeps the screen, and taking the notice down leaves
                    // whatever replaced it.
                    if (!menu_open && !dialog_visible && (!down || overlay_owner == OverlayOwner::notice)) {
                        overlay.pixels = std::move(pixels);
                        overlay.width = width;
                        overlay.aspect = 0.0f;
                        overlay.height = height;
                        overlay.visible = !down;
                        overlay_owner = down ? OverlayOwner::none : OverlayOwner::notice;
                        ++overlay.generation;
                    }
                    continue;
                }
                if (songs_pending && !menu_pending && !dialog_pending) {
                    std::optional<SongsView> songs_view = std::move(*songs_pending);
                    songs_pending.reset();
                    lock.unlock();
                    if (overlay_owner != OverlayOwner::none && overlay_owner != OverlayOwner::songs) continue; // not its turn
                    std::vector<std::uint32_t> pixels;
                    if (songs_view) {
                        if (!menu_renderer) menu_renderer = std::make_unique<overlay::MenuRenderer>(font_directory);
                        SongAnchor a = song_anchor(songs_view->spot, songs_view->hud_size);
                        // Widescreen: the canvas is wider than 480. The spots by the HUD keep their distance from the left
                        // edge (the HUD moved there); the middle and the player's own spot move with the middle.
                        const auto place = songs_view->spot.place;
                        if (songs_view->aspect > 0.0f && (place == overlay::SongPlace::top_middle || place == overlay::SongPlace::custom)) {
                            a.x += (272.0f * songs_view->aspect - 480.0f) * 0.5f;
                        }
                        menu_renderer->render_song_panel(songs_view->panel, a.x, a.y, a.ax, a.ay, songs_view->width, songs_view->height,
                                                         pixels, songs_view->placing);
                    }
                    std::lock_guard overlay_lock(overlay.mutex);
                    const bool free = overlay_owner == OverlayOwner::none || overlay_owner == OverlayOwner::songs;
                    if (!menu_open && !dialog_visible && free) {
                        overlay.pixels = std::move(pixels);
                        overlay.width = songs_view ? songs_view->width : 0;
                        overlay.aspect = songs_view ? songs_view->aspect : 0.0f;
                        overlay.height = songs_view ? songs_view->height : 0;
                        overlay.visible = songs_view.has_value();
                        overlay_owner = songs_view ? OverlayOwner::songs : OverlayOwner::none;
                        ++overlay.generation;
                    }
                    continue;
                }
                if (menu_pending) { // the menu first: it covers the game
                    menu_view = std::move(menu_pending);
                    menu_pending.reset();
                } else {
                    view = std::move(*dialog_pending);
                    dialog_pending.reset();
                }
            }
            if (menu_view) {
                if (!menu_renderer) menu_renderer = std::make_unique<overlay::MenuRenderer>(font_directory);
                int width = 1920, height = 1088;
                {
                    std::lock_guard lock(dialog_mutex);
                    width = overlay_pixel_w;
                    height = overlay_pixel_h;
                }
                std::vector<std::uint32_t> pixels;
                menu_renderer->render(*menu_view, width, height, pixels, false);
                std::lock_guard lock(overlay.mutex);
                if (menu_open) { // the menu may have been closed while this was drawn
                    overlay.pixels = std::move(pixels);
                    overlay.width = width;
                    overlay.aspect = 0.0f;
                    overlay.height = height;
                    if (!overlay.visible) overlay.visible = true;
                    overlay_owner = OverlayOwner::menu;
                    ++overlay.generation;
                }
                continue;
            }
            if (!dialogs) dialogs = std::make_unique<DialogOverlay>(font_directory);
            const bool visible = view.kind != DialogView::Kind::None;
            if (gpu_state == 1) {
                int width = 1920, height = 1088; // the size it is shown at: not stretched, so sharp
                {
                    std::lock_guard lock(dialog_mutex);
                    width = overlay_pixel_w;
                    height = overlay_pixel_h;
                }
                std::vector<std::uint32_t> pixels;
                if (visible) dialogs->render(view, width, height, pixels);
                {
                    std::lock_guard lock(dialog_mutex);
                    dialog_targets = visible ? dialogs->targets() : std::vector<DialogOverlay::Target>{};
                }
                std::lock_guard lock(overlay.mutex);
                overlay.pixels = std::move(pixels);
                overlay.width = width;
                overlay.aspect = 0.0f;
                overlay.height = height;
                overlay.visible = visible;
                overlay_owner = visible ? OverlayOwner::dialog : OverlayOwner::none;
                ++overlay.generation;
            } else {
                std::vector<std::uint32_t> pixels;
                if (visible) dialogs->render(view, 1, pixels);
                std::lock_guard lock(soft_mutex);
                soft_overlay = std::move(pixels);
            }
        }
    }
    Runtime *runtime{}; // 0 not started, 1 active, 2 unavailable (software presentation)
};

#if defined(__ANDROID__)
namespace {
std::atomic<Frontend::Impl *> g_android_frontend{nullptr};
std::atomic<bool> g_android_mouse_look{false}; // the game holds the mouse: its camera follows it
std::atomic<bool> g_android_touch_edit{false}; // the menu's "Edit touch controls", until the app takes it
} // namespace

// Android's touch controls (platforms/android/touch_pad.cpp) step aside while the menu or a dialog is open: they take
// touches themselves.
extern "C" __attribute__((visibility("default"))) bool mhf_android_menu_open() {
    const Frontend::Impl *impl = g_android_frontend.load();
    return impl != nullptr && (impl->menu_open || impl->dialog_clicks);
}
extern "C" __attribute__((visibility("default"))) bool mhf_android_mouse_look() { return g_android_mouse_look.load(); }
extern "C" __attribute__((visibility("default"))) bool mhf_android_take_touch_edit() { return g_android_touch_edit.exchange(false); }
#endif

Frontend::Frontend() : impl_(std::make_unique<Impl>()) {
#if defined(__ANDROID__)
    g_android_frontend = impl_.get();
#endif
}
Frontend::~Frontend() {
#if defined(__ANDROID__)
    g_android_frontend = nullptr;
#endif
    if (impl_->dialog_thread.joinable()) {
        {
            std::lock_guard lock(impl_->dialog_mutex);
            impl_->dialog_stop = true;
        }
        impl_->dialog_cv.notify_all();
        impl_->dialog_thread.join();
    }
    // The GE thread draws into our window: stop it before the window is destroyed.
    if (impl_->runtime != nullptr && impl_->gpu) stop_gpu_backend(*impl_->runtime);
}

bool Frontend::set_renderer(const std::string &name) {
    if (name == "gl" || name == "opengl") {
        impl_->vulkan = false;
        return true;
    }
    if (name == "vulkan") {
#if defined(MHF_HAS_VULKAN)
        impl_->vulkan = true;
#else
        std::fprintf(stderr, "[frontend] this build has no Vulkan renderer: using OpenGL\n");
        impl_->vulkan = false;
#endif
        return true;
    }
    return false;
}

namespace {

#if defined(MHF_HAS_VULKAN)
// Vulkan's instance, device and swapchain for the window the host opened for it. False (and logged) when any of it
// cannot be had: the caller then uses OpenGL.
bool start_vulkan(Frontend::Impl &impl) {
    host::VulkanWindow window;
    if (!impl.host.vulkan_window(window)) return false;
    vk::WindowHooks hooks;
    hooks.get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(window.get_instance_proc_addr);
    hooks.instance_extensions = window.instance_extensions;
    hooks.create_surface = [create = window.create_surface](VkInstance instance, VkSurfaceKHR &surface) {
        return create(instance, &surface);
    };
    impl.vk_context = vk::Context::create(hooks);
    if (impl.vk_context) {
        int width = 0, height = 0;
        impl.host.window_pixel_size(width, height);
        impl.vk_window_pixels.store(static_cast<std::uint64_t>(static_cast<std::uint32_t>(width)) << 32u | static_cast<std::uint32_t>(height));
        std::atomic<std::uint64_t> *pixels = &impl.vk_window_pixels;
        impl.vk_presenter = vk::Presenter::create(*impl.vk_context, [pixels](int &w, int &h) {
            const std::uint64_t size = pixels->load(std::memory_order_relaxed);
            w = static_cast<int>(size >> 32u);
            h = static_cast<int>(size & 0xFFFFFFFFu);
        });
    }
    if (impl.vk_presenter) return true;
    impl.vk_context.reset();
    return false;
}
#endif

} // namespace

bool Frontend::open(const char *title, bool hidden, int scale, bool gpu, int render_scale, bool fullscreen,
                    TextureFilter texture_filter, int target_fps) {
    // Debugging: MHF_RENDERER=gl|vulkan picks the GPU renderer without the command line.
    if (const char *r = std::getenv("MHF_RENDERER"); r != nullptr && !set_renderer(r)) {
        std::fprintf(stderr, "[frontend] MHF_RENDERER=%s: not a renderer (gl, vulkan)\n", r);
    }
    host::HostOptions o;
    o.title = title;
    o.hidden = hidden;
    o.scale = scale;
    o.opengl = gpu;
    impl_->gpu = gpu;
    impl_->render_scale = render_scale;
    impl_->texture_filter = texture_filter;
    impl_->target_fps = target_fps;
    impl_->title = title;
#if defined(MHF_HAS_VULKAN)
    if (gpu && impl_->vulkan) {
        // Vulkan, or OpenGL in a window made again for it when Vulkan cannot start (no loader, no driver, no
        // Vulkan 1.1 device that can show pictures in the window).
        host::HostOptions v = o;
        v.opengl = false;
        v.vulkan = true;
        const bool opened = impl_->host.open(v);
        if (opened && start_vulkan(*impl_)) {
            impl_->open = true;
        } else {
            std::fprintf(stderr, "[frontend] no Vulkan: using OpenGL\n");
            impl_->vulkan = false;
            impl_->open = opened ? impl_->host.reopen_window(o) : impl_->host.open(o);
        }
    } else {
        impl_->vulkan = false;
        impl_->open = impl_->host.open(o);
    }
#else
    impl_->vulkan = false;
    impl_->open = impl_->host.open(o);
#endif
    if (impl_->open && fullscreen && !hidden) impl_->host.toggle_fullscreen();
    return impl_->open;
}

void Frontend::set_controls_file(const std::string &path) { impl_->controls_file = std::filesystem::path(path); }

void Frontend::set_texture_pack(const std::string &folder, const std::string &game_id, bool mipmaps, int anisotropy) {
    impl_->live.texture_pack_folder = folder;
    impl_->live.texture_pack_game = game_id;
    impl_->live.texture_pack_mipmaps = mipmaps;
    impl_->live.texture_pack_anisotropy = std::clamp(anisotropy, 1, 16);
}

void Frontend::set_world_scale(float centimetres) {
    impl_->live.world_scale = centimetres;
}

void Frontend::set_shadow_textures(std::vector<std::uint64_t> air, std::vector<std::uint64_t> solid, std::vector<std::uint64_t> cave) {
    impl_->live.shadow_air_textures = std::move(air);
    impl_->live.shadow_solid_textures = std::move(solid);
    impl_->live.shadow_cave_textures = std::move(cave);
}

void Frontend::set_shadow_haze_textures(std::vector<std::uint64_t> textures) { impl_->live.shadow_haze_textures = std::move(textures); }
void Frontend::set_shadow_zone_suns(std::vector<std::pair<std::string, std::array<float, 3>>> suns) { impl_->live.shadow_zone_suns = std::move(suns); }
void Frontend::set_shadow_cave_zones(std::vector<std::string> zones) { impl_->live.shadow_cave_zones = std::move(zones); }

void Frontend::set_shadow_zones(std::vector<std::string> names, std::vector<std::pair<std::uint32_t, int>> textures) {
    impl_->live.shadow_zone_names = std::move(names);
    impl_->live.shadow_zone_textures = std::move(textures);
}

void Frontend::set_hud(int size) { impl_->live.hud_size = std::clamp(size, 50, 100); }

void Frontend::set_widescreen(bool on) {
    impl_->live.widescreen = on;
    impl_->widescreen_known = true;
    impl_->widescreen_offered = true;
}

void Frontend::set_smaa(bool on) {
    impl_->live.smaa = on;
    impl_->smaa_known = true;
}

void Frontend::set_fps_counter(bool on) {
    impl_->live.fps_counter = on;
    impl_->fps_counter_offered = true;
}

float Frontend::game_aspect() const { return impl_->live.wide_aspect.load(std::memory_order_relaxed); }

void Frontend::set_shadows(bool on, bool whole_map, int quality, int darkness) {
    impl_->live.shadow = on;
    impl_->live.shadow_whole_map = whole_map;
    impl_->live.shadow_quality = std::clamp(quality, 0, 2);
    impl_->live.shadow_strength = static_cast<float>(std::clamp(darkness, 0, 100)) / 100.0f;
    impl_->shadows_known = true;
    impl_->shadows_offered = true;
}

void Frontend::set_song_spot(overlay::SongSpot spot) { impl_->song_spot = spot; }

void Frontend::offer_songs(bool on, overlay::SongSpot spot) {
    impl_->song_spot = spot;
    impl_->songs_offered = true;
    impl_->songs_on = on;
}

void Frontend::add_game_option(GameOption option) { impl_->game_options.push_back(std::move(option)); }
void Frontend::add_enhancement(std::string section, GameOption option) {
    option.section = std::move(section);
    add_game_option(std::move(option));
}
void Frontend::offer_hall_chat(bool on) {
    impl_->chat_offered = true;
    impl_->chat_on = on;
}

void Frontend::set_mouse_look(std::function<bool()> wanted) { impl_->mouse_look = std::move(wanted); }

void Frontend::set_actions(std::string_view game, const std::vector<host::ActionBindings> &bindings,
                           std::function<host::ActionState()> state) {
    impl_->actions.set(impl_->host, host::game_actions(game), bindings, std::move(state));
    impl_->action_menu.set(game, bindings);
}

bool Frontend::game_input_blocked() const {
    return impl_->menu_open || impl_->song_placing || impl_->dialog_input || impl_->chat.writing() || impl_->game_hint_input_latched;
}

void Frontend::set_game_hint(std::string hint, std::vector<overlay::HintSprite> sprites) {
    impl_->game_hint = std::move(hint);
    impl_->game_hint_sprites = std::move(sprites);
}

void Frontend::set_sharpness(std::optional<float> left) {
    impl_->live.sharpness_left.store(left ? std::clamp(*left, 0.0f, 1.0f) : -1.0f, std::memory_order_relaxed);
}

void Frontend::set_song_panel(std::optional<overlay::SongPanel> panel) {
    if (panel) impl_->songs_seen = panel;
    impl_->songs = std::move(panel);
}

void Frontend::offer_wishlist() { impl_->wishlist_offered = true; }
bool Frontend::wishlist_shown() const { return impl_->wishlist_on; }
void Frontend::set_wishlist(overlay::SongPanel::Wishlist list) { impl_->wishlist = std::move(list); }

void Frontend::set_friends_files(const std::string &friends, const std::string &actions) {
    impl_->friends_file = std::filesystem::path(friends);
    impl_->friend_actions_file = std::filesystem::path(actions);
}

void Frontend::post_notice(OverlayNotice notice) {
    Impl::Notice n;
    n.eyebrow = std::move(notice.eyebrow);
    n.title = std::move(notice.title);
    n.detail = std::move(notice.detail);
    if (notice.icon_size > 0 && notice.icon.size() == static_cast<std::size_t>(notice.icon_size) * static_cast<std::size_t>(notice.icon_size)) {
        n.icon_size = notice.icon_size;
        n.icon = std::move(notice.icon);
    }
    n.seconds = std::clamp(notice.seconds, 1, 30);
    if (n.title.empty()) return;
    std::lock_guard lock(impl_->dialog_mutex);
    if (impl_->notice_queue.size() < 16) impl_->notice_queue.push_back(std::move(n)); // a flood keeps the first ones
}

void Frontend::play_sound(std::shared_ptr<const std::vector<std::int16_t>> stereo) {
    if (!stereo || stereo->empty()) return;
    std::lock_guard lock(impl_->sounds_mutex);
    if (impl_->sounds.size() >= 4) impl_->sounds.erase(impl_->sounds.begin()); // a burst keeps the newest
    impl_->sounds.push_back({std::move(stereo), 0});
    impl_->any_sound = true;
}

void Frontend::set_indicator(std::optional<OverlayIndicator> indicator) {
    std::optional<Impl::Indicator> next;
    if (indicator) {
        next = Impl::Indicator{}; // not emplace(): clang sees Indicator, a member of the incomplete Impl, as not constructible
        next->text = std::move(indicator->text);
        next->name = std::move(indicator->name);
        if (indicator->icon_size > 0 &&
            indicator->icon.size() == static_cast<std::size_t>(indicator->icon_size) * static_cast<std::size_t>(indicator->icon_size)) {
            next->icon_size = indicator->icon_size;
            next->icon = std::move(indicator->icon);
        }
    }
    std::lock_guard lock(impl_->dialog_mutex);
    impl_->indicator_posted = std::move(next); // only the latest counts
}

template <typename KeyBindings, typename PadBindings>
void Frontend::set_bindings(const KeyBindings &keys, const PadBindings &pad) {
    impl_->keys = keys;
    impl_->pad = pad;
    impl_->host.set_keymap(keys);
    impl_->host.set_padmap(pad);
}

// The game's keyboard and controller bindings (mhfu --keymap, --padmap); the homebrew runner never instantiates it.
template void Frontend::set_bindings<host::KeyBindings, host::PadBindings>(const host::KeyBindings &, const host::PadBindings &);

namespace {

std::uint32_t expand(std::uint32_t v, unsigned bits) {
    return bits == 5 ? (v << 3u) | (v >> 2u) : bits == 6 ? (v << 2u) | (v >> 4u) : v | (v << 4u);
}

// Where the overlays are shown, in pixels: the window letterboxed to the PSP's 480:272, as the GL backend draws them.
void shown_size(const host::SdlHost &host, int &width, int &height) {
    int pixel_w = 0, pixel_h = 0;
    host.window_pixel_size(pixel_w, pixel_h);
    width = pixel_w;
    height = pixel_w * 272 / 480;
    if (height > pixel_h) {
        height = pixel_h;
        width = pixel_h * 480 / 272;
    }
    if (width < 480 || height < 272) { // no window yet, or a tiny one
        width = 1920;
        height = 1088;
    }
    width = std::min(width, 7680);
    height = std::min(height, 4352);
}

void copy_frame(Runtime &rt, std::vector<std::uint32_t> &out) {
    const auto &d = display_state(rt);
    if (d.framebuffer == 0) {
        std::fill(out.begin(), out.end(), 0xFF000000u);
        return;
    }
    auto &mem = rt.memory();
    const std::uint32_t bpp = d.pixel_format == 3 ? 4u : 2u;
    const std::uint8_t *base = mem.raw_pointer(d.framebuffer, static_cast<std::size_t>(d.stride) * 271u * bpp + 480u * bpp);
    if (base == nullptr) {
        std::fill(out.begin(), out.end(), 0xFF000000u);
        return;
    }
    for (std::uint32_t y = 0; y < 272; ++y) {
        const std::uint8_t *row = base + static_cast<std::size_t>(y) * d.stride * bpp;
        for (std::uint32_t x = 0; x < 480; ++x) {
            std::uint32_t c;
            if (d.pixel_format == 3) {
                std::memcpy(&c, row + x * 4u, 4);
            } else {
                std::uint16_t p16;
                std::memcpy(&p16, row + x * 2u, 2);
                const std::uint32_t p = p16;
                std::uint32_t r, g, b;
                if (d.pixel_format == 0) { r = expand(p & 31u, 5); g = expand((p >> 5u) & 63u, 6); b = expand((p >> 11u) & 31u, 5); }
                else if (d.pixel_format == 1) { r = expand(p & 31u, 5); g = expand((p >> 5u) & 31u, 5); b = expand((p >> 10u) & 31u, 5); }
                else { r = expand(p & 15u, 4); g = expand((p >> 4u) & 15u, 4); b = expand((p >> 8u) & 15u, 4); }
                c = r | (g << 8u) | (b << 16u);
            }
            out[y * 480 + x] = c | 0xFF000000u;
        }
    }
}

void blend_over(std::vector<std::uint32_t> &frame, const std::vector<std::uint32_t> &overlay) {
    for (std::size_t i = 0; i < frame.size() && i < overlay.size(); ++i) {
        const std::uint32_t o = overlay[i], a = o >> 24u;
        if (a == 0) continue;
        const std::uint32_t f = frame[i], inv = 255u - a;
        std::uint32_t out = 0xFF000000u;
        for (unsigned shift = 0; shift < 24; shift += 8) {
            const std::uint32_t c = ((o >> shift) & 0xFFu) + (((f >> shift) & 0xFFu) * inv + 127u) / 255u;
            out |= std::min(c, 255u) << shift;
        }
        frame[i] = out;
    }
}

bool look_at_friends(Frontend::Impl &impl);
std::string server_name(const std::string &host);

// While the game runs (no menu): a notice when friends come into the player's private room or leave it, so that
// joining someone's room, or a friend joining the player's, says so at once instead of only once both are in the
// Gathering Hall. The friends are the launcher's (look_at_friends); the room and the server are the game's own.
void watch_friends(Frontend::Impl &impl, Runtime &rt) {
    const auto now = std::chrono::steady_clock::now();
    if (impl.card && now >= impl.notice_until) {
        impl.card.reset();
        impl.corner_dirty = true; // show_corner() draws what is left
    }
    const bool changed = look_at_friends(impl);
    const std::string room = rt.adhoc_room(), server = rt.adhoc_server();
    std::vector<std::string> here;
    std::vector<std::string> names;
    if (!room.empty()) {
        for (const auto &f : impl.friends) {
            if (!f.invite && f.state == "playing" && f.room == room && f.server == server) here.push_back(f.key);
        }
    }
    if (!changed && here == impl.in_my_room) return;
    std::vector<std::string> came, left;
    const auto name_of = [&](const std::string &key) {
        for (const auto &f : impl.friends) {
            if (f.key == key && !f.name.empty()) return f.name;
        }
        return std::string("A friend");
    };
    for (const auto &k : here) {
        if (std::find(impl.in_my_room.begin(), impl.in_my_room.end(), k) == impl.in_my_room.end()) came.push_back(name_of(k));
    }
    for (const auto &k : impl.in_my_room) {
        if (std::find(here.begin(), here.end(), k) == here.end()) left.push_back(name_of(k));
    }
    impl.in_my_room = here;
    if ((came.empty() && left.empty()) || impl.gpu_state != 1 || impl.dialog_visible) return;
    const auto names_of = [](const std::vector<std::string> &list) {
        std::string out = list.front();
        for (std::size_t i = 1; i < list.size(); ++i) out += (i + 1 == list.size() ? " and " : ", ") + list[i];
        return out;
    };
    Frontend::Impl::Notice notice;
    if (!came.empty()) {
        notice.title = names_of(came) + (came.size() == 1 ? " is in your room" : " are in your room");
        notice.detail = rt.adhoc_in_hall() ? "Private room " + format_adhoc_room_code(room) + ": you meet in the Gathering Hall."
                                           : "Private room " + format_adhoc_room_code(room) + ": enter the Gathering Hall to meet.";
    } else {
        notice.title = names_of(left) + " left your room";
        notice.detail = "Private room " + format_adhoc_room_code(room) + ".";
    }
    impl.notice_until = now + std::chrono::seconds(5);
    impl.card = std::move(notice);
    impl.corner_dirty = true;
    (void)rt;
}

// While the game runs (no menu): a notice when the server's VPN connects, is lost or cannot work (HunterVerse), since
// without it the player would only find an empty Gathering Hall.
void watch_network(Frontend::Impl &impl, Runtime &rt) {
    const auto now = std::chrono::steady_clock::now();
    if (now < impl.network_look || impl.gpu_state != 1 || impl.dialog_visible || impl.card) return;
    impl.network_look = now + std::chrono::seconds(1);
    std::string status = rt.adhoc_network_status();
    if (status == impl.network_told) return;
    impl.network_told = status;
    if (status.empty()) return;
    Frontend::Impl::Notice notice;
    notice.title = server_name(rt.adhoc_server());
    notice.detail = std::move(status);
    impl.notice_until = now + std::chrono::seconds(6);
    impl.card = std::move(notice);
    impl.corner_dirty = true;
}

// Adds the sounds of play_sound() to the game's mixed output, at the sound effects volume.
void mix_host_sounds(Frontend::Impl &impl, std::int16_t *out, std::size_t frames) {
    std::lock_guard lock(impl.sounds_mutex);
    const int volume = std::clamp(impl.sfx_volume, 0, 100);
    for (auto &s : impl.sounds) {
        const auto &v = *s.samples;
        const std::size_t n = std::min(frames * 2, v.size() - s.at);
        if (volume > 0) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::int32_t mixed = out[i] + v[s.at + i] * volume / 100;
                out[i] = static_cast<std::int16_t>(std::clamp(mixed, -32768, 32767));
            }
        }
        s.at += n;
    }
    std::erase_if(impl.sounds, [](const Frontend::Impl::HostSound &s) { return s.at >= s.samples->size(); });
    impl.any_sound = !impl.sounds.empty();
}

// While the game runs (no menu): the corner. The next card posted with post_notice() once the one shown (a friend's,
// or the one before) is down (watch_friends() takes each down when its time is up), and the latest indicator. Drawn
// again when it changes; an indicator that changes often is drawn at most ten times a second.
void show_corner(Frontend::Impl &impl, Runtime &rt) {
    using clock = std::chrono::steady_clock;
    const auto now = clock::now();
    if (impl.gpu_state != 1 || impl.dialog_visible) return;
    bool indicator_changed = false;
    {
        std::lock_guard lock(impl.dialog_mutex);
        if (!impl.card && !impl.notice_queue.empty()) {
            impl.card = std::move(impl.notice_queue.front());
            impl.notice_queue.pop_front();
            impl.notice_until = now + std::chrono::seconds(impl.card->seconds);
            impl.corner_dirty = true;
        }
        if (impl.indicator_posted) {
            impl.indicator = std::move(*impl.indicator_posted);
            impl.indicator_posted.reset();
            impl.indicator_until = now + std::chrono::seconds(4); // its hide may never come (the game closed a scene)
            indicator_changed = true;
        }
    }
    if (impl.indicator && now >= impl.indicator_until) {
        impl.indicator.reset();
        indicator_changed = true;
    }
    if (indicator_changed) {
        // An indicator that goes away, or the first one, is drawn at once; updates wait their turn.
        if (!impl.indicator || !impl.notice_shown || now - impl.indicator_drawn >= std::chrono::milliseconds(100)) {
            impl.corner_dirty = true;
        } else {
            std::lock_guard lock(impl.dialog_mutex);
            if (!impl.indicator_posted) impl.indicator_posted = impl.indicator; // look again at the next poll
            return;
        }
    }
    {
        // Drawn at the size the window shows it now, and again when that changes (to full screen and back): stretched, it blurs.
        std::lock_guard lock(impl.dialog_mutex);
        const int was_w = impl.overlay_pixel_w, was_h = impl.overlay_pixel_h;
        shown_size(impl.host, impl.overlay_pixel_w, impl.overlay_pixel_h);
        if (impl.notice_shown && (was_w != impl.overlay_pixel_w || was_h != impl.overlay_pixel_h)) impl.corner_dirty = true;
    }
    if (!impl.corner_dirty) return;
    impl.corner_dirty = false;
    impl.indicator_drawn = now;
    Frontend::Impl::Notice picture = impl.card ? *impl.card : Frontend::Impl::Notice{};
    picture.indicator = impl.indicator;
    impl.notice_shown = impl.card.has_value() || impl.indicator.has_value();
    if (!impl.dialog_thread.joinable()) {
        if (!impl.notice_shown) return;
        impl.font_directory = rt.options().font_directory;
        impl.dialog_thread = std::thread([&impl] { impl.dialog_worker(); });
    }
    std::lock_guard lock(impl.dialog_mutex);
    impl.notice_pending = std::move(picture);
    impl.dialog_cv.notify_one();
}

// While the game runs (no menu): the hunting horn's songs over the quest HUD. They show while the drawing thread finds the
// HUD (a flip without it, a loading screen or a cut scene, hides them after a moment) and nothing else is over the game;
// they come back by themselves once a notice, a dialog or the menu is gone.
void show_songs(Frontend::Impl &impl, Runtime &rt) {
    using Owner = Frontend::Impl::OverlayOwner;
    const auto now = std::chrono::steady_clock::now();
    if (impl.live.quest_hud.load(std::memory_order_relaxed)) impl.quest_hud_seen = now;
    const bool hud = now - impl.quest_hud_seen < std::chrono::milliseconds(300);
    // What to show: the songs being moved, wherever the game is; else the host's songs at their place, over the quest HUD.
    const overlay::SongPanel *panel = nullptr;
    overlay::SongSpot spot;
    if (impl.song_placing && impl.songs_seen) {
        panel = &*impl.songs_seen;
        spot = {overlay::SongPlace::custom, static_cast<int>(impl.song_x), static_cast<int>(impl.song_y)};
    } else if (impl.songs && impl.song_spot && impl.songs_on && hud &&impl.gpu_state == 1 && !impl.dialog_visible && !impl.notice_shown) {
        panel = &*impl.songs;
        spot = *impl.song_spot;
    }
    std::optional<overlay::SongPanel> combined;
    if ((!impl.game_hint.empty() || !impl.game_hint_sprites.empty()) && hud && impl.gpu_state == 1 && !impl.dialog_visible &&
        !impl.notice_shown && !impl.song_placing) {
        combined = panel ? *panel : overlay::SongPanel{};
        combined->hint = impl.game_hint;
        combined->hint_sprites = impl.game_hint_sprites;
        panel = &*combined;
    }
    if (impl.wishlist_on && impl.gpu_state == 1 && !impl.dialog_visible && !impl.notice_shown && !impl.song_placing) {
        if (!combined) combined = panel ? *panel : overlay::SongPanel{};
        combined->wishlist = impl.wishlist;
        panel = &*combined;
    }
    int width = 0, height = 0;
    // Widescreen: over the stretched picture, so that they stay by the quest HUD at the window's edge.
    const float aspect = impl.live.wide_aspect.load(std::memory_order_relaxed);
    if (panel != nullptr) {
        std::lock_guard lock(impl.dialog_mutex);
        shown_size(impl.host, impl.overlay_pixel_w, impl.overlay_pixel_h);
        width = impl.overlay_pixel_w;
        height = impl.overlay_pixel_h;
        if (aspect > 0.0f) {
            int pixel_w = 0, pixel_h = 0;
            impl.host.window_pixel_size(pixel_w, pixel_h);
            width = pixel_w;
            height = static_cast<int>(std::lround(static_cast<float>(pixel_w) / aspect));
            if (height > pixel_h) {
                height = pixel_h;
                width = static_cast<int>(std::lround(static_cast<float>(pixel_h) * aspect));
            }
        }
    }
    const int hud_size = impl.live.hud_size.load();
    const auto &shown = impl.songs_shown;
    const bool same = panel == nullptr ? !shown
                                       : shown && shown->panel == *panel && shown->spot == spot && shown->hud_size == hud_size &&
                                             shown->width == width && shown->height == height && shown->placing == impl.song_placing &&
                                             shown->aspect == aspect;
    // Asked again when the screen lost them to something that is gone now (the overlay is free).
    const bool lost = panel != nullptr && impl.overlay_owner == Owner::none;
    if (same && !lost) return;
    std::optional<Frontend::Impl::SongsView> want;
    if (panel != nullptr) want = Frontend::Impl::SongsView{*panel, spot, hud_size, width, height, impl.song_placing, aspect};
    {
        std::lock_guard lock(impl.dialog_mutex);
        if (same && impl.songs_pending) return; // lost, but asked again already and not drawn yet
        impl.songs_pending = want;
    }
    impl.songs_shown = std::move(want);
    if (!impl.dialog_thread.joinable()) {
        impl.font_directory = rt.options().font_directory;
        impl.dialog_thread = std::thread([&impl] { impl.dialog_worker(); });
    }
    impl.dialog_cv.notify_one();
}

void menu_point(const host::SdlHost::WindowRect &window, float nx, float ny, float &x, float &y);

#if defined(__ANDROID__)
constexpr bool kTouchKeyboard = true;
#else
constexpr bool kTouchKeyboard = false;
#endif

// A dialog that waits for the player: not a notice in the corner.
bool takes_input(DialogView::Kind kind) { return kind != DialogView::Kind::None && kind != DialogView::Kind::Toast; }

// The hall's chat: takes in what the others wrote (at every poll, the menu up or not). True when something came.
bool receive_chat(Frontend::Impl &impl, Runtime &rt) {
    if (!impl.chat_offered) return false;
    bool came = false;
    for (const Runtime::AdhocChat &m : rt.take_adhoc_chat()) {
        if (!impl.chat_on) continue;
        impl.chat.received(m.name, m.text, rt.now_us());
        came = true;
    }
    return came;
}

void open_chat(Frontend::Impl &impl, Runtime &rt, bool key_grid) {
    if (!impl.chat_on || rt.options().adhoc_server.empty()) return; // offline: there is nobody to write to
    if (!rt.adhoc_in_hall()) {
        impl.chat.notice("Enter an online Gathering Hall to chat.", rt.now_us());
        return;
    }
    impl.chat.open(key_grid, rt.now_us());
}

// While the player writes: the controller's keys, sending, and what ends it (a dialog of the game's, the hall left).
void step_chat(Frontend::Impl &impl, Runtime &rt, const ControllerState &pad) {
    if (takes_input(current_dialog(rt).kind) || !rt.adhoc_in_hall() || !impl.chat_on) impl.chat.close();
    impl.chat.pad(pad, rt.now_us());
}

void send_chat(Frontend::Impl &impl, Runtime &rt) {
    const auto message = impl.chat.take_outgoing();
    if (message && !rt.send_adhoc_chat(*message)) impl.chat.notice("Not sent: you are no longer in the hall.", rt.now_us());
}

// Keys, text and the redraw of the system dialogs (mhf/psp/dialog.hpp) and of the hall's chat.
void update_dialogs(Frontend::Impl &impl, Runtime &rt) {
    const bool open = takes_input(current_dialog(rt).kind);
    const bool was_writing = impl.chat.writing();
    for (const auto &k : impl.host.take_key_events()) {
        using K = host::KeyEvent::Kind;
        const bool writing = impl.chat.writing();
        if (!open && !writing) {
            if (k.kind == K::Escape) impl.menu_requested = true;
            // T writes to the hall unless the player chose another way, or T does something else right now.
            if (k.kind == K::Chat && !impl.actions.mapper().commands("chat") &&
                !impl.actions.mapper().uses("KeyT", impl.actions.state())) {
                open_chat(impl, rt, false);
            }
            // Y shows the wishlist, by the same rule.
            if (k.kind == K::Wishlist && impl.wishlist_offered && !impl.actions.mapper().commands("wishlist") &&
                !impl.actions.mapper().uses("KeyY", impl.actions.state())) {
                impl.wishlist_on = !impl.wishlist_on;
            }
            continue;
        }
        const auto key = [&](DialogKey which) {
            if (writing) impl.chat.key(which, rt.now_us());
            else dialog_key(rt, which);
        };
        switch (k.kind) {
        case K::Text:
            if (writing) impl.chat.type(k.text, rt.now_us());
            else dialog_text(rt, k.text);
            break;
        case K::Enter: key(DialogKey::Enter); break;
        case K::Escape: key(DialogKey::Escape); break;
        case K::Backspace: key(DialogKey::Backspace); break;
        case K::Left: key(DialogKey::Left); break;
        case K::Right: key(DialogKey::Right); break;
        case K::Up: key(DialogKey::Up); break;
        case K::Down: key(DialogKey::Down); break;
        case K::PrevTab:
        case K::NextTab:
        case K::Chat:
        case K::Wishlist: break;
        }
    }
    // A click or a tap on what the dialog offers.
    const bool chat = impl.chat.writing();
    const auto kind = impl.chat.view(current_dialog(rt), rt.now_us()).kind;
    const bool clicks = kind == DialogView::Kind::Message || kind == DialogView::Kind::Keyboard || kind == DialogView::Kind::List;
    if (clicks != impl.dialog_clicks) {
        impl.dialog_clicks = clicks;
        impl.host.set_mouse_events(clicks);
        if (clicks) impl.host.show_cursor(true);
    }
    for (const auto &m : clicks ? impl.host.take_mouse_events() : std::vector<host::MouseEvent>{}) {
        if (m.kind != host::MouseEvent::Kind::Down) continue;
        float x = 0.0f, y = 0.0f;
        menu_point(impl.host.window_rect(), m.x, m.y, x, y);
        int choice = -1;
        {
            std::lock_guard lock(impl.dialog_mutex);
            for (const auto &t : impl.dialog_targets) {
                if (x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h) choice = t.choice;
            }
            if (kind != DialogView::Kind::Keyboard && choice >= 0) impl.dialog_targets.clear(); // answered: not twice
        }
        if (choice >= 0 && chat) impl.chat.pick(choice, rt.now_us());
        else if (choice >= 0) dialog_pick(rt, choice);
    }
#if !defined(__ANDROID__) // there the keyboard on the screen would cover the dialog's own
    impl.host.set_text_input(dialog_wants_text(rt) || impl.chat.writing());
#endif
    if (was_writing && !impl.chat.writing()) impl.chat_held = ~0u; // what closed it (Enter is Start) is still down
    send_chat(impl, rt);
    const DialogView &view = impl.chat.view(current_dialog(rt), rt.now_us());
    if (view.version == impl.dialog_version) return;
    impl.dialog_version = view.version;
    impl.dialog_visible = view.kind != DialogView::Kind::None;
    impl.dialog_input = takes_input(view.kind);
    if (!impl.dialog_thread.joinable()) {
        impl.font_directory = rt.options().font_directory;
        impl.dialog_thread = std::thread([&impl] { impl.dialog_worker(); });
    }
    {
        std::lock_guard lock(impl.dialog_mutex);
        impl.dialog_pending = view; // only the newest view matters
        shown_size(impl.host, impl.overlay_pixel_w, impl.overlay_pixel_h);
    }
    impl.dialog_cv.notify_one();
}

enum MenuId {
    kResume = 1, kQuit, kQuitYes, kQuitNo, kMusic, kSfx, kScale, kFps, kFullscreen, kTextureFilter, kSmaa, kTexturePack, kHudSize, kSongPlace, kSongMove, kPadStick, kRestoreKeys, kRestorePad,
    kHalls, kRoomCode, kJoinRoom, kServer, kFriendsMore, kSongsOn, kPackMipmaps, kAnisotropy, kShadow, kShadowStrength, kShadowWholeMap, kShadowQuality, kWidescreen,
    kMeasureFramePacing, kCopyFramePacing, kCopyFramePacingCsv, kTouchEdit, kChatWrite, kFpsCounter
};
// The detail of a row for what only the OpenGL renderer does so far (issue #216).
constexpr const char *kNotYetWithVulkan = "Not yet with the Vulkan renderer (experimental).";
constexpr int kGameOptionBase = 3000; // the game's options: kGameOptionBase + an index into Impl::game_options
constexpr int kFoldBase = 3900;       // the titles that fold the enhancements away, by section
constexpr int kModFoldBase = 3950;    // and those of the mods, by mod
constexpr std::size_t kMostGameOptions = 900;
constexpr int kFriendBase = 4000; // the Online tab's friend rows: kFriendBase + an index into Impl::friends

// The ad hoc servers the Online section offers: the launcher's list (launcher/ui/src/servers.ts, keep the two alike).
struct AdhocServerChoice {
    std::string_view host, name, location;
};
constexpr AdhocServerChoice kServers[] = {
    {"socom.cc", "Socom", "France, the busiest"},
    {"psp.mgn.pub", "MGN", "United States, has a Monster Hunter community"},
    {"adhoc.gamesnexus.ovh", "Games Nexus", "Italy"},
    {"psi-hate.com", "Psi-Hate", "United States"},
    {"cat.wjg.jp", "Neko PSP", "Japan"},
    {"hunterverse", "HunterVerse", ""}, // its line says how its VPN is doing
};

// A private room is a code on a server: the same code elsewhere is another room.
std::string room_key(const std::string &server, const std::string &room) { return server + " " + room; }

// Whose the current room is: "" the player's own, else the friend's name; nothing when the game does not know.
std::optional<std::string> room_owner(const Frontend::Impl &impl) {
    if (impl.own_rooms.contains(impl.room)) return std::string();
    const auto f = impl.friend_rooms.find(room_key(impl.server, impl.room));
    if (f != impl.friend_rooms.end()) return f->second;
    return std::nullopt;
}

// A server's name in the list, else its address.
std::string server_name(const std::string &host) {
    for (const AdhocServerChoice &s : kServers) {
        if (s.host == host) return std::string(s.name);
    }
    return host;
}

// The friends the launcher wrote: "friend|invite <tab> key <tab> state <tab> server <tab> room <tab> name" per line.
// Anything that does not read as one is skipped.
std::vector<Frontend::Impl::Friend> read_friends(const std::filesystem::path &file) {
    std::vector<Frontend::Impl::Friend> out;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line) && out.size() < 64;) {
        std::vector<std::string> field;
        std::size_t start = 0;
        for (int n = 0; n < 5; ++n) {
            const std::size_t tab = line.find('\t', start);
            if (tab == std::string::npos) break;
            field.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (field.size() != 5) continue;
        Frontend::Impl::Friend f;
        f.invite = field[0] == "invite";
        f.key = field[1];
        f.state = field[2];
        f.server = field[3];
        f.room = field[4];
        f.name = line.substr(start, 48);
        const bool key_ok = f.key.size() == 64 && std::all_of(f.key.begin(), f.key.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
        const bool server_ok = f.server.size() <= 253 && std::all_of(f.server.begin(), f.server.end(), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' || c == '-' || c == '_' || c == ':';
        });
        const bool room_ok = f.room.empty() || adhoc_room_code(f.room) == f.room;
        const bool state_ok = f.state == "offline" || f.state == "launcher" || f.state == "playing";
        if ((field[0] == "friend" || f.invite) && key_ok && server_ok && room_ok && state_ok) out.push_back(std::move(f));
    }
    return out;
}

// Tells the launcher what the player did with a friend ("invite" or "dismiss").
void friend_action(const std::filesystem::path &file, const char *action, const std::string &key) {
    if (file.empty()) return;
    std::ofstream out(file, std::ios::binary | std::ios::app);
    out << action << ' ' << key << '\n';
}

// The Controls tab: one Binding row per key action (ids from kKeyBase, in the order of host::kKeyActions) and per pad button
// (from kPadBase, in the order of host::kPadActions).
constexpr int kKeyBase = 1000, kPadBase = 2000;
constexpr std::size_t kPadButtons = 12; // the pad actions before the stick
constexpr std::string_view kStickChoices[] = {"left", "right", ""};

constexpr int kMaxScale = 10;                 // 1x..10x the PSP's 480x272
constexpr int kFpsChoices[] = {30, 60, 90, 120, 150, 180}; // whole multiples of the game's 30 fps
constexpr int kHudSizes[] = {100, 90, 80, 70, 60, 50};      // percent of the size the game draws its HUD at
constexpr int kAnisotropyLevels[] = {1, 2, 4, 8, 16};       // a texture pack's anisotropic filtering, 1 being off

// The on-screen keyboard for a friend's room code (with a controller): these characters, then Delete and Join.
constexpr std::string_view kCodeAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; // Crockford base32, as room codes
constexpr int kCodeDelete = static_cast<int>(kCodeAlphabet.size()), kCodeJoin = kCodeDelete + 1;

overlay::MenuItem menu_item(overlay::MenuItem::Kind kind, int id, std::string label, int value = 0) {
    overlay::MenuItem item;
    item.kind = kind;
    item.id = id;
    item.label = std::move(label);
    item.value = value;
    return item;
}

// The sidebar's heading and the key hints, which follow what the player uses: keyboard or controller.
void menu_heading(overlay::MenuView &v, const Frontend::Impl &impl) {
    v.title = "MHForever";
    const std::size_t dash = impl.title.find(" - ");
    v.subtitle = dash == std::string::npos ? std::string() : host::ActionMenu::short_name(impl.title.substr(dash + 3));
    if (impl.action_menu.capturing()) v.hint = "Press the keys or buttons, together if you like  |  Esc cancels";
    else if (impl.capture_id != 0) v.hint = "Press the new key or button  |  Backspace removes it  |  Esc cancels";
    else if (impl.action_menu.typing()) v.hint = "Type a part of its name  |  Enter goes back to the list  |  Esc clears it";
    else if (impl.code_keyboard) v.hint = "A types  |  B closes the keyboard  |  Join when the code is complete";
    else if (impl.code_typing) v.hint = "Type the code  |  Enter joins  |  Esc stops typing";
    else if (impl.menu_pad_used) v.hint = "A choose  |  B back  |  LB RB sections";
    else v.hint = "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
}

// The Online section: public halls (everyone on the server, PPSSPP and PSP players too) or a private room's halls.
overlay::MenuTab menu_online(const Frontend::Impl &impl) {
    using Kind = overlay::MenuItem::Kind;
    const bool private_room = !impl.room.empty();
    overlay::MenuTab tab{"Online", {}, "Choose who you meet in the Gathering Hall.", private_room ? "Private" : "Public"};
    overlay::MenuItem halls = menu_item(Kind::Choice, kHalls, "", private_room ? 1 : 0);
    halls.options = {"Public halls", "Private room"};
    halls.option_details = {"Everyone on the server, including PSP and PPSSPP players.", "Only friends with your room code."};
    tab.items.push_back(halls);

    // Friends: invites first, then who is online; five at most unless the player asks for all.
    if (!impl.friends_file.empty()) {
        tab.items.push_back(menu_item(Kind::Heading, 0, "Friends"));
        std::vector<overlay::MenuItem> rows;
        int offline = 0;
        for (std::size_t i = 0; i < impl.friends.size(); ++i) {
            const Frontend::Impl::Friend &f = impl.friends[i];
            if (!f.invite && f.state == "offline") {
                ++offline;
                continue;
            }
            const std::string place = f.server.empty() ? "offline, on their own"
                                                       : (f.room.empty() ? "public halls on " : "private room " + format_adhoc_room_code(f.room) + " on ") +
                                                             server_name(f.server);
            overlay::MenuItem row = menu_item(Kind::Person, kFriendBase + static_cast<int>(i), f.name.empty() ? "Friend" : f.name, 1);
            if (f.invite) {
                row.detail = "Invites you: " + place;
                row.actions = {"Join", "Not now"};
                row.primary_action = 0;
            } else {
                const bool here = f.server == impl.server && f.room == impl.room;
                row.detail = f.state == "launcher" ? "In the launcher" : here ? "Playing, with you: " + place : "Playing, " + place;
                if (f.state == "playing" && !f.server.empty() && !here) row.actions.push_back("Join");
                if (!impl.server.empty() && !here) row.actions.push_back("Invite");
            }
            rows.push_back(std::move(row));
        }
        constexpr std::size_t kShown = 5;
        for (std::size_t i = 0; i < rows.size() && (impl.friends_expanded || i < kShown); ++i) tab.items.push_back(rows[i]);
        if (rows.size() > kShown) {
            overlay::MenuItem more = menu_item(Kind::Button, kFriendsMore, impl.friends_expanded ? "Show fewer friends" : "Show all friends online (" + std::to_string(rows.size()) + ")");
            tab.items.push_back(more);
        }
        if (impl.friends.empty()) {
            tab.items.push_back(menu_item(Kind::Info, 0, "Add friends in the launcher (Friends): here you see where they play, join them and invite them."));
        } else if (offline > 0) {
            tab.items.push_back(menu_item(Kind::Info, 0, std::to_string(offline) + (offline == 1 ? " friend is" : " friends are") + " offline."));
        }
    }

    // The private room: its code, who is in it, where the player stands, and joining another one by code.
    if (private_room) {
        tab.items.push_back(menu_item(Kind::Heading, 0, "")); // a line between the parts
        const std::optional<std::string> owner = room_owner(impl);
        const std::string title = !owner ? "Private room" : owner->empty() ? "Your room" : *owner + "'s room";
        overlay::MenuItem code = menu_item(Kind::Banner, kRoomCode, title);
        code.text = format_adhoc_room_code(impl.room);
        // Someone else's room: Leave makes a room of the player's own. Their own: New code does the same.
        const bool mine = owner && owner->empty();
        code.actions = {"Copy", mine ? "New code" : "Leave"};
        code.primary_action = 0;
        tab.items.push_back(code);
        const bool in_room = impl.hall.in && impl.hall.room == impl.room;
        overlay::MenuItem you = menu_item(Kind::Person, 0, impl.nickname, 1);
        you.detail = in_room ? "You, in the Gathering Hall" : "You";
        tab.items.push_back(you);
        std::vector<std::string> listed{impl.nickname};
        if (in_room) {
            for (const std::string &name : impl.hall.players) {
                overlay::MenuItem player = menu_item(Kind::Person, 0, name.empty() ? "Hunter" : name, 1);
                player.detail = "In your hall";
                tab.items.push_back(player);
                listed.push_back(name);
            }
        }
        for (const Frontend::Impl::Friend &f : impl.friends) { // friends in the room, in another hall or in the village
            if (f.invite || f.state != "playing" || f.server != impl.server || f.room != impl.room) continue;
            if (std::find(listed.begin(), listed.end(), f.name) != listed.end()) continue;
            overlay::MenuItem player = menu_item(Kind::Person, 0, f.name.empty() ? "Friend" : f.name, 1);
            player.detail = "In this room, not in your hall";
            tab.items.push_back(player);
            listed.push_back(f.name);
        }
        std::string status;
        if (in_room) {
            const std::size_t others = impl.hall.players.size();
            status = others == 0 ? "In the Gathering Hall, alone so far. Friends join with the code " + format_adhoc_room_code(impl.room) + "."
                                 : "In the Gathering Hall with " + std::to_string(others) + (others == 1 ? " other player." : " other players.");
        } else if (impl.hall.in) {
            status = "You are still in a public hall: you enter room " + format_adhoc_room_code(impl.room) + " once you leave it and enter again.";
        } else {
            status = "In the village. Enter the Gathering Hall to meet the players of this room.";
        }
        tab.items.push_back(menu_item(Kind::Info, 0, status));
        // The note change_room() leaves ("... you see the halls of room X") says what the status above says already.
        if (!impl.room_note.empty() && impl.room_note.find("halls of room") == std::string::npos) {
            tab.items.push_back(menu_item(Kind::Info, 0, impl.room_note));
        }
        overlay::MenuItem join = menu_item(Kind::Text, kJoinRoom, "Join another room", impl.code_typing || impl.code_keyboard ? 1 : 0);
        join.text = impl.code_typed;
        join.placeholder = impl.menu_pad_used ? "Press A to enter a room code" : "Type or paste a code, like K7QF-29XM";
        if (impl.code_keyboard) {
            for (const char c : kCodeAlphabet) join.keys.emplace_back(1, c);
            join.keys.emplace_back("Delete");
            join.keys.emplace_back("Join");
        }
        join.actions = {"Paste", "Join"};
        join.primary_action = adhoc_room_code(impl.code_typed).empty() ? -1 : 1;
        tab.items.push_back(join);
    } else if (!impl.room_note.empty()) {
        tab.items.push_back(menu_item(Kind::Info, 0, impl.room_note));
    }

    // The hall's chat: its last messages, and writing one (the menu closes).
    if (impl.chat_on) {
        tab.items.push_back(menu_item(Kind::Heading, 0, "Hall chat"));
        const auto &lines = impl.chat.lines();
        for (std::size_t i = lines.size() - std::min<std::size_t>(lines.size(), 5); i < lines.size(); ++i) {
            tab.items.push_back(menu_item(Kind::Info, 0, lines[i].name + ": " + lines[i].text));
        }
        overlay::MenuItem write = menu_item(Kind::Button, kChatWrite, "Write to the hall");
        write.detail = impl.hall.in ? "Everyone in your hall sees it. On a keyboard, the T key does the same."
                                    : "Once you are in an online Gathering Hall.";
        write.enabled = impl.hall.in;
        tab.items.push_back(write);
    }

    tab.items.push_back(menu_item(Kind::Heading, 0, ""));
    overlay::MenuItem server = menu_item(Kind::Choice, kServer, "Server", -1);
    for (std::size_t i = 0; i < std::size(kServers); ++i) {
        server.options.emplace_back(kServers[i].name);
        if (kServers[i].host == impl.server) {
            server.value = static_cast<int>(i);
            server.detail = kServers[i].location.empty() ? impl.network_status : std::string(kServers[i].location);
        }
    }
    if (server.value < 0) { // one typed in the launcher
        server.value = static_cast<int>(server.options.size());
        server.options.push_back(impl.server);
    }
    tab.items.push_back(server);
    return tab;
}

// Whether a game option's row shows: while its switch is on, and that switch's own.
bool option_shown(const Frontend::Impl &impl, const Frontend::GameOption &option) {
    for (std::string above = option.shown_with; !above.empty();) {
        const auto with = std::ranges::find(impl.game_options, above, &Frontend::GameOption::setting);
        if (with == impl.game_options.end()) return true;
        if (with->value == 0) return false;
        above = with->shown_with;
    }
    return true;
}

overlay::MenuItem option_row(const Frontend::Impl &impl, std::size_t index) {
    using Kind = overlay::MenuItem::Kind;
    const Frontend::GameOption &o = impl.game_options[index];
    overlay::MenuItem row = menu_item(!o.choices.empty() ? Kind::Choice : o.slider ? Kind::Slider : Kind::Toggle, kGameOptionBase + static_cast<int>(index), o.label, o.value);
    row.detail = o.detail;
    if (o.opengl_only && impl.gpu_state == 1 && impl.vulkan) {
        row.enabled = false;
        row.detail = kNotYetWithVulkan;
    }
    if (!o.choices.empty()) {
        row.value = o.choice_index();
        for (const auto &choice : o.choices) row.options.push_back(choice.label);
    } else if (o.slider) {
        row.min = o.min;
        row.max = o.max;
        row.step = o.step;
        row.unit = o.unit;
        row.decimals = o.decimals;
    }
    return row;
}

// The camera's options are on the Controls page, as in the launcher.
constexpr std::string_view kCameraOptions[] = {"analogCamera", "analogCameraTurnSpeed", "analogCameraTiltSpeed", "analogAimSpeed", "mouseCamera", "mouseCameraSpeed"};
bool camera_option(const Frontend::GameOption &option) { return std::ranges::find(kCameraOptions, option.setting) != std::end(kCameraOptions); }

std::vector<host::ActionMenu::Camera> camera_options(const Frontend::Impl &impl) {
    std::vector<host::ActionMenu::Camera> out;
    for (std::size_t i = 0; i < impl.game_options.size(); ++i) {
        const Frontend::GameOption &o = impl.game_options[i];
        if (camera_option(o) && option_shown(impl, o)) out.push_back({o.setting, option_row(impl, i)});
    }
    return out;
}

// The hunting horn's songs, the last of the hunting enhancements.
void add_song_rows(const Frontend::Impl &impl, std::vector<overlay::MenuItem> &rows) {
    using Kind = overlay::MenuItem::Kind;
    if (!impl.song_spot) return;
    if (impl.songs_offered) { // the songs can be shown: the player turns them on and off here
        overlay::MenuItem on = menu_item(Kind::Toggle, kSongsOn, "Show hunting horn songs", impl.songs_on ? 1 : 0);
        on.detail = "Displays the hunting horn's songs, the song being played and active effects during quests.";
        rows.push_back(on);
    }
    if (!impl.songs_on) return;
    // A spot of the player's own selects none of the places.
    const bool own = impl.song_spot->place == overlay::SongPlace::custom;
    overlay::MenuItem place = menu_item(Kind::Choice, kSongPlace, "Hunting horn songs position", own ? -1 : static_cast<int>(impl.song_spot->place));
    for (const std::string_view label : overlay::kSongPlaceLabels) place.options.emplace_back(label);
    place.detail = own ? "Custom position." : "Position of the song list.";
    rows.push_back(place);
    overlay::MenuItem move = menu_item(Kind::Button, kSongMove, "Move the songs anywhere");
    move.text = "Move";
    move.detail = impl.songs_seen ? "Drag with the mouse, or use the arrow keys or the D-pad." : "Available after a quest with a hunting horn.";
    move.enabled = impl.songs_seen.has_value() && impl.gpu_state == 1;
    rows.push_back(move);
}

// The game's options that change while playing (add_game_option), by section as in the launcher; a row shown with a switch
// only while it is on.
std::vector<overlay::MenuItem> enhancement_rows(const Frontend::Impl &impl) {
    using Kind = overlay::MenuItem::Kind;
    std::vector<overlay::MenuItem> rows;
    std::vector<std::string_view> sections;
    for (const Frontend::GameOption &o : impl.game_options) {
        if (!camera_option(o) && o.mod.empty() && std::ranges::find(sections, o.section) == sections.end()) sections.push_back(o.section);
    }
    constexpr std::string_view kSongsSection = "Hunting";
    if (impl.song_spot && std::ranges::find(sections, kSongsSection) == sections.end()) sections.push_back(kSongsSection);
    static constexpr std::string_view kOrder[] = {"Hunting", "Village and hall", "Smithy", "Faster start"}; // the launcher's
    std::ranges::stable_sort(sections, {}, [](std::string_view s) { return std::ranges::find(kOrder, s) - std::begin(kOrder); });
    for (std::size_t n = 0; n < sections.size(); ++n) {
        const std::size_t title = rows.size();
        if (!sections[n].empty()) rows.push_back(menu_item(Kind::Heading, kFoldBase + static_cast<int>(n), std::string(sections[n])));
        int on = 0, of = 0;
        for (std::size_t i = 0; i < impl.game_options.size(); ++i) {
            const Frontend::GameOption &o = impl.game_options[i];
            if (camera_option(o) || !o.mod.empty() || o.section != sections[n]) continue;
            if (o.shown_with.empty()) {
                ++of;
                on += o.value != 0 ? 1 : 0;
            }
            if (option_shown(impl, o)) rows.push_back(option_row(impl, i));
        }
        if (sections[n] == kSongsSection) {
            if (impl.songs_offered) {
                ++of;
                on += impl.songs_on ? 1 : 0;
            }
            add_song_rows(impl, rows);
        }
        if (!sections[n].empty()) rows[title].detail = on == 0 ? "All off" : std::to_string(on) + " of " + std::to_string(of) + " on";
    }
    return rows;
}

// The options of the mods that are on, under each one's name, which folds them away when there are more.
std::vector<overlay::MenuItem> mod_rows(const Frontend::Impl &impl) {
    std::vector<overlay::MenuItem> rows;
    std::set<std::string_view> mods;
    for (const Frontend::GameOption &o : impl.game_options) {
        if (!o.mod.empty()) mods.insert(o.mod);
    }
    std::string_view mod;
    int n = 0;
    for (std::size_t i = 0; i < impl.game_options.size(); ++i) {
        const Frontend::GameOption &o = impl.game_options[i];
        if (o.mod.empty()) continue;
        if (o.mod != mod) {
            mod = o.mod;
            rows.push_back(menu_item(overlay::MenuItem::Kind::Heading, mods.size() > 1 ? kModFoldBase + std::min(n++, 49) : 0, o.section));
        }
        if (option_shown(impl, o)) rows.push_back(option_row(impl, i));
    }
    return rows;
}

// The mods' options, which the runtime knows once the game runs.
void add_mod_options(Frontend::Impl &impl, Runtime &rt) {
    if (std::exchange(impl.mod_options_added, true)) return;
    const auto &mods = rt.mod_options();
    for (std::size_t m = 0; m < mods.size(); ++m) {
        const std::string prefix = "mod/" + mods[m].mod + "/";
        for (std::size_t i = 0; i < mods[m].options.size(); ++i) {
            if (impl.game_options.size() >= kMostGameOptions) return;
            const mhf::mhfu::ModOption &of = mods[m].options[i];
            Frontend::GameOption o;
            o.setting = prefix + of.name;
            o.label = of.label;
            o.detail = of.detail;
            if (!of.live) o.detail += (o.detail.empty() ? "" : " ") + std::string("Changes the next time the game starts.");
            o.slider = of.type == mhf::mhfu::ModOption::Type::Number;
            o.value = of.value;
            o.min = of.min;
            o.max = of.max;
            o.step = of.step;
            o.unit = of.unit;
            o.decimals = of.decimals;
            if (!of.shown_with.empty()) o.shown_with = prefix + of.shown_with;
            for (std::size_t c = 0; c < of.choices.size(); ++c) o.choices.push_back({static_cast<int>(c), of.choices[c]});
            o.section = mods[m].name;
            o.mod = mods[m].mod;
            o.mod_option = of.name;
            o.changed = [&rt, m, i](int value) { rt.set_mod_option(m, i, value); };
            impl.game_options.push_back(std::move(o));
        }
    }
}

// A section as the launcher's game settings show it.
overlay::MenuTab settings_tab(const char *name, const std::string &game, const std::vector<overlay::MenuItem> &rows) {
    overlay::MenuTab tab{name, {}, ""};
    tab.page = overlay::settings_page(name, game, rows);
    return tab;
}

overlay::MenuView menu_main(const Frontend::Impl &impl) {
    using Kind = overlay::MenuItem::Kind;
    overlay::MenuView v;
    menu_heading(v, impl);

    overlay::MenuItem resume = menu_item(Kind::Button, kResume, "Back to the game");
#if defined(__ANDROID__)
    constexpr const char *kAlsoResumes = "Back also resumes.";
#else
    constexpr const char *kAlsoResumes = "Esc also resumes.";
#endif
    resume.detail = impl.online && impl.net_up ? "You are online: the game keeps running while this menu is open."
                                              : std::string("The game is paused. ") + kAlsoResumes;
    overlay::MenuItem quit = menu_item(Kind::Button, kQuit, "Quit the game");
    quit.detail = "Return to the launcher. Unsaved progress will be lost.";
    quit.danger = true;
    resume.text = "Resume";
    quit.text = "Quit";
#if defined(__ANDROID__)
    overlay::MenuItem touch = menu_item(Kind::Button, kTouchEdit, "Edit touch controls");
    touch.detail = "Move, resize, lock and add on-screen buttons.";
    touch.text = "Edit";
    const std::vector<overlay::MenuItem> game{resume, touch, quit};
#else
    const std::vector<overlay::MenuItem> game{resume, quit};
#endif
    const std::vector<overlay::MenuItem> audio{menu_item(Kind::Slider, kMusic, "Music", impl.music_volume),
                                               menu_item(Kind::Slider, kSfx, "Sound effects", impl.sfx_volume)};

    // The launcher's Video section: its rows, in its order and words (launcher/ui/src/SettingsPage.tsx).
    std::vector<overlay::MenuItem> video, pack;
    overlay::MenuItem scale = menu_item(Kind::Choice, kScale, "Internal resolution", impl.render_scale - 1);
    for (int n = 1; n <= kMaxScale; ++n) scale.options.push_back(std::to_string(n) + "\xC3\x97");
    scale.detail = std::to_string(480 * impl.render_scale) + " \xC3\x97 " + std::to_string(272 * impl.render_scale) + (impl.render_scale == 4 ? " (recommended)" : "");
    video.push_back(scale);
    overlay::MenuItem fps = menu_item(Kind::Choice, kFps, "Frame rate");
    for (std::size_t i = 0; i < std::size(kFpsChoices); ++i) {
        fps.options.push_back(std::to_string(kFpsChoices[i]));
        if (kFpsChoices[i] <= impl.target_fps) fps.value = static_cast<int>(i);
    }
    fps.detail = impl.target_fps == 30 ? std::string("Original frame rate.") : std::to_string(impl.target_fps) + " fps with interpolated frames.";
    video.push_back(fps);
    if (impl.gpu_state == 1 && !impl.vulkan && impl.fps_counter_offered) { // the OpenGL renderer draws it
        overlay::MenuItem counter = menu_item(Kind::Toggle, kFpsCounter, "FPS counter", impl.live.fps_counter ? 1 : 0);
        counter.detail = "Shows the frames per second in the top right corner of the game.";
        video.push_back(counter);
    }
#if !defined(__ANDROID__) // always fullscreen there
    overlay::MenuItem fullscreen = menu_item(Kind::Toggle, kFullscreen, "Fullscreen", impl.host.window_rect().fullscreen ? 1 : 0);
    fullscreen.detail = "Press F11 or Alt+Enter to switch while playing.";
    video.push_back(fullscreen);
#endif
    if (impl.gpu_state == 1 && impl.widescreen_offered) { // the GPU renderer stretches the picture; the software one draws the PSP's screen as it is
        overlay::MenuItem wide = menu_item(Kind::Toggle, kWidescreen, "Widescreen", impl.live.widescreen ? 1 : 0);
        wide.detail = "Fills wide windows and screens with a wider view.";
        video.push_back(wide);
    }
    if (impl.shadows_offered) {
        overlay::MenuItem shadow = menu_item(Kind::Toggle, kShadow, "Projected shadows", impl.live.shadow ? 1 : 0);
        shadow.detail = "Characters and scenery cast shadows.";
        video.push_back(shadow);
    }
    if (impl.shadows_offered && impl.live.shadow) { // its settings unfold under the switch while it is on
        overlay::MenuItem whole = menu_item(Kind::Toggle, kShadowWholeMap, "Whole map shadows", impl.live.shadow_whole_map ? 1 : 0);
        whole.detail = "Scenery casts shadows too.";
        video.push_back(whole);
        overlay::MenuItem quality = menu_item(Kind::Choice, kShadowQuality, "Shadow quality", impl.live.shadow_quality.load());
        quality.options = {"Low", "Medium", "High"};
        quality.detail = "Higher quality costs more performance.";
        video.push_back(quality);
        overlay::MenuItem dark = menu_item(Kind::Slider, kShadowStrength, "Shadow darkness", static_cast<int>(impl.live.shadow_strength * 100.0f + 0.5f));
        dark.detail = "Adjusts how dark shadows are.";
        video.push_back(dark);
    }
    const TextureFilter filter = impl.live.texture_filter.load();
    overlay::MenuItem tex_filter = menu_item(Kind::Choice, kTextureFilter, "Texture filtering", static_cast<int>(filter));
    tex_filter.options = {"Auto", "Linear", "Nearest"};
    tex_filter.detail = tex_filter.value == 1   ? "Applies bilinear filtering to 3D textures."
                        : tex_filter.value == 2 ? "Sharp, pixelated textures without smoothing."
                                                : "Uses the game's own texture filtering.";
    video.push_back(tex_filter);
    overlay::MenuItem smaa = menu_item(Kind::Toggle, kSmaa, "Anti-aliasing (SMAA)", impl.live.smaa ? 1 : 0);
    smaa.detail = "Smooths jagged 3D edges without blurring textures.";
    video.push_back(smaa);
    const int hud_size = impl.live.hud_size;
    overlay::MenuItem hud = menu_item(Kind::Choice, kHudSize, "HUD scale");
    for (std::size_t i = 0; i < std::size(kHudSizes); ++i) {
        hud.options.push_back(std::to_string(kHudSizes[i]) + "%");
        if (kHudSizes[i] == hud_size) hud.value = static_cast<int>(i);
    }
    hud.detail = hud_size == 100 ? std::string("Original size.") : "Quest HUD at " + std::to_string(hud_size) + "% of its original size.";
    video.push_back(hud);

    if (!impl.live.texture_pack_folder.empty()) {
        overlay::MenuItem on = menu_item(Kind::Toggle, kTexturePack, "HD textures", impl.live.texture_pack ? 1 : 0);
        on.detail = "Replaces the game's textures with the selected pack.";
        pack.push_back(on);
    }
    if (!impl.live.texture_pack_folder.empty() && impl.live.texture_pack) { // its filtering, shown only while it is on
        overlay::MenuItem mips = menu_item(Kind::Toggle, kPackMipmaps, "Mipmaps", impl.live.texture_pack_mipmaps ? 1 : 0);
        mips.detail = "Smooths distant textures and reduces shimmering.";
        pack.push_back(mips);
        overlay::MenuItem aniso = menu_item(Kind::Choice, kAnisotropy, "Anisotropic filtering");
        for (std::size_t i = 0; i < std::size(kAnisotropyLevels); ++i) {
            aniso.options.push_back(kAnisotropyLevels[i] == 1 ? std::string("Off") : std::to_string(kAnisotropyLevels[i]) + "\xC3\x97");
            if (kAnisotropyLevels[i] <= impl.live.texture_pack_anisotropy) aniso.value = static_cast<int>(i);
        }
        aniso.detail = "Sharpens textures viewed at an angle.";
        pack.push_back(aniso);
    }
    if (impl.gpu_state == 1) {
        video.push_back(menu_item(Kind::Heading, 0, "Frame pacing"));
        if (impl.previous_capture) video.push_back(menu_item(Kind::Info, 0, "Previous: " + impl.previous_capture->summary()));
        if (impl.last_capture) video.push_back(menu_item(Kind::Info, 0, "Latest: " + impl.last_capture->summary()));
        if (impl.capture_too_short) video.push_back(menu_item(Kind::Info, 0, "Too few frames to measure. Try again."));
        auto measure = menu_item(Kind::Button, kMeasureFramePacing, "Measure frame pacing");
        measure.text = "Measure";
        measure.detail = "Play for 10 seconds, then return here for results.";
        video.push_back(measure);
        if (impl.last_capture) {
            // What came of it goes on the button itself: a row after the last one can be out of sight.
            const bool copied = !impl.capture_copy_note.empty();
            auto results = menu_item(Kind::Button, kCopyFramePacing, "Copy results");
            results.text = "Copy";
            results.detail = copied && !impl.capture_copied_csv ? impl.capture_copy_note : "Copies the summary as text.";
            video.push_back(std::move(results));
            auto csv = menu_item(Kind::Button, kCopyFramePacingCsv, "Copy diagnostics as CSV");
            csv.text = "Copy";
            csv.detail = copied && impl.capture_copied_csv ? impl.capture_copy_note
                                                           : "Includes interpolation decisions, swap rates and host timings.";
            video.push_back(std::move(csv));
        }
    }
    if (impl.gpu_state == 1 && impl.vulkan) {
        // What only the OpenGL renderer does so far is shown as unavailable, never drawn wrong (issue #216).
        static constexpr int kOpenGlOnly[] = {kFps, kTexturePack, kPackMipmaps, kAnisotropy, kShadow,
                                              kShadowWholeMap, kShadowQuality, kShadowStrength};
        for (auto *rows : {&video, &pack}) {
            for (overlay::MenuItem &item : *rows) {
                if (std::find(std::begin(kOpenGlOnly), std::end(kOpenGlOnly), item.id) == std::end(kOpenGlOnly)) continue;
                item.enabled = false;
                item.detail = kNotYetWithVulkan;
            }
        }
    }
    host::ActionMenu::Simple simple;
    simple.game = v.subtitle;
    simple.keys = &impl.keys;
    simple.pad = &impl.pad;
    simple.key_base = kKeyBase;
    simple.pad_base = kPadBase;
    simple.restore_keys = kRestoreKeys;
    simple.restore_pad = kRestorePad;
    simple.stick = kPadStick;
    simple.asking = impl.capture_id;
    simple.pad_connected = impl.host.controller_connected();
    simple.camera = camera_options(impl);
    overlay::MenuTab controls{"Controls", {}, ""};
    controls.page = impl.action_menu.page(simple);
    // The launcher's sections, in its order.
    v.tabs = {settings_tab("Game", v.subtitle, game), settings_tab("Video", v.subtitle, video)};
    if (const auto rows = enhancement_rows(impl); !rows.empty()) v.tabs.push_back(settings_tab("Enhancements", v.subtitle, rows));
    if (const auto rows = mod_rows(impl); !rows.empty()) v.tabs.push_back(settings_tab("Mods", v.subtitle, rows));
    if (!pack.empty()) v.tabs.push_back(settings_tab("Texture pack", v.subtitle, pack));
    v.tabs.push_back(controls);
    v.tabs.push_back(settings_tab("Audio", v.subtitle, audio));
    if (impl.online) v.tabs.push_back(menu_online(impl));
    return v;
}

overlay::MenuView menu_confirm_quit(const Frontend::Impl &impl) {
    using Kind = overlay::MenuItem::Kind;
    overlay::MenuView v;
    menu_heading(v, impl);
    overlay::MenuItem yes = menu_item(Kind::Button, kQuitYes, "Quit without saving");
    yes.danger = true;
    v.tabs = {overlay::MenuTab{"Quit the game?", {menu_item(Kind::Button, kQuitNo, "Keep playing"), yes},
                               "Unsaved progress will be lost."}};
    return v;
}

// When the launcher asked for it, writes what the player chose in the menu (bindings, volumes, room) where it will find
// it: the choice then survives the session (the launcher folds the file into its settings).
void save_controls(const Frontend::Impl &impl) {
    if (impl.controls_file.empty()) return;
    std::error_code ec;
    const std::filesystem::path temp = impl.controls_file.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        out << "keymap=" << host::format_keymap(impl.keys) << "\npadmap=" << host::format_padmap(impl.pad) << "\n";
        if (impl.action_menu.changed()) out << "actions=" << host::format_action_map(impl.action_menu.map()) << "\n";
        out << "music-volume=" << impl.music_volume << "\nsfx-volume=" << impl.sfx_volume << "\n";
        if (impl.song_spot) out << "horn-songs-place=" << overlay::format_song_spot(*impl.song_spot) << "\n";
        if (impl.songs_offered) out << "horn-songs=" << (impl.songs_on ? "true" : "false") << "\n";
        if (impl.hud_size_changed) out << "hud-size=" << impl.live.hud_size.load() << "\n";
        if (impl.widescreen_known) out << "option.widescreen=" << (impl.live.widescreen ? "true" : "false") << "\n";
        if (impl.smaa_known) out << "option.smaa=" << (impl.live.smaa ? "true" : "false") << "\n";
        if (impl.fps_counter_offered) out << "option.fpsCounter=" << (impl.live.fps_counter ? "true" : "false") << "\n";
        if (impl.texture_filter_changed) {
            out << "option.textureFilter=" << texture_filter_name(impl.live.texture_filter.load()) << "\n";
        }
        if (impl.pack_filter_changed) {
            out << "option.packMipmaps=" << (impl.live.texture_pack_mipmaps ? "true" : "false") << "\n";
            out << "option.anisotropy=" << impl.live.texture_pack_anisotropy.load() << "\n";
        }
        if (impl.shadows_known) {
            out << "option.projectedShadows=" << (impl.live.shadow ? "true" : "false") << "\n";
            out << "option.wholeMapShadows=" << (impl.live.shadow_whole_map ? "true" : "false") << "\n";
            out << "option.shadowQuality=" << impl.live.shadow_quality.load() << "\n";
            out << "option.shadowDarkness=" << static_cast<int>(impl.live.shadow_strength * 100.0f + 0.5f) << "\n";
        }
        for (const Frontend::GameOption &o : impl.game_options) {
            if (!o.mod.empty()) { // only what changed here: the launcher may have others by now
                if (!o.touched) continue;
                mhf::mhfu::ModOption as;
                as.decimals = o.decimals;
                out << "mod-option." << o.mod_option << "=" << mhf::mhfu::value_text(as, o.value) << "\t" << o.mod << "\n";
                continue;
            }
            out << "option." << o.setting << "=";
            if (o.slider || !o.choices.empty()) out << o.value << "\n";
            else out << (o.value != 0 ? "true" : "false") << "\n";
        }
        if (impl.room_known) out << "room=" << impl.room << "\n" << "server=" << impl.server << "\n"; // the launcher offers them next time
        out.close(); // settings this short are still in the stream's buffer: a full disk shows only here
        if (!out) {
            std::fprintf(stderr, "[frontend] could not save the controls: is the disk full?\n");
            std::filesystem::remove(temp, ec);
            return;
        }
    }
    std::filesystem::rename(temp, impl.controls_file, ec); // replaces the previous file in one step
    if (ec) std::fprintf(stderr, "[frontend] could not save the controls: %s\n", ec.message().c_str());
}

// Applies the bindings at once and saves them for the launcher.
void apply_bindings(Frontend::Impl &impl) {
    impl.host.set_keymap(impl.keys);
    impl.host.set_padmap(impl.pad);
    save_controls(impl);
}

// Applies the volumes at once and saves them for the launcher, which otherwise starts the game with its own again.
void apply_volumes(Frontend::Impl &impl, Runtime &rt) {
    rt.set_volumes(impl.music_volume, impl.sfx_volume);
    save_controls(impl);
}

// Shows the menu's main view again.
void show_main(Frontend::Impl &impl) { impl.menu.set(menu_main(impl)); }

// Builds the view shown again (its hints follow the keyboard or the controller).
void refresh_menu(Frontend::Impl &impl) {
    if (impl.menu_confirming_quit) impl.menu.set(menu_confirm_quit(impl));
    else impl.menu.set(menu_main(impl));
}

// Gives the game another room ("" for the public halls) and says when it applies.
void change_room(Frontend::Impl &impl, Runtime &rt, const std::string &room) {
    impl.room = room;
    if (!room.empty()) impl.last_room = room;
    rt.set_adhoc_room(room);
    const std::string where = room.empty() ? "the public halls" : "the halls of room " + format_adhoc_room_code(room);
    impl.room_note = rt.adhoc_in_hall() ? "You are in a hall now: you see " + where + " once you leave it and enter again."
                                        : "Next time you enter the Gathering Hall you see " + where + ".";
    apply_bindings(impl);
    refresh_menu(impl);
}

// Reads the launcher's friends file again when it changed (at most once a second). True when the list changed.
bool look_at_friends(Frontend::Impl &impl) {
    if (impl.friends_file.empty()) return false;
    const auto now = std::chrono::steady_clock::now();
    if (now - impl.friends_looked < std::chrono::seconds(1)) return false;
    impl.friends_looked = now;
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(impl.friends_file, ec);
    if (ec || time == impl.friends_time) return false;
    impl.friends_time = time;
    impl.friends = read_friends(impl.friends_file);
    return true;
}

// Looks at the hall the game is in (at most once a second). True when who is there changed.
bool look_at_hall(Frontend::Impl &impl, Runtime &rt) {
    const auto now = std::chrono::steady_clock::now();
    if (now - impl.hall_looked < std::chrono::seconds(1)) return false;
    impl.hall_looked = now;
    Runtime::AdhocHall hall = rt.adhoc_hall();
    if (hall.in == impl.hall.in && hall.room == impl.hall.room && hall.players == impl.hall.players) return false;
    impl.hall = std::move(hall);
    return true;
}

// Gives the game another ad hoc server and says when it applies.
void change_server(Frontend::Impl &impl, Runtime &rt, const std::string &host) {
    impl.server = host;
    rt.set_adhoc_server(host);
    impl.network_status = rt.adhoc_network_status();
    const std::string name = server_name(host);
    impl.room_note = rt.adhoc_server_pending() ? "You are in a hall or a quest now: you move to " + name + " once you leave it."
                                               : "Next time you enter the Gathering Hall you meet the players on " + name + ".";
    apply_bindings(impl);
}

// A friend's row in the Online tab: Join their room (or their invite), Invite them to the player's, or put an invite away.
void friend_pressed(Frontend::Impl &impl, Runtime &rt, std::size_t index, const std::string &action) {
    if (index >= impl.friends.size()) return;
    const Frontend::Impl::Friend f = impl.friends[index];
    const std::string name = f.name.empty() ? "your friend" : f.name;
    if (action == "Join") {
        if (f.invite) friend_action(impl.friend_actions_file, "dismiss", f.key);
        if (f.server != impl.server) change_server(impl, rt, f.server);
        const std::string server_note = impl.room_note;
        const std::string room = room_key(f.server, f.room);
        if (!f.room.empty() && !impl.friend_rooms.contains(room)) impl.friend_rooms[room] = f.name.empty() ? "Your friend" : f.name;
        change_room(impl, rt, f.room);
        if (rt.adhoc_server_pending()) impl.room_note = server_note;
        impl.room_note = "Joining " + name + ". " + impl.room_note;
        std::erase_if(impl.friends, [&](const Frontend::Impl::Friend &x) { return x.invite && x.key == f.key; });
    } else if (action == "Invite") {
        friend_action(impl.friend_actions_file, "invite", f.key);
        impl.room_note = "Invite sent to " + name + ".";
    } else if (action == "Not now") {
        friend_action(impl.friend_actions_file, "dismiss", f.key);
        std::erase_if(impl.friends, [&](const Frontend::Impl::Friend &x) { return x.invite && x.key == f.key; });
    }
    refresh_menu(impl);
}

void set_code_typing(Frontend::Impl &impl, bool on) {
    if (impl.code_typing == on && !impl.code_keyboard) return;
    impl.code_typing = on;
    impl.code_keyboard = false;
    impl.host.set_text_input(on);
    refresh_menu(impl);
}

// The on-screen keyboard under the code field, for a controller; the keyboard types meanwhile too.
void set_code_keyboard(Frontend::Impl &impl, bool on) {
    impl.code_keyboard = on;
    impl.code_typing = false;
    impl.host.set_text_input(on);
    refresh_menu(impl);
}

// Joins the room whose code was typed or picked.
void join_typed_room(Frontend::Impl &impl, Runtime &rt) {
    const std::string code = adhoc_room_code(impl.code_typed);
    impl.code_typing = false;
    impl.code_keyboard = false;
    impl.host.set_text_input(false);
    if (code.empty()) {
        impl.room_note = "That is not a room code: 8 letters and digits, like K7QF-29XM.";
        refresh_menu(impl);
        return;
    }
    impl.code_typed.clear();
    change_room(impl, rt, code);
}

// One more character of a code: the dash comes by itself after four.
void type_code_char(std::string &typed, char c) {
    if (typed.size() >= 9) return;
    if (c != '-' && typed.size() == 4 && typed.find('-') == std::string::npos) typed.push_back('-');
    typed.push_back(c);
}

// One character less, and the dash with it.
void erase_code_char(std::string &typed) {
    if (!typed.empty()) typed.pop_back();
    if (!typed.empty() && typed.back() == '-') typed.pop_back();
}

void end_capture(Frontend::Impl &impl) {
    if (impl.capture_id == 0) return;
    impl.capture_id = 0;
    impl.host.set_capture(false);
    refresh_menu(impl);
}

// Gives `value` to `action`. No other action keeps it: one that had it takes what this one had. A pad button may hold
// several sources ("left_shoulder+left_trigger"): the new one is taken out of those lists.
template <typename Bindings, typename Lookup>
void assign_binding(Bindings &bindings, Lookup binding_of, std::string_view action, const std::string &value, bool pad) {
    std::string *slot = binding_of(bindings, action);
    if (slot == nullptr) return;
    const std::string previous = *slot;
    if (!value.empty()) {
        const std::size_t count = pad ? kPadButtons : host::kKeyActions.size();
        for (std::size_t i = 0; i < count; ++i) {
            std::string *other = binding_of(bindings, pad ? host::kPadActions[i] : host::kKeyActions[i]);
            if (other == nullptr || other == slot) continue;
            if (!pad) {
                if (*other == value) *other = previous;
                continue;
            }
            std::string rest;
            bool found = false;
            std::size_t start = 0;
            while (start <= other->size()) {
                const std::size_t plus = other->find('+', start);
                const std::string part = other->substr(start, plus == std::string::npos ? std::string::npos : plus - start);
                if (part == value) found = true;
                else if (!part.empty()) rest += (rest.empty() ? "" : "+") + part;
                if (plus == std::string::npos) break;
                start = plus + 1;
            }
            if (found) *other = rest.empty() ? previous : rest;
        }
    }
    *slot = value;
}

// What the player pressed while a Controls row waited for it.
void handle_capture(Frontend::Impl &impl) {
    const bool pad_row = impl.capture_id >= kPadBase;
    const std::size_t index = static_cast<std::size_t>(impl.capture_id - (pad_row ? kPadBase : kKeyBase));
    for (const host::CapturedInput &c : impl.host.take_captured()) {
        const bool clear = !c.pad && (c.name == "Backspace" || c.name == "Delete");
        if (!c.pad && (c.name == "Escape" || (pad_row && c.name.starts_with("Mouse")))) { // or a click elsewhere
            end_capture(impl);
            return;
        }
        if (c.pad != pad_row && !clear) continue; // a keyboard row takes a key, a controller row a button
        if (!c.pad && c.name == "F11") continue; // the game keeps it for fullscreen
        const std::string value = clear ? std::string() : c.name;
        if (pad_row) {
            assign_binding(impl.pad, [](host::PadBindings &b, std::string_view a) { return host::pad_binding(b, a); }, host::kPadActions[index], value, true);
        } else {
            assign_binding(impl.keys, [](host::KeyBindings &b, std::string_view a) { return host::key_binding(b, a); }, host::kKeyActions[index], value, false);
        }
        apply_bindings(impl);
        end_capture(impl);
        return;
    }
}

// The advanced controls the player changed in the menu: they work from now on, and the launcher keeps them.
void apply_actions(Frontend::Impl &impl) {
    if (!impl.action_menu.take_change()) return;
    impl.actions.bind(impl.host, impl.action_menu.map());
    if (const auto camera = impl.action_menu.take_camera()) { // the layout has the mouse on the camera
        for (Frontend::GameOption &o : impl.game_options) {
            const int wanted = o.setting == "analogCamera" ? camera->analog : o.setting == "mouseCamera" ? camera->mouse : o.value;
            if (wanted == o.value) continue;
            o.value = wanted;
            if (o.changed) o.changed(wanted);
        }
    }
    save_controls(impl);
}

// Starts a frame pacing measurement (frame_pacing_capture.hpp) of the next 10 seconds, labelled with the settings.
void start_frame_pacing(Frontend::Impl &impl) {
    std::string &label = impl.capture_settings;
    const std::string filter = ", filter " + std::string(texture_filter_name(impl.live.texture_filter.load()));
    if (impl.vulkan) { // the other settings are OpenGL's so far
        label = "Vulkan, " + std::to_string(impl.render_scale) + "x" + filter + (impl.live.smaa ? ", SMAA on" : ", SMAA off");
    } else {
        label = std::to_string(impl.target_fps) + " fps target, " + std::to_string(impl.render_scale) + "x";
        if (impl.shadows_offered) {
            constexpr const char *quality[] = {"low", "medium", "high"};
            label += ", shadows ";
            label += impl.live.shadow ? quality[std::clamp(impl.live.shadow_quality.load(), 0, 2)] : "off";
            if (impl.live.shadow && impl.live.shadow_whole_map) label += " (whole map)";
        }
        if (!impl.live.texture_pack_folder.empty()) label += impl.live.texture_pack ? ", pack on" : ", pack off";
        label += filter;
        label += impl.live.smaa ? ", SMAA on" : ", SMAA off";
    }
    label += impl.live.widescreen ? ", widescreen on" : ", widescreen off";
    impl.live.frame_pacing.start(FramePacingCapture::Clock::now());
}

// What the menu reported (a key, a click, a drag). False once the menu should close.
bool menu_handle(Frontend::Impl &impl, Runtime &rt, const overlay::Menu::Event &e) {
    if (host::ActionMenu::owns(e.id) && (e.kind == overlay::Menu::Event::Kind::Activated || e.kind == overlay::Menu::Event::Kind::Changed)) {
        impl.action_menu.handle(e, camera_options(impl));
        impl.host.set_text_input(impl.action_menu.typing());
        apply_actions(impl);
        refresh_menu(impl);
        return true;
    }
    switch (e.kind) {
    case overlay::Menu::Event::Kind::Back:
        if (impl.code_typing || impl.code_keyboard) {
            set_code_typing(impl, false);
            return true;
        }
        if (impl.menu_confirming_quit) {
            impl.menu_confirming_quit = false;
            show_main(impl);
            return true;
        }
        return false;
    case overlay::Menu::Event::Kind::Activated:
        switch (e.id) {
        case kResume: return false;
        case kMeasureFramePacing:
            start_frame_pacing(impl);
            return false;
        case kCopyFramePacing: {
            if (!impl.last_capture) return true;
            std::string report = "MHForever frame pacing\n";
            if (impl.previous_capture) report += "Previous: " + impl.previous_capture->summary() + "\n";
            report += "Latest: " + impl.last_capture->summary();
            impl.capture_copied_csv = false;
            impl.capture_copy_note = impl.host.set_clipboard_text(report) ? "Copied." : "Clipboard unavailable.";
            refresh_menu(impl);
            return true;
        }
        case kCopyFramePacingCsv: {
            if (!impl.last_capture) return true;
            std::ostringstream report;
            report.imbue(std::locale::classic());
            report << std::setprecision(10);
            FramePacingReport::write_csv_header(report);
            if (impl.previous_capture) {
                impl.previous_capture->write_csv_row(report, "previous", MHF_PACING_VERSION, MHF_PACING_REVISION);
            }
            impl.last_capture->write_csv_row(report, "latest", MHF_PACING_VERSION, MHF_PACING_REVISION);
            impl.capture_copied_csv = true;
            impl.capture_copy_note = impl.host.set_clipboard_text(report.str()) ? "Diagnostics copied." : "Clipboard unavailable.";
            refresh_menu(impl);
            return true;
        }
#if defined(__ANDROID__)
        case kTouchEdit: // the menu closes, and the app shows its editor over the game (TouchEditor.java)
            g_android_touch_edit = true;
            return false;
#endif
        case kChatWrite: // the menu closes, and the player writes over the game
            impl.chat_requested = true;
            return false;
        case kSongMove: // the menu closes, and the songs are moved over the game
            impl.song_placing_requested = impl.songs_seen.has_value() && impl.gpu_state == 1;
            return false;
        case kQuit:
            impl.menu_confirming_quit = true;
            impl.menu.set(menu_confirm_quit(impl));
            return true;
        case kQuitNo:
            impl.menu_confirming_quit = false;
            show_main(impl);
            return true;
        case kQuitYes:
            rt.exit_program_from_host(0);
            return false;
        case kRestoreKeys:
            impl.keys = host::KeyBindings{};
            apply_bindings(impl);
            refresh_menu(impl);
            return true;
        case kRestorePad:
            impl.pad = host::PadBindings{};
            apply_bindings(impl);
            refresh_menu(impl);
            return true;
        case kFriendsMore:
            impl.friends_expanded = !impl.friends_expanded;
            refresh_menu(impl);
            return true;
        case kRoomCode:
            if (e.action == 1) { // New code, or Leave someone's room: a private room of the player's own
                const std::optional<std::string> owner = room_owner(impl);
                const std::string left = !owner || owner->empty() ? std::string() : *owner + "'s room";
                const std::string fresh = new_adhoc_room_code();
                impl.own_rooms.insert(fresh);
                change_room(impl, rt, fresh);
                if (!left.empty()) impl.room_note = "You left " + left + ". This room is yours: only those you give its code to come in.";
                refresh_menu(impl);
            } else {
                impl.host.set_clipboard_text(format_adhoc_room_code(impl.room));
                impl.room_note = "Copied " + format_adhoc_room_code(impl.room) + ". Send it to your friends.";
                refresh_menu(impl);
            }
            return true;
        case kJoinRoom:
            if (e.action == 0) { // Paste
                const std::string clip = impl.host.clipboard_text();
                const std::string code = adhoc_room_code(clip);
                impl.code_typed = code.empty() ? clip.substr(0, 9) : format_adhoc_room_code(code);
                if (code.empty()) impl.room_note = "The clipboard holds no room code (8 letters and digits, like K7QF-29XM).";
                refresh_menu(impl);
            } else if (e.action == 1) {
                join_typed_room(impl, rt);
            } else if (impl.menu_pad_used && !impl.menu.view().pointer) { // the field, with a controller: a keyboard pops up
                set_code_keyboard(impl, !impl.code_keyboard);
            } else { // with the keyboard or the mouse: type into it
                set_code_typing(impl, !impl.code_typing);
            }
            return true;
        default:
            if (e.id >= kFriendBase && e.id < kFriendBase + 1000 && e.action >= 0) {
                const auto &rows = impl.menu.view().items();
                const auto row = std::find_if(rows.begin(), rows.end(), [&](const overlay::MenuItem &m) { return m.id == e.id; });
                if (row != rows.end() && e.action < static_cast<int>(row->actions.size())) {
                    friend_pressed(impl, rt, static_cast<std::size_t>(e.id - kFriendBase), row->actions[static_cast<std::size_t>(e.action)]);
                }
            } else if (e.id >= kKeyBase && e.id < kPadBase + static_cast<int>(kPadButtons)) { // a Controls row: wait for the new key or button
                const bool same = impl.capture_id == e.id;
                impl.capture_id = same ? 0 : e.id;
                impl.host.set_capture(!same);
                refresh_menu(impl);
            }
            return true;
        }
    case overlay::Menu::Event::Kind::Key: // the on-screen keyboard of the code field
        if (e.value == kCodeJoin) {
            join_typed_room(impl, rt);
            return true;
        }
        if (e.value == kCodeDelete) erase_code_char(impl.code_typed);
        else if (e.value >= 0 && e.value < kCodeDelete) type_code_char(impl.code_typed, kCodeAlphabet[static_cast<std::size_t>(e.value)]);
        refresh_menu(impl);
        return true;
    case overlay::Menu::Event::Kind::Changed:
        if (e.id >= kGameOptionBase && e.id < kGameOptionBase + static_cast<int>(impl.game_options.size())) {
            Frontend::GameOption &o = impl.game_options[static_cast<std::size_t>(e.id - kGameOptionBase)];
            o.value = !o.choices.empty() ? o.choice_value(e.value)
                      : o.slider         ? std::clamp(e.value, o.min, o.max)
                                         : (e.value != 0 ? 1 : 0);
            o.touched = true;
            if (o.changed) o.changed(o.value);
            save_controls(impl); // the launcher keeps it for the next time
            refresh_menu(impl); // the page shows the new value, and the rows shown with this one come and go
            return true;
        }
        switch (e.id) {
        case kMusic:impl.music_volume = e.value; apply_volumes(impl, rt); break;
        case kSfx: impl.sfx_volume = e.value; apply_volumes(impl, rt); break;
        case kFullscreen: impl.host.toggle_fullscreen(); break;
        case kTextureFilter:
            if (e.value >= 0 && e.value <= 2) {
                impl.live.texture_filter = static_cast<TextureFilter>(e.value);
                impl.texture_filter_changed = true;
                save_controls(impl);
            }
            break;
        case kSmaa:
            impl.live.smaa = e.value != 0;
            impl.smaa_known = true;
            save_controls(impl);
            break;
        case kFpsCounter:
            impl.live.fps_counter = e.value != 0;
            save_controls(impl);
            break;
        case kTexturePack:
            impl.live.texture_pack = e.value != 0;
            refresh_menu(impl); // its mipmaps and anisotropic filtering show with it
            break;
        case kPackMipmaps:
            impl.live.texture_pack_mipmaps = e.value != 0;
            impl.pack_filter_changed = true;
            save_controls(impl); // the launcher keeps it for the next time
            break;
        case kAnisotropy:
            if (e.value >= 0 && e.value < static_cast<int>(std::size(kAnisotropyLevels))) {
                impl.live.texture_pack_anisotropy = kAnisotropyLevels[e.value];
                impl.pack_filter_changed = true;
                save_controls(impl);
            }
            break;
        case kShadow:
            impl.live.shadow = e.value != 0;
            impl.shadows_known = true;
            save_controls(impl); // the launcher keeps them for the next time
            refresh_menu(impl); // the settings under it appear or go
            break;
        case kShadowStrength:
            impl.live.shadow_strength = static_cast<float>(std::clamp(e.value, 0, 100)) / 100.0f;
            impl.shadows_known = true;
            save_controls(impl);
            break;
        case kShadowWholeMap:
            impl.live.shadow_whole_map = e.value != 0;
            impl.shadows_known = true;
            save_controls(impl);
            break;
        case kShadowQuality:
            impl.live.shadow_quality = std::clamp(e.value, 0, 2);
            impl.shadows_known = true;
            save_controls(impl);
            break;
        case kWidescreen:
            impl.live.widescreen = e.value != 0;
            impl.widescreen_known = true;
            save_controls(impl); // the launcher keeps it for the next time
            break;
        case kHudSize:
            if (e.value >= 0 && e.value < static_cast<int>(std::size(kHudSizes))) {
                impl.live.hud_size = kHudSizes[e.value];
                impl.hud_size_changed = true;
                save_controls(impl); // the launcher keeps the size for the next time
            }
            break;
        case kSongsOn:
            impl.songs_on = e.value != 0;
            save_controls(impl);
            refresh_menu(impl); // the place and "Move them anywhere" show with the songs
            break;
        case kSongPlace:
            if (e.value >= 0 && e.value < static_cast<int>(overlay::kSongPlaceNames.size())) {
                impl.song_spot = overlay::SongSpot{static_cast<overlay::SongPlace>(e.value)};
                save_controls(impl); // the launcher keeps the place for the next time
            }
            break;
        case kScale:
            impl.render_scale = e.value + 1;
            impl.live.scale = impl.render_scale; // the drawing thread applies it at the next picture
            refresh_menu(impl);                  // the size shown beside the label follows
            break;
        case kServer:
            if (e.value >= 0 && e.value < static_cast<int>(std::size(kServers))) {
                change_server(impl, rt, std::string(kServers[static_cast<std::size_t>(e.value)].host));
                if (!impl.room.empty()) impl.room_note += " Your friends have to choose " + server_name(impl.server) + " too.";
                refresh_menu(impl);
            }
            break;
        case kHalls:
            if (e.value == 0) change_room(impl, rt, "");
            else if (!impl.last_room.empty()) change_room(impl, rt, impl.last_room);
            else {
                const std::string fresh = new_adhoc_room_code();
                impl.own_rooms.insert(fresh);
                change_room(impl, rt, fresh);
            }
            break;
        case kPadStick:
            impl.pad.stick = std::string(kStickChoices[std::clamp(e.value, 0, static_cast<int>(std::size(kStickChoices)) - 1)]);
            apply_bindings(impl);
            refresh_menu(impl);
            break;
        case kFps:
            impl.target_fps = kFpsChoices[std::clamp(e.value, 0, static_cast<int>(std::size(kFpsChoices)) - 1)];
            impl.live.fps = impl.target_fps;
            break;
        default: break;
        }
        refresh_menu(impl); // a page shows the settings as they were when it was made: it is made again with the new value
        return true;
    case overlay::Menu::Event::Kind::None: break;
    }
    return true;
}

bool menu_press(Frontend::Impl &impl, Runtime &rt, overlay::Menu::Key key) { return menu_handle(impl, rt, impl.menu.press(key)); }

// A position over the window (fractions) as a point of the menu's 480x272 canvas, which sits letterboxed in the window.
void menu_point(const host::SdlHost::WindowRect &window, float nx, float ny, float &x, float &y) {
    const float picture = 480.0f / 272.0f;
    const float aspect = window.height > 0 ? static_cast<float>(window.width) / static_cast<float>(window.height) : picture;
    float fw = 1.0f, fh = 1.0f;
    if (aspect > picture) fw = picture / aspect;
    else fh = aspect / picture;
    x = (nx - (1.0f - fw) * 0.5f) / fw * 480.0f;
    y = (ny - (1.0f - fh) * 0.5f) / fh * 272.0f;
}

void menu_pad_keys(MenuPad &state, const host::GamepadState &g, std::uint64_t now_ms, std::vector<overlay::Menu::Key> &out) {
    using Key = overlay::Menu::Key;
    const bool dir[4] = {g.up || g.left_y < -0.6f, g.down || g.left_y > 0.6f, g.left || g.left_x < -0.6f, g.right || g.left_x > 0.6f};
    bool *held[4] = {&state.up, &state.down, &state.left, &state.right};
    const Key keys[4] = {Key::Up, Key::Down, Key::Left, Key::Right};
    for (int i = 0; i < 4; ++i) {
        if (dir[i] && !*held[i]) {
            out.push_back(keys[i]);
            state.repeat_at_ms[i] = now_ms + 350;
        } else if (dir[i] && now_ms >= state.repeat_at_ms[i]) {
            out.push_back(keys[i]);
            state.repeat_at_ms[i] = now_ms + 70;
        }
        *held[i] = dir[i];
    }
    if (g.south && !state.accept) out.push_back(Key::Accept);
    if ((g.east || g.start || g.guide) && !state.back) out.push_back(Key::Back);
    if (g.left_shoulder && !state.prev) out.push_back(Key::PrevTab);
    if (g.right_shoulder && !state.next) out.push_back(Key::NextTab);
    state.accept = g.south;
    state.back = g.east || g.start || g.guide;
    state.prev = g.left_shoulder;
    state.next = g.right_shoulder;
}

// The in-game menu pauses the game, except online: there it runs on behind the menu, without input, so that the other
// players of an ad hoc session keep hearing from this one (a paused PSP drops out of the quest). `open_menu` puts it up,
// `step_menu` runs on every poll of the emulation thread, or from `pause_behind_menu`, until the player goes back to the
// game or quits, and `close_menu` takes it down. The menu is drawn as an overlay over the game.
void open_menu(Frontend::Impl &impl, Runtime &rt) {
    if (!impl.capture_settings.empty()) {
        impl.capture_copy_note.clear();
        const auto result = impl.live.frame_pacing.finish();
        impl.capture_too_short = !result.has_value();
        if (result) {
            impl.previous_capture = std::move(impl.last_capture);
            impl.last_capture = FramePacingReport{impl.capture_settings, *result};
        }
        impl.capture_settings.clear();
    }
    if (impl.font_directory.empty()) impl.font_directory = rt.options().font_directory;
    if (!impl.dialog_thread.joinable() && impl.gpu_state == 1) impl.dialog_thread = std::thread([&impl] { impl.dialog_worker(); });
    impl.menu_confirming_quit = false;
    impl.action_menu.open(impl.actions.look());
    impl.online = !rt.options().adhoc_server.empty();
    impl.net_up = impl.online && rt.adhoc_in_use();
    impl.server = rt.adhoc_server();
    impl.network_status = rt.adhoc_network_status();
    impl.code_keyboard = false;
    impl.code_typing = false;
    if (impl.online) {
        impl.room = rt.adhoc_room();
        if (!impl.room.empty()) impl.last_room = impl.room;
        impl.room_known = true;
        impl.room_note.clear();
    }
    impl.friends_looked = {};
    look_at_friends(impl);
    impl.nickname = rt.options().adhoc_nickname;
    impl.hall_looked = {};
    if (impl.online) look_at_hall(impl, rt);
    if (!impl.menu_layouter) impl.menu_layouter = std::make_unique<overlay::MenuRenderer>(impl.font_directory);
    impl.menu.measure_with(impl.menu_layouter.get());
    add_mod_options(impl, rt);
    impl.menu.set(menu_main(impl));
    impl.menu_open = true;
    {
        std::lock_guard lock(impl.overlay.mutex);
        impl.overlay.continuous = impl.gpu_state == 1;
    }
    // The drawing thread may be asleep with nothing to wait for: it has to see the menu to start drawing it.
    if (impl.gpu_state == 1) wake_gpu_backend(rt);
    (void)impl.host.take_key_events();
    impl.host.set_text_input(false);
    impl.host.set_mouse_events(true);
    impl.host.show_cursor(true);
    impl.menu_started = std::chrono::steady_clock::now();
    impl.menu_layout_version = ~0ull;
    impl.menu_shown_version = ~0ull;
    impl.menu_dragging = -1;
    impl.menu_pointer_row = -1;
    impl.menu_finger = {};
    impl.menu_pad = MenuPad{};
    impl.menu_pad.accept = impl.menu_pad.back = impl.menu_pad.prev = impl.menu_pad.next = true; // what is held now must not act in the menu
}

void close_menu(Frontend::Impl &impl) {
    impl.host.set_mouse_events(false);
    impl.host.set_text_input(false);
    impl.code_typing = false;
    impl.code_keyboard = false;
    impl.capture_id = 0;
    impl.host.set_capture(false);
    impl.action_menu.cancel(impl.host);
    impl.menu.let_go();
    impl.game_hint_input_latched = impl.host.input().east;
    impl.menu_open = false;
    {
        std::lock_guard lock(impl.overlay.mutex);
        impl.overlay.continuous = false;
        impl.overlay.visible = false;
        impl.overlay.pixels.clear();
        impl.overlay.width = 0;
        impl.overlay_owner = Frontend::Impl::OverlayOwner::none;
        ++impl.overlay.generation;
    }
    {
        std::lock_guard lock(impl.dialog_mutex);
        impl.menu_pending.reset();
    }
    impl.soft_menu.clear();
    impl.dialog_version = ~0ull; // a system dialog the game opened meanwhile is drawn now
    impl.menu_requested = false;
    impl.guide_down = true; // the guide button that closed the menu is still down: it must not reopen it
}

// Moving the hunting horn's songs (the in-game menu's "Move the songs anywhere"): the game runs on without input, the card
// shows where it is, and the mouse drags it, the arrows and the D-pad nudge it; Enter or A keeps the spot (a place of
// the player's own, saved for the launcher), Esc or B leaves it where it was.
void start_song_placing(Frontend::Impl &impl) {
    impl.song_placing_requested = false;
    if (!impl.songs_seen || !impl.song_spot) return;
    if (!impl.menu_layouter) impl.menu_layouter = std::make_unique<overlay::MenuRenderer>(impl.font_directory);
    const auto [w, h] = impl.menu_layouter->song_panel_size(*impl.songs_seen);
    const SongAnchor a = song_anchor(*impl.song_spot, impl.live.hud_size.load());
    impl.song_x = std::clamp(a.x - w * a.ax, 1.0f, 479.0f - w);
    impl.song_y = std::clamp(a.y - h * a.ay, 1.0f, 271.0f - h);
    impl.song_placing = true;
    impl.song_dragging = false;
    impl.song_pad = MenuPad{};
    impl.song_pad.accept = impl.song_pad.back = true; // the button that chose it in the menu is still down
    impl.song_placing_started = std::chrono::steady_clock::now();
    (void)impl.host.take_key_events();
    (void)impl.host.take_mouse_events();
    impl.host.set_mouse_events(true);
    impl.host.show_cursor(true);
}

void step_song_placing(Frontend::Impl &impl) {
    using Key = overlay::Menu::Key;
    std::vector<Key> keys;
    for (const auto &k : impl.host.take_key_events()) {
        using K = host::KeyEvent::Kind;
        switch (k.kind) {
        case K::Up: keys.push_back(Key::Up); break;
        case K::Down: keys.push_back(Key::Down); break;
        case K::Left: keys.push_back(Key::Left); break;
        case K::Right: keys.push_back(Key::Right); break;
        case K::Enter: keys.push_back(Key::Accept); break;
        case K::Escape:
        case K::Backspace: keys.push_back(Key::Back); break;
        default: break;
        }
    }
    const auto since = std::chrono::steady_clock::now() - impl.song_placing_started;
    menu_pad_keys(impl.song_pad, impl.host.controllers(), static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(since).count()), keys);
    const auto [w, h] = impl.menu_layouter->song_panel_size(*impl.songs_seen);
    bool keep = false, cancel = false;
    for (const Key key : keys) {
        constexpr float kStep = 2.0f;
        switch (key) {
        case Key::Up: impl.song_y -= kStep; break;
        case Key::Down: impl.song_y += kStep; break;
        case Key::Left: impl.song_x -= kStep; break;
        case Key::Right: impl.song_x += kStep; break;
        case Key::Accept: keep = true; break;
        case Key::Back: cancel = true; break;
        default: break;
        }
    }
    const host::SdlHost::WindowRect window = impl.host.window_rect();
    for (const auto &m : impl.host.take_mouse_events()) {
        float x = 0.0f, y = 0.0f;
        menu_point(window, m.x, m.y, x, y);
        if (m.kind == host::MouseEvent::Kind::Down) {
            impl.song_dragging = x >= impl.song_x && x <= impl.song_x + w && y >= impl.song_y && y <= impl.song_y + h;
            impl.song_grip_x = x - impl.song_x;
            impl.song_grip_y = y - impl.song_y;
        } else if (m.kind == host::MouseEvent::Kind::Move && impl.song_dragging) {
            impl.song_x = x - impl.song_grip_x;
            impl.song_y = y - impl.song_grip_y;
        } else if (m.kind == host::MouseEvent::Kind::Up) {
            impl.song_dragging = false;
        }
    }
    impl.song_x = std::clamp(impl.song_x, 1.0f, 479.0f - w);
    impl.song_y = std::clamp(impl.song_y, 1.0f, 271.0f - h);
    if (!keep && !cancel) return;
    if (keep) {
        impl.song_spot = overlay::SongSpot{overlay::SongPlace::custom, static_cast<int>(std::lround(impl.song_x)), static_cast<int>(std::lround(impl.song_y))};
        save_controls(impl); // the launcher keeps the spot for the next time
    }
    impl.song_placing = false;
    impl.song_dragging = false;
    impl.host.set_mouse_events(false);
    impl.guide_down = true; // a button that ended it must not open the menu
}

// One poll with the menu open: its keys, the gamepad and the mouse, then its picture when it changed. False once the
// menu has closed.
bool step_menu(Frontend::Impl &impl, Runtime &rt) {
    using Key = overlay::Menu::Key;
    bool open = true;
    const bool friends_changed = look_at_friends(impl);
    const bool hall_changed = impl.online && look_at_hall(impl, rt);
    if ((friends_changed || hall_changed || impl.chat_came) && impl.capture_id == 0 && !impl.action_menu.capturing()) refresh_menu(impl); // who is online and in the hall, as it changes
    const bool binding = impl.action_menu.capturing(); // or a new binding of an action
    const bool capturing = impl.capture_id != 0 || binding; // a Controls row waits for a key or a button: nothing else acts
    std::vector<Key> keys;
    bool typed = false;
    for (const auto &k : impl.host.take_key_events()) {
        if (capturing) continue;
        using K = host::KeyEvent::Kind;
        if (impl.code_typing || impl.code_keyboard) { // typing a room code: the keyboard writes, Enter joins, Esc stops
            if (k.kind == K::Text) {
                for (const char raw : k.text) {
                    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
                    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') type_code_char(impl.code_typed, c);
                }
                typed = true;
            } else if (k.kind == K::Backspace) {
                erase_code_char(impl.code_typed);
                typed = true;
            } else if (k.kind == K::Enter) {
                join_typed_room(impl, rt);
            } else if (k.kind == K::Escape) {
                set_code_typing(impl, false);
            }
            continue;
        }
        if (impl.action_menu.typing()) { // the search on the Controls page
            typed = impl.action_menu.type(k) || typed;
            if (!impl.action_menu.typing()) impl.host.set_text_input(false);
            continue;
        }
        switch (k.kind) {
        case K::Up: keys.push_back(Key::Up); break;
        case K::Down: keys.push_back(Key::Down); break;
        case K::Left: keys.push_back(Key::Left); break;
        case K::Right: keys.push_back(Key::Right); break;
        case K::Enter: keys.push_back(Key::Accept); break;
        case K::Escape:
        case K::Backspace: keys.push_back(Key::Back); break;
        case K::PrevTab: keys.push_back(Key::PrevTab); break;
        case K::NextTab: keys.push_back(Key::NextTab); break;
        case K::Text:
        case K::Chat:
        case K::Wishlist: break;
        }
    }
    if (typed) refresh_menu(impl);
    const std::size_t from_keyboard = keys.size();
    const auto since = std::chrono::steady_clock::now() - impl.menu_started;
    MenuPad &pad_state = impl.menu_pad;
    if (capturing) {
        if (!binding) {
            handle_capture(impl);
            if (impl.capture_id == 0) (void)impl.host.take_mouse_events(); // the click that was bound does nothing else
        } else if (impl.action_menu.capture(impl.host)) {
            apply_actions(impl);
            refresh_menu(impl);
        }
        // What is held when the capture ends (the button just assigned) must not act in the menu.
        if (impl.capture_id == 0 && !impl.action_menu.capturing()) pad_state.accept = pad_state.back = pad_state.prev = pad_state.next = pad_state.up = pad_state.down = pad_state.left = pad_state.right = true;
    } else {
        menu_pad_keys(pad_state, impl.host.controllers(), static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(since).count()), keys);
    }
    if (!keys.empty()) { // the hints and the way to type a code follow the last thing used
        const bool pad = keys.size() > from_keyboard;
        if (pad != impl.menu_pad_used) {
            impl.menu_pad_used = pad;
            refresh_menu(impl);
        }
    }
    for (const Key key : keys) {
        if (!menu_press(impl, rt, key)) {
            open = false;
            break;
        }
    }
    // The mouse: hover selects, a click acts, a held button drags a slider, the wheel moves a slider or the selection.
    const auto mouse = impl.host.take_mouse_events();
    constexpr float kFlingStop = 12.0f; // canvas units a second: slower than this the rows have stopped
    float dragged = 0.0f;               // how far a finger has dragged the rows since the last poll
    if (open && !mouse.empty()) {
        overlay::MenuLayout &layout = impl.menu_layout;
        if (impl.menu.view().version != impl.menu_layout_version) {
            layout = impl.menu_layouter->layout(impl.menu.view());
            impl.menu_layout_version = impl.menu.view().version;
            impl.menu.sync_scroll(layout.scroll);
        }
        const host::SdlHost::WindowRect window = impl.host.window_rect();
        for (const auto &m : mouse) {
            float x = 0.0f, y = 0.0f;
            menu_point(window, m.x, m.y, x, y);
            if (impl.menu.view().page() != nullptr && impl.menu.view().version != impl.menu_layout_version) { // it moves as it is used
                layout = impl.menu_layouter->layout(impl.menu.view());
                impl.menu_layout_version = impl.menu.view().version;
            }
            using Hit = overlay::MenuLayout::Hit;
            Hit hit = layout.hit(x, y);
            auto kind = m.kind;
            auto &finger = impl.menu_finger;
            if (m.touch && m.kind == host::MouseEvent::Kind::Down && !((hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Spot) && hit.on_bar)) {
                const bool moving = std::fabs(finger.speed) > kFlingStop;
                finger = {}; // a slider's track takes the finger at once, as the mouse: it drags it
                finger.down = true;
                finger.y = y;
                finger.hit = moving ? Hit{} : hit; // a finger that stops the rows taps nothing
                finger.at = std::chrono::steady_clock::now();
                continue;
            }
            if (m.touch && finger.down && m.kind == host::MouseEvent::Kind::Move) {
                // Up or down: the rows follow the finger, and lifting it no longer taps.
                constexpr float kStart = 8.0f;
                if (!finger.scrolling && std::fabs(y - finger.y) > kStart) {
                    finger.scrolling = true;
                    finger.y = y;
                    finger.at = std::chrono::steady_clock::now();
                }
                if (finger.scrolling) {
                    dragged += y - finger.y;
                    finger.y = y;
                }
                continue;
            }
            if (m.touch && finger.down && m.kind == host::MouseEvent::Kind::Up) {
                const Hit landed = finger.hit;
                finger.down = false;
                if (std::exchange(finger.scrolling, false)) { // held still before it left: the rows stay there
                    if (std::chrono::steady_clock::now() - finger.at > std::chrono::milliseconds(80)) finger.speed = 0.0f;
                    continue;
                }
                finger = {};
                hit = landed; // a tap clicks where it landed
                kind = host::MouseEvent::Kind::Down;
            }
            if (m.touch && kind == host::MouseEvent::Kind::Move && impl.menu_dragging < 0 && !impl.menu.dragging()) continue; // a finger does not hover
            if (kind == host::MouseEvent::Kind::Move) {
                impl.menu.set_pointer(true);
                impl.menu_pointer_row = hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option || hit.kind == Hit::Kind::Action ? hit.index : -1;
                if (hit.kind == Hit::Kind::Key) impl.menu.hover_key(hit.sub);
                if (impl.menu.dragging()) {
                    open = menu_handle(impl, rt, impl.menu.drag_spot(x, layout)) && open;
                } else if (impl.menu.view().page() != nullptr) {
                    impl.menu.hover_spot(hit.kind == Hit::Kind::Spot ? hit.index : -1, layout);
                } else if (impl.menu_dragging >= 0 && impl.menu_dragging < static_cast<int>(layout.bars.size())) {
                    const auto &bar = layout.bars[static_cast<std::size_t>(impl.menu_dragging)];
                    if (bar.w > 0) open = menu_handle(impl, rt, impl.menu.drag_slider(impl.menu_dragging, (x - bar.x) / bar.w)) && open;
                } else if (hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option) {
                    impl.menu.hover_row(hit.index);
                } else if (hit.kind == Hit::Kind::Action) {
                    impl.menu.hover_row(hit.index, hit.sub);
                }
            } else if (kind == host::MouseEvent::Kind::Down) {
                impl.menu.set_pointer(true);
                if (impl.capture_id != 0) { // a click elsewhere gives up the assignment
                    end_capture(impl);
                    continue;
                }
                const auto &rows = impl.menu.view().items();
                const bool on_field = hit.kind == Hit::Kind::Row && hit.index >= 0 && hit.index < static_cast<int>(rows.size()) &&
                                      rows[static_cast<std::size_t>(hit.index)].kind == overlay::MenuItem::Kind::Text;
                const bool on_keypad = hit.kind == Hit::Kind::Key || hit.kind == Hit::Kind::Keypad;
                if ((impl.code_typing || impl.code_keyboard) && !on_field && !on_keypad && hit.kind != Hit::Kind::Action) {
                    set_code_typing(impl, false); // a click elsewhere stops typing
                }
                switch (hit.kind) {
                case Hit::Kind::Key: open = menu_handle(impl, rt, impl.menu.click_key(hit.sub)) && open; break;
                case Hit::Kind::Keypad: break;
                case Hit::Kind::Spot: open = menu_handle(impl, rt, impl.menu.click_spot(hit, layout)) && open; break;
                case Hit::Kind::Resume:
                case Hit::Kind::Close: open = false; break;
                case Hit::Kind::Tab: impl.menu.click_tab(hit.index); break;
                case Hit::Kind::Option: open = menu_handle(impl, rt, impl.menu.click_option(hit.index, hit.sub)) && open; break;
                case Hit::Kind::Action: open = menu_handle(impl, rt, impl.menu.click_action(hit.index, hit.sub)) && open; break;
                case Hit::Kind::Row:
                    if (on_field && (impl.code_typing || impl.code_keyboard)) break; // already typing there
                    open = menu_handle(impl, rt, impl.menu.click_row(hit.index, hit.along, hit.on_bar)) && open;
                    if (hit.on_bar) impl.menu_dragging = hit.index;
                    break;
                case Hit::Kind::None: break;
                }
            } else if (kind == host::MouseEvent::Kind::Up) {
                impl.menu_dragging = -1;
                impl.menu.let_go();
            } else if (kind == host::MouseEvent::Kind::Wheel) {
                open = menu_handle(impl, rt, impl.menu.scroll(m.wheel, impl.menu_pointer_row, layout)) && open;
                layout = impl.menu_layouter->layout(impl.menu.view()); // the next notch scrolls from here
                impl.menu_layout_version = impl.menu.view().version;
            }
            if (!open) break;
        }
        impl.menu_layout_version = ~0ull; // the rows may have moved
    }
    // The rows follow the finger, then go on on their own for a moment after it leaves.
    if (auto &finger = impl.menu_finger; open && (dragged != 0.0f || (!finger.down && finger.speed != 0.0f))) {
        const auto now = std::chrono::steady_clock::now();
        const float seconds = std::clamp(std::chrono::duration<float>(now - finger.at).count(), 0.001f, 0.1f);
        finger.at = now;
        if (dragged != 0.0f) {
            finger.speed += (dragged / seconds - finger.speed) * 0.4f;
        } else {
            dragged = finger.speed * seconds;
            finger.speed *= std::exp(-3.5f * seconds);
        }
        const overlay::MenuLayout layout = impl.menu_layouter->layout(impl.menu.view());
        const bool moved = impl.menu.drag_rows(dragged, layout);
        if (!finger.down && (!moved || std::fabs(finger.speed) < kFlingStop)) finger.speed = 0.0f;
        impl.menu_layout_version = ~0ull;
    }
    // The menu is drawn at the size the window shows it (letterboxed to 480:272, in pixels), so it is never stretched:
    // stretched, its text blurs. A resized window draws it again.
    bool resized = false;
    {
        std::lock_guard lock(impl.dialog_mutex);
        const int was_w = impl.overlay_pixel_w, was_h = impl.overlay_pixel_h;
        shown_size(impl.host, impl.overlay_pixel_w, impl.overlay_pixel_h);
        resized = was_w != impl.overlay_pixel_w || was_h != impl.overlay_pixel_h;
    }
    if (const bool full = impl.host.window_rect().fullscreen; full != impl.menu_fullscreen) {
        impl.menu_fullscreen = full;
        if (!capturing) refresh_menu(impl);
    }
    if (open && (resized || impl.menu.view().version != impl.menu_shown_version)) {
        impl.menu_shown_version = impl.menu.view().version;
        if (impl.gpu_state == 1) {
            {
                std::lock_guard lock(impl.dialog_mutex);
                impl.menu_pending = impl.menu.view();
            }
            impl.dialog_cv.notify_one();
        } else { // the software path blends it over every picture it presents
            if (!impl.menu_renderer) impl.menu_renderer = std::make_unique<overlay::MenuRenderer>(impl.font_directory);
            impl.menu_renderer->render(impl.menu.view(), 1, impl.soft_menu);
        }
    }
    if (!open) close_menu(impl);
    return open;
}

// Debugging: MHF_PACING_CAPTURE=<seconds> starts the menu's frame pacing measurement that long after the first poll and
// logs its result, then measures again, so that renderers, machines and places can be compared without the menu. Opening
// the menu ends it, and the result is there instead.
void step_auto_capture(Frontend::Impl &impl) {
    using State = Frontend::Impl::AutoCapture;
    if (impl.auto_capture == State::Done || impl.gpu_state != 1) return;
    if (impl.auto_capture == State::Waiting) {
        static const char *const after = std::getenv("MHF_PACING_CAPTURE");
        if (after == nullptr) {
            impl.auto_capture = State::Done;
            return;
        }
        const auto now = FramePacingCapture::Clock::now();
        if (!impl.first_poll) impl.first_poll = now;
        if (std::chrono::duration<double>(now - *impl.first_poll).count() < std::atof(after) || impl.menu_open) return;
        impl.auto_capture = State::Running;
        start_frame_pacing(impl);
        return;
    }
    if (impl.capture_settings.empty()) { // the menu took it
        impl.auto_capture = State::Done;
        return;
    }
    if (impl.live.frame_pacing.active()) return;
    impl.auto_capture = State::Waiting;
    if (const auto result = impl.live.frame_pacing.finish()) {
        const std::string summary = FramePacingReport{impl.capture_settings, *result}.summary();
        std::fprintf(stderr, "[frontend] frame pacing: %s\n", summary.c_str());
    }
    impl.capture_settings.clear();
}

ControllerState map_input(const host::GamepadState &g) {
    ControllerState s;
    auto set = [&](bool on, std::uint32_t bit) { if (on) s.buttons |= bit; };
    set(g.south, buttons::kCross);
    set(g.east, buttons::kCircle);
    set(g.west, buttons::kSquare);
    set(g.north, buttons::kTriangle);
    set(g.left_shoulder, buttons::kLTrigger);
    set(g.right_shoulder, buttons::kRTrigger);
    set(g.start, buttons::kStart);
    set(g.select, buttons::kSelect);
    set(g.up, buttons::kUp);
    set(g.down, buttons::kDown);
    set(g.left, buttons::kLeft);
    set(g.right, buttons::kRight);
    s.dpad_buttons = s.buttons & (buttons::kUp | buttons::kDown | buttons::kLeft | buttons::kRight);
    // The PSP has no right stick: it drives the D-pad, which is what the game uses for its camera (docs/07-launcher-ux.md §5).
    constexpr float kRightStickThreshold = 0.5f;
    set(g.right_y < -kRightStickThreshold, buttons::kUp);
    set(g.right_y > kRightStickThreshold, buttons::kDown);
    set(g.right_x < -kRightStickThreshold, buttons::kLeft);
    set(g.right_x > kRightStickThreshold, buttons::kRight);
    auto axis = [](float v) { return static_cast<std::uint8_t>(std::clamp(128.0f + v * 127.0f, 0.0f, 255.0f)); };
    s.lx = axis(g.left_x);
    s.ly = axis(g.left_y);
    s.right_stick_x = std::clamp(g.right_x, -1.0f, 1.0f);
    s.right_stick_y = std::clamp(g.right_y, -1.0f, 1.0f);
    return s;
}

// The advanced controls: what the inputs bound to actions press now.
host::ActionOutput play_actions(Frontend::Impl &impl, Runtime &rt) {
    host::ActionOutput out = impl.actions.update(impl.host, rt.now_us(), takes_input(current_dialog(rt).kind),
                                                 impl.menu_open || impl.song_placing || impl.chat.writing());
    for (const host::ActionCommand &command : out.commands) {
        if (command.name == "chat") open_chat(impl, rt, kTouchKeyboard || command.pad);
        if (command.name == "wishlist" && impl.wishlist_offered) impl.wishlist_on = !impl.wishlist_on;
    }
    return out;
}

// Widescreen: the shape the game draws its 3D at, the window's (from the PSP's 480:272 up to 32:9). Only the
// GPU renderers stretch the picture; a window narrower than 480:272 keeps the game as it is.
void follow_window(Frontend::Impl &impl) {
    float aspect = 0.0f;
    int pixel_w = 0, pixel_h = 0;
    impl.host.window_pixel_size(pixel_w, pixel_h);
#if defined(MHF_HAS_VULKAN)
    impl.vk_window_pixels.store(static_cast<std::uint64_t>(static_cast<std::uint32_t>(pixel_w)) << 32u |
                                     static_cast<std::uint32_t>(pixel_h),
                                 std::memory_order_relaxed);
#endif
    if (impl.live.widescreen.load(std::memory_order_relaxed) && impl.gpu_state == 1 && pixel_w > 0 && pixel_h > 0) {
        const float window = static_cast<float>(pixel_w) / static_cast<float>(pixel_h);
        if (window > 480.0f / 272.0f * 1.01f) aspect = std::min(window, 32.0f / 9.0f);
    }
    impl.live.wide_aspect.store(aspect, std::memory_order_relaxed);
}

// The software path's picture, with what lies over it.
void show_software(Frontend::Impl &impl, Runtime &rt) {
    copy_frame(rt, impl.frame);
    if (impl.menu_open) {
        blend_over(impl.frame, impl.soft_menu);
    } else if (impl.dialog_visible) {
        std::lock_guard lock(impl.soft_mutex);
        blend_over(impl.frame, impl.soft_overlay);
    }
#if defined(MHF_HAS_VULKAN)
    if (impl.vk_presenter) {
        if (!impl.vk_presenter->show(impl.frame.data(), 480, 272, 480) && !impl.vk_failed_logged) {
            impl.vk_failed_logged = true;
            std::fprintf(stderr, "[frontend] the Vulkan device was lost: nothing more is shown\n");
        }
    } else
#endif
    impl.host.present(impl.frame.data(), 480, 272, 480);
}

// The in-game menu pauses the game unless its ad hoc network is up: the other players of a hall or a quest have to keep
// hearing from this one, or it drops out.
bool menu_pauses(const Frontend::Impl &impl, Runtime &rt) { return impl.menu_open && (!impl.online || !rt.adhoc_in_use()); }

// Keeps the game's thread, and the PSP's clock with it, until the player goes back to the game or quits. The menu works
// as over the running game, on the last picture.
void pause_behind_menu(Frontend::Impl &impl, Runtime &rt) {
    rt.hold_time(true);
    while (menu_pauses(impl, rt)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(impl.gpu_state == 2 ? 16 : 4));
        if (!impl.host.poll()) {
            rt.exit_program_from_host(0);
            break;
        }
        follow_window(impl);
        (void)play_actions(impl, rt); // what is pressed here is not a fresh press for the game later
        step_menu(impl, rt);
        rt.run_pause_hook();
        if (impl.gpu_state == 2) show_software(impl, rt);
    }
    rt.hold_time(false);
    impl.audio_primed = false; // the device ran dry
}

} // namespace

void Frontend::attach(Runtime &rt, std::function<void()> extra) {
    Impl *impl = impl_.get();
    Runtime *runtime = &rt;
    impl->runtime = runtime;
    impl->music_volume = rt.options().music_volume;
    impl->sfx_volume = rt.options().sfx_volume;
    impl->live.texture_filter = impl->texture_filter;
    if (std::error_code ec; rt.options().custom_font.empty() || !std::filesystem::is_regular_file(rt.options().custom_font, ec)) {
        // Kaneda's HD text is drawn over Liberation Sans: with a font of the player's, the text is drawn from that font.
        const std::u8string folder = (rt.options().font_directory / "hd-text").u8string();
        impl->live.builtin_textures_folder.assign(folder.begin(), folder.end());
    }
#if defined(MHF_HAS_VULKAN)
    if (impl->gpu && impl->open && impl->vulkan) {
        set_gpu_backend_factory(rt, [impl, runtime]() -> std::unique_ptr<gpu::Backend> {
            auto backend = make_vulkan_backend(*impl->vk_context, impl->vk_presenter.get(), impl->render_scale, runtime->memory(),
                                               impl->texture_filter, &impl->overlay, &impl->live);
            if (!backend) std::fprintf(stderr, "[frontend] the Vulkan renderer could not start: using the software renderer\n");
            impl->gpu_state = backend ? 1 : 2;
            return backend;
        });
    } else
#endif
    if (impl->gpu && impl->open) {
        set_gpu_backend_factory(rt, [impl, runtime]() -> std::unique_ptr<gpu::Backend> {
            impl->live.font_folder = runtime->options().font_directory;
            if (!impl->controls_file.empty()) impl->live.texture_use_folder = impl->controls_file.parent_path() / "texture-use";
            auto backend = make_gl_backend(static_cast<SDL_Window *>(impl->host.window_handle()), impl->render_scale,
                                           runtime->memory(), impl->texture_filter, &impl->overlay, impl->target_fps,
                                           &impl->live);
            if (!backend) std::fprintf(stderr, "[frontend] no OpenGL 3.3: using the software renderer\n");
            impl->gpu_state = backend ? 1 : 2;
            return backend;
        });
    } else {
        impl->gpu_state = 2;
    }
    rt.kernel_host_poll([impl, runtime, extra]() {
        // The scheduler comes by each time a thread of the game waits, some forty times a frame: reading the events and
        // the controller that often only takes time from the game.
        constexpr std::uint64_t kPollEveryUs = 2000;
        const std::uint64_t poll_time = runtime->now_us();
        if (impl->last_poll_us != 0 && poll_time - impl->last_poll_us < kPollEveryUs) return;
        impl->last_poll_us = poll_time;
        if (impl->open) {
            if (!impl->host.poll()) {
                runtime->exit_program_from_host(0);
                return;
            }
            follow_window(*impl);
            const host::ActionOutput acted = play_actions(*impl, *runtime);
            const host::GamepadState pad = impl->host.input();
            if (!pad.east) impl->game_hint_input_latched = false;
            // Mouse look holds the mouse only while the game has the input: a menu, a system dialog or moving the
            // songs lets it go (the in-game menu is used with the mouse).
            const bool look = !impl->menu_open && !impl->song_placing && impl->mouse_look && impl->mouse_look() &&
                              !impl->chat.writing() && !takes_input(current_dialog(*runtime).kind);
            impl->host.set_relative_mouse(look);
#if defined(__ANDROID__)
            g_android_mouse_look = look;
#endif
            // No buttons, but the mouse's motion as it stands (it no longer moves while let go), so hooks that take
            // its difference see no jump when the game has the input again.
            ControllerState idle;
            impl->host.mouse_motion(idle.mouse_x, idle.mouse_y);
            impl->chat_came = receive_chat(*impl, *runtime);
            if (impl->menu_open) {
                set_controller_state(*runtime, idle); // the menu has the input
                step_menu(*impl, *runtime);
                if (menu_pauses(*impl, *runtime)) pause_behind_menu(*impl, *runtime);
                if (!impl->menu_open && impl->song_placing_requested) start_song_placing(*impl);
            } else if (impl->song_placing) {
                set_controller_state(*runtime, idle); // moving the songs has the input, as the menu does
                step_song_placing(*impl);
                show_songs(*impl, *runtime);
            } else {
                host::GamepadState held = pad;
                if (acted.right_x != 0.0f) held.right_x = acted.right_x;
                if (acted.right_y != 0.0f) held.right_y = acted.right_y;
                ControllerState state = map_input(held);
                state.buttons |= acted.buttons;
                state.dpad_buttons |= acted.buttons & (buttons::kUp | buttons::kDown | buttons::kLeft | buttons::kRight);
                if (acted.stick_x != 0) state.lx = acted.stick_x < 0 ? 1 : 255;
                if (acted.stick_y != 0) state.ly = acted.stick_y < 0 ? 1 : 255;
                if (impl->chat_requested) open_chat(*impl, *runtime, kTouchKeyboard || impl->menu_pad_used);
                impl->chat_requested = false;
                if (impl->chat.writing()) { // writing has the input, the game runs on without it
                    step_chat(*impl, *runtime, state);
                    if (!impl->chat.writing()) impl->chat_held = ~0u;
                    state = idle;
                } else {
                    impl->chat_held &= state.buttons;
                    state.buttons &= ~impl->chat_held;
                }
                // A held Circle that closed the menu belongs to the menu until released.
                if (impl->game_hint_input_latched) state.buttons &= ~buttons::kCircle;
                impl->host.mouse_motion(state.mouse_x, state.mouse_y);
                set_controller_state(*runtime, state);
                update_dialogs(*impl, *runtime);
                watch_friends(*impl, *runtime);
                watch_network(*impl, *runtime);
                show_corner(*impl, *runtime);
                show_songs(*impl, *runtime);
                if (pad.guide && !impl->guide_down) impl->menu_requested = true;
                impl->guide_down = pad.guide;
                if (impl->menu_requested && !impl->chat.writing() && !takes_input(current_dialog(*runtime).kind)) {
                    set_controller_state(*runtime, idle); // nothing stays pressed while the menu is up
                    open_menu(*impl, *runtime);
                }
                impl->menu_requested = false;
            }
            step_auto_capture(*impl);
            const std::uint64_t now = runtime->now_us();
            const std::uint64_t vblank = now / kVblankPeriodUs;
            if (vblank != impl->last_vblank && impl->gpu_state == 2) {
                impl->last_vblank = vblank;
                show_software(*impl, *runtime);
            }
            // Audio: hand the device the output for the real time elapsed since the last poll.
            const std::uint64_t elapsed = now - impl->last_audio_us;
            if (elapsed >= 5000) {
                impl->last_audio_us = now;
                // The time since the last poll in frames, keeping the fraction: truncating it every few milliseconds
                // starved the device by ~0.2 % (a click every time its queue ran empty). The queue is steered toward
                // kAudioCushion frames by a few frames per poll, so the device clock and ours cannot drift apart.
                constexpr std::int64_t kAudioCushion = 1764; // 40 ms
                if (!impl->audio_primed) { // start with the cushion filled with silence
                    impl->audio_primed = true;
                    const std::vector<std::int16_t> silence(static_cast<std::size_t>(kAudioCushion) * 2, 0);
                    impl->host.queue_audio(silence.data(), static_cast<std::size_t>(kAudioCushion));
                }
                impl->audio_owed += static_cast<double>(elapsed) * 44100.0 / 1'000'000.0;
                const std::uint64_t wanted = static_cast<std::uint64_t>(impl->audio_owed);
                const std::int64_t queued_now = static_cast<std::int64_t>(impl->host.queued_audio_frames());
                const std::int64_t steer = std::clamp((kAudioCushion - queued_now) / 128, std::int64_t{-2}, std::int64_t{2});
                const std::int64_t target = std::max<std::int64_t>(static_cast<std::int64_t>(wanted) + steer, 0);
                const auto frames = static_cast<std::size_t>(std::min<std::int64_t>(target, 4096));
                impl->audio_owed -= static_cast<double>(wanted);
                if (wanted > 4096u) impl->audio_owed = 0.0; // a long stall: the rest of that time is gone
                static const bool log_audio = std::getenv("MHF_AUDIO_LOG") != nullptr;
                if (log_audio) {
                    auto &st = impl->audio_stats;
                    const std::uint64_t queued = impl->host.queued_audio_frames();
                    ++st.polls;
                    st.empty += queued == 0 ? 1u : 0u;
                    st.min_queued = std::min(st.min_queued, queued);
                    st.sum_queued += queued;
                    st.longest_gap_us = std::max(st.longest_gap_us, elapsed);
                    if (wanted > frames + 2u) st.lost_us += (wanted - frames) * 1'000'000u / 44100u; // time never mixed
                    if (queued > 44100u / 5u) ++st.dropped;                                       // chunk thrown away
                    if (now - st.last_print_us >= 5'000'000u) {
                        if (st.last_print_us != 0 && st.polls > 0) {
                            std::fprintf(stderr,
                                         "[audio] 5 s: polls %llu, device queue empty at %llu, queue min %llu / avg %llu frames, "
                                         "longest gap %llu ms, mixed-away time %llu ms, chunks dropped %llu\n",
                                         static_cast<unsigned long long>(st.polls), static_cast<unsigned long long>(st.empty),
                                         static_cast<unsigned long long>(st.min_queued == ~0ull ? 0 : st.min_queued),
                                         static_cast<unsigned long long>(st.sum_queued / st.polls),
                                         static_cast<unsigned long long>(st.longest_gap_us / 1000u),
                                         static_cast<unsigned long long>(st.lost_us / 1000u),
                                         static_cast<unsigned long long>(st.dropped));
                        }
                        st = {};
                        st.min_queued = ~0ull;
                        st.last_print_us = now;
                    }
                }
                std::vector<std::int16_t> mixed(frames * 2);
                const std::size_t produced = mix_audio(*runtime, mixed.data(), frames);
                if (produced > 0 && impl->any_sound) mix_host_sounds(*impl, mixed.data(), produced);
                if (produced > 0) impl->host.queue_audio(mixed.data(), produced);
            }
        }
        if (extra) extra();
    });
}

} // namespace mhf::psp
