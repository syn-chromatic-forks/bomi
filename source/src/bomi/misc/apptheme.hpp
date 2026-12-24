#ifndef APPTHEME_HPP
#define APPTHEME_HPP

// Dark mode for all windows, menus and title bars. Light is the "Window style" of the preferences, untouched.
class AppTheme {
public:
    enum Mode { FollowSystem, Light, Dark };
    static auto setMode(int mode) -> void;
    static auto isDark() -> bool;
};

#endif // APPTHEME_HPP
