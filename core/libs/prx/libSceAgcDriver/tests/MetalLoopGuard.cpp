#include "prx/libSceAgcDriver/Execution/include/MetalLoopGuard.hpp"

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using AgcDriver::Metal::GuardLoops;

void Require(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("Metal loop guard: " + what);
}

AgcDriver::Metal::GuardedSource Guard(const std::string& source) {
    return GuardLoops(source, 100, 4096, 7);
}

bool Holds(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

bool Refuses(const std::string& source) {
    try {
        static_cast<void>(Guard(source));
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

bool RefusesSetting(const char* setting) {
    try {
        static_cast<void>(AgcDriver::Metal::LoopGuardRounds(setting));
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void Settings() {
    Require(AgcDriver::Metal::LoopGuardRounds(nullptr) == 0, "an unset limit is not off");
    Require(AgcDriver::Metal::LoopGuardRounds("0") == 0, "a limit of zero is not off");
    Require(AgcDriver::Metal::LoopGuardRounds("65536") == 65536, "a limit is misread");
    for (const char* wrong : {"", "-1", " 5", "12x", "1073741825", "99999999999999999999999"}) Require(RefusesSetting(wrong), std::string("the limit '") + wrong + "' is accepted");
}

void Loops() {
    const std::string plain = "kernel void main0() {\n    // while (true)\n    /* for (;;) */\n    int whiles = 1;\n    do { whiles = 2; } while (false);\n}\n";
    const auto kept = Guard(plain);
    Require(kept.text == plain && kept.lines.empty(), "a program without loops changed");

    const auto simple = Guard("kernel void main0() {\n    int i = 0;\n    while (i < 5) ++i;\n    for (;;) { break; }\n    for (int j = 0; j < 3; ++j) {}\n    do { ++i; } while (i < 9);\n}\n");
    Require(simple.lines.size() == 4 && simple.lines[0] == 3 && simple.lines[3] == 6, "loops or their lines are miscounted");
    Require(Holds(simple.text, "while (aps5_guard_round(aps5_spent, 0u) && (i < 5))"), "a while loop is unguarded");
    Require(Holds(simple.text, "for (; aps5_guard_round(aps5_spent, 1u);)"), "an endless for loop is unguarded");
    Require(Holds(simple.text, "aps5_guard_round(aps5_spent, 2u) && ( j < 3)"), "a for loop is unguarded");
    Require(Holds(simple.text, "while (aps5_guard_round(aps5_spent, 3u) && (i < 9));"), "a do loop is unguarded");
    Require(Holds(simple.text, "report + 2, 7u"), "the program is not named");
    Require(simple.laneLoops == 0 && simple.groupLoops == 0, "a plain loop waits for others");

    const auto lanes = Guard("kernel void main0() {\n    while (simd_any(true)) {}\n    while (true) { simdgroup_barrier(mem_flags::mem_none); }\n}\n");
    Require(lanes.laneLoops == 2 && Holds(lanes.text, "while (metal::simd_all(aps5_guard_round(aps5_spent, 0u)) && (simd_any(true)))"), "lanes leave their common loop apart");

    const auto group = Guard("void inner() { threadgroup_barrier(mem_flags::mem_none); }\nvoid outer() { inner(); }\nvoid other() {}\nkernel void main0() {\n    while (simd_any(true)) { threadgroup_barrier(mem_flags::mem_none); }\n    do { outer(); } while (true);\n    while (true) other();\n}\n");
    Require(group.groupLoops == 2 && group.lines.size() == 3, "loops that wait for the group are miscounted");
    Require(Holds(group.text, "while (aps5_guard_group(aps5_group_spent, 0u) && (simd_any(true)))") && Holds(group.text, "while (aps5_guard_group(aps5_group_spent, 1u) && (true));"), "a group loop does not count its own rounds");
    Require(Holds(group.text, "while (aps5_guard_round(aps5_spent, 2u) && (true)) other();"), "a loop without a group wait counts as one");

    const auto value = Guard("int find() { while (true) { return 1; } }\n");
    Require(Holds(value.text, "return {};\n}"), "a function whose loop is given up returns nothing");
    const auto copied = Guard("template<typename T, uint A>\ninline enable_if_t<!spvIsArray<T>::value> copy(thread T (&dst)[A], device const T (&src)[A])\n{\n    for (uint i = 0; i < A; i++) dst[i] = src[i];\n}\n");
    Require(copied.lines.size() == 1 && !Holds(copied.text, "return {};"), "a void template function returns a value");
    const auto chosen = Guard("template<typename T>\ninline enable_if_t<spvIsArray<T>::value, int> find(T value)\n{\n    while (true) { return 1; }\n}\n");
    Require(Holds(chosen.text, "return {};\n}"), "a template function with a result returns nothing");

    Require(Refuses("#define SPIN while (true) {}\nkernel void main0() { SPIN }\n"), "a loop in a macro passes unguarded");
    Require(Refuses("kernel void main0() { while (true) {}\n"), "an unclosed function passes");
}

}

int main() {
    try {
        Require(std::string_view(std::getenv("APS5_METAL_LOOP_GUARD") != nullptr ? std::getenv("APS5_METAL_LOOP_GUARD") : "") != "", "tests run without a guard by default");
        Settings();
        Loops();
        std::puts("Metal loop guard tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
