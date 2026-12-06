#pragma once

#include "localization.h"
#include <array>
#include <string>
#include <vector>

// Task Scheduler Admin Autostart
BOOL IsAdminAutostartEnabled();
BOOL SetAdminAutostart(BOOL enable);

enum ShortcutAction { SwitchLayoutAction, CorrectLayoutAction, CycleCaseAction, ShortcutCount };

struct Shortcut {
    UINT key;
    UINT modifiers;
};

inline constexpr std::array<Shortcut, ShortcutCount> DefaultShortcuts = {{
    {VK_CAPITAL, 0}, {VK_CAPITAL, MOD_CONTROL}, {VK_CAPITAL, MOD_SHIFT}
}};
inline constexpr WCHAR DisabledLayoutShortcut[] = L"-";

bool IsSupportedShortcut(Shortcut shortcut);
bool SameShortcut(Shortcut first, Shortcut second);

struct RecapsOptions {
    std::array<Shortcut, ShortcutCount> shortcuts = DefaultShortcuts;
    std::array<std::wstring, 2> altShiftLayouts;
    bool convertSelection = true;
    bool correctLastWord = false;
    bool caretIndicator = true;
    bool soundFeedback = false;
    Ui::Language language = Ui::Language::Windows;
};

struct SettingsLayout {
    std::wstring id;
    std::wstring name;
    bool enabled;
};

struct SettingsDialogData {
    RecapsOptions options;
    std::vector<SettingsLayout> layouts;
    std::vector<std::wstring> ignoredApps;
    std::wstring activeApp;
    size_t maxIgnoredApps;
};

bool ShowSettingsDialog(HWND parent, SettingsDialogData& data);
