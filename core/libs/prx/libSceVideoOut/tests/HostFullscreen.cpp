#include "prx/libSceVideoOut/include/DisplayWindow.hpp"
#include "prx/libSceVideoOut/include/HostFullscreen.hpp"
#include "prx/libSceVideoOut/include/MainThread.hpp"
#include "tests/HostMainThread.hpp"
#include "prx/libSceVideoOut/include/MacFullscreen.hpp"
#include "SDL_syswm.h"
#import <AppKit/AppKit.h>
#include <IOKit/IOKitLib.h>
#import <objc/runtime.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <algorithm>
#include <functional>
#include <thread>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

static void Require(bool value, const char* reason) {
    if (!value) {
        std::fprintf(stderr, "%s\n", reason);
        std::abort();
    }
}

class FakeWindow final : public IHostFullscreenWindow {
public:
    bool fullscreen = false;
    bool restoresSize = true;
    bool failTransition = false;
    bool slow = false;
    bool switching = false;
    bool asked = false;
    bool failCursor = false;
    HostWindowSize size{1280, 720};
    HostWindowSize desktop{1920, 1080};
    HostWindowSize beforeFullscreen{};
    bool cursorShown = true;
    int cursorCalls = 0;
    int fullscreenCalls = 0;
    int sizeCalls = 0;

    bool IsFullscreen() const override { return fullscreen; }
    bool IsSwitching() const override { return switching; }
    void SetFullscreen(bool value) override {
        fullscreenCalls++;
        asked = value;
        switching = true;
        if (!slow) Answer();
    }
    void StopWaiting() override { switching = false; }
    void Answer() {
        switching = false;
        if (failTransition) return;
        Become(asked);
    }
    void Become(bool value) {
        if (value) {
            beforeFullscreen = size;
            size = desktop;
        } else if (restoresSize) {
            size = beforeFullscreen;
        }
        fullscreen = value;
    }
    HostWindowSize Size() const override { return size; }
    void SetSize(HostWindowSize value) override {
        sizeCalls++;
        size = value;
    }
    void ShowCursor(bool show) override {
        cursorCalls++;
        if (failCursor) throw std::runtime_error("cursor refused");
        cursorShown = show;
    }
};

static void ToggleTest() {
    FakeWindow window;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size);
    Require(window.fullscreenCalls == 0 && window.sizeCalls == 0, "adopting windowed touched the window");
    state.Toggle();
    Require(window.fullscreen && window.size == window.desktop, "toggle did not enter fullscreen");
    state.Toggle();
    Require(!window.fullscreen && window.size == HostWindowSize{1280, 720}, "toggle did not leave fullscreen at the windowed size");
    Require(window.sizeCalls == 0, "a window that restores its own size was resized again");
    window.size = {1000, 562};
    state.Toggle();
    state.Toggle();
    Require(window.size == HostWindowSize{1000, 562}, "a resize between toggles was not remembered");
}

static void RestoreSizeTest() {
    FakeWindow window;
    window.restoresSize = false;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size);
    state.Toggle();
    state.Toggle();
    Require(!window.fullscreen && window.sizeCalls == 1 && window.size == HostWindowSize{1280, 720}, "a window that stays at the desktop size was not restored");
    window.size = {0, 0};
    state.Toggle();
    state.Toggle();
    Require(!window.fullscreen && window.sizeCalls == 2 && window.size == HostWindowSize{1280, 720}, "a minimized toggle overwrote the adopted windowed size");
}

static void AdoptTest() {
    FakeWindow created;
    created.fullscreen = true;
    created.size = created.desktop;
    HostFullscreenState started(created);
    started.Adopt(HostFullscreenMode::Borderless, {960, 540});
    Require(created.fullscreenCalls == 0, "adopting a window created fullscreen switched it again");
    started.Toggle();
    Require(!created.fullscreen && created.size == HostWindowSize{960, 540}, "leaving fullscreen from a fullscreen start did not give the creation size");

    FakeWindow plain;
    HostFullscreenState requested(plain);
    requested.Adopt(HostFullscreenMode::Borderless, plain.size);
    Require(plain.fullscreen && plain.fullscreenCalls == 1, "borderless mode did not enter fullscreen");
    requested.Toggle();
    Require(!plain.fullscreen && plain.size == HostWindowSize{1280, 720}, "leaving a borderless start lost the windowed size");
}

static void FailureTest() {
    using Clock = HostFullscreenState::Clock;
    Clock::time_point now{};
    FakeWindow window;
    window.restoresSize = false;
    HostFullscreenState state(window);
    const auto giveUp = [&] {
        for (int step = 0; step < 100; ++step) state.Update(now += HostFullscreenState::RetryPause);
    };
    state.Adopt(HostFullscreenMode::Windowed, window.size, now);
    window.size = {800, 600};
    window.failTransition = true;
    state.Toggle(now);
    Require(window.fullscreenCalls == 1 && !state.Settled(), "a refused transition is not asked for again");
    state.Update(now + HostFullscreenState::RetryPause - std::chrono::milliseconds(1));
    Require(window.fullscreenCalls == 1, "a refused transition was asked for again at once");
    giveUp();
    Require(window.fullscreenCalls == HostFullscreenState::SwitchTries && state.Settled(), "a refused transition was not given up");
    Require(!window.fullscreen && window.size == HostWindowSize{800, 600} && window.sizeCalls == 0, "a refused transition changed the window");
    window.failTransition = false;
    window.size = {0, 0};
    state.Toggle(now);
    Require(window.fullscreen, "toggle did not work after a refused transition");
    state.Toggle(now);
    Require(!window.fullscreen && window.size == HostWindowSize{1280, 720}, "a refused transition overwrote the saved windowed size");
    state.Toggle(now);
    window.failTransition = true;
    const int sizeCalls = window.sizeCalls;
    state.Toggle(now);
    giveUp();
    Require(window.fullscreen && window.sizeCalls == sizeCalls && state.Settled(), "a refused way back resized the fullscreen window");
    state.Toggle(now);
    window.failTransition = false;
    state.Update(now += HostFullscreenState::RetryPause);
    Require(!window.fullscreen && state.Settled(), "the second try did not leave fullscreen");
    window.failTransition = true;
    state.Toggle(now);
    const int calls = window.fullscreenCalls;
    state.Toggle(now);
    giveUp();
    Require(!window.fullscreen && window.fullscreenCalls == calls && state.Settled(), "toggling back did not end the tries");
}

static void SlowSwitchTest() {
    using Clock = HostFullscreenState::Clock;
    const Clock::time_point start{};
    FakeWindow window;
    window.slow = true;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Borderless, window.size, start);
    Require(!window.fullscreen && window.fullscreenCalls == 1 && !state.Settled(), "a slow start did not go on in the window");
    state.Update(start + std::chrono::seconds(4));
    Require(window.fullscreenCalls == 1 && !state.Settled(), "a slow switch was asked for twice");
    window.Answer();
    state.Update(start + std::chrono::seconds(5));
    Require(window.fullscreen && state.Settled(), "a slow switch was not taken over");
    state.Toggle(start + std::chrono::seconds(6));
    window.Answer();
    state.Update(start + std::chrono::seconds(7));
    Require(!window.fullscreen && window.size == HostWindowSize{1280, 720} && state.Settled(), "a slow way back lost the windowed size");
}

static void RepeatedToggleTest() {
    using Clock = HostFullscreenState::Clock;
    const Clock::time_point now{};
    FakeWindow window;
    window.slow = true;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size, now);
    state.Toggle(now);
    state.Toggle(now);
    Require(window.fullscreenCalls == 1, "a second toggle cut into the running switch");
    window.Answer();
    state.Update(now);
    Require(window.fullscreenCalls == 2 && !window.asked, "the second toggle was lost");
    window.Answer();
    state.Update(now);
    Require(!window.fullscreen && state.Settled(), "two quick toggles did not end in the window");
    state.Toggle(now);
    state.Toggle(now);
    state.Toggle(now);
    window.Answer();
    state.Update(now);
    Require(window.fullscreen && window.fullscreenCalls == 3 && state.Settled(), "three quick toggles did not end in fullscreen after one switch");
}

static void UnansweredSwitchTest() {
    using Clock = HostFullscreenState::Clock;
    const Clock::time_point start{};
    FakeWindow window;
    window.slow = true;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size, start);
    state.Toggle(start);
    state.Update(start + HostFullscreenState::SwitchLimit - std::chrono::milliseconds(1));
    Require(!state.Settled(), "an unanswered switch was given up early");
    state.Update(start + HostFullscreenState::SwitchLimit);
    Require(state.Settled() && !window.fullscreen && window.sizeCalls == 0, "an unanswered switch was not given up");
    state.Toggle(start + std::chrono::seconds(20));
    window.Answer();
    state.Update(start + std::chrono::seconds(21));
    Require(window.fullscreen && state.Settled(), "toggle did not work after an unanswered switch");
}

static void SwitchByMacTest() {
    FakeWindow window;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size);
    window.Become(true);
    state.Update();
    Require(window.fullscreen && window.fullscreenCalls == 0, "a switch by macOS was undone");
    state.Toggle();
    Require(!window.fullscreen && window.fullscreenCalls == 1, "toggle did not leave the fullscreen macOS entered");
    window.switching = true;
    state.Toggle();
    Require(window.fullscreenCalls == 1, "toggle cut into a switch by macOS");
    window.switching = false;
    window.Become(true);
    state.Update();
    Require(window.fullscreen && window.fullscreenCalls == 1 && state.Settled(), "toggle during a switch by macOS did not end in fullscreen");
}

static void CursorTest() {
    FakeWindow window;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size);
    state.Refresh(false);
    state.Refresh(true);
    Require(window.cursorCalls == 0 && window.cursorShown, "a windowed run touched the cursor");
    state.Toggle();
    state.Refresh(true);
    Require(window.cursorCalls == 0 && window.cursorShown, "the cursor was hidden for a title that reads the mouse");
    state.Refresh(false);
    Require(window.cursorCalls == 1 && !window.cursorShown, "the cursor stayed visible in fullscreen with no mouse in use");
    state.Refresh(false);
    Require(window.cursorCalls == 1, "an unchanged policy touched the cursor again");
    state.Refresh(true);
    Require(window.cursorCalls == 2 && window.cursorShown, "the cursor stayed hidden after the title opened the mouse");
    state.Refresh(false);
    Require(!window.cursorShown, "the cursor was not hidden again");
    state.Toggle();
    state.Refresh(false);
    Require(window.cursorShown, "the cursor stayed hidden after leaving fullscreen");
    const int calls = window.cursorCalls;
    state.Refresh(false);
    state.Release();
    Require(window.cursorCalls == calls, "Release touched a cursor that was already shown");
    state.Toggle();
    state.Refresh(false);
    Require(!window.cursorShown, "the cursor was not hidden on the second fullscreen");
    state.Release();
    Require(window.cursorShown, "Release did not show the cursor it hid");
    state.Release();
    Require(window.cursorCalls == calls + 2, "a second Release touched the cursor");
}

static void ReleaseFailureTest() {
    FakeWindow window;
    HostFullscreenState state(window);
    state.Adopt(HostFullscreenMode::Windowed, window.size);
    state.Toggle();
    state.Refresh(false);
    Require(!window.cursorShown, "the cursor was not hidden before the failing release");
    window.failCursor = true;
    const int calls = window.cursorCalls;
    state.Release();
    Require(window.cursorCalls == calls + 1, "Release did not try to show the cursor");
    state.Release();
    Require(window.cursorCalls == calls + 1, "Release kept retrying after a refused cursor");
    window.failCursor = false;
    state.Refresh(false);
    Require(!window.cursorShown && window.cursorCalls == calls + 2, "the cursor policy did not recover after a refused release");
}

static void ParseTest() {
    Require(ParseHostFullscreenMode(nullptr) == HostFullscreenMode::Windowed, "unset did not stay windowed");
    Require(ParseHostFullscreenMode("") == HostFullscreenMode::Windowed, "empty did not stay windowed");
    Require(ParseHostFullscreenMode("0") == HostFullscreenMode::Windowed, "0 was not windowed");
    Require(ParseHostFullscreenMode("windowed") == HostFullscreenMode::Windowed, "windowed was not windowed");
    Require(ParseHostFullscreenMode("1") == HostFullscreenMode::Borderless, "1 was not borderless");
    Require(ParseHostFullscreenMode("borderless") == HostFullscreenMode::Borderless, "borderless was not borderless");
    for (const char* legacy : {"2", "true", "false", "yes", "on", "off", "exclusive", "Borderless", "00", " 1", "1 ", "-1"}) {
        bool unrecognized = false;
        Require(ParseHostFullscreenMode(legacy, &unrecognized) == HostFullscreenMode::Borderless, (std::string("a documented non-empty value stopped meaning fullscreen: ") + legacy).c_str());
        Require(unrecognized, (std::string("a legacy value was not flagged: ") + legacy).c_str());
    }
    for (const char* known : {"", "0", "windowed", "1", "borderless"}) {
        bool unrecognized = true;
        ParseHostFullscreenMode(known, &unrecognized);
        Require(!unrecognized, (std::string("a recognised value was flagged: ") + known).c_str());
    }
    bool unrecognized = true;
    ParseHostFullscreenMode(nullptr, &unrecognized);
    Require(!unrecognized, "unset was flagged");
    const std::string warning = HostFullscreenWarning("yes please");
    Require(warning.find("ANYPS5_FULLSCREEN") != std::string::npos && warning.find("'yes please'") != std::string::npos, "the warning did not name the variable and the value");
    Require(warning.find('\n') == std::string::npos, "the warning was not one line");
    const std::string nullWarning = HostFullscreenWarning(nullptr);
    Require(nullWarning.find("ANYPS5_FULLSCREEN=''") != std::string::npos, "a null warning did not sanitize to empty");
    Require(nullWarning.find('\r') == std::string::npos && nullWarning.find('\n') == std::string::npos, "a null warning was not one line");
    const std::string multilineWarning = HostFullscreenWarning("1\r\nborderless");
    Require(multilineWarning.find("ANYPS5_FULLSCREEN='1\\r\\nborderless'") != std::string::npos, "the warning did not escape control characters");
    Require(multilineWarning.find('\r') == std::string::npos && multilineWarning.find('\n') == std::string::npos, "the warning contained raw line breaks");
}

static bool Borderless(const DisplayWindow& window) {
    return (SDL_GetWindowFlags(window.Handle()) & SDL_WINDOW_BORDERLESS) != 0;
}

static void BorderlessCoverTest() {
    const auto cover = BorderlessCoverRect(HostWindowRect{1920, 0, 2560, 1440});
    Require(cover.has_value() && *cover == HostWindowRect{1920, 0, 2560, 1440}, "a borderless window does not cover its whole display");
    Require(!BorderlessCoverRect(HostWindowRect{0, 0, 0, 1080}).has_value(), "a display with no width was covered");
    Require(!BorderlessCoverRect(HostWindowRect{0, 0, 1920, 0}).has_value(), "a display with no height was covered");
    Require(!BorderlessCoverRect(HostWindowRect{0, 0, -1, 1080}).has_value(), "a negative display width was covered");
}

static bool Fullscreen(const DisplayWindow& window) {
    return window.IsFullscreen();
}

static bool DisplayRequired() {
    return std::getenv("ANYPS5_REQUIRE_DISPLAY") != nullptr;
}

static bool SkipsWithoutDisplay(const std::string& reason, bool required) {
    return !required && reason.find("Metal support") != std::string::npos;
}

static void SkipPolicyTest() {
    const std::string noMetal = "DisplayWindow: Metal support is either not configured in SDL or not available in current SDL video driver (offscreen) or platform";
    Require(SkipsWithoutDisplay(noMetal, false), "a missing Metal window did not skip");
    Require(!SkipsWithoutDisplay(noMetal, true), "a missing Metal window skipped although a display was required");
    for (const char* unexpected : {"DisplayWindow: failed to decode icon0.png", "DisplayWindow: initial window extent is smaller than the minimum", "DisplayWindow: Vulkan support is either not configured in SDL or not available in current SDL video driver (offscreen) or platform", "DisplayWindow: Failed loading libvulkan.1.dylib: image not found", "SetWindowSubclass failed", "unrelated error mentioning Metal", ""}) {
        Require(!SkipsWithoutDisplay(unexpected, false), (std::string("an unexpected failure was skipped: ") + unexpected).c_str());
    }
}
static std::filesystem::path OwnDirectory() {
    const auto base = std::filesystem::temp_directory_path();
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto directory = base / ("anyps5_host_fullscreen_" + std::to_string(static_cast<long long>(::getpid())) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" + std::to_string(attempt));
        if (std::filesystem::create_directory(directory)) return directory;
    }
    Require(false, "could not create a private test directory");
    return {};
}

class OwnedDirectory {
public:
    OwnedDirectory() : directory(OwnDirectory()), previous(std::filesystem::current_path()) {
        std::filesystem::create_directories(directory / "app0" / "sce_sys");
        std::ofstream(directory / "app0" / "sce_sys" / "param.json") << R"({"titleId":"PPSA00000","localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Fullscreen Test"}}})";
        std::filesystem::current_path(directory);
    }
    ~OwnedDirectory() {
        std::error_code ignored;
        std::filesystem::current_path(previous, ignored);
        std::filesystem::remove_all(directory, ignored);
    }
    OwnedDirectory(const OwnedDirectory&) = delete;
    OwnedDirectory& operator=(const OwnedDirectory&) = delete;
    const std::filesystem::path& Path() const { return directory; }

private:
    std::filesystem::path directory;
    std::filesystem::path previous;
};

static bool VideoAvailable() {
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) == 0) return true;
    Require(!DisplayRequired(), (std::string("a display was required but SDL video failed: ") + SDL_GetError()).c_str());
    std::printf("skipped, no display or Metal device: SDL video driver: %s\n", SDL_GetError());
    return false;
}

static bool Open(DisplayWindow& window) {
    try {
        window.Ensure(640, 360);
    } catch (const std::exception& error) {
        Require(SkipsWithoutDisplay(error.what(), DisplayRequired()), (std::string("window creation failed: ") + error.what()).c_str());
        std::printf("skipped, no display or Metal device: %s\n", error.what());
        return false;
    }
    return true;
}

static int FailedCreateTest() {
    OwnedDirectory owned;
    std::ofstream(owned.Path() / "app0" / "sce_sys" / "icon0.png", std::ios::binary) << "\x89PNG\r\n\x1a\n not an image";
    if (!VideoAvailable()) return 77;
    {
        DisplayWindow window;
        bool thrown = false;
        try {
            window.Ensure(640, 360);
        } catch (const std::exception& error) {
            thrown = std::strstr(error.what(), "icon0.png") != nullptr;
            if (!thrown) {
                Require(SkipsWithoutDisplay(error.what(), DisplayRequired()), (std::string("window creation failed: ") + error.what()).c_str());
                std::printf("skipped, no display or Metal device: %s\n", error.what());
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
                return 77;
            }
        }
        Require(thrown, "a corrupt icon did not stop window creation");
        Require(window.Handle() != nullptr, "the SDL window did not exist when creation failed");
        window.Destroy();
        Require(window.Handle() == nullptr, "Destroy did not release a window whose creation failed");
        window.Destroy();
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return 0;
}

static void SetWindowModeSetting(const char* value) {
    SDL_setenv("ANYPS5_WINDOW_MODE", value, 1);
}

static void SetFullscreenSetting(const char* value) {
    SDL_setenv("ANYPS5_FULLSCREEN", value, 1);
    const char* seen = std::getenv("ANYPS5_FULLSCREEN");
    Require(seen != nullptr && std::strcmp(seen, value) == 0, "the fullscreen setting did not reach the environment that production reads");
}

static void Settle(DisplayWindow& window) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!window.IsSettled()) {
        Require(std::chrono::steady_clock::now() < limit, "the window did not settle in five seconds");
        SDL_PumpEvents();
        window.ServeSwitches();
        SDL_Delay(1);
    }
}

static int WindowTest() {
    OwnedDirectory owned;
    if (!VideoAvailable()) return 77;
    SetFullscreenSetting("windowed");
    HostWindowSize windowed;
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(!Fullscreen(window), "windowed mode opened fullscreen");
        Require((SDL_GetWindowFlags(window.Handle()) & (SDL_WINDOW_METAL | SDL_WINDOW_VULKAN)) == SDL_WINDOW_METAL, "the window was not created for Metal alone");
        SDL_GetWindowSize(window.Handle(), &windowed.width, &windowed.height);
        window.ToggleFullscreen();
        Settle(window);
        Require(Fullscreen(window), "F11 did not enter fullscreen");
        Require(SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE, "the cursor stayed visible in fullscreen with no mouse open");
        window.UpdateTitle();
        window.ToggleFullscreen();
        Settle(window);
        Require(!Fullscreen(window), "F11 did not leave fullscreen");
        Require(SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE, "the cursor stayed hidden after leaving fullscreen");
        HostWindowSize back;
        SDL_GetWindowSize(window.Handle(), &back.width, &back.height);
        Require(back == windowed, "leaving fullscreen did not restore the windowed size");
    }
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        HostWindowSize before;
        SDL_GetWindowSize(window.Handle(), &before.width, &before.height);
        window.ToggleBorderless();
        Settle(window);
        Require(Borderless(window) && !Fullscreen(window), "ToggleBorderless did not remove the decorations without fullscreen");
        SDL_Rect display{};
        Require(SDL_GetDisplayBounds(SDL_GetWindowDisplayIndex(window.Handle()), &display) == 0, "the display bounds were not readable");
        int x = 0;
        int y = 0;
        HostWindowSize covered;
        SDL_GetWindowPosition(window.Handle(), &x, &y);
        SDL_GetWindowSize(window.Handle(), &covered.width, &covered.height);
        Require(x == display.x && y == display.y && covered.width == display.w && covered.height == display.h, "the borderless window does not cover its display");
        window.ToggleBorderless();
        Settle(window);
        HostWindowSize back;
        SDL_GetWindowSize(window.Handle(), &back.width, &back.height);
        Require(!Borderless(window) && back == before, "leaving borderless did not restore the windowed size");
        window.ToggleBorderless();
        Settle(window);
        window.ToggleFullscreen();
        Settle(window);
        Require(Fullscreen(window) && !Borderless(window), "F11 while borderless did not leave borderless before entering fullscreen");
        window.ToggleFullscreen();
        Settle(window);
        Require(!Fullscreen(window) && !Borderless(window), "F11 did not leave fullscreen");
    }
    SetFullscreenSetting("borderless");
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(Fullscreen(window), "borderless mode did not open fullscreen");
        window.ToggleFullscreen();
        Settle(window);
        HostWindowSize back;
        SDL_GetWindowSize(window.Handle(), &back.width, &back.height);
        Require(!Fullscreen(window) && back == windowed, "leaving a fullscreen start did not give the creation size");
    }
    SetFullscreenSetting("windowed");
    SetWindowModeSetting("borderless");
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(Borderless(window) && !Fullscreen(window), "ANYPS5_WINDOW_MODE=borderless did not start borderless");
        window.ToggleBorderless();
        Settle(window);
        Require(!Borderless(window) && !Fullscreen(window), "F2 did not leave a borderless start");
    }
    SetFullscreenSetting("borderless");
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(Fullscreen(window) && !Borderless(window), "a fullscreen start did not take precedence over a borderless window mode");
    }
    SetFullscreenSetting("windowed");
    SetWindowModeSetting("yes");
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(!Borderless(window) && !Fullscreen(window), "a window mode other than borderless started borderless");
    }
    SetFullscreenSetting("yes");
    {
        DisplayWindow window;
        if (!Open(window)) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return 77;
        }
        Settle(window);
        Require(Fullscreen(window), "a legacy non-empty value did not open fullscreen");
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return 0;
}

#undef main


static const char* WhyScreenIsNotInUse() {
    if (CGDisplayIsAsleep(CGMainDisplayID())) return "the display is asleep";
    const io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    const CFTypeRef locked = IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleLocked"), kCFAllocatorDefault, 0);
    const CFTypeRef users = IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleUsers"), kCFAllocatorDefault, 0);
    IOObjectRelease(root);
    const char* reason = "no user is at the screen";
    if (users != nullptr && CFGetTypeID(users) == CFArrayGetTypeID()) {
        for (id user in (__bridge NSArray*)users) {
            if (![user isKindOfClass:[NSDictionary class]] || ![user[@"kCGSSessionOnConsoleKey"] boolValue]) continue;
            reason = [user[@"CGSSessionScreenIsLocked"] boolValue] ? "the screen is locked" : nullptr;
        }
    }
    if (locked != nullptr && CFGetTypeID(locked) == CFBooleanGetTypeID() && CFBooleanGetValue(static_cast<CFBooleanRef>(locked))) reason = "the screen is locked";
    if (users != nullptr) CFRelease(users);
    if (locked != nullptr) CFRelease(locked);
    return reason;
}

static double TimedOnMainThread(const char* what, const std::function<void()>& function) {
    const auto start = std::chrono::steady_clock::now();
    OnMainThread(function);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s: %.2f s\n", what, seconds);
    std::fflush(stdout);
    return seconds;
}

static void ServeWindowEvents(std::chrono::milliseconds time) {
    const auto end = std::chrono::steady_clock::now() + time;
    while (std::chrono::steady_clock::now() < end) {
        OnMainThread([] {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {}
        });
        ::usleep(16000);
    }
}

static void ShortcutEventTest() {
    SDL_Event event{};
    event.type = SDL_KEYDOWN;
    event.key.keysym.scancode = SDL_SCANCODE_F;
    Require(!IsFullscreenShortcut(event), "F alone was taken for the fullscreen shortcut");
    event.key.keysym.mod = KMOD_LCTRL;
    Require(!IsFullscreenShortcut(event), "Ctrl+F was taken for the fullscreen shortcut");
    event.key.keysym.mod = KMOD_RGUI;
    Require(!IsFullscreenShortcut(event), "Cmd+F was taken for the fullscreen shortcut");
    event.key.keysym.mod = KMOD_LCTRL | KMOD_RGUI | KMOD_CAPS;
    Require(IsFullscreenShortcut(event), "Ctrl+Cmd+F was not taken for the fullscreen shortcut");
    event.type = SDL_KEYUP;
    Require(!IsFullscreenShortcut(event), "releasing F is kept from the title");
}

static NSWindow* CocoaWindowOf(const DisplayWindow& window) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    Require(SDL_GetWindowWMInfo(window.Handle(), &info) == SDL_TRUE, "the Cocoa window was not readable");
    return info.info.cocoa.window;
}

static IMP macSwitch = nullptr;

static void RefusedSwitch(id self, SEL, id) {
    const bool leaving = ([static_cast<NSWindow*>(self) styleMask] & NSWindowStyleMaskFullScreen) != 0;
    dispatch_async(dispatch_get_main_queue(), ^{
        [[NSNotificationCenter defaultCenter] postNotificationName:leaving ? @"NSWindowDidFailToExitFullScreenNotification" : @"NSWindowDidFailToEnterFullScreenNotification" object:self];
    });
}

static void UnansweredSwitch(id, SEL, id) {}

static void LateSwitch(id self, SEL command, id sender) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        reinterpret_cast<void (*)(id, SEL, id)>(macSwitch)(self, command, sender);
    });
}

static void ReplaceMacSwitch(const DisplayWindow& window, IMP replacement) {
    Class type = object_getClass(CocoaWindowOf(window));
    const Method original = class_getInstanceMethod([NSWindow class], @selector(toggleFullScreen:));
    macSwitch = method_getImplementation(original);
    class_replaceMethod(type, @selector(toggleFullScreen:), replacement != nullptr ? replacement : macSwitch, method_getTypeEncoding(original));
}

static void PressShortcut(const DisplayWindow& window) {
    NSEvent* const event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagControl | NSEventModifierFlagCommand timestamp:0 windowNumber:CocoaWindowOf(window).windowNumber context:nil characters:@"f" charactersIgnoringModifiers:@"f" isARepeat:NO keyCode:3];
    Require([NSApp.mainMenu performKeyEquivalent:event], "the menu did not take Ctrl+Cmd+F");
}

static constexpr double PauseLimit = 0.25;

static double Switched(DisplayWindow& window, const char* what, bool fullscreen, double limit, const std::function<void()>& function) {
    const auto start = std::chrono::steady_clock::now();
    double longest = 0;
    const auto step = [&](const std::function<void()>& work) {
        const auto before = std::chrono::steady_clock::now();
        OnMainThread(work);
        longest = std::max(longest, std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count());
    };
    const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    step(function);
    bool settled = false;
    while (!settled) {
        Require(elapsed() < limit, (std::string("too slow: ") + what).c_str());
        step([&] {
            SDL_Event event;
            while (SDL_PollEvent(&event) != 0) {}
            window.ServeSwitches();
            settled = window.IsSettled();
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    const double seconds = elapsed();
    std::printf("%s: %.2f s, longest pause %.3f s\n", what, seconds, longest);
    std::fflush(stdout);
    Require(longest < PauseLimit, (std::string("the picture stopped too long: ") + what).c_str());
    Require(OnMainThread([&] { return window.IsFullscreen() == fullscreen; }), (std::string("the window is in the wrong mode after: ") + what).c_str());
    ServeWindowEvents(std::chrono::milliseconds(300));
    return seconds;
}

static constexpr double UsualLimit = 5.0;

static void SwitchTimes(DisplayWindow& window) {
    Switched(window, "leave fullscreen", false, UsualLimit, [&] { window.ToggleFullscreen(); });
    Switched(window, "enter fullscreen", true, UsualLimit, [&] { window.ToggleFullscreen(); });
    Switched(window, "leave and enter at once", true, UsualLimit, [&] {
        window.ToggleFullscreen();
        window.ToggleFullscreen();
    });
    Switched(window, "leave for borderless", false, UsualLimit, [&] { window.ToggleBorderless(); });
    Require(OnMainThread([&] { return Borderless(window); }), "F2 in fullscreen did not end borderless");
    Switched(window, "enter from borderless", true, UsualLimit, [&] { window.ToggleFullscreen(); });
}

static void SwitchByMac(DisplayWindow& window) {
    Switched(window, "leave with Ctrl+Cmd+F", false, UsualLimit, [&] {
        PressShortcut(window);
        window.ServeSwitches();
    });
    Switched(window, "enter with Ctrl+Cmd+F", true, UsualLimit, [&] {
        PressShortcut(window);
        window.ServeSwitches();
    });
    Switched(window, "leave with F11", false, UsualLimit, [&] { window.ToggleFullscreen(); });
    Switched(window, "enter with the green button", true, UsualLimit, [&] { [CocoaWindowOf(window) toggleFullScreen:nil]; });
    Switched(window, "leave after the green button", false, UsualLimit, [&] { window.ToggleFullscreen(); });
}

static void SwitchRefused(DisplayWindow& window) {
    OnMainThread([&] { ReplaceMacSwitch(window, reinterpret_cast<IMP>(RefusedSwitch)); });
    Switched(window, "a refused way out", true, UsualLimit, [&] { window.ToggleFullscreen(); });
    Switched(window, "a way out that is refused once", false, UsualLimit, [&] {
        window.ToggleFullscreen();
        ReplaceMacSwitch(window, nullptr);
    });
    Switched(window, "enter again", true, UsualLimit, [&] { window.ToggleFullscreen(); });
    OnMainThread([&] { ReplaceMacSwitch(window, nullptr); });
    Switched(window, "leave after a refusal", false, UsualLimit, [&] { window.ToggleFullscreen(); });
    OnMainThread([&] { ReplaceMacSwitch(window, reinterpret_cast<IMP>(UnansweredSwitch)); });
    Switched(window, "a way in without an answer", false, 12.0, [&] { window.ToggleFullscreen(); });
    OnMainThread([&] { ReplaceMacSwitch(window, nullptr); });
    Switched(window, "enter after no answer", true, UsualLimit, [&] { window.ToggleFullscreen(); });
}

static void SwitchLate(DisplayWindow& window) {
    OnMainThread([&] { ReplaceMacSwitch(window, reinterpret_cast<IMP>(LateSwitch)); });
    const double seconds = Switched(window, "leave two seconds late", false, UsualLimit, [&] { window.ToggleFullscreen(); });
    Require(seconds >= 1.9, "the late switch was not late");
    OnMainThread([&] { ReplaceMacSwitch(window, nullptr); });
}

template <void (*Steps)(DisplayWindow&)>
static int SwitchTest(int, char**) {
    ::alarm(25);
    if (const char* reason = WhyScreenIsNotInUse()) {
        std::printf("skipped, %s\n", reason);
        return 77;
    }
    OwnedDirectory owned;
    const bool cocoa = OnMainThread([] { return VideoAvailable() && std::strcmp(SDL_GetCurrentVideoDriver(), "cocoa") == 0; });
    if (!cocoa) {
        std::printf("skipped, no window of the desktop\n");
        return 77;
    }
    SetFullscreenSetting("borderless");
    DisplayWindow window;
    bool opened = false;
    const double start = TimedOnMainThread("open the window", [&] { opened = Open(window); });
    if (!opened) return 77;
    Require(start < 2.0, "opening the window waited for fullscreen");
    Switched(window, "start in fullscreen", true, UsualLimit, [] {});
    Steps(window);
    OnMainThread([&] {
        window.Destroy();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    });
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "switch_times") == 0) return RunWithHostMainThread<SwitchTest<SwitchTimes>>(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "switch_by_mac") == 0) return RunWithHostMainThread<SwitchTest<SwitchByMac>>(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "switch_refused") == 0) return RunWithHostMainThread<SwitchTest<SwitchRefused>>(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "switch_late") == 0) return RunWithHostMainThread<SwitchTest<SwitchLate>>(argc, argv);
    ShortcutEventTest();
    if (argc > 1 && std::strcmp(argv[1], "window") == 0) return WindowTest();
    if (argc > 1 && std::strcmp(argv[1], "failedcreate") == 0) return FailedCreateTest();
    ParseTest();
    Require(WindowModeStartsBorderless("borderless") && !WindowModeStartsBorderless(nullptr), "ANYPS5_WINDOW_MODE=borderless was not recognised");
    for (const char* other : {"", "windowed", "1", "0", "Borderless", "borderless ", "yes"}) {
        Require(!WindowModeStartsBorderless(other), (std::string("a window mode other than borderless started borderless: ") + other).c_str());
    }
    SkipPolicyTest();
    ToggleTest();
    RestoreSizeTest();
    AdoptTest();
    FailureTest();
    SlowSwitchTest();
    RepeatedToggleTest();
    UnansweredSwitchTest();
    SwitchByMacTest();
    CursorTest();
    ReleaseFailureTest();
    BorderlessCoverTest();
    return 0;
}
