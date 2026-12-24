// The theme of the system in the mode chosen in the preferences.
#pragma once

#include <string_view>
#include <ui/theme.h>

// Only the colors of the mode change: the window buttons, the accent, the fonts
// and the icons stay the ones of the system.
inline cutefish::ui::Theme themeForChoice(const cutefish::ui::Theme& system, std::string_view choice)
{
    using cutefish::ui::Theme;
    if ((choice != "dark" && choice != "light") || system.darkMode == (choice == "dark"))
        return system;
    const Theme mode = choice == "dark" ? Theme::dark() : Theme::light();
    Theme theme = system;
    theme.darkMode = mode.darkMode;
    theme.background = mode.background;
    theme.secondBackground = mode.secondBackground;
    theme.alternateBackground = mode.alternateBackground;
    theme.text = mode.text;
    theme.disabledText = mode.disabledText;
    return theme;
}
