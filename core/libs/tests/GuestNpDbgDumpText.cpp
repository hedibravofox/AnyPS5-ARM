#include "prx/libSceNpCommon/include/Api.hpp"
#include "tests/TemporaryFile.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <string>

#include <sys/mman.h>
#include <unistd.h>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "sceNpDbgDumpText check failed at line %u\n", location.line());
        std::abort();
    }
}

std::string Dumped(const char* text, int length, int expected) {
    std::fflush(stdout);
    auto* captured = TemporaryFile::Open();
    Require(captured != nullptr);
    const int saved = ::dup(::fileno(stdout));
    Require(saved >= 0 && ::dup2(::fileno(captured), ::fileno(stdout)) == ::fileno(stdout));
    const int result = sceNpDbgDumpText(text, length);
    std::fflush(stdout);
    Require(::dup2(saved, ::fileno(stdout)) == ::fileno(stdout) && ::close(saved) == 0);
    Require(result == expected);
    std::rewind(captured);
    std::string output;
    char buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), captured)) != 0) output.append(buffer, read);
    Require(std::fclose(captured) == 0);
    return output;
}

const char* ReadableEndBeforeGuard() {
    const long hostPageSize = sysconf(_SC_PAGESIZE);
    Require(hostPageSize > 0);
    const std::size_t pageSize = static_cast<std::size_t>(hostPageSize);
    auto* pages = static_cast<char*>(mmap(nullptr, 2 * pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
    Require(mprotect(pages + pageSize, pageSize, PROT_NONE) == 0);
    std::memset(pages, 'w', pageSize);
    return pages + pageSize;
}

}

int main() {
    Require(Dumped("hello world", 5, 5) == "hello");
    Require(Dumped("abc", 10, 3) == "abc");
    Require(Dumped("abc", -1, 3) == "abc");
    Require(Dumped("abc", 0, 0).empty());
    std::string longText(10000, 'x');
    for (std::size_t index = 0; index < longText.size(); ++index) longText[index] = static_cast<char>('a' + index % 26);
    Require(Dumped(longText.c_str(), 9000, 9000) == longText.substr(0, 9000));
    Require(Dumped(longText.c_str(), -1, 10000) == longText);
    Require(Dumped(nullptr, 4, 0).empty());
    Require(Dumped(reinterpret_cast<const char*>(std::uintptr_t{0x10}), 4, 0).empty());
    const char* const guard = ReadableEndBeforeGuard();
    Require(Dumped(guard - 7, 7, 7) == "wwwwwww");
    Require(Dumped(guard - 7, 20, 7) == "wwwwwww");
    Require(Dumped(guard - 7, -1, 7) == "wwwwwww");
    std::puts("sceNpDbgDumpText prints its text through checked copies");
    return 0;
}
