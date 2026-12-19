#include "prx/libSceIcu/libSceIcu.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <sys/mman.h>
#include <unistd.h>

static_assert(std::is_same_v<decltype(&locale_getKeywordsStart_nid_postfix), const char* (APS5_VABI*)(const char*)>);

namespace {

void Check(const char* localeID, const char* expected) {
    const char* actual = locale_getKeywordsStart_nid_postfix(localeID);
    if (actual != expected) {
        std::fprintf(stderr, "locale \"%s\": expected offset %td, got %td\n", localeID, expected - localeID, actual - localeID);
        std::abort();
    }
}

void CheckNullThrows() {
    try {
        locale_getKeywordsStart_nid_postfix(nullptr);
    } catch (const std::invalid_argument&) {
        return;
    }
    std::fputs("a null locale did not throw\n", stderr);
    std::abort();
}

struct GuardedPages {
    unsigned char* base = nullptr;
    std::size_t pageSize = 4096;

    GuardedPages() {
        const long size = sysconf(_SC_PAGESIZE);
        pageSize = size > 0 ? static_cast<std::size_t>(size) : 4096;
        void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapped == MAP_FAILED) std::abort();
        base = static_cast<unsigned char*>(mapped);
        if (mprotect(base + pageSize, pageSize, PROT_NONE) != 0) std::abort();
    }

    ~GuardedPages() {
        if (!base) return;
        munmap(base, pageSize * 2);
    }

    unsigned char* Guard() const { return base + pageSize; }
};

void CheckInvalidArgument(const char* localeID, const char* label) {
    errno = EAGAIN;
    try {
        (void)locale_getKeywordsStart_nid_postfix(localeID);
    } catch (const std::invalid_argument&) {
        if (errno != EAGAIN) {
            std::fprintf(stderr, "%s altered errno\n", label);
            std::abort();
        }
        return;
    }
    std::fprintf(stderr, "%s did not throw invalid_argument\n", label);
    std::abort();
}

void CheckGuardedPointers() {
    GuardedPages pages;
    CheckInvalidArgument(reinterpret_cast<const char*>(pages.Guard()), "guard pointer");
    unsigned char* unterminated = pages.Guard() - 5;
    std::memcpy(unterminated, "en_US", 5);
    CheckInvalidArgument(reinterpret_cast<const char*>(unterminated), "unterminated locale");

    unsigned char* boundaryAt = pages.Guard() - 3;
    boundaryAt[0] = 'e';
    boundaryAt[1] = 'n';
    boundaryAt[2] = '@';
    errno = EAGAIN;
    Check(reinterpret_cast<const char*>(boundaryAt), reinterpret_cast<const char*>(boundaryAt + 2));
    if (errno != EAGAIN) std::abort();

    unsigned char* boundaryNul = pages.Guard() - 3;
    boundaryNul[0] = 'e';
    boundaryNul[1] = 'n';
    boundaryNul[2] = '\0';
    errno = EAGAIN;
    Check(reinterpret_cast<const char*>(boundaryNul), nullptr);
    if (errno != EAGAIN) std::abort();
}

}

int main() {
    const char keywords[] = "de_DE@collation=phonebook;currency=EUR";
    Check(keywords, keywords + 5);
    const char twoSigns[] = "en@a=b@c=d";
    Check(twoSigns, twoSigns + 2);
    const char leading[] = "@calendar=buddhist";
    Check(leading, leading);
    const char trailing[] = "sr_Latn_RS@";
    Check(trailing, trailing + 10);
    const char highBytes[] = "\xff\x80@x=y";
    Check(highBytes, highBytes + 2);
    const char pastTerminator[] = "fr\0@x=y";
    Check(pastTerminator, nullptr);
    Check("", nullptr);
    Check("en_US_POSIX", nullptr);
    Check("ja_JP;calendar=japanese", nullptr);

    for (const std::size_t position : {0u, 1u, 4095u, 65535u}) {
        std::string locale(65536, 'a');
        locale[position] = '@';
        Check(locale.c_str(), locale.c_str() + position);
    }
    const std::string noKeywords(65536, 'a');
    Check(noKeywords.c_str(), nullptr);

    CheckNullThrows();
    CheckGuardedPointers();
    std::puts("ICU locale keyword tests passed");
}
