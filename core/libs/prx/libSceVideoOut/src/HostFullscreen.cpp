#include "prx/libSceVideoOut/include/HostFullscreen.hpp"
#include <cstdio>
#include <cstring>

HostFullscreenMode ParseHostFullscreenMode(const char* value, bool* unrecognized) {
    if (unrecognized != nullptr) *unrecognized = false;
    if (value == nullptr || *value == '\0') return HostFullscreenMode::Windowed;
    if (std::strcmp(value, "0") == 0 || std::strcmp(value, "windowed") == 0) return HostFullscreenMode::Windowed;
    if (std::strcmp(value, "1") != 0 && std::strcmp(value, "borderless") != 0 && unrecognized != nullptr) *unrecognized = true;
    return HostFullscreenMode::Borderless;
}

bool WindowModeStartsBorderless(const char* value) {
    return value != nullptr && std::strcmp(value, "borderless") == 0;
}

std::string HostFullscreenWarning(const char* value) {
    std::string sanitized;
    if (value != nullptr) {
        for (const char* p = value; *p != '\0'; ++p) {
            const unsigned char ch = static_cast<unsigned char>(*p);
            if (ch == '\r') {
                sanitized += "\\r";
            } else if (ch == '\n') {
                sanitized += "\\n";
            } else if (ch == '\t') {
                sanitized += "\\t";
            } else if (ch < 0x20 || ch == 0x7f) {
                static constexpr char hex[] = "0123456789abcdef";
                sanitized += "\\x";
                sanitized += hex[ch >> 4];
                sanitized += hex[ch & 0x0f];
            } else {
                sanitized += *p;
            }
        }
    }
    return "DisplayWindow: ANYPS5_FULLSCREEN='" + sanitized + "' is not 0, 1, windowed or borderless; treating it as borderless";
}

std::optional<HostWindowRect> BorderlessCoverRect(HostWindowRect display) {
    if (display.width <= 0 || display.height <= 0) return std::nullopt;
    return display;
}

HostFullscreenState::HostFullscreenState(IHostFullscreenWindow& window) : window(window) {}

void HostFullscreenState::Adopt(HostFullscreenMode mode, HostWindowSize size, Clock::time_point now) {
    windowedSize = size;
    if (mode == HostFullscreenMode::Borderless) wanted = true;
    Update(now);
}

void HostFullscreenState::Toggle(Clock::time_point now) {
    wanted = !wanted.value_or(begun.value_or(window.IsFullscreen()));
    tries = 0;
    notBefore = {};
    Update(now);
}

void HostFullscreenState::Update(Clock::time_point now) {
    if (begun) finish(now);
    if (begun || !wanted || window.IsSwitching() || now < notBefore) return;
    const bool target = *wanted;
    wanted.reset();
    if (target == window.IsFullscreen()) return;
    begin(target, now);
    finish(now);
}

bool HostFullscreenState::Settled() const {
    return !begun && !wanted && !window.IsSwitching();
}

void HostFullscreenState::begin(bool fullscreen, Clock::time_point now) {
    sizeBefore = window.Size();
    begun = fullscreen;
    begunAt = now;
    tries++;
    window.SetFullscreen(fullscreen);
}

void HostFullscreenState::finish(Clock::time_point now) {
    const bool late = now - begunAt >= SwitchLimit;
    if (window.IsSwitching() && !late) return;
    if (window.IsSwitching()) window.StopWaiting();
    const bool target = *begun;
    const bool actual = window.IsFullscreen();
    begun.reset();
    if (actual != target) {
        const bool again = !late && !wanted && tries < SwitchTries;
        if (again) {
            wanted = target;
            notBefore = now + RetryPause;
        }
        std::fprintf(stderr, "[videoout] macOS %s to %s fullscreen (try %d of %d), the window stays %s and the game goes on%s\n", late ? "did not answer a request" : "refused", target ? "enter" : "leave", tries, SwitchTries, actual ? "fullscreen" : "windowed", again ? "; asking again" : "");
        return;
    }
    tries = 0;
    if (target) {
        if (sizeBefore.width > 0 && sizeBefore.height > 0) windowedSize = sizeBefore;
    } else if (windowedSize.width > 0 && windowedSize.height > 0 && !(window.Size() == windowedSize)) {
        window.SetSize(windowedSize);
    }
}

void HostFullscreenState::Refresh(bool titleReadsMouse) {
    const bool hide = window.IsFullscreen() && !titleReadsMouse;
    if (hide == cursorHidden) return;
    window.ShowCursor(!hide);
    cursorHidden = hide;
}

void HostFullscreenState::Release() noexcept {
    if (!cursorHidden) return;
    cursorHidden = false;
    try {
        window.ShowCursor(true);
    } catch (...) {
    }
}
