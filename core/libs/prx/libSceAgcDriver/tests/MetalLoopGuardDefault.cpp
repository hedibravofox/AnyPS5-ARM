#include <cstdlib>

namespace {

[[gnu::constructor]] void GuardShaderLoops() {
    setenv("APS5_METAL_LOOP_GUARD", ANYPS5_TEST_LOOP_ROUNDS, 0);
}

}
