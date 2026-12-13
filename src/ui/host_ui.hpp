#pragma once
#include "core/config.hpp"
#include "core/ui_language.hpp"
#include "protocol/discovery_process.hpp"
#include "protocol/discovery_server.hpp"
#include "ui/system_tray.hpp"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <functional>
#include <future>
#include <mutex>
#include <memory>
#include <stop_token>
#include <unordered_map>

namespace asl {
class UdpSession;

class HostUI {
public:
    HostUI(HostConfig& cfg, std::mutex& cfg_mtx, std::string cfg_path, DiscoveryServer& disc, UdpSession* session = nullptr);
    ~HostUI();
    bool init();
    bool run_setup();
    void run();
    void shutdown();
    void enter_fullscreen_launcher();
    void session_ended();
    void pad_pressed(uint16_t buttons);

private:
    enum class Page { Home, Settings, Devices, Computer, About };
    enum class Modal { None, Profile, Pin, Microphone, Unpair, Close };
    struct Target { SDL_Rect rect; std::function<void()> invoke; };
    struct Choice {
        std::string title;
        std::function<void()> select;
        const UiLanguage* language = nullptr;
        bool selected = false;
    };
    struct ButtonMotion { float hover = 0, press = 0; Uint64 updated = 0; };
    struct Theme { SDL_Color bg, panel, raised, hover, border, text, muted, ink, shadow; };
    struct Image { SDL_Texture* texture = nullptr; int w = 0, h = 0; };
    struct TextureDeleter {
        void operator()(SDL_Texture* texture) const { SDL_DestroyTexture(texture); }
    };
    using Texture=std::unique_ptr<SDL_Texture,TextureDeleter>;
    struct FilteredImage {
        SDL_Rect source;
        int w, h;
        Texture texture;
    };
    struct Bitmap {
        int w = 0, h = 0;
        Uint64 last_used = 0;
        std::vector<uint8_t> rgba;
        std::vector<FilteredImage> filtered;
    };
    struct SystemInfo { std::string os, cpu, ram, gpu, ip; };

    bool loop(bool setup_only);
    void render(int w, int h);
    void welcome(int w, int h, const HostConfig&);
    void dashboard(int w, int h, const HostConfig&);
    void settings(SDL_Rect area, const HostConfig&);
    void profiles(SDL_Rect area, const HostConfig&, bool launcher);
    void overlay(int w, int h, const HostConfig&, const std::optional<PendingPinRequest>& pending);
    void handle_key(SDL_Keycode key);
    void handle_text(std::string_view text);
    void navigate(Page page);
    void exit_launcher();
    void select_profile(size_t idx);
    void stop_profile();
    bool launch_command(const AppEntry&, const std::string& command);
    void edit_profile(const AppEntry* profile);
    void save_profile();
    void browse_image();
    void poll_picker();
    bool change(const std::function<void(HostConfig&)>&);
    void finish_welcome();
    void submit_pin();
    void start_probe();
    void enable_steam_search();
    void open_url(const std::string& url);
    void hide_to_tray();
    void show_from_tray();
    void update_tray();
    void advance_welcome(int step);
    void popup(SDL_Rect anchor, SDL_Rect bounds, const std::vector<Choice>& choices, int columns);
    std::vector<Choice> language_choices();
    std::string language_name(const UiLanguage&) const;
    static SystemInfo read_system_info();
    std::string label(const char* en, const char* ru) const;
    Theme palette(bool light) const;

    void fill(SDL_Rect, SDL_Color);
    void round(SDL_Rect, int radius, SDL_Color);
    void card(SDL_Rect, SDL_Color, int radius = 20, bool floating = false);
    TTF_Font* localized_font(TTF_Font*, size_t language) const;
    void text(TTF_Font*, const std::string&, int x, int y, SDL_Color, int max_width = 0, bool center = false,
              std::optional<size_t> language = {});
    int paragraph(const std::string&, int x, int y, int width, bool center = false, bool heading = false);
    SDL_Rect button_surface(SDL_Rect, std::string_view id, bool primary = false, bool flat = false);
    void toggle_switch(SDL_Rect, bool on, std::function<void()>);
    Bitmap* load_image(const std::string&);
    Texture upload_image(const uint8_t* rgba, int w, int h, int stride);
    SDL_Texture* round_mask(int radius);
    SDL_Texture* filtered_image(Bitmap&, SDL_Rect source, int w, int h);
    bool picture(const std::string&, SDL_Rect, bool cover = false, bool tint = false);
    void button(SDL_Rect, std::string, std::function<void()>, bool primary = false);
    void action(SDL_Rect, std::function<void()>);
    void field(SDL_Rect, const std::string&, const std::string&, int index);
    void stream_status(const HostConfig&, int x, int y);

    HostConfig& cfg_;
    std::mutex& cfg_mtx_;
    std::string cfg_path_;
    DiscoveryServer& disc_;
    UdpSession* session_;
    SDL_Window* win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    std::array<TTF_Font*, 4> fonts_{};
    std::array<std::array<TTF_Font*, 4>, ui_languages.size()> locale_fonts_{};
    TTF_Font *display_ = nullptr, *title_ = nullptr, *body_ = nullptr, *small_ = nullptr;
    std::string assets_;
    std::unordered_map<std::string, Bitmap> images_;
    size_t image_bytes_ = 0;
    std::unordered_map<int, Texture> round_masks_;
    std::unordered_map<std::string, Image> text_cache_;
    std::vector<Target> targets_;
    Theme t_{};
    size_t language_ = 0;
    std::unordered_map<std::string, ButtonMotion> button_motion_;
    std::optional<SDL_Rect> pressed_, popup_area_;
    Uint64 release_time_ = 0;
    bool mouse_down_ = false;
    std::stop_source steam_auth_stop_;
    std::future<std::pair<std::unique_ptr<DiscoveryProcess>, int>> steam_auth_;
    std::string banner_;
    SystemInfo machine_;
    std::future<std::string> probe_;
    std::string hardware_;
    bool hardware_checked_ = false;
    bool can_authorize_search_ = false;
    Page page_ = Page::Home;
    Modal modal_ = Modal::None;
    bool onboarding_ = false, sidebar_ = false, reveal_ip_ = false;
    int welcome_step_ = 0, welcome_next_ = -1, category_ = 0, scroll_ = 0, device_page_ = 0;
    int selected_setting_ = 0, open_choice_ = -1;
    Uint64 animation_start_ = 0, greeting_start_ = 0, last_frame_ = 0;
    float sidebar_width_ = 64;
    int mx_ = -1, my_ = -1, width_ = 1060, height_ = 720, focus_ = -1, field_ = -1;
    int profile_page_ = 0;
    bool fullscreen_ = false, remote_launcher_ = false;
    int launcher_focus_ = 0;
    uint64_t pin_ticket_ = 0, unpair_id_ = 0;
    std::string pin_input_, edit_text_;
    AppEntry draft_;
    std::optional<AppEntry> active_profile_;
    std::vector<int> children_;
    int picker_fd_ = -1;
    std::string picker_output_;
    std::mutex event_mtx_;
    std::vector<uint16_t> pad_events_;
    bool pending_open_launcher_ = false, pending_close_launcher_ = false;
    SystemTray tray_;
    bool tray_hidden_ = false, was_in_tray_before_stream_ = false, quit_requested_ = false;
    Uint64 suppress_quit_until_ = 0;
};
}
