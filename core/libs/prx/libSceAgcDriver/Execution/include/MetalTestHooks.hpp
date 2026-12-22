#pragma once

namespace AgcDriver::Metal {

struct TestHooks {
    bool (*hideDevices)() = nullptr;
};

inline constexpr const char* TestHooksSymbol = "aps5_metal_test_hooks";

using FindTestHooks = const TestHooks* (*)();

const TestHooks* ActiveTestHooks();

}
