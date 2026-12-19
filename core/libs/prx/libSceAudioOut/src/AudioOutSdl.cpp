#include "prx/libSceAudioOut/include/AudioOutSdl.hpp"

#include "SDL.h"
#include <cerrno>
#include <mutex>

namespace {

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() {
        errno = savedErrno;
    }
};

}

int InitializeSdlAudio_nid_no_patch() {
    const ErrnoGuard errnoGuard;
    static std::mutex initializationMutex;
    std::lock_guard lock(initializationMutex);
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) != 0) {
        return 0;
    }
    return SDL_InitSubSystem(SDL_INIT_AUDIO);
}

bool WasapiDefaultOutputAbsent_nid_no_patch() {
    return false;
}
