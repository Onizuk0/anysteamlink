#include "ui/host_ui.hpp"
#include "protocol/udp_session.hpp"
#include "video/ffmpeg_encoder.hpp"
#include "ui/host_ui_translations.hpp"
#include <algorithm>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#include <spawn.h>

#include <sys/utsname.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#else
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#endif
#include <utility>

#include <sstream>
#ifndef _WIN32
#include <arpa/inet.h>
extern char** environ;
#endif

namespace asl {
namespace {
constexpr SDL_Color red{223, 78, 82, 255};
bool inside(SDL_Rect r, int x, int y) { const SDL_Point point{x,y}; return SDL_PointInRect(&point, &r); }
#ifndef _WIN32
std::string read_line(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::string value;
    std::getline(file, value);
    return value;
}
#endif
void erase_last(std::string& text) {
    if (text.empty()) return;
    auto i = text.size() - 1;
    while (i && (uint8_t(text[i]) & 0xc0) == 0x80) --i;
    text.resize(i);
}
std::string text_value(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}
const char* font_path(const std::string& assets) {
#ifndef _WIN32
    static std::string bundled;
    // Prefer DejaVuSans (contains UI glyphs like '▾' and '›') before LiberationSans.
    for (auto path : {"/usr/share/fonts/dejavu/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                      "/usr/share/fonts/TTF/DejaVuSans.ttf"})
        if (std::filesystem::exists(path)) return path;
    bundled = assets + "/DejaVuSans.ttf";
    if (std::filesystem::exists(bundled)) return bundled.c_str();
    for (auto path : {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                      "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
                      "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"})
        if (std::filesystem::exists(path)) return path;
#else
    (void)assets;
    return "C:/Windows/Fonts/segoeui.ttf";
#endif
    return nullptr;
}
}

HostUI::HostUI(HostConfig& cfg, std::mutex& mutex, std::string config, DiscoveryServer& disc, UdpSession* session)
    : cfg_(cfg), cfg_mtx_(mutex), cfg_path_(std::move(config)), disc_(disc), session_(session) {}

HostUI::~HostUI() { shutdown(); }

bool HostUI::init() {
    if (win_) return true;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0 || TTF_Init() != 0) return false;
#ifdef _WIN32
    SDL_InitSubSystem(SDL_INIT_AUDIO);
#endif
    win_ = SDL_CreateWindow("AnySteamLink", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1060, 720,
                            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!win_) return false;
    SDL_SetWindowMinimumSize(win_, 920, 650);
    ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
    if (!ren_) return false;
    SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
    if (char* base=SDL_GetBasePath()) {
        assets_=std::string(base)+"assets";
        SDL_free(base);
    }
    if (!std::filesystem::exists(std::filesystem::u8path(assets_))) assets_="assets";
    const auto* path = font_path(assets_);
    if (!path) return false;
    constexpr int sizes[]{52, 30, 16, 13};
    for (size_t i = 0; i < fonts_.size(); ++i) {
        fonts_[i] = TTF_OpenFont(path, sizes[i]);
        if (!fonts_[i]) return false;
        if (i < 2) TTF_SetFontStyle(fonts_[i], TTF_STYLE_BOLD);
    }
    display_ = fonts_[0]; title_ = fonts_[1]; body_ = fonts_[2]; small_ = fonts_[3];
    const auto bundled_font=assets_+"/NotoSansCJK-Regular.ttc";
    const char* cjk_path = nullptr;
    for (auto candidate : {bundled_font.c_str(), "/app/share/fonts/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                           "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                           "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc"}) {
        if (std::filesystem::exists(std::filesystem::u8path(candidate))) { cjk_path = candidate; break; }
    }
    if (cjk_path) {
        for (size_t i = 0; i < ui_languages.size(); ++i) {
            if (ui_languages[i].font_face < 0) continue;
            for (size_t j = 0; j < fonts_.size(); ++j) {
                auto*& font = locale_fonts_[i][j];
                font = TTF_OpenFontIndex(cjk_path, sizes[j], ui_languages[i].font_face);
                if (font && j < 2) TTF_SetFontStyle(font, TTF_STYLE_BOLD);
            }
        }
    }
#ifndef _WIN32
    can_authorize_search_=!std::filesystem::exists("/.flatpak-info");
#else
    if (char* base = SDL_GetBasePath()) {
        std::error_code ec;
        can_authorize_search_ = std::filesystem::exists(std::filesystem::u8path(std::string(base) + "asl-discovery-svc.exe"), ec);
        SDL_free(base);
    }
#endif
    machine_ = read_system_info();
    onboarding_ = !cfg_.onboarding_done;
    language_ = ui_language_index(cfg_.ui_language);
    animation_start_ = greeting_start_ = SDL_GetTicks64();
    if (auto* icon = load_image(assets_ + "/ico_desktop_512_512.png"); icon && icon->w > 0 && icon->h > 0) {
        if (SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
                icon->rgba.data(), icon->w, icon->h, 32, icon->w * 4, SDL_PIXELFORMAT_RGBA32)) {
            SDL_SetWindowIcon(win_, surf);
            SDL_FreeSurface(surf);
        }
    }
    const char* video_drv = SDL_GetCurrentVideoDriver();
    if (!video_drv || std::string_view(video_drv) != "dummy") {
        tray_.init(assets_ + "/ico_desktop_512_512.png");
        update_tray();
    }
    SDL_StartTextInput();
    return true;
}

void HostUI::shutdown() {
    if (!win_) return;
    tray_.shutdown();
    steam_auth_stop_.request_stop();
    if (steam_auth_.valid()) steam_auth_.get();
    stop_profile();
#ifndef _WIN32
    if (picker_fd_ >= 0) { close(picker_fd_); picker_fd_ = -1; }
#endif
    images_.clear();
    image_bytes_=0;
    round_masks_.clear();
    for (auto& [_, image] : text_cache_) SDL_DestroyTexture(image.texture);
    text_cache_.clear();
    for (auto* font : fonts_) if (font) TTF_CloseFont(font);
    for (const auto& family : locale_fonts_)
        for (auto* font : family) if (font) TTF_CloseFont(font);
    SDL_DestroyRenderer(ren_);
    SDL_DestroyWindow(win_);
    win_ = nullptr;
    ren_ = nullptr;
    TTF_Quit();
    SDL_Quit();
}

std::string HostUI::label(const char* en, const char* ru) const {
    if (language_ == 1) return ru;
    if (language_ < 2 || (ui_languages[language_].font_face >= 0 && !locale_fonts_[language_][2])) return en;
    return translated_label(en, language_);
}

std::string HostUI::language_name(const UiLanguage& language) const {
    if (language.latin_name && !locale_fonts_[ui_language_index(language.code)][2]) return language.latin_name;
    return language.name;
}

std::vector<HostUI::Choice> HostUI::language_choices() {
    std::vector<Choice> choices;
    for (size_t i = 0; i < ui_languages.size(); ++i) {
        const auto& language = ui_languages[i];
        choices.push_back({language_name(language), [this,i] {
            if (change([i](auto& next){ next.ui_language=ui_languages[i].code; })) {
                language_=i;
                if (ui_languages[i].font_face >= 0 && !locale_fonts_[i][2])
                    banner_=label("Install Noto Sans CJK and restart ASL to display this language.",
                                  "Установи Noto Sans CJK и перезапусти ASL для этого языка.");
            }
        }, &language, i == language_});
    }
    return choices;
}

void HostUI::advance_welcome(int step) {
    if (welcome_next_ != -1) return;
    welcome_next_=step;
    animation_start_=SDL_GetTicks64();
    open_choice_=focus_=-1;
}

#ifndef _WIN32
void HostUI::enable_steam_search() {
    if (steam_auth_.valid() || disc_.steam_search_starting()) return;
    banner_.clear();
    steam_auth_=std::async(std::launch::async, [stop=steam_auth_stop_.get_token()] {
        auto receiver=std::make_unique<DiscoveryProcess>();
        const int fd=receiver->start_for_session(stop);
        return std::pair{std::move(receiver),fd};
    });
}

#endif
bool HostUI::change(const std::function<void(HostConfig&)>& update) {
    std::lock_guard lock(cfg_mtx_);
    HostConfig next = cfg_;
    update(next);
    if (!next.save(cfg_path_)) {
        banner_ = label("Could not save settings", "Не удалось сохранить настройки");
        return false;
    }
    if (session_) session_->restrict_input(next.allow_input, next.allow_gamepad);
    cfg_ = std::move(next);
    banner_.clear();
    return true;
}

void HostUI::finish_welcome() {
    bool already_completed;
    {
        std::lock_guard lock(cfg_mtx_);
        already_completed = cfg_.onboarding_done;
    }
    if (!already_completed && !change([](auto& cfg){ cfg.onboarding_done = true; })) return;
    onboarding_ = false;
    open_choice_ = -1;
    navigate(Page::Home);
}

void HostUI::edit_profile(const AppEntry* profile) {
    draft_=profile?*profile:AppEntry{};
    field_=0; focus_=-1; modal_=Modal::Profile;
    banner_.clear();
}

void HostUI::save_profile() {
    draft_.name=text_value(draft_.name);
    if (draft_.name.empty()) { banner_=label("Enter a profile name","Введи название профиля"); field_=0; return; }
    if (!draft_.image.empty()) {
        std::error_code ec;
        auto absolute=std::filesystem::absolute(std::filesystem::u8path(draft_.image),ec);
        if (!ec) {auto bytes=absolute.u8string();draft_.image.assign(bytes.begin(),bytes.end());}
        if (!load_image(draft_.image)) { banner_=label("Choose a valid PNG image","Выбери корректное изображение PNG"); field_=1; return; }
    }
    if (!draft_.is_desktop && text_value(draft_.command).empty()) {
        banner_=label("Enter a launch command","Введи команду запуска"); field_=2; return;
    }
    if (change([this](auto& c){
        if (draft_.id.empty()) {
            int number=1;
            do {draft_.id="profile-"+std::to_string(number++);}
            while (std::any_of(c.apps.begin(),c.apps.end(),[&](const auto& p){return p.id==draft_.id;}));
        }
        for(auto& profile:c.apps) if(profile.id==draft_.id){profile=draft_;return;}
        c.apps.push_back(draft_);
    })) modal_=Modal::None;
}

void HostUI::overlay(int w,int h,const HostConfig& cfg,const std::optional<PendingPinRequest>& pending) {
    if (!pending && modal_==Modal::None) return;
    targets_.clear();
    open_choice_=-1;
    popup_area_.reset();
    fill({0,0,w,h},{0,0,0,118});
    const int height=pending?291:modal_==Modal::Profile?543:modal_==Modal::Unpair?246:modal_==Modal::Close?262:285;
    const SDL_Rect box{(w-600)/2,(h-height)/2,600,height};
    card(box,t_.panel,23,true);
    const int x=box.x+26,y=box.y+23,inset=box.w-52;
    SDL_Rect cancel{x,box.y+box.h-62,142,39}, confirm{box.x+box.w-192,cancel.y,165,39};
    const auto dismiss=[this,pending]{
        if (pending) {disc_.cancel_pin(pending->ticket);pin_input_.clear();}
        else {modal_=Modal::None;edit_text_.clear();}
        focus_=-1;
    };
    const auto cancel_text=label("Cancel","Отмена");
    if (pending) {
        text(title_,label("Pair device","Сопряжение устройства"),x,y,t_.text);
        paragraph(label("Enter the four-digit PIN shown on ","Введи четырёхзначный код с устройства ")+pending->device_name,x,y+60,inset);
        field({x,y+127,inset,42},label("Pairing PIN","Код сопряжения"),pin_input_.empty()?"••••":pin_input_,0);
        button(cancel,cancel_text,dismiss);
        button(confirm,label("Pair","Сопрячь"),[this]{submit_pin();},true);
    } else if (modal_==Modal::Profile) {
        text(title_,draft_.id.empty()?label("New profile","Новый профиль"):label("Edit profile","Редактирование профиля"),x,y,t_.text);
        field({x,y+75,inset,40},label("Profile name","Название профиля"),draft_.name,0);
        field({x,y+145,inset-117,40},label("PNG image · optional","Изображение PNG · необязательно"),draft_.image,1);
        button({x+inset-108,y+145,108,40},label("Browse","Выбрать"),[this]{browse_image();});
        if (!draft_.is_desktop) {
            field({x,y+215,inset,40},label("Launch command","Команда запуска"),draft_.command,2);
            field({x,y+285,inset,40},label("Exit command · optional","Команда при выходе · необязательно"),draft_.stop_command,3);
            field({x,y+355,inset,40},label("Working directory · optional","Рабочая папка · необязательно"),draft_.workdir,4);
        } else {
            paragraph(label("Desktop shares the current screen and runs without a launch command.",
                            "Профиль рабочего стола открывает текущий экран без команды запуска."),x,y+230,inset);
        }
        if (!banner_.empty()) text(small_,banner_,x,cancel.y-26,red,inset);
        button(cancel,cancel_text,dismiss);
        button(confirm,label("Save profile","Сохранить"),[this]{save_profile();},true);
    } else if (modal_==Modal::Unpair) {
        text(title_,label("Unpair this device?","Отвязать устройство?"),x,y,t_.text);
        paragraph(label("Its current stream will end. It will need a new PIN to connect again.",
                        "Текущая трансляция завершится. Для нового подключения понадобится PIN."),x,y+65,inset);
        button(cancel,cancel_text,dismiss);
        button(confirm,label("Unpair","Отвязать"),[this]{
            if (!disc_.unpair(unpair_id_)) banner_=label("Could not unpair device","Не удалось отвязать устройство");
            modal_=Modal::None;
        },true);
    } else if (modal_==Modal::Close) {
        text(title_,label("Close AnySteamLink?","Закрыть AnySteamLink?"),x,y,t_.text);
        paragraph(label("Minimize to tray to keep AnySteamLink running in the background, or quit completely.",
                        "Сверни в трей, чтобы AnySteamLink продолжил работать в фоне, или закрой программу полностью."),
                  x,y+60,inset);
        if (!tray_.available()) {
            text(small_,label("No system tray detected on this desktop — the window will minimize to the taskbar.",
                              "Системный трей не обнаружен — окно свернётся на панель задач."),
                 x,cancel.y-30,t_.muted,inset);
        }
        SDL_Rect quit_btn{box.x+box.w-374,cancel.y,176,39};
        SDL_Rect tray_btn{box.x+box.w-188,cancel.y,162,39};
        button({x,cancel.y,120,39},cancel_text,dismiss);
        button(quit_btn,label("Quit","Закрыть полностью"),[this]{
            modal_=Modal::None;
            quit_requested_=true;
        });
        button(tray_btn,label("Minimize to tray","Свернуть в трей"),[this]{
            modal_=Modal::None;
            hide_to_tray();
        },true);
    } else {
        const bool pin=modal_==Modal::Pin;
        text(title_,pin?label("Connection PIN","PIN подключения"):label("Remote microphone","Удалённый микрофон"),x,y,t_.text);
        paragraph(pin?label("Use 4–8 digits. Clear the field to turn the PIN off.","Введи 4–8 цифр. Пустое поле отключает PIN."):
                      label("Enter the PulseAudio or PipeWire-Pulse sink name. Leave empty to disable.",
                            "Введи имя выхода PulseAudio или PipeWire-Pulse. Пустое поле отключает микрофон."),
                  x,y+53,inset);
        field({x,y+132,inset,40},pin?label("New PIN","Новый PIN"):label("Sink name","Имя выхода"),
              pin?std::string(edit_text_.size(),'*'):edit_text_,0);
        if (pin && cfg.stream_pin_enabled && edit_text_.empty())
            text(small_,label("Saving an empty PIN clears the current PIN.","Сохранение пустого поля сбросит текущий PIN."),x,y+105,t_.muted,inset);
        button(cancel,cancel_text,dismiss);
        button(confirm,label("Save","Сохранить"),[this]{submit_pin();},true);
    }
}

void HostUI::submit_pin() {
    if (auto pending=disc_.pending_pin()) {
        if (pin_input_.size()!=4) {banner_=label("Enter four digits","Введи четыре цифры");return;}
        const bool ok=disc_.submit_pin(pin_input_,pending->ticket);
        banner_=ok?label("Pairing PIN sent","Код сопряжения отправлен"):label("Wrong or expired PIN","Код неверен или устарел");
        pin_input_.clear();
    } else if (modal_==Modal::Pin) {
        if ((!edit_text_.empty() && !HostConfig::valid_stream_pin(edit_text_)) || !disc_.set_stream_pin(edit_text_)) {
            banner_=label("Could not save. Use a PIN of 4–8 digits.","Не удалось сохранить. Нужен PIN из 4–8 цифр.");
            return;
        }
        modal_=Modal::None;
        edit_text_.clear();
        banner_=label("Connection PIN updated","PIN подключения обновлён");
    } else if (modal_==Modal::Microphone) {
        const auto sink=text_value(edit_text_);
        if (sink.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")!=std::string::npos) {
            banner_=label("Use a PulseAudio sink name without spaces.","Укажи имя аудиовыхода PulseAudio без пробелов.");
            return;
        }
        if (change([&](auto& cfg){cfg.microphone_sink=sink;})) {modal_=Modal::None;edit_text_.clear();}
    }
}

#ifndef _WIN32
void HostUI::open_url(const std::string& url) {
    if (url.empty()) return;
    std::string cmd = "xdg-open";
    std::string arg = url;
    char* argv[] = {cmd.data(), arg.data(), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, cmd.c_str(), nullptr, nullptr, argv, environ) == 0 && pid > 0)
        children_.push_back(pid);
}

void HostUI::browse_image() {
    if (picker_fd_>=0) return;
    int output[2];
    if (pipe2(output,O_CLOEXEC)!=0) return;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files,output[1],STDOUT_FILENO);
    const bool kde=std::getenv("KDE_FULL_SESSION") && access("/usr/bin/kdialog",X_OK)==0;
    const auto picker_title=label("Select a profile image","Выбери обложку профиля");
    const char* gtk_args[]={"zenity","--file-selection","--title",picker_title.c_str(),"--file-filter=PNG | *.png *.PNG",nullptr};
    const char* kde_args[]={"kdialog","--title",picker_title.c_str(),"--getopenfilename",".","*.png *.PNG|PNG",nullptr};
    auto args=kde?kde_args:gtk_args;
    pid_t pid;
    int result=posix_spawnp(&pid,args[0],&files,nullptr,const_cast<char* const*>(args),environ);
    posix_spawn_file_actions_destroy(&files);
    close(output[1]);
    if (result!=0) {
        close(output[0]);
        banner_=label("Paste the PNG path into the image field.","Вставь путь к PNG в поле изображения.");
        return;
    }
    const int flags=fcntl(output[0],F_GETFL);
    if (flags<0 || fcntl(output[0],F_SETFL,flags|O_NONBLOCK)<0) {close(output[0]);children_.push_back(pid);return;}
    children_.push_back(pid);
    picker_output_.clear(); picker_fd_=output[0];
}

void HostUI::poll_picker() {
    if (picker_fd_<0) return;
    char bytes[4096];
    ssize_t n=read(picker_fd_,bytes,sizeof(bytes));
    if (n>0 && picker_output_.size()<8192) {picker_output_.append(bytes,n);return;}
    if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
    close(picker_fd_);picker_fd_=-1;
    if (modal_==Modal::Profile && !text_value(picker_output_).empty())
        draft_.image=text_value(picker_output_);
    picker_output_.clear();
}

bool HostUI::launch_command(const AppEntry& profile,const std::string& command) {
    if (command.empty()) return true;
    const std::string directory=profile.workdir.empty()?".":profile.workdir;
    const char* argv[]={"sh","-c","cd -- \"$1\" && exec /bin/sh -c \"$2\"","asl-profile",
                        directory.c_str(),command.c_str(),nullptr};
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files,STDIN_FILENO,"/dev/null",O_RDONLY,0);
    pid_t pid;
    const int code=posix_spawn(&pid,"/bin/sh",&files,nullptr,const_cast<char* const*>(argv),environ);
    posix_spawn_file_actions_destroy(&files);
    if (code!=0) {banner_=label("Could not run profile command","Не удалось выполнить команду профиля");return false;}
    children_.push_back(pid);
    return true;
}

#endif
void HostUI::stop_profile() {
    if (!active_profile_) return;
    auto profile=std::move(*active_profile_);
    active_profile_.reset();
    launch_command(profile,profile.stop_command);
}

void HostUI::select_profile(size_t idx) {
    AppEntry profile;
    {std::lock_guard lock(cfg_mtx_);if(idx>=cfg_.apps.size()) return; profile=cfg_.apps[idx];}
    const bool launch=remote_launcher_;
    exit_launcher();
    if (!launch) return;
    stop_profile();
    if (launch_command(profile,profile.command)) {
        active_profile_=std::move(profile);
        SDL_MinimizeWindow(win_);
    }
}

void HostUI::exit_launcher() {
    fullscreen_=false;
    remote_launcher_=false;
    profile_page_=0;
    focus_=-1;
    SDL_SetWindowFullscreen(win_,0);
}

void HostUI::enter_fullscreen_launcher() {
    std::lock_guard lock(event_mtx_);
    pending_open_launcher_=true;
}

void HostUI::session_ended() {
    std::lock_guard lock(event_mtx_);
    pending_open_launcher_=false;
    pending_close_launcher_=true;
    pad_events_.clear();
}

void HostUI::pad_pressed(uint16_t buttons) {
    std::lock_guard lock(event_mtx_);
    if (pad_events_.size()<32) pad_events_.push_back(buttons);
}

#ifndef _WIN32
HostUI::SystemInfo HostUI::read_system_info() {
    SystemInfo info;
    utsname system{};
    if (uname(&system)==0) info.os=std::string(system.sysname)+" "+system.release+" · "+system.machine;
    std::ifstream cpu("/proc/cpuinfo");
    std::string line;
    while (std::getline(cpu,line)) {
        if (line.starts_with("model name") && line.find(':')!=std::string::npos) {
            info.cpu=text_value(line.substr(line.find(':')+1));
            break;
        }
    }
    std::ifstream memory("/proc/meminfo");
    long long kb=0;
    if (memory>>line>>kb && kb>0) {
        std::ostringstream display;
        display.setf(std::ios::fixed);
        display.precision(1);
        display << (kb / 1048576.0) << " GiB";
        info.ram=display.str();
    }
    ifaddrs* interfaces=nullptr;
    if (getifaddrs(&interfaces)==0) {
        for (auto* iface=interfaces;iface;iface=iface->ifa_next) {
            if (!iface->ifa_addr || iface->ifa_addr->sa_family!=AF_INET ||
                (iface->ifa_flags&IFF_LOOPBACK) || !(iface->ifa_flags&IFF_UP)) continue;
            char address[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET,&reinterpret_cast<sockaddr_in*>(iface->ifa_addr)->sin_addr,address,sizeof(address))) {
                const std::string name=iface->ifa_name;
                if (info.ip.empty() || name.starts_with("wl") || name.starts_with("en") || name.starts_with("eth"))
                    info.ip=address;
            }
        }
        freeifaddrs(interfaces);
    }
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/sys/class/drm",ec),end; it!=end && !ec; it.increment(ec)) {
        const auto name=it->path().filename().string();
        if (!name.starts_with("card") || name.find('-')!=std::string::npos) continue;
        const auto vendor=read_line(it->path()/"device/vendor");
        const auto id=read_line(it->path()/"device/device");
        if (vendor.empty() || id.empty()) continue;
        if (!info.gpu.empty()) info.gpu+=" / ";
        info.gpu+=std::string(vendor=="0x10de"?"NVIDIA":vendor=="0x1002"?"AMD":vendor=="0x8086"?"Intel":vendor)+" "+id;
    }
    if (access("/usr/bin/lspci",X_OK)==0) {
        if (auto* pci=popen("/usr/bin/lspci -nn 2>/dev/null","r")) {
            char buffer[1024];
            std::string gpu;
            while(fgets(buffer,sizeof(buffer),pci)) {
                std::string line(buffer);
                if (line.find("[0300]")==std::string::npos && line.find("[0302]")==std::string::npos &&
                    line.find("[0380]")==std::string::npos) continue;
                const auto description=line.find("]: ");
                if(description!=std::string::npos) {
                    if (!gpu.empty()) gpu+=" / ";
                    gpu+=text_value(line.substr(description+3));
                }
            }
            pclose(pci);
            if (!gpu.empty()) info.gpu=std::move(gpu);
        }
    }
    return info;
}

#endif
void HostUI::start_probe() {
    if (probe_.valid() || hardware_checked_) return;
    probe_=std::async(std::launch::async,[]{
        std::string result;
        for (auto codec:{CodecPref::H264,CodecPref::HEVC,CodecPref::AV1}) {
            const auto encoder=FFmpegEncoder::hardware_encoder(codec);
            if (!encoder.empty()) result+=(result.empty()?"":" / ")+encoder;
        }
        return result;
    });
}

void HostUI::render(int w,int h) {
    HostConfig copy;
    {std::lock_guard lock(cfg_mtx_);copy=cfg_;}
    t_=palette(copy.light_theme);
    targets_.clear();
    popup_area_.reset();
    fill({0,0,w,h},t_.bg);
    for (int i=0;i<38;++i) {
        SDL_Color c=t_.bg;
        const int step=(38-i)/8;
        c.r+=step;c.g+=step;c.b+=step;
        const int y=h*i/38;
        fill({0,y,w,h*(i+1)/38-y},c);
    }
    auto pending=disc_.pending_pin();
    if (fullscreen_ && !pending) {
        SDL_Rect panel{32,30,w-64,h-60};
        card(panel,t_.panel,24,true);
        text(title_,label("Choose a profile","Выбери профиль"),65,76,t_.text,w-340);
        stream_status(copy,66,125);
        button({w-192,63,126,39},label("Back","Назад"),[this]{exit_launcher();});
        if (remote_launcher_ && session_ && session_->is_active())
            button({w-215,121,149,38},label("Disconnect","Отключить"),[this]{session_->disconnect();});
        profiles({66,std::max(200,h/2-150),w-132,std::min(350,h-258)},copy,true);
        text(small_,label("D-pad to choose   •   A to open   •   B to go back","Крестовина — выбор   •   A — открыть   •   B — назад"),
             w/2,h-82,t_.muted,w-150,true);
    } else if (onboarding_) welcome(w,h,copy);
    else dashboard(w,h,copy);
    overlay(w,h,copy,pending);
    if (banner_.size() && !(modal_==Modal::Profile && !pending)) {
        const int bw=std::min(w-46,530);
        card({(w-bw)/2,h-47,bw,34},t_.raised,11,true);
        text(small_,banner_,w/2,h-39,t_.text,bw-20,true);
    }
}

void HostUI::handle_key(SDL_Keycode key) {
    if (key==SDLK_ESCAPE) {
        focus_=-1;
        if (auto pending=disc_.pending_pin()) {disc_.cancel_pin(pending->ticket);pin_input_.clear();}
        else if (fullscreen_) exit_launcher();
        else if (modal_!=Modal::None) {modal_=Modal::None;edit_text_.clear();banner_.clear();}
        else open_choice_=-1;
        return;
    }
    const bool enter=key==SDLK_RETURN || key==SDLK_KP_ENTER;
    if (key==SDLK_TAB && !targets_.empty()) {
        const int count=targets_.size();
        const bool back=SDL_GetModState()&KMOD_SHIFT;
        focus_=focus_<0?(back?count-1:0):(focus_+count+(back?-1:1))%count;
        return;
    }
    if (enter && focus_>=0 && focus_<int(targets_.size())) {
        auto callback=targets_[focus_].invoke;
        callback();
        return;
    }
    if (fullscreen_) {
        if (key==SDLK_LEFT || key==SDLK_RIGHT) {
            std::lock_guard lock(cfg_mtx_);
            launcher_focus_=std::clamp(launcher_focus_+(key==SDLK_RIGHT?1:-1),0,std::max(0,int(cfg_.apps.size())-1));
        } else if (enter) select_profile(launcher_focus_);
        return;
    }
    if (enter && (disc_.pending_pin() || modal_==Modal::Pin || modal_==Modal::Microphone)) {submit_pin();return;}
    if (enter && modal_==Modal::Profile) {save_profile();return;}
    if (key!=SDLK_BACKSPACE) return;
    if (disc_.pending_pin()) erase_last(pin_input_);
    else if (modal_==Modal::Pin || modal_==Modal::Microphone) erase_last(edit_text_);
    else if (modal_==Modal::Profile) {
        std::string* values[]={&draft_.name,&draft_.image,&draft_.command,&draft_.stop_command,&draft_.workdir};
        if (field_>=0 && field_<5) erase_last(*values[field_]);
    }
}

void HostUI::handle_text(std::string_view input) {
    const auto append=[&](std::string& target,size_t max,bool digits) {
        if (target.size()>max || input.size()>max-target.size()) return;
        if (digits && !std::all_of(input.begin(),input.end(),[](auto c){return c>='0' && c<='9';})) return;
        target+=input;
    };
    if (disc_.pending_pin()) append(pin_input_,4,true);
    else if (modal_==Modal::Pin) append(edit_text_,8,true);
    else if (modal_==Modal::Microphone) append(edit_text_,180,false);
    else if (modal_==Modal::Profile) {
        std::string* values[]={&draft_.name,&draft_.image,&draft_.command,&draft_.stop_command,&draft_.workdir};
        if (field_>=0 && field_<5) append(*values[field_],field_==0?120:4096,false);
    }
}

void HostUI::hide_to_tray() {
    focus_=-1;
    open_choice_=-1;
    pressed_.reset();
    mouse_down_=false;
    if (tray_.available()) {
        tray_hidden_=true;
        SDL_HideWindow(win_);
    } else {
        SDL_MinimizeWindow(win_);
    }
}

void HostUI::show_from_tray() {
    tray_hidden_=false;
    was_in_tray_before_stream_=false;
    SDL_ShowWindow(win_);
    SDL_RestoreWindow(win_);
    SDL_RaiseWindow(win_);
}

void HostUI::update_tray() {
    const bool streaming = session_ && session_->is_active();
    TrayLabels labels{
        streaming ? label("AnySteamLink · Streaming", "AnySteamLink · Идёт трансляция")
                  : label("AnySteamLink · Ready", "AnySteamLink · Готов к подключению"),
        label("Open AnySteamLink", "Открыть AnySteamLink"),
        label("Disconnect stream", "Отключиться от трансляции"),
        label("Quit", "Закрыть полностью"),
    };
    tray_.update(labels, streaming);
}

bool HostUI::run_setup() { return !onboarding_ || loop(true); }
void HostUI::run() { loop(false); }

bool HostUI::loop(bool setup_only) {
    bool initial_render=true;
    quit_requested_=false;
    while (!setup_only || onboarding_) {
        if (quit_requested_) return false;
        update_tray();
        for (TrayAction act=tray_.poll(); act!=TrayAction::None; act=tray_.poll()) {
            if (act==TrayAction::Open) {
                show_from_tray();
                initial_render=true;
            } else if (act==TrayAction::Disconnect) {
                if (session_ && session_->is_active()) session_->disconnect();
                stop_profile();
            } else if (act==TrayAction::Quit) {
                if (session_ && session_->is_active()) session_->disconnect();
                return false;
            }
        }
        std::vector<uint16_t> pad;
        bool start=false,stop=false;
        {
            std::lock_guard lock(event_mtx_);
            pad.swap(pad_events_);
            start=std::exchange(pending_open_launcher_,false);
            stop=std::exchange(pending_close_launcher_,false);
        }
        if (stop) {
            stop_profile();
            if (fullscreen_&&remote_launcher_) exit_launcher();
            if (was_in_tray_before_stream_) {
                was_in_tray_before_stream_=false;
                hide_to_tray();
            }
        }
        if (start) {
            was_in_tray_before_stream_=tray_hidden_;
            if (tray_hidden_) {
                tray_hidden_=false;
                SDL_ShowWindow(win_);
            }
            fullscreen_=remote_launcher_=true;launcher_focus_=0;focus_=-1;
            SDL_RestoreWindow(win_);
            SDL_SetWindowFullscreen(win_,SDL_WINDOW_FULLSCREEN_DESKTOP);
        }
        if (probe_.valid() && probe_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            hardware_=probe_.get(); hardware_checked_=true;
        }
        if (steam_auth_.valid() && steam_auth_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            auto [receiver, fd]=steam_auth_.get();
#ifdef _WIN32
            (void)receiver;
            if (fd<0)
                banner_=label("Steam Link search could not be enabled. You can try again.",
                              "Не удалось включить поиск Steam Link. Можно попробовать снова.");
#else
            if (fd<0 || !disc_.enable_steam_search(std::move(receiver),fd))
                banner_=label("Steam Link search could not be enabled. You can try again.",
                              "Не удалось включить поиск Steam Link. Можно попробовать снова.");
#endif
        }
        if (button_motion_.size()>128) {
            const auto now=SDL_GetTicks64();
            std::erase_if(button_motion_,[now](const auto& entry){return now-entry.second.updated>1000;});
        }
#ifndef _WIN32
        std::erase_if(children_,[](int pid){return waitpid(pid,nullptr,WNOHANG)!=0;});
        poll_picker();
#endif
        auto pending=disc_.pending_pin();
        const uint64_t ticket=pending?pending->ticket:0;
        const bool ticket_changed=ticket!=pin_ticket_;
        if (ticket_changed) {
            pin_ticket_=ticket;pin_input_.clear();focus_=-1;
            if (pending) {
                if (tray_hidden_) show_from_tray();
                if(fullscreen_) exit_launcher();
                SDL_RestoreWindow(win_);SDL_RaiseWindow(win_);
            }
        }
        for (auto buttons:pad) {
            if (!fullscreen_ || pending) break;
            if (buttons&(1u<<SDL_CONTROLLER_BUTTON_B)) {exit_launcher();break;}
            if (buttons&(1u<<SDL_CONTROLLER_BUTTON_DPAD_LEFT)) handle_key(SDLK_LEFT);
            if (buttons&(1u<<SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) handle_key(SDLK_RIGHT);
            if (buttons&(1u<<SDL_CONTROLLER_BUTTON_A)) {select_profile(launcher_focus_);break;}
        }
        if (!tray_hidden_) {
            SDL_GetWindowSize(win_,&width_,&height_);
            if (initial_render || start || stop || ticket_changed) render(width_,height_);
            initial_render=false;
        }
        SDL_Event event;
        while ((!setup_only || onboarding_) && SDL_PollEvent(&event)) {
            if (event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_CLOSE) {
                if (setup_only) return false;
                if (tray_hidden_) return false;
                suppress_quit_until_=SDL_GetTicks64()+200;
                modal_=Modal::Close;
                open_choice_=-1;
                focus_=-1;
                render(width_,height_);
                continue;
            }
            if (event.type==SDL_QUIT) {
                if (!setup_only && !tray_hidden_ && SDL_GetTicks64()<=suppress_quit_until_)
                    continue;
                return false;
            }
            if (event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_SIZE_CHANGED) {
                SDL_GetWindowSize(win_,&width_,&height_);
                render(width_,height_);
            }
            if (event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_FOCUS_LOST) {
                pressed_.reset();
                mouse_down_=false;
                mx_=my_=-1;
            }
            if (event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_LEAVE) mx_=my_=-1;
            if (event.type==SDL_MOUSEMOTION) {mx_=event.motion.x;my_=event.motion.y;}
            if ((event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP) && event.button.button==SDL_BUTTON_LEFT) {
                mx_=event.button.x;my_=event.button.y;
                auto it=std::find_if(targets_.rbegin(),targets_.rend(),[&](const auto& target){return inside(target.rect,mx_,my_);});
                if (event.type==SDL_MOUSEBUTTONDOWN) {
                    focus_=-1;
                    mouse_down_=true;
                    pressed_.reset();
                    if (popup_area_ && !inside(*popup_area_,mx_,my_)) {
                        open_choice_=-1;
                        render(width_,height_);
                    } else if (it!=targets_.rend()) pressed_=it->rect;
                } else {
                    release_time_=SDL_GetTicks64();
                    const bool was_down=std::exchange(mouse_down_,false);
                    if (was_down && pressed_ && it!=targets_.rend() && SDL_RectEquals(&it->rect,&*pressed_)) {
                        auto callback=it->invoke;
                        callback();
                        render(width_,height_);
                    }
                }
            }
            if (event.type==SDL_MOUSEWHEEL && page_==Page::Settings && !onboarding_ && !fullscreen_ &&
                modal_==Modal::None && !pending && open_choice_<0)
                scroll_=std::max(0,scroll_-(event.wheel.direction==SDL_MOUSEWHEEL_FLIPPED?-event.wheel.y:event.wheel.y));
            if (event.type==SDL_KEYDOWN) {
                if (onboarding_ && welcome_next_!=-1 && !pending) continue;
                if ((SDL_GetModState()&KMOD_CTRL) && event.key.keysym.sym==SDLK_v && (modal_!=Modal::None || pending)) {
                    if(auto* paste=SDL_GetClipboardText()) {handle_text(paste);SDL_free(paste);}
                } else handle_key(event.key.keysym.sym);
                render(width_,height_);
            }
            if (event.type==SDL_TEXTINPUT) handle_text(event.text.text);
            if (event.type==SDL_DROPFILE) {
                if (event.drop.file && modal_==Modal::Profile && !pending) draft_.image=event.drop.file;
                SDL_free(event.drop.file);
            }
        }
        if (quit_requested_) return false;
        if (!tray_hidden_) {
            render(width_,height_);
            SDL_RenderPresent(ren_);
            last_frame_=SDL_GetTicks64();
            SDL_Delay(12);
        } else {
            SDL_Delay(50);
        }
    }
    return true;
}
}
