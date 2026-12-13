#include "ui/host_ui.hpp"
#include "core/version.hpp"
#include "protocol/udp_session.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace asl {
namespace {
constexpr SDL_Color green{51,176,109,255}, orange{225,134,54,255}, red{223,78,82,255};
constexpr int collapsed=64, expanded=238;
#ifdef ASL_HAS_PYROWAVE
constexpr bool has_pyrowave = true;
#else
constexpr bool has_pyrowave = false;
#endif
bool uses_pyrowave(const VideoSettings& cfg) {
    return has_pyrowave && cfg.pyrowave_enabled();
}
int bitrate_cap(const VideoSettings& cfg) {
    return uses_pyrowave(cfg) ? cfg.max_bitrate_kbps : std::min(cfg.max_bitrate_kbps,150000);
}
bool inside(SDL_Rect rect,int x,int y) {
    const SDL_Point point{x,y};
    return SDL_PointInRect(&point,&rect);
}
std::string bitrate_label(int value) {
    return value % 1000 ? std::to_string(value) + " kbps" : std::to_string(value / 1000) + " Mbps";
}

}

void HostUI::welcome(int w,int h,const HostConfig& cfg) {
    const int card_w = 720, card_h = 566;
    const int x = (w-card_w)/2, top = (h-card_h)/2;
    const auto ticks = SDL_GetTicks64();
    constexpr float fade_out=105.f, fade_in=180.f;
    const float elapsed=float(ticks-animation_start_);
    const bool transitioning=welcome_next_!=-1;
    if (transitioning && elapsed>=fade_out) {
        welcome_step_=welcome_next_;
        if (elapsed>=fade_out+fade_in) welcome_next_=-1;
    }
    const float phase=std::clamp((elapsed-fade_out)/fade_in,0.f,1.f);
    const float eased=1.f-(1.f-phase)*(1.f-phase)*(1.f-phase);
    const int y=top+(transitioning && elapsed>=fade_out?int(9*(1.f-eased)):0);
    card({x,top,card_w,card_h}, t_.panel, 27, true);
    const int middle = w/2;
    picture(assets_+"/ico_217_72.png", {middle-65,top+24,130,44});
    text(small_,std::to_string(welcome_step_+1)+" / 5",x+card_w-70,top+38,t_.muted);
    const auto slide = [this](int page) { advance_welcome(page); };
    const auto forward = label("Continue","Далее");
    const auto back = label("Back","Назад");
    const SDL_Rect next{x+card_w-198,top+card_h-71,164,43}, previous{x+34,top+card_h-71,124,43};
    if (welcome_step_ == 0) {
        constexpr Uint64 period=2850;
        const Uint64 elapsed=ticks-greeting_start_, stage=elapsed/period, time=elapsed%period;
        const size_t greeting=stage%ui_languages.size();
        const auto& word=ui_languages[greeting];
        const float alpha=std::min({1.f,time/380.f,(period-time)/420.f});
        auto fg=t_.text;
        fg.a=uint8_t(alpha*255);
        const bool has_glyphs=word.font_face<0 || locale_fonts_[greeting][0];
        text(display_,has_glyphs?word.greeting:"Welcome",middle,y+130,fg,530,true,greeting);
        paragraph(label("Choose the language for AnySteamLink.","Выбери язык интерфейса AnySteamLink."),middle,y+220,600,true);
        const SDL_Rect select{middle-169,y+277,338,48};
        const auto& language=ui_languages[language_];
        const auto face=button_surface(select,"language");
        text(body_,language_name(language),face.x+58,face.y+13,t_.text,face.w-100);
        text(body_,"▾",face.x+face.w-32,face.y+12,t_.muted,0,false,0);
        picture(assets_+"/flags/"+language.flag+"_512x512.png",{face.x+17,face.y+11,26,26});
        action(select,[this]{open_choice_=0;focus_=-1;});
        button(next,forward,[slide]{slide(1);},true);
        if (open_choice_==0) popup(select,{x+24,top+76,card_w-48,card_h-86},language_choices(),2);
    } else if (welcome_step_ == 1 || welcome_step_ == 2) {
        const bool coexistence = welcome_step_ == 2;
        const auto image = coexistence ? "/how_it_works_illustration_1672_741.png" : "/what_is_this_illustration_1672_741.png";
        const SDL_Rect art{x+27,y+78,card_w-54,286};
        round(art,13,{0,0,0,255});
        picture(assets_+image,{art.x+10,art.y+5,art.w-20,art.h-10});
        text(title_,coexistence?label("Works alongside Steam","Работает рядом со Steam"):
             label("Your PC, on another screen","Твой ПК на другом экране"),middle,y+379,t_.text,card_w-68,true);
        paragraph(coexistence ?
            label("In Steam Link, choose your usual PC for Steam or the entry marked (ASL) for AnySteamLink.",
                  "В Steam Link выбери обычную плитку ПК для Steam или плитку с пометкой (ASL) для AnySteamLink.") :
            label("Stream your desktop and games to a phone, computer or handheld running a compatible Steam Link client.",
                  "Транслируй рабочий стол и игры на телефон, компьютер или портативную консоль с совместимым клиентом Steam Link."),
            middle,y+427,card_w-68,true);
        const int step=welcome_step_;
        button(previous,back,[slide,step]{slide(step-1);});
        button(next,forward,[slide,step]{slide(step+1);},true);
    } else if (welcome_step_ == 3) {
        text(title_,label("Set up your host","Настроим хост?"),middle,y+171,t_.text,620,true);
        paragraph(label("Choose video, sound and remote controls now, or open the host with the default settings.",
                        "Можно сразу выбрать параметры видео, звука и управления или открыть хост с текущими настройками."),
                  middle,y+231,535,true);
        button({middle-173,y+329,346,47},label("Quick setup","Быстрая настройка"),[slide]{slide(4);},true);
        button({middle-173,y+386,346,47},label("Skip to dashboard","Перейти на главный экран"),[this]{finish_welcome();});
        button(previous,back,[slide]{slide(2);});
    } else {
        text(title_,label("Quick setup","Быстрая настройка"),x+34,y+100,t_.text);
        paragraph(label("You can change these options later in Settings.","Эти параметры можно изменить позже в настройках."),
                  x+34,y+150,650);
        auto toggle = [&](int row, std::string name, bool value, std::function<void(HostConfig&)> edit) {
            auto line=SDL_Rect{x+34,y+199+row*63,card_w-68,50};
            card(line,t_.raised,12);
            text(body_,name,line.x+15,line.y+15,t_.text,line.w-115);
            toggle_switch({line.x+line.w-86,line.y+6,76,38},value,[this,edit]{change(edit);});
        };
        toggle(0,label("Hardware encoding","Аппаратное кодирование"),cfg.encoder.hardware,[](auto& c){c.encoder.hardware=!c.encoder.hardware;});
        toggle(1,label("Stream audio","Передавать звук"),cfg.audio_channels>0,[](auto& c){c.audio_channels=c.audio_channels?0:2;});
        toggle(2,label("Remote control","Удалённое управление"),cfg.allow_input,[](auto& c){c.allow_input=!c.allow_input;});
        toggle(3,label("Light theme","Светлая тема"),cfg.light_theme,[](auto& c){c.light_theme=!c.light_theme;});
        button(previous,back,[slide]{slide(3);});
        button(next,label("Open ASL","Открыть ASL"),[this]{finish_welcome();},true);
    }
    if (welcome_next_!=-1) {
        auto cover=t_.panel;
        cover.a=Uint8(255*(elapsed<fade_out?elapsed/fade_out:1.f-eased));
        round({x+2,top+72,card_w-4,card_h-74},24,cover);
        targets_.clear();
    }
}

void HostUI::navigate(Page p) {
    page_=p;
    open_choice_=-1;
    scroll_=0;
    focus_=-1;
    if (page_ == Page::Computer) start_probe();
}

void HostUI::stream_status(const HostConfig& c, int x, int y) {
    using Status=UdpSession::Status;
    auto status=session_?session_->status():Status::Ready;
    SDL_Color color=orange;
    std::string message=label("Waiting for a connection","Ожидание подключения");
    if (status==Status::Streaming) {color=green; message=label("Streaming","Идёт трансляция");}
    else if (status==Status::Connecting) message=label("Connecting…","Подключение…");
    else if (!disc_.online()) {color=red;message=label("Discovery unavailable","Поиск хоста недоступен");}
    else if ((!c.ffmpeg_enabled() && !uses_pyrowave(c)) ||
        status==Status::NoCommonCodec || status==Status::CaptureStopped || status==Status::CodecsDisabled) {
        color=t_.muted;
        if (status==Status::NoCommonCodec) message=label("No common video codec","Нет общего видеокодека");
        else if (status==Status::CaptureStopped) message=label("Screen capture stopped","Захват экрана остановлен");
        else message=label("All video codecs are off","Все видеокодеки выключены");
    } else if (status!=Status::Ready) {
        color=red;
        switch (status) {
        case Status::CaptureError: message=label("Screen capture failed","Ошибка захвата экрана"); break;
        case Status::EncoderError: message=label("Video encoder failed","Ошибка видеокодера"); break;
        case Status::SocketError: message=label("Stream socket failed","Ошибка сетевого сокета"); break;
        case Status::AuthError: message=label("Authentication failed","Ошибка авторизации"); break;
        case Status::TimedOut: message=label("Connection timed out","Время подключения истекло"); break;
        default: message=label("Session protocol failed","Ошибка протокола сессии"); break;
        }
    }
    round({x,y+7,10,10},5,color);
    text(body_,message,x+19,y,t_.text);
}

void HostUI::profiles(SDL_Rect area,const HostConfig& cfg,bool launcher) {
    const int gap=14;
    const int columns=area.w>=800?4:3;
    const int tile_w=(area.w-(columns-1)*gap)/columns;
    const int tile_h=std::clamp(area.h-48,154,280);
    const int total=int(cfg.apps.size())+(launcher?0:1);
    const int last=std::max(0,(total-1)/columns);
    if (launcher) profile_page_=launcher_focus_/columns;
    profile_page_=std::clamp(profile_page_,0,last);
    for (int col=0;col<columns;++col) {
        const int index=profile_page_*columns+col;
        if (index>=total) break;
        const bool add=index==int(cfg.apps.size());
        SDL_Rect r{area.x+col*(tile_w+gap),area.y,tile_w,tile_h};
        const bool hover=inside(r,mx_,my_) || (launcher && index==launcher_focus_);
        card(r,hover?t_.hover:t_.raised,16);
        const int art_h=r.h*85/100;
        if (add) {
            round({r.x+8,r.y+8,r.w-16,art_h-10},11,t_.panel);
            picture(assets_+"/icons/add_512x512.png",{r.x+r.w/2-19,r.y+art_h/2-19,38,38},false,true);
            text(small_,label("Add profile","Добавить профиль"),r.x+r.w/2,r.y+art_h+3,t_.text,r.w-17,true);
            action(r,[this]{edit_profile(nullptr);});
        } else {
            const auto& app=cfg.apps[index];
            const SDL_Rect art{r.x+8,r.y+8,r.w-16,art_h-11};
            round(art,11,t_.panel);
            if (!picture(app.image,{art.x+3,art.y+3,art.w-6,art.h-6},true))
                picture(assets_+(app.is_desktop?"/icons/desktop_512x512.png":"/icons/controller_128x128.png"),
                         {r.x+r.w/2-25,r.y+art_h/2-25,50,50},false,true);
            auto name=app.is_desktop && app.name=="Desktop"?label("Desktop","Рабочий стол"):app.name;
            text(small_,name,r.x+r.w/2,r.y+art_h+3,t_.text,r.w-20,true);
            action(r,[this,launcher,index,id=app.id]{
                if (launcher) select_profile(index);
                else {
                    std::optional<AppEntry> profile;
                    { std::lock_guard lock(cfg_mtx_);
                      for (const auto& entry:cfg_.apps) if (entry.id==id) {profile=entry;break;} }
                    if (profile) edit_profile(&*profile);
                }
            });
        }
    }
    if (last && !launcher) {
        const int y=area.y+tile_h+12;
        if (profile_page_) button({area.x,y,44,32},"‹",[this]{--profile_page_;});
        if (profile_page_<last) button({area.x+area.w-44,y,44,32},"›",[this]{++profile_page_;});
        text(small_,std::to_string(profile_page_+1)+" / "+std::to_string(last+1),area.x+area.w/2,y+7,t_.muted,100,true);
    }
}

void HostUI::dashboard(int w,int h,const HostConfig& cfg) {
    const float width=sidebar_?expanded:collapsed;
    const float dt=float(SDL_GetTicks64()-last_frame_);
    sidebar_width_+=(width-sidebar_width_)*std::min(1.f,std::max(.04f,dt/74.f));
    if (std::abs(width-sidebar_width_)<.7f) sidebar_width_=width;
    const SDL_Rect nav{20,20,int(sidebar_width_),h-40};
    const SDL_Rect main{nav.x+nav.w+14,20,w-nav.w-54,h-40};
    card(nav,t_.panel,20,true);
    card(main,t_.panel,22,true);
    const bool open = nav.w>180;
    const SDL_Rect toggle{open?nav.x+nav.w-54:nav.x+10,nav.y+15,44,37};
    const auto menu_face=button_surface(toggle,"sidebar");
    picture(assets_+(sidebar_?"/icons/menu-close_64x64.png":"/icons/menu-open_64x64.png"),
            {menu_face.x+(menu_face.w-25)/2,menu_face.y+(menu_face.h-25)/2,25,25},false,true);
    action(toggle,[this]{sidebar_=!sidebar_;open_choice_=-1;});
    const int person_y=nav.y+65;
    SDL_Rect pc{nav.x+9,person_y,nav.w-18,63};
    round(pc,12,t_.raised);
    picture(assets_+"/icons/person_64x64.png",{pc.x+10,pc.y+18,25,25},false,true);
    if (open) {
        text(small_,cfg.host_name,pc.x+44,pc.y+10,t_.text,pc.w-54);
        const bool has_ip=!machine_.ip.empty();
        const auto ip=has_ip?(reveal_ip_?machine_.ip:"•••.•••.•••.•••"):label("No LAN address","Нет адреса LAN");
        text(small_,ip,pc.x+44,pc.y+35,t_.muted,pc.w-(has_ip?83:54));
        if (has_ip) {
            const SDL_Rect eye{pc.x+pc.w-36,pc.y+27,31,31};
            const auto face=button_surface(eye,"ip");
            picture(assets_+(reveal_ip_?"/icons/eye-open_64x64.png":"/icons/eye-closed_64x64.png"),
                    {face.x+(face.w-22)/2,face.y+(face.h-22)/2,22,22},false,true);
            action(eye,[this]{reveal_ip_=!reveal_ip_;});
        }
    } else action(pc,[this]{sidebar_=true;});
    struct Nav { Page page; const char* icon; const char* en; const char* ru; };
    const Nav links[]={{Page::Home,"desktop","Home","Главная"},{Page::Settings,"settings","Settings","Настройки"},
        {Page::Devices,"controller","Paired devices","Устройства"},{Page::Computer,"display-settings","Computer","Компьютер"},
        {Page::About,"info","About","О приложении"}};
    for (int i=0;i<int(std::size(links));++i) {
        const auto& link=links[i];
        SDL_Rect r{nav.x+9,person_y+78+i*51,nav.w-18,43};
        const auto face=button_surface(r,link.icon,false,page_!=link.page);
        picture(assets_+"/icons/"+link.icon+"_512x512.png",{face.x+9,face.y+(face.h-29)/2,29,29},false,true);
        if (open) text(body_,label(link.en,link.ru),face.x+43,face.y+11,t_.text,face.w-50);
        action(r,[this,p=link.page]{navigate(p);});
    }
    button({nav.x+nav.w-54,nav.y+nav.h-50,44,35},cfg.light_theme?"☾":"☀",[this]{change([](auto& c){c.light_theme=!c.light_theme;});});

    const int x=main.x+27, right=main.x+main.w-27, y=main.y+25;
    const auto title=[&] {
        switch (page_) {
        case Page::Home: return label("Overview","Главная");
        case Page::Settings: return label("Settings","Настройки");
        case Page::Devices: return label("Paired devices","Устройства");
        case Page::Computer: return label("Computer","Компьютер");
        case Page::About: return label("About AnySteamLink","О приложении");
        }
        return std::string();
    }();
    text(title_,title,x,y,t_.text,right-x-(session_ && session_->is_active()?170:0));
    if (session_ && session_->is_active())
        button({right-152,y,152,40},label("Disconnect","Отключить"),[this]{session_->disconnect();});
    SDL_Rect area{x,y+65,right-x,main.h-109};
    if (page_==Page::Home) {
        SDL_Rect state{area.x,area.y,area.w,131};
        card(state,t_.raised,15);
        stream_status(cfg,state.x+18,state.y+23);
        std::string codecs;
        for (const auto& [enabled,name] : {std::pair{cfg.allow_h264,"H.264"}, {cfg.allow_hevc,"HEVC"},
                                           {cfg.allow_av1,"AV1"},{uses_pyrowave(cfg),"PyroWave"}})
            if (enabled) codecs += (codecs.empty()?"":" / ") + std::string(name);
        const std::string quality = (cfg.max_width ? std::to_string(cfg.max_width)+"×"+std::to_string(cfg.max_height):
                                     label("Auto resolution","Авторазрешение")) + "  ·  " +
            (cfg.max_fps?std::to_string(cfg.max_fps)+" FPS":label("Auto FPS","Авто FPS"))+
            "  ·  "+bitrate_label(bitrate_cap(cfg))+(codecs.empty()?"":"  ·  "+codecs);
        text(small_,quality,state.x+18,state.y+60,t_.muted,state.w-36);
        std::string hint;
        using Mode = DiscoveryServer::SearchMode;
        const auto mode=disc_.search_mode();
        const bool authorizing=steam_auth_.valid() || disc_.steam_search_starting();
        const bool offer_steam=disc_.online() && (authorizing || mode==Mode::DirectBusy ||
                                                 mode==Mode::DirectFree || mode==Mode::Error);
        if (active_profile_) {
            hint=label("Profile · ","Профиль · ")+active_profile_->name;
            button({state.x+state.w-160,state.y+79,143,36},label("Exit profile","Выйти из профиля"),[this]{stop_profile();});
        } else if (!disc_.online()) {
            hint=label("Check the terminal for discovery details.","Подробности об ошибке поиска — в терминале.");
        } else if (offer_steam) {
            hint=label("Direct connection is available on UDP 27047.","Прямое подключение доступно на UDP 27047.");
        } else {
            hint=label("Connect in Steam Link to ","Подключись в Steam Link к ")+cfg.host_name;
        }
        text(small_,hint,state.x+18,state.y+91,t_.muted,state.w-(active_profile_?184:36));
        int profiles_y=area.y+159;
        if (offer_steam) {
            const SDL_Rect notice{area.x,state.y+state.h+12,area.w,112};
            card(notice,t_.raised,14);
            round({notice.x+1,notice.y+14,4,notice.h-28},2,orange);
            const auto title=mode==Mode::DirectBusy ?
                label("Steam Link search is blocked","Автопоиск Steam Link заблокирован") :
                label("Steam Link search is limited","Автопоиск Steam Link ограничен");
            text(body_,title,notice.x+16,notice.y+12,t_.text,notice.w-32);
            const auto detail=!can_authorize_search_ ?
                label("Close Steam and restart ASL for automatic discovery.",
                      "Для автопоиска закрой Steam и перезапусти ASL.") :
                authorizing ?
                label("Confirm the system request if prompted.","Подтверди системный запрос, если он появится.") :
                mode==Mode::DirectBusy ?
                label("UDP 27036 is busy. Allow ASL to appear alongside Steam.","UDP 27036 занят. Разреши ASL появляться рядом со Steam.") :
                label("Enable automatic discovery alongside Steam.","Включи автоматический поиск ASL рядом со Steam.");
            const auto enable=label("Enable Steam Link search","Включить автопоиск");
            int button_w=0;
            if (can_authorize_search_ && !authorizing) {
                TTF_SizeUTF8(localized_font(body_,language_),enable.c_str(),&button_w,nullptr);
                button_w=std::clamp(button_w+26,184,256);
            }
            paragraph(detail,notice.x+16,notice.y+41,notice.w-button_w-38);
            if (can_authorize_search_ && !authorizing)
                button({notice.x+notice.w-button_w-16,notice.y+54,button_w,39},enable,[this]{enable_steam_search();},true);
            profiles_y=notice.y+notice.h+11;
        }
        text(title_,label("Profiles","Профили"),area.x,profiles_y,t_.text);
        text(small_,label("Profiles appear in the launcher when a client connects.",
                          "Профили появятся в меню запуска при подключении клиента."),area.x,profiles_y+44,t_.muted,area.w);
        profiles({area.x,profiles_y+75,area.w,area.y+area.h-profiles_y-75},cfg,false);
    } else if (page_==Page::Settings) settings(area,cfg);
    else if (page_==Page::Devices) {
        paragraph(label("Devices that can connect to this host.","Устройства, которым разрешено подключаться к этому хосту."),
                  area.x,area.y,area.w);
        if (cfg.paired_clients.empty()) text(body_,label("No paired devices yet","Сопряжённых устройств пока нет"),area.x,area.y+65,t_.text);
        constexpr int per_page=5;
        const int last=std::max(0,(int(cfg.paired_clients.size())-1)/per_page);
        device_page_=std::clamp(device_page_,0,last);
        for (int i=0;i<per_page;++i) {
            const auto index=size_t(device_page_*per_page+i);
            if (index>=cfg.paired_clients.size()) break;
            const auto& device=cfg.paired_clients[index];
            SDL_Rect r{area.x,area.y+48+i*67,area.w,57};
            card(r,t_.raised,11);
            text(body_,device.name,r.x+14,r.y+9,t_.text,r.w-176);
            text(small_,std::to_string(device.device_id),r.x+14,r.y+31,t_.muted,r.w-176);
            button({r.x+r.w-140,r.y+9,130,39},label("Unpair","Отвязать"),[this,id=device.device_id]{unpair_id_=id;modal_=Modal::Unpair;});
        }
        if (device_page_) button({area.x,area.y+394,85,36},"‹",[this]{--device_page_;});
        if (device_page_<last) button({right-85,area.y+394,85,36},"›",[this]{++device_page_;});
    } else if (page_==Page::Computer) {
        const std::string acceleration = !hardware_checked_ ? label("Checking encoders…","Проверяем кодировщики…") :
            hardware_.empty()?label("Unavailable on this host","Недоступно на этом ПК") :
            !cfg.encoder.hardware?label("Available · turned off in settings","Доступно · выключено в настройках") :
                label("Available and enabled","Доступно и включено");
        const std::pair<std::string,std::string> system[]={
            {label("System","Система"),machine_.os},{label("Processor","Процессор"),machine_.cpu},
            {label("Memory","Память"),machine_.ram},{label("Graphics","Видеокарта"),machine_.gpu},
            {label("Hardware encoding","Аппаратное кодирование"),acceleration},{label("Working encoders","Рабочие кодировщики"),hardware_}};
        for (int i=0;i<int(std::size(system));++i) {
            SDL_Rect r{area.x,area.y+i*60,area.w,52};
            card(r,t_.raised,11);
            text(small_,system[i].first,r.x+14,r.y+6,t_.muted,r.w-28);
            text(body_,system[i].second.empty()?"—":system[i].second,r.x+14,r.y+24,t_.text,r.w-28);
        }
    } else {
        picture(assets_+"/ico_434_145.png",{area.x,area.y,164,55});
        paragraph(label("AnySteamLink is a desktop and game streaming host for compatible Steam Link clients.",
                        "AnySteamLink транслирует игры и рабочий стол в совместимые клиенты Steam Link."),area.x,area.y+68,area.w);

        const int cards_y = area.y + 122;
        SDL_Rect ver_card{area.x, cards_y, area.w, 80};
        card(ver_card, t_.raised, 11);
        text(small_, label("Version", "Версия"), ver_card.x + 14, ver_card.y + 8, t_.muted, ver_card.w - 28);
        text(body_, std::string(kAppVersion) + "  (Beta)", ver_card.x + 14, ver_card.y + 26, t_.text, ver_card.w - 28);
        text(small_, label("Beta — early testing build, not all features and platforms have been fully verified.",
                           "Бета-версия — тестовая сборка, не все функции и платформы проверены до конца."),
             ver_card.x + 14, ver_card.y + 52, t_.muted, ver_card.w - 28);

        SDL_Rect feat_card{area.x, cards_y + 92, area.w, 56};
        card(feat_card, t_.raised, 11);
        text(small_, label("Features", "Возможности"), feat_card.x + 14, feat_card.y + 8, t_.muted, feat_card.w - 28);
        text(body_, "H.264 · HEVC · AV1 · PyroWave · HDR10 · 4:4:4 · LAN UDP " + std::to_string(cfg.discovery_port),
             feat_card.x + 14, feat_card.y + 28, t_.text, feat_card.w - 28);

        SDL_Rect repo_card{area.x, cards_y + 160, area.w, 64};
        card(repo_card, t_.raised, 11);
        text(small_, label("Repository", "Репозиторий"), repo_card.x + 14, repo_card.y + 8, t_.muted, repo_card.w - 310);
        text(body_, kRepoUrl, repo_card.x + 14, repo_card.y + 30, t_.text, repo_card.w - 310);
        button({repo_card.x + repo_card.w - 294, repo_card.y + 13, 138, 38},
               label("Copy link", "Копировать ссылку"), [this]{
                   SDL_SetClipboardText(kRepoUrl);
                   banner_ = label("Link copied", "Ссылка скопирована");
               });
        button({repo_card.x + repo_card.w - 148, repo_card.y + 13, 134, 38},
               label("Open GitHub", "Открыть GitHub"), [this]{
                   open_url(kRepoUrl);
               }, true);

        if (!banner_.empty()) text(small_, banner_, area.x, cards_y + 238, t_.muted, area.w);

        button({area.x, cards_y + 264, 220, 43}, label("First launch", "Первое открытие"), [this]{
            onboarding_=true;
            welcome_step_=0;
            open_choice_=-1;welcome_next_=-1;
            greeting_start_=animation_start_=SDL_GetTicks64();
            focus_=-1;
        });
    }
}

void HostUI::settings(SDL_Rect r,const HostConfig& c) {
    const std::string names[]={label("Video","Видео"),label("Audio","Звук"),label("Network","Сеть"),
                               label("Controls","Управление"),label("General","Общие")};
    constexpr int gap=7;
    const int cell=(r.w-4*gap)/5;
    for (int i=0;i<5;++i)
        button({r.x+i*(cell+gap),r.y,cell,40},names[i],[this,i]{
            category_=i;scroll_=selected_setting_=0;open_choice_=focus_=-1;
        },category_==i);

    struct Setting {
        std::string title, detail, value;
        std::function<void()> activate;
        std::optional<bool> enabled;
        std::vector<Choice> choices;
        bool available = true;
    };
    std::vector<Setting> rows;
    const auto edit=[this](std::function<void(HostConfig&)> update) {
        return [this,update=std::move(update)] { change(update); };
    };
    const auto activate=[&](std::string title, std::string detail, std::string value, std::function<void()> action) {
        rows.push_back({std::move(title),std::move(detail),std::move(value),std::move(action),{},{}});
    };
    const auto toggle=[&](std::string title, std::string detail, bool value, std::function<void(HostConfig&)> update) {
        rows.push_back({std::move(title),std::move(detail),{},edit(std::move(update)),value,{}});
    };
    const auto select=[&]<typename T>(std::string title, std::string detail, T current, std::string value,
                                      const std::vector<std::pair<T,std::string>>& options, auto set) {
        std::vector<Choice> choices;
        for (const auto& [option,name]:options) {
            const bool selected=option==current;
            if (selected) value=name;
            choices.push_back({name,edit([set,option](auto& next){set(next,option);}),nullptr,selected});
        }
        rows.push_back({std::move(title),std::move(detail),std::move(value),{},{},std::move(choices)});
    };
    // Keep rows stable and preferences intact while the prerequisite is off.
    const auto require=[&](bool available, const std::string& prerequisite) {
        if (available) return;
        auto& row=rows.back();
        row.available=false;
        row.detail=label("Requires ","Требуется ")+prerequisite+". "+row.detail;
    };
    const auto automatic=label("Auto","Авто");
    const auto numeric_options=[&](std::initializer_list<int> values, std::string suffix) {
        std::vector<std::pair<int,std::string>> options;
        for (int value:values) options.emplace_back(value,value?std::to_string(value)+suffix:automatic);
        return options;
    };
    const auto bitrate_options=[](std::initializer_list<int> values, int cap){
        std::vector<std::pair<int,std::string>> options;
        for (int value:values) if (value<=cap) options.emplace_back(value,bitrate_label(value));
        return options;
    };

    if (category_==0) {
        const auto codec=[&](const char* name, std::string detail, bool VideoSettings::* flag) {
            toggle(name,std::move(detail),c.*flag,[flag](auto& next){next.*flag=!(next.*flag);next.codec=CodecPref::Auto;});
        };
        codec("H.264",label("Reliable video on most devices.","Надёжное видео на большинстве устройств."),&VideoSettings::allow_h264);
        codec("HEVC",label("Sharper video at the same bitrate on devices with H.265 support.",
                           "Более чёткое видео при том же битрейте на устройствах с поддержкой H.265."),&VideoSettings::allow_hevc);
        codec("AV1",label("Efficient video compression on devices with AV1 support.",
                          "Эффективно сжимает видео на устройствах с поддержкой AV1."),&VideoSettings::allow_av1);
        if (has_pyrowave) {
            codec("PyroWave",label("Experimental codec for clients that support PyroWave.",
                               "Экспериментальный кодек для клиентов с поддержкой PyroWave."),&VideoSettings::allow_pyrowave);
            require(c.encoder.hardware,label("Hardware encoding","Аппаратное кодирование"));
        }
        const bool pyro=uses_pyrowave(c);
        const bool standard=c.ffmpeg_enabled();
        const std::string standard_codecs="H.264 / HEVC / AV1";
        using Size=std::pair<int,int>;
        const auto resolution=[&](Size size){
            return size.first?std::to_string(size.first)+"×"+std::to_string(size.second):automatic;
        };
        const Size current{c.max_width,c.max_height};
        std::vector<std::pair<Size,std::string>> sizes;
        for (Size size: {Size{0,0},{854,480},{1280,720},{1600,900},{1920,1080},{2560,1440},{3840,2160},{7680,4320}})
            sizes.emplace_back(size,resolution(size));
        select(label("Resolution limit","Лимит разрешения"),
               label("Limits how many pixels the stream can send. A lower resolution saves bandwidth.",
                     "Ограничивает размер картинки. Меньшее разрешение экономит трафик."),
               current,resolution(current),sizes,[](auto& next,Size size){next.max_width=size.first;next.max_height=size.second;});
        select(label("Frame rate limit","Лимит частоты кадров"),
               label("Caps frames per second. Higher values make movement smoother and use more bandwidth.",
                     "Ограничивает число кадров в секунду. Чем выше лимит, тем плавнее движение и больше трафика."),
               c.max_fps,std::to_string(c.max_fps)+" FPS",numeric_options({0,24,30,40,45,50,60,90,120}," FPS"),
               [](auto& next,int fps){next.max_fps=fps;});
        select(label("Maximum bitrate","Максимальный битрейт"),
               label("Limits how much data video can send each second. Raise it if the picture looks blocky.",
                     "Ограничивает объём видеоданных в секунду. Увеличь лимит, если картинка распадается на квадраты."),
               bitrate_cap(c),bitrate_label(bitrate_cap(c)),
               bitrate_options({2000,5000,10000,15000,25000,35000,50000,80000,100000,150000,200000,300000,500000},pyro?500000:150000),
               [](auto& next,int value){
                   next.max_bitrate_kbps=value;
                   next.min_bitrate_kbps=std::min(next.min_bitrate_kbps,value);
               });
        toggle(label("Adaptive bitrate","Адаптивный битрейт"),
               label("Reduces bitrate when the network struggles and raises it when the connection recovers.",
                     "Снижает битрейт при проблемах с сетью и повышает его, когда связь восстановится."),
               c.auto_bitrate,[](auto& next){next.auto_bitrate=!next.auto_bitrate;});
        select(label("Minimum bitrate","Минимальный битрейт"),
               label("Sets how far adaptive bitrate can drop when the connection slows down.",
                     "Задаёт нижнюю границу битрейта при замедлении сети, если включена адаптация."),
               c.min_bitrate_kbps,bitrate_label(c.min_bitrate_kbps),bitrate_options({1000,2000,4000,8000,15000,25000,50000},bitrate_cap(c)),
               [](auto& next,int value){next.min_bitrate_kbps=value;});
        require(c.auto_bitrate,label("Adaptive bitrate","Адаптивный битрейт"));
        select(label("Video quality","Качество видео"),
               label("Choose how much work the encoder does. Higher quality needs more processing time.",
                     "Задаёт, сколько работы выполняет кодировщик. Высокое качество может увеличить время кодирования."),
               c.quality,automatic,{{EncodeQuality::Auto,automatic},{EncodeQuality::Fast,label("Fast","Быстро")},
                                    {EncodeQuality::Balanced,label("Balanced","Баланс")},{EncodeQuality::Beautiful,label("High quality","Качество")}},
               [](auto& next,EncodeQuality quality){next.quality=quality;});
        require(standard,standard_codecs);
        toggle(label("Hardware encoding","Аппаратное кодирование"),
               label("Uses the graphics chip to encode video and reduce CPU load.",
                     "Кодирует видео на графическом чипе, чтобы разгрузить процессор."),
               c.encoder.hardware,[](auto& next){next.encoder.hardware=!next.encoder.hardware;});
        select(label("Software encoder threads","Потоки программного кодировщика"),
               label("Sets how many CPU threads encode video in software. Auto lets the encoder decide.",
                     "Задаёт число потоков CPU для кодирования видео. В режиме «Авто» число потоков выбирает кодировщик."),
               c.encoder.software_threads,std::to_string(c.encoder.software_threads),numeric_options({0,1,2,4,6,8,12,16,24,32,64},""),
               [](auto& next,int threads){next.encoder.software_threads=threads;});
        require(standard,standard_codecs);
        select(label("Encoding latency","Задержка кодирования"),
               label("Lower modes shorten the time between capture and sending the frame.",
                     "Режимы с низкой задержкой сокращают время от захвата кадра до отправки."),
               c.latency,automatic,{{LatencyMode::Balanced,label("Balanced","Баланс")},{LatencyMode::Low,label("Low","Низкая")},
                                    {LatencyMode::UltraLow,label("Ultra low","Сверхнизкая")}},
               [](auto& next,LatencyMode mode){next.latency=mode;});
        require(standard,standard_codecs);
        toggle(label("Bitrate overlay","Индикатор битрейта"),
               label("Shows the current bitrate on top of the SDR stream.","Показывает текущий битрейт поверх SDR-трансляции."),
               c.show_overlay,[](auto& next){next.show_overlay=!next.show_overlay;});
        if (has_pyrowave) {
            toggle(label("Full color detail (4:4:4)","Полная детализация цвета (4:4:4)"),
               label("Keeps more color detail for text and fine edges on supported clients.",
                     "Сохраняет детали цвета у текста и тонких линий на совместимых клиентах."),
                   c.encoder.yuv444,[](auto& next){next.encoder.yuv444=!next.encoder.yuv444;});
            require(pyro,"PyroWave");
        }
        toggle("HDR10",label("Allows HDR where capture and playback support it. Restart ASL to apply.",
                             "Разрешает HDR при поддержке захватом и клиентом. Для применения перезапусти ASL."),
               c.allow_hdr,[](auto& next){next.allow_hdr=!next.allow_hdr;});
        require(c.hdr_codec_enabled(),"HEVC / AV1");
#ifdef ASL_HAVE_NVFBC
        toggle("NvFBC",label("Prefers NVIDIA screen capture on X11. Restart ASL to apply.",
                             "Предпочитает захват экрана через NVIDIA на X11. Для применения перезапусти ASL."),
               c.use_nvfbc,[](auto& next){next.use_nvfbc=!next.use_nvfbc;});
        const auto* wl=std::getenv("WAYLAND_DISPLAY");
        const auto* display=std::getenv("DISPLAY");
        require((!wl || !*wl) && display && *display,"X11");
#endif
    } else if (category_==1) {
        select(label("Stream audio","Звук трансляции"),
               label("Chooses how many audio channels the host sends to the client.",
                     "Задаёт, сколько звуковых каналов хост отправляет клиенту."),
               c.audio_channels,std::to_string(c.audio_channels),
               {{0,label("Off","Выкл.")},{1,label("Mono","Моно")},{2,label("Stereo","Стерео")},{6,"5.1"},{8,"7.1"}},
               [](auto& next,int channels){next.audio_channels=channels;});
#ifndef _WIN32
        activate(label("Remote microphone sink","Выход удалённого микрофона"),
                 label("Routes the client's microphone to a named audio output on this PC.",
                       "Направляет звук с микрофона клиента на указанный аудиовыход этого ПК."),
                 c.microphone_sink.empty()?label("Off","Выкл."):c.microphone_sink,
                 [this,sink=c.microphone_sink]{modal_=Modal::Microphone;edit_text_=sink;field_=0;focus_=-1;});
#endif
    } else if (category_==2) {
        toggle(label("Low latency networking","Низкая задержка сети"),
               label("Keeps the network send queue short for a quicker response to controls.",
                     "Сокращает очередь отправки пакетов, чтобы управление отзывалось быстрее."),
               c.low_latency_networking,[](auto& next){next.low_latency_networking=!next.low_latency_networking;});
        toggle(label("Prioritize network traffic","Приоритет сетевого трафика"),
               label("Marks stream packets as higher priority on networks that honor these marks.",
                     "Помечает пакеты трансляции как приоритетные для сетей, которые учитывают такие метки."),
               c.prioritize_network_traffic,[](auto& next){next.prioritize_network_traffic=!next.prioritize_network_traffic;});
        activate(label("Connection PIN","PIN подключения"),
                 label("Asks the client for a PIN before each stream. Open to set or clear the PIN.",
                       "Запрашивает PIN перед каждой трансляцией. Открой, чтобы задать или сбросить PIN."),
                 c.stream_pin_enabled?label("On","Вкл."):label("Off","Выкл."),
                 [this]{modal_=Modal::Pin;edit_text_.clear();field_=0;focus_=-1;});
    } else if (category_==3) {
        toggle(label("Remote control","Удалённое управление"),
               label("Lets the connected client control this PC with a keyboard, mouse or gamepad.",
                     "Разрешает клиенту управлять этим ПК с клавиатуры, мыши или геймпада."),
               c.allow_input,[](auto& next){next.allow_input=!next.allow_input;});
        toggle(label("Virtual gamepad","Виртуальный геймпад"),
#ifdef _WIN32
               label("Emulates an Xbox 360 controller. Install ViGEmBus and reconnect.",
                     "Эмулирует геймпад Xbox 360. Установи ViGEmBus и подключись заново."),
#else
               label("Uses uinput for gamepad and motion controls. Reconnect to enable.",
                     "Использует uinput для геймпада и датчиков движения. Для включения подключись заново."),
#endif
               c.allow_gamepad,[](auto& next){next.allow_gamepad=!next.allow_gamepad;});
        require(c.allow_input,label("Remote control","Удалённое управление"));
    } else {
        toggle(label("Light theme","Светлая тема"),
               label("Switches the application to a light background.","Переключает приложение на светлый фон."),
               c.light_theme,[](auto& next){next.light_theme=!next.light_theme;});
        rows.push_back({label("Language","Язык"),
                        label("Changes the language of the AnySteamLink interface.","Меняет язык интерфейса AnySteamLink."),
                        language_name(ui_languages[language_]),{},{},language_choices()});
        activate(label("Preview remote launcher","Посмотреть меню запуска"),
                 label("Opens the profile menu that a connected client sees.",
                       "Показывает меню профилей, которое увидит подключённый клиент."),
                 label("Open","Открыть"),[this]{
                     fullscreen_=true; remote_launcher_=false; launcher_focus_=0; focus_=-1;
                     SDL_SetWindowFullscreen(win_,SDL_WINDOW_FULLSCREEN_DESKTOP);
                 });
    }

    constexpr int row_h=46, stride=52;
    const int y=r.y+60, details_w=std::clamp(r.w/3,173,300);
    const int list_x=r.x+details_w+14, list_w=r.x+r.w-list_x;
    const int visible=std::max(1,(r.h-60-39+stride-row_h)/stride);
    const int max_scroll=std::max(0,int(rows.size())-visible);
    scroll_=std::clamp(scroll_,0,max_scroll);
    selected_setting_=std::clamp(selected_setting_,0,int(rows.size())-1);
    int details=selected_setting_;
    SDL_Rect anchor{};
    for (int i=scroll_;i<int(rows.size()) && i<scroll_+visible;++i) {
        const auto& setting=rows[i];
        const SDL_Rect line{list_x,y+(i-scroll_)*stride,list_w,row_h};
        const bool hover=open_choice_<0 && inside(line,mx_,my_);
        if (hover || focus_==int(targets_.size()) || (setting.available && focus_==int(targets_.size())+1)) details=i;
        round(line,10,hover || i==selected_setting_?t_.hover:t_.raised);
        const int control_width=setting.enabled?65:std::clamp(list_w/3,118,180);
        const SDL_Rect control{line.x+line.w-control_width-6,line.y+5,control_width,line.h-10};
        text(body_,setting.title,line.x+12,line.y+12,setting.available?t_.text:t_.muted,line.w-control_width-27);
        action(line,[this,i]{selected_setting_=i;});
        if (!setting.available) {
            text(body_,"—",control.x+control.w/2,line.y+12,t_.muted,control.w,true);
        } else if (setting.enabled) {
            toggle_switch(control,*setting.enabled,[this,i,update=setting.activate]{selected_setting_=i;update();});
        } else if (!setting.choices.empty()) {
            button(control,setting.value+" ▾",[this,i]{selected_setting_=open_choice_=i;focus_=-1;});
            if (i==open_choice_) anchor=control;
        } else button(control,setting.value,[this,i,update=setting.activate]{selected_setting_=i;update();});
    }
    const auto& detail=rows[details];
    const SDL_Rect tile{r.x,y,details_w,202};
    card(tile,t_.raised,14);
    const int after_title=paragraph(detail.title,tile.x+15,tile.y+14,tile.w-30,false,true);
    paragraph(detail.detail,tile.x+15,after_title+8,tile.w-30);
    if (max_scroll>0) {
        const int foot=y+visible*stride+1;
        text(small_,std::to_string(scroll_+1)+"–"+std::to_string(std::min(int(rows.size()),scroll_+visible))+
             " / "+std::to_string(rows.size()),list_x+5,foot+7,t_.muted);
        if (scroll_>0) button({list_x+list_w-79,foot,35,29},"↑",[this]{scroll_=std::max(0,scroll_-3);});
        if (scroll_<max_scroll) button({list_x+list_w-35,foot,35,29},"↓",[this,max_scroll]{scroll_=std::min(max_scroll,scroll_+3);});
    }
    if (open_choice_>=0 && anchor.w) {
        const auto& choices=rows[open_choice_].choices;
        popup(anchor,r,choices,choices.size()>8 || choices.front().language?2:1);
    }
}

}
