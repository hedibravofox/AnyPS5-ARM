#include "prx/libSceJpegEnc/include/Api.hpp"
#include "prx/libScePngEnc/include/Api.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <sys/mman.h>
#include <unistd.h>

namespace {

void Require(bool condition, int line) {
    if (condition) return;
    std::fprintf(stderr, "Encoder delete check failed at line %d\n", line);
    std::abort();
}

#define Check(condition) Require((condition), __LINE__)

class Pages {
public:
    explicit Pages(std::size_t minimum) {
        const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        size = ((minimum + page - 1) / page) * page;
        data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Check(data != MAP_FAILED);
    }

    ~Pages() {
        Check(munmap(data, size) == 0);
    }

    void ReadOnly() { Protect(false); }
    void ReadWrite() { Protect(true); }

    void* data = nullptr;
    std::size_t size = 0;

private:
    void Protect(bool writable) {
        Check(mprotect(data, size, writable ? PROT_READ | PROT_WRITE : PROT_READ) == 0);
    }
};

}

int main() {
    constexpr std::int32_t jpegInvalidAddress = static_cast<std::int32_t>(0x80650101);
    constexpr std::int32_t jpegInvalidHandle = static_cast<std::int32_t>(0x80650104);
    constexpr std::int32_t pngInvalidAddress = static_cast<std::int32_t>(0x80690101);
    constexpr std::int32_t pngInvalidHandle = static_cast<std::int32_t>(0x80690104);

    JpegEncCreateParam jpegParam{sizeof(JpegEncCreateParam), 0};
    Pages jpegMemory(0x800);
    void* jpegHandle = nullptr;
    Check(sceJpegEncCreate(&jpegParam, jpegMemory.data, 0x800, &jpegHandle) == 0);
    jpegMemory.ReadOnly();
    Check(sceJpegEncDelete(jpegHandle) == jpegInvalidAddress);
    jpegMemory.ReadWrite();
    Check(sceJpegEncDelete(jpegHandle) == 0);
    Check(sceJpegEncDelete(jpegHandle) == jpegInvalidHandle);

    PngEncCreateParam pngParam{sizeof(PngEncCreateParam), 0, 16, 4};
    const int pngSize = scePngEncQueryMemorySize(&pngParam);
    Check(pngSize > 0);
    Pages pngMemory(static_cast<std::size_t>(pngSize));
    void* pngHandle = nullptr;
    Check(scePngEncCreate(&pngParam, pngMemory.data, pngSize, &pngHandle) == 0);
    pngMemory.ReadOnly();
    Check(scePngEncDelete(pngHandle) == pngInvalidAddress);
    pngMemory.ReadWrite();
    Check(scePngEncDelete(pngHandle) == 0);
    Check(scePngEncDelete(pngHandle) == pngInvalidHandle);
}
