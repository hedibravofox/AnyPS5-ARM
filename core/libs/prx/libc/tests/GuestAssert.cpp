#include "prx/libc/include/Api.hpp"
#include <cstdint>
#include <cstring>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const auto* unmapped = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    if (std::strcmp(argv[1], "readable") == 0) _Assert_nid_postfix("count > 0", "Source.cpp:12");
    if (std::strcmp(argv[1], "unmapped") == 0) _Assert_nid_postfix(unmapped, unmapped);
    if (std::strcmp(argv[1], "null") == 0) _Assert_nid_postfix(nullptr, nullptr);
    return 3;
}
