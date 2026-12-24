#pragma once

#include <crt_externs.h>
#include <cstdlib>

extern "C" [[noreturn]] void Aps5StartGuest_nid_no_patch(void (*entry)(void*, void*), void* block);

template <int (*Run)(int, char**)>
int RunWithHostMainThread(int argc, char** argv) {
    static_cast<void>(argc);
    static_cast<void>(argv);
    Aps5StartGuest_nid_no_patch([](void*, void*) { std::exit(Run(*_NSGetArgc(), *_NSGetArgv())); }, nullptr);
}
