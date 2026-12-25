#include "prx/libSceVideoOut/include/DisplayWindow.hpp"
#include "prx/libSceVideoOut/include/MacFullscreen.hpp"
#include "prx/libSceVideoOut/include/StatsOverlay.hpp"
#include "prx/libSceVideoOut/include/Telemetry.hpp"
#include "prx/libSceVideoOut/include/WindowTitleUpdate.hpp"
#include "prx/libSceAgcDriver/Execution/include/AspectFit.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceMouse/include/MouseState.hpp"
#include "prx/libkernel/AppMetadata/include/AppMetadata.hpp"
#include "Decoder/Png.hpp"
#include "SDL_metal.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>


namespace {

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(std::string("DisplayWindow: ") + reason);
}

// ANYPS5_WINDOW_SIZE sets the share of the usable display the first window takes, as a percent
// (1 to 100, DisplayWindowInitialSizePercent by default). ANYPS5_FULLSCREEN is upstream's HostFullscreen.
std::uint32_t initialSizePercent() {
    const char* text = std::getenv("ANYPS5_WINDOW_SIZE");
    if (text == nullptr || *text == '\0') return DisplayWindowInitialSizePercent;
    char* end = nullptr;
    const auto value = std::strtoul(text, &end, 10);
    if (*end != '\0' || value == 0 || value > 100) throw std::runtime_error("DisplayWindow: ANYPS5_WINDOW_SIZE must be a percent from 1 to 100, not '" + std::string(text) + "'");
    return static_cast<std::uint32_t>(value);
}

int initialDisplayIndex() {
    const auto value = std::getenv("ANYPS5_DISPLAY_INDEX");
    if (value == nullptr) return 0;
    char* end = nullptr;
    const auto index = std::strtol(value, &end, 10);
    const auto count = SDL_GetNumVideoDisplays();
    require(end != value && *end == '\0' && index >= 0 && index < count, "ANYPS5_DISPLAY_INDEX is not a connected display index");
    return static_cast<int>(index);
}

void applyAppIcon(SDL_Window* window) {
    if (!HasAppIcon_nid_postfix()) return;
    const auto data = GetAppIconData_nid_postfix();
    auto image = Decoder::Png::Decode(std::span<const std::uint8_t>(data.bytes, static_cast<std::size_t>(data.size)));
    require(image.has_value(), "failed to decode icon0.png");
    SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom(image->pixels.data(), static_cast<int>(image->width), static_cast<int>(image->height), 32, static_cast<int>(image->width * 4), SDL_PIXELFORMAT_RGBA32);
    require(icon != nullptr, SDL_GetError());
    SDL_SetWindowIcon(window, icon);
    SDL_FreeSurface(icon);
}

class SdlHostWindow final : public IHostFullscreenWindow {
public:
    explicit SdlHostWindow(SDL_Window* window) : window(window), mac(window) {}

    bool IsFullscreen() const override {
        if (mac.Available()) return mac.IsFullscreen();
        return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    }

    bool IsSwitching() const override {
        return mac.IsSwitching();
    }

    void SetFullscreen(bool fullscreen) override {
        if (mac.Available()) {
            mac.Switch();
            return;
        }
        SDL_SetWindowFullscreen(window, fullscreen ? static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0u);
    }

    void StopWaiting() override {
        mac.StopWaiting();
    }

    HostWindowSize Size() const override {
        HostWindowSize size;
        SDL_GetWindowSize(window, &size.width, &size.height);
        return size;
    }

    void SetSize(HostWindowSize size) override {
        SDL_SetWindowSize(window, size.width, size.height);
    }

    void ShowCursor(bool show) override {
        require(SDL_ShowCursor(show ? SDL_ENABLE : SDL_DISABLE) >= 0, SDL_GetError());
    }

private:
    SDL_Window* window;
    MacFullscreenWindow mac;
};


}

DisplayWindow::~DisplayWindow() {
    Destroy();
}

void DisplayWindow::Ensure(std::uint32_t sourceWidth, std::uint32_t sourceHeight) {
    require(sourceWidth != 0 && sourceHeight != 0, "source extent must be non-zero");
    if (window == nullptr) create(sourceWidth, sourceHeight);
    updateAspectRatio(sourceWidth, sourceHeight);
}

void DisplayWindow::create(std::uint32_t sourceWidth, std::uint32_t sourceHeight) {
    SDL_Rect usable{};
    const auto displayIndex = initialDisplayIndex();
    require(SDL_GetDisplayUsableBounds(displayIndex, &usable) == 0, SDL_GetError());
    const auto percent = initialSizePercent();
    require(usable.w > 0 && usable.h > 0, "usable display extent must be positive");
    const auto boundsWidth = static_cast<std::uint32_t>(static_cast<std::uint64_t>(usable.w) * percent / 100);
    const auto boundsHeight = static_cast<std::uint32_t>(static_cast<std::uint64_t>(usable.h) * percent / 100);
    const auto initialSize = AgcDriver::ComputeContainSize_nid_postfix(sourceWidth, sourceHeight, boundsWidth, boundsHeight, true);
    require(initialSize.width >= DisplayWindowMinimumWidth && initialSize.height >= DisplayWindowMinimumHeight, "initial window extent is smaller than the minimum");
    const char* fullscreenSetting = std::getenv("ANYPS5_FULLSCREEN");
    bool unrecognizedFullscreen = false;
    const auto fullscreenMode = ParseHostFullscreenMode(fullscreenSetting, &unrecognizedFullscreen);
    if (unrecognizedFullscreen) std::fprintf(stderr, "%s\n", HostFullscreenWarning(fullscreenSetting).c_str());
    const auto title = GetAppTitle_nid_postfix();
    window = SDL_CreateWindow(title.value, SDL_WINDOWPOS_CENTERED_DISPLAY(displayIndex), SDL_WINDOWPOS_CENTERED_DISPLAY(displayIndex), static_cast<int>(initialSize.width), static_cast<int>(initialSize.height), SDL_WINDOW_SHOWN | SDL_WINDOW_METAL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    require(window != nullptr, SDL_GetError());
    SDL_SetWindowMinimumSize(window, static_cast<int>(DisplayWindowMinimumWidth), static_cast<int>(DisplayWindowMinimumHeight));
    applyAppIcon(window);
    installSubclass();
    MacAdoptFullscreenMenuItem();
    hostWindow = std::make_unique<SdlHostWindow>(window);
    fullscreen = std::make_unique<HostFullscreenState>(*hostWindow);
    fullscreen->Adopt(fullscreenMode, HostWindowSize{static_cast<int>(initialSize.width), static_cast<int>(initialSize.height)});
    if (fullscreenMode == HostFullscreenMode::Windowed && WindowModeStartsBorderless(std::getenv("ANYPS5_WINDOW_MODE"))) enterBorderless();
}

void DisplayWindow::updateAspectRatio(std::uint32_t sourceWidth, std::uint32_t sourceHeight) {
    aspectWidth = sourceWidth;
    aspectHeight = sourceHeight;
}

void DisplayWindow::Destroy() noexcept {
    if (window == nullptr) return;
    if (fullscreen) fullscreen->Release();
    fullscreen.reset();
    hostWindow.reset();
    removeSubclass();
    SDL_DestroyWindow(window);
    window = nullptr;
    borderless = false;
    borderlessWanted = false;
}

SDL_Window* DisplayWindow::Handle() const {
    return window;
}

bool DisplayWindow::IsFullscreen() const {
    return hostWindow != nullptr && hostWindow->IsFullscreen();
}

bool DisplayWindow::IsSettled() const {
    return fullscreen == nullptr || (fullscreen->Settled() && !borderlessWanted);
}

void DisplayWindow::ToggleFullscreen() {
    require(window != nullptr && fullscreen != nullptr, "window must exist before toggling fullscreen");
    borderlessWanted = false;
    if (borderless) leaveBorderless();
    fullscreen->Toggle();
    fullscreen->Refresh(MouseIsOpen_nid_no_patch());
}

void DisplayWindow::ToggleBorderless() {
    require(window != nullptr && fullscreen != nullptr, "window must exist before toggling borderless");
    if (borderless) {
        leaveBorderless();
    } else if (borderlessWanted) {
        borderlessWanted = false;
    } else if (fullscreen->Settled() && !hostWindow->IsFullscreen()) {
        enterBorderless();
    } else {
        borderlessWanted = true;
        if (hostWindow->IsFullscreen() && fullscreen->Settled()) fullscreen->Toggle();
        serveBorderless();
    }
    fullscreen->Refresh(MouseIsOpen_nid_no_patch());
}

void DisplayWindow::serveBorderless() {
    if (!borderlessWanted || !fullscreen->Settled()) return;
    borderlessWanted = false;
    if (!hostWindow->IsFullscreen()) enterBorderless();
}

bool IsFullscreenShortcut(const SDL_Event& event) {
    if (event.type != SDL_KEYDOWN || event.key.keysym.scancode != SDL_SCANCODE_F) return false;
    return (event.key.keysym.mod & KMOD_CTRL) != 0 && (event.key.keysym.mod & KMOD_GUI) != 0;
}

void DisplayWindow::ServeSwitches() {
    if (window == nullptr || fullscreen == nullptr) return;
    if (MacTakeFullscreenMenuRequest()) ToggleFullscreen();
    fullscreen->Update();
    serveBorderless();
}

void DisplayWindow::enterBorderless() {
    const auto displayIndex = SDL_GetWindowDisplayIndex(window);
    require(displayIndex >= 0, SDL_GetError());
    SDL_Rect bounds{};
    require(SDL_GetDisplayBounds(displayIndex, &bounds) == 0, SDL_GetError());
    const auto cover = BorderlessCoverRect(HostWindowRect{bounds.x, bounds.y, bounds.w, bounds.h});
    require(cover.has_value(), "display extent must be positive");
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    SDL_GetWindowPosition(window, &x, &y);
    SDL_GetWindowSize(window, &width, &height);
    windowedRect = HostWindowRect{x, y, width, height};
    SDL_SetWindowBordered(window, SDL_FALSE);
    SDL_SetWindowPosition(window, cover->x, cover->y);
    SDL_SetWindowSize(window, cover->width, cover->height);
    borderless = true;
}

void DisplayWindow::leaveBorderless() {
    SDL_SetWindowBordered(window, SDL_TRUE);
    if (windowedRect.width > 0 && windowedRect.height > 0) {
        SDL_SetWindowSize(window, windowedRect.width, windowedRect.height);
        SDL_SetWindowPosition(window, windowedRect.x, windowedRect.y);
    }
    borderless = false;
}

void WindowPixelSize(SDL_Window* window, int& width, int& height) {
    SDL_Metal_GetDrawableSize(window, &width, &height);
}

void DisplayWindow::DrawableSize(std::uint32_t& width, std::uint32_t& height) const {
    if (window == nullptr) {
        width = 0;
        height = 0;
        return;
    }
    int drawableWidth = 0;
    int drawableHeight = 0;
    WindowPixelSize(window, drawableWidth, drawableHeight);
    width = drawableWidth > 0 ? static_cast<std::uint32_t>(drawableWidth) : 0;
    height = drawableHeight > 0 ? static_cast<std::uint32_t>(drawableHeight) : 0;
}

void DisplayWindow::UpdateTitle() {
    require(window != nullptr, "window must exist before updating title");
    static const AppTitle title = GetAppTitle_nid_postfix();
    static auto fpsStart = std::chrono::steady_clock::now();
    static std::uint64_t fpsFrames = 0;
    static double currentFps = 0.0;
    const auto now = std::chrono::steady_clock::now();
    frameNum++;
    fpsFrames++;
    const double elapsed = std::chrono::duration<double>(now - fpsStart).count();
    bool fpsWindowClosed = false;
    if (elapsed >= 2.0) {
        currentFps = static_cast<double>(fpsFrames) / elapsed;
        fpsStart = now;
        fpsFrames = 0;
        fpsWindowClosed = true;
    }
    if (WindowTitleUpdate::ShouldPush(frameNum, fpsWindowClosed)) {
        char text[160];
        std::snprintf(text, sizeof(text), "%s | FPS: %.2f (%llu)", title.value, currentFps, static_cast<unsigned long long>(frameNum));
        SDL_SetWindowTitle(window, text);
    }
    StatsOverlay::Present(window);
    if (fullscreen) fullscreen->Refresh(MouseIsOpen_nid_no_patch());
    if (auto* telemetry = VideoOutTelemetry::Instance(); telemetry != nullptr && VideoOutTelemetry::SamplePresent(frameNum)) telemetry->EmitPresent(frameNum, currentFps);
}

void DisplayWindow::installSubclass() {
}

void DisplayWindow::removeSubclass() noexcept {
}

void DisplayWindow::applyAspectRatio(void* hwnd, std::uintptr_t edge, void* rect) const {
    static_cast<void>(hwnd);
    static_cast<void>(edge);
    static_cast<void>(rect);
}

std::intptr_t DisplayWindow::windowProc(void* hwnd, unsigned int message, std::uintptr_t wParam, std::intptr_t lParam, std::uintptr_t subclassId, std::uintptr_t referenceData) {
    static_cast<void>(hwnd);
    static_cast<void>(message);
    static_cast<void>(wParam);
    static_cast<void>(lParam);
    static_cast<void>(subclassId);
    static_cast<void>(referenceData);
    return 0;
}
