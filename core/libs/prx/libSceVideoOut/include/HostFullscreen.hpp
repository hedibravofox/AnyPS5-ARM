#ifndef CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_HOSTFULLSCREEN_HPP
#define CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_HOSTFULLSCREEN_HPP

#include <chrono>
#include <optional>
#include <string>

enum class HostFullscreenMode {
    Windowed,
    Borderless,
};

HostFullscreenMode ParseHostFullscreenMode(const char* value, bool* unrecognized = nullptr);
std::string HostFullscreenWarning(const char* value);
bool WindowModeStartsBorderless(const char* value);

struct HostWindowSize {
    int width = 0;
    int height = 0;
    friend bool operator==(const HostWindowSize&, const HostWindowSize&) = default;
};

struct HostWindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    friend bool operator==(const HostWindowRect&, const HostWindowRect&) = default;
};

std::optional<HostWindowRect> BorderlessCoverRect(HostWindowRect display);

class IHostFullscreenWindow {
public:
    virtual ~IHostFullscreenWindow() = default;
    virtual bool IsFullscreen() const = 0;
    virtual bool IsSwitching() const = 0;
    virtual void SetFullscreen(bool fullscreen) = 0;
    virtual void StopWaiting() = 0;
    virtual HostWindowSize Size() const = 0;
    virtual void SetSize(HostWindowSize size) = 0;
    virtual void ShowCursor(bool show) = 0;
};

class HostFullscreenState {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds SwitchLimit{10};
    static constexpr std::chrono::milliseconds RetryPause{500};
    static constexpr int SwitchTries = 6;

    explicit HostFullscreenState(IHostFullscreenWindow& window);

    void Adopt(HostFullscreenMode mode, HostWindowSize windowedSize, Clock::time_point now = Clock::now());
    void Toggle(Clock::time_point now = Clock::now());
    void Update(Clock::time_point now = Clock::now());
    bool Settled() const;
    void Refresh(bool titleReadsMouse);
    void Release() noexcept;

private:
    IHostFullscreenWindow& window;
    void begin(bool fullscreen, Clock::time_point now);
    void finish(Clock::time_point now);

    HostWindowSize windowedSize;
    HostWindowSize sizeBefore;
    std::optional<bool> wanted;
    std::optional<bool> begun;
    Clock::time_point begunAt{};
    Clock::time_point notBefore{};
    int tries = 0;
    bool cursorHidden = false;
};

#endif
