#include "prx/libSceVideoOut/include/HostHdrProbe.hpp"
#include "prx/libSceAgcDriver/Execution/include/HostHdr.hpp"
#include <stdexcept>


namespace {


}

HostHdrProbe::~HostHdrProbe() {
    Release();
}

void HostHdrProbe::Release() noexcept {
    factory = nullptr;
    monitor = nullptr;
}

void HostHdrProbe::Poll(SDL_Window* window) {
    if (window == nullptr) throw std::runtime_error("VideoOut: the HDR probe needs the window");
    if (published) return;
    AgcDriverSetHostDisplayHdr_nid_postfix({});
    published = true;
}
