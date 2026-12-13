#pragma once
#include <array>
#include <string_view>

namespace asl {
struct UiLanguage {
    const char* code;
    const char* name;
    const char* flag;
    const char* greeting;
    const char* latin_name = nullptr;
    long font_face = -1;
};

inline constexpr std::array ui_languages{
    UiLanguage{"en", "English", "gb", "Hello"},
    UiLanguage{"ru", "Русский", "ru", "Привет"},
    UiLanguage{"es", "Español", "es", "Hola"},
    UiLanguage{"pt", "Português", "pt", "Olá"},
    UiLanguage{"de", "Deutsch", "de", "Hallo"},
    UiLanguage{"ja", "日本語", "jp", "こんにちは", "Japanese", 0},
    UiLanguage{"zh", "简体中文", "cn", "你好", "Chinese (Simplified)", 2},
    UiLanguage{"ko", "한국어", "kr", "안녕하세요", "Korean", 1},
};

inline size_t ui_language_index(std::string_view code) {
    for (size_t i = 0; i < ui_languages.size(); ++i)
        if (ui_languages[i].code == code) return i;
    return 0;
}
}
