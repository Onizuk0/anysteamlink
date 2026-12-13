#include "ui/host_ui.hpp"
#include "protocol/udp_session.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unistd.h>

using namespace asl;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Failed at %d: %s (%s)\n", __LINE__, #x, SDL_GetError()); std::abort(); } } while (false)

namespace {
void push(SDL_Event event) { CHECK(SDL_PushEvent(&event) == 1); }
void click(int x,int y) {
    SDL_Event e{};
    e.type=SDL_MOUSEBUTTONDOWN;
    e.button.button=SDL_BUTTON_LEFT;
    e.button.x=x; e.button.y=y;
    push(e);
    e.type=SDL_MOUSEBUTTONUP;
    push(e);
}
void key(SDL_Keycode code) {
    SDL_Event e{};
    e.type=SDL_KEYDOWN;
    e.key.keysym.sym=code;
    push(e);
}
void type(std::string_view value) {
    while (!value.empty()) {
        SDL_Event e{};
        e.type=SDL_TEXTINPUT;
        // SDL limits each text event to 31 UTF-8 bytes.
        size_t count=std::min(value.size(),sizeof(e.text.text)-1);
        while (count<value.size() && (uint8_t(value[count])&0xc0)==0x80) --count;
        std::copy_n(value.data(),count,e.text.text);
        push(e);
        value.remove_prefix(count);
    }
}
void quit() { SDL_Event event{}; event.type=SDL_QUIT; push(event); }
void next_slide() {
    click(776,595);
    std::this_thread::sleep_for(std::chrono::milliseconds(520));
}
void wait_for_file(const std::string& path,const std::string& expected) {
    for (int attempt=0;attempt<100;++attempt) {
        std::ifstream file(path);
        std::string line;
        if (std::getline(file,line) && line==expected) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(false);
}
}

int main() {
    char dir[]="/tmp/asl-ui-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root=dir;
    const auto path=root+"/host.ini";
    std::ofstream(path) << "host_name=Test (ASL)\napp=legacy|Legacy|true||0\n";
    HostConfig cfg,saved;
    CHECK(cfg.load(path));
    CHECK(cfg.apps.size()==2 && cfg.apps[1].id=="legacy" && !cfg.onboarding_done);
    std::mutex mutex;
    DiscoveryServer discovery(cfg,mutex,path);
    UdpSession session(cfg,mutex);
    HostUI ui(cfg,mutex,path,discovery,&session);
    CHECK(ui.init());

    // Pick Russian, move through both illustrated panels and complete quick setup.
    std::thread setup([] {
        click(530,376); click(558,430);
        for (int i=0;i<3;++i) next_slide();
        click(520,427);
        std::this_thread::sleep_for(std::chrono::milliseconds(520));
        click(797,301);
        click(776,595);
        quit();
    });
    CHECK(ui.run_setup());
    setup.join();
    SDL_FlushEvent(SDL_QUIT);
    CHECK(saved.load(path) && saved.onboarding_done && saved.ui_language=="ru" && !saved.encoder.hardware);

    auto run=[&]{ quit(); ui.run(); CHECK(saved.load(path)); };
    // The two legacy profiles precede the card for creating one.
    click(650,420);
    click(280,205);
    type("Проверка");
    const std::string start="printf start | cat > launch";
    const std::string stop="printf stop | cat > exit";
    click(280,340);type(start);
    click(280,412);type(stop);
    click(280,482);type(root);
    key(SDLK_RETURN);
    run();
    CHECK(saved.apps.size()==3);
    CHECK(saved.apps.back().name=="Проверка" && saved.apps.back().command==start &&
          saved.apps.back().stop_command==stop && saved.apps.back().workdir==root);

    ui.enter_fullscreen_launcher();
    key(SDLK_RIGHT);key(SDLK_RIGHT);key(SDLK_RETURN);
    run();
    wait_for_file(root+"/launch","start");
    ui.session_ended();
    run();
    wait_for_file(root+"/exit","stop");

    click(45,232); // Settings
    click(970,194); // Toggle H.264 in the Video tab.
    run();
    CHECK(!saved.allow_h264 && saved.allow_hevc);
#ifdef ASL_HAS_PYROWAVE
    click(970,349); // PyroWave requires hardware encoding.
    click(990,650); click(990,650); // Scroll six rows.
    click(970,609); // 4:4:4 is unavailable.
    run();
    CHECK(!saved.allow_pyrowave && !saved.encoder.yuv444);
    click(970,401); // Hardware encoding
    click(970,609); // Still no PyroWave.
    run();
    CHECK(saved.encoder.hardware && !saved.encoder.yuv444);
    click(191,125); // Back to the start of Video
    click(970,349);
    click(990,650); click(990,650);
    click(970,609);
    run();
    CHECK(saved.allow_pyrowave && saved.encoder.yuv444);
#endif
    click(735,125); // Controls
    click(970,194); // Disable remote control
    click(970,246); // Gamepad must be locked.
    run();
    CHECK(!saved.allow_input && saved.allow_gamepad);
    click(970,194);
    click(970,246);
    run();
    CHECK(saved.allow_input && !saved.allow_gamepad);
    click(375,125); // Audio tab
    click(927,194); // Stream audio dropdown
    click(920,353); // 5.1
    run();
    CHECK(saved.audio_channels==6);
    click(555,125); // Network tab
    click(923,290);type("4321");key(SDLK_RETURN);
    run();
    CHECK(saved.stream_pin_enabled && saved.stream_pin_matches("4321"));

    click(925,125); // General tab
    click(925,243); // Language dropdown
    click(760,409); // Simplified Chinese
    run();
    CHECK(saved.ui_language=="zh");

    IncomingStreamSession request;
    request.session_key.resize(16);
    request.authorize=[] {std::abort();return false;};
    uint16_t port=0;
    CHECK(session.start(request,port));
    click(944,64);
    run();
    CHECK(!session.is_active());
    session.stop();

    click(44,680); // Light theme.
    run();
    CHECK(saved.light_theme);
    click(44,387); // About
    click(242,517); // First launch
    run();
    CHECK(saved.onboarding_done); // An interrupted replay must not reset the next startup.
    std::thread replay([&] {
        click(530,376); click(420,430); // Select English.
        for (int attempt=0;attempt<100;++attempt) {
            HostConfig current;
            if (current.load(path) && current.ui_language=="en") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        for (int i=0;i<3;++i) next_slide();
        click(530,487);
        quit();
    });
    CHECK(ui.run_setup());
    replay.join();
    SDL_FlushEvent(SDL_QUIT);
    CHECK(saved.load(path) && saved.onboarding_done && saved.light_theme && saved.ui_language=="en");
    std::filesystem::remove_all(dir);
}
