#ifndef CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_MACFULLSCREEN_HPP
#define CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_MACFULLSCREEN_HPP

#include <memory>
#include "SDL.h"

class MacFullscreenWindow {
public:
    explicit MacFullscreenWindow(SDL_Window* window);
    ~MacFullscreenWindow();
    MacFullscreenWindow(const MacFullscreenWindow&) = delete;
    MacFullscreenWindow& operator=(const MacFullscreenWindow&) = delete;

    bool Available() const;
    bool IsFullscreen() const;
    bool IsSwitching() const;
    void Switch();
    void StopWaiting();

private:
    struct State;
    std::unique_ptr<State> state;
};

void MacAdoptFullscreenMenuItem();
bool MacTakeFullscreenMenuRequest();

#endif
