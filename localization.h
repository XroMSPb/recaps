#pragma once

#include <atomic>
#include <windows.h>

namespace Ui {
enum class Language : DWORD { Windows, English, Russian };

constexpr Language DecodeLanguage(DWORD value) {
    switch (value) {
    case (DWORD)Language::English: return Language::English;
    case (DWORD)Language::Russian: return Language::Russian;
    default: return Language::Windows;
    }
}

inline std::atomic<Language> language{Language::Windows};

inline void SetLanguage(Language value) {
    language.store(value, std::memory_order_relaxed);
}

inline bool IsRussian() {
    switch (language.load(std::memory_order_relaxed)) {
    case Language::Russian: return true;
    case Language::English: return false;
    default: return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    }
}

inline const WCHAR* Text(const WCHAR* english, const WCHAR* russian) {
    return IsRussian() ? russian : english;
}

struct Phrase {
    const WCHAR* english;
    const WCHAR* russian;

    const WCHAR* Get() const { return Text(english, russian); }
};
}
