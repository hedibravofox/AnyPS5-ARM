#include <cstdlib>

namespace {

[[gnu::constructor]] void GuardShaderLoops() {
    setenv("APS5_METAL_LOOP_GUARD", "65536", 0);
}

}
