#include "prx/libSceAgcDriver/Execution/include/DisplayBuffer.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/HostHdr.hpp"
#include "prx/libSceAgcDriver/Execution/include/PqToSdr.hpp"
#include "prx/libSceAgcDriver/Execution/include/Presentation.hpp"
#include "prx/libSceAgcDriver/Execution/include/Screenshot.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/Shutdown.hpp"
#include "tests/VideoOutTestEnvironment.hpp"
#include "Decoder/Png.hpp"
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_vulkan.h>
#include <SDL_metal.h>
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int SkipReturnCode = 77;
constexpr std::uint32_t Width = 320;
constexpr std::uint32_t Height = 180;
constexpr std::uint32_t Pitch = 384;
constexpr std::uint64_t Bgra8 = 0x8000000000000000ull;
constexpr std::uint64_t Rgb10Pq = 0x8100070422000000ull;
constexpr std::size_t PixelBytes = static_cast<std::size_t>(Width) * Height * 4u;
constexpr std::size_t BlockBytes = 2u * 1024u * 1024u;
constexpr std::size_t BufferSpacing = BlockBytes / 2u;
constexpr std::size_t BufferOffset = 32768u;

void Require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

void SetEnvironment(const char* name, const std::string& value) {
    Require(setenv(name, value.c_str(), 1) == 0, std::string("cannot set ") + name);
}

class GuestBlock {
public:
    GuestBlock() {
        block = static_cast<std::uint8_t*>(std::aligned_alloc(65536, BlockBytes));
        Require(block != nullptr, "cannot allocate the guest block");
        GuestAllocations::Mutation().Add(block, BlockBytes, true, true, true);
    }

    ~GuestBlock() {
        GuestAllocations::Mutation().Remove(block);
        std::free(block);
    }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    std::uint8_t* Data() { return block; }

private:
    std::uint8_t* block = nullptr;
};

std::uint32_t Bgra8Texel(std::uint32_t x, std::uint32_t y) {
    return (x & 255u) | ((y & 255u) << 8u) | (((x ^ y) & 255u) << 16u) | (255u << 24u);
}

std::uint32_t PqTexel(std::uint32_t x, std::uint32_t y) {
    const auto code = (x * 3u + y * 5u) % 1024u;
    return code | (((code * 7u) % 1024u) << 10u) | ((1023u - code) << 20u) | (3u << 30u);
}

AgcDriver::DisplayBuffer Prepare(std::uint8_t* memory, std::uint64_t format, const std::function<std::uint32_t(std::uint32_t, std::uint32_t)>& texel) {
    AgcDriver::DisplayBuffer buffer{reinterpret_cast<std::uint64_t>(memory), format, Width, Height, AgcDriver::DisplayTilingGcn, Pitch};
    buffer.alignment = 4096;
    const auto bytes = AgcDriver::DisplayBufferSize(buffer);
    Require(bytes + BufferOffset <= BufferSpacing, "the PS4 display buffer does not fit its part of the guest block");
    std::memset(memory, 0x55, bytes);
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto word = texel(x, y);
            std::memcpy(memory + AgcDriver::DisplayBufferOffset(buffer, x, y), &word, sizeof(word));
        }
    }
    return buffer;
}

std::vector<std::byte> ExpectedBgra8() {
    std::vector<std::byte> pixels(PixelBytes);
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto word = Bgra8Texel(x, y);
            std::memcpy(pixels.data() + (static_cast<std::size_t>(y) * Width + x) * 4u, &word, sizeof(word));
        }
    }
    return pixels;
}

std::vector<std::byte> ExpectedPq(float whiteNits) {
    std::vector<std::byte> pixels(PixelBytes);
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto pixel = AgcDriver::PqToSdrPixel(PqTexel(x, y), true, whiteNits);
            std::memcpy(pixels.data() + (static_cast<std::size_t>(y) * Width + x) * 4u, pixel.data(), pixel.size());
        }
    }
    return pixels;
}

int LargestDifference(std::span<const std::byte> frame, const std::vector<std::byte>& expected) {
    int worst = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) worst = std::max(worst, std::abs(std::to_integer<int>(expected[i]) - std::to_integer<int>(frame[i])));
    return worst;
}

void FindDump(const std::vector<std::vector<std::byte>>& dumps, const std::vector<std::byte>& expected, const char* what) {
    int best = 256;
    for (const auto& dump : dumps) best = std::min(best, LargestDifference(dump, expected));
    Require(best <= 1, std::string(what) + ": no frame dump within one level of the expected pixels (closest differs by " + std::to_string(best) + ", " + std::to_string(dumps.size()) + " dumps)");
}

std::vector<std::vector<std::byte>> ReadDumps() {
    std::vector<std::vector<std::byte>> dumps;
    for (int index = 0; index < 16; ++index) {
        char name[32];
        std::snprintf(name, sizeof(name), "frame_%03d.bmp", index);
        std::ifstream file(name, std::ios::binary);
        if (!file) continue;
        std::vector<char> bmp((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Require(bmp.size() == 54u + PixelBytes, std::string(name) + " does not hold the buffer's extent at full scale");
        dumps.emplace_back(PixelBytes);
        std::memcpy(dumps.back().data(), bmp.data() + 54, PixelBytes);
    }
    return dumps;
}

std::vector<std::filesystem::path> ListFiles(const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) paths.push_back(entry.path());
    return paths;
}

void CheckScreenshot(const std::filesystem::path& path, const std::vector<std::byte>& expected, const char* what) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<std::uint8_t> png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto image = Decoder::Png::Decode(png);
    Require(image.has_value() && image->width == Width && image->height == Height, std::string(what) + ": the screenshot does not decode at the buffer's extent");
    std::vector<std::byte> frame(PixelBytes);
    for (std::size_t i = 0; i + 4 <= PixelBytes; i += 4) {
        frame[i] = static_cast<std::byte>(image->pixels[i + 2]);
        frame[i + 1] = static_cast<std::byte>(image->pixels[i + 1]);
        frame[i + 2] = static_cast<std::byte>(image->pixels[i]);
        frame[i + 3] = static_cast<std::byte>(image->pixels[i + 3]);
    }
    const auto worst = LargestDifference(frame, expected);
    Require(worst <= 1, std::string(what) + ": the screenshot differs from the expected pixels by " + std::to_string(worst));
}

bool MetalBackend() {
    return true;
}

std::pair<std::uint32_t, std::uint32_t> DrawableSize(SDL_Window* window) {
    int width = 0;
    int height = 0;
    if (MetalBackend()) SDL_Metal_GetDrawableSize(window, &width, &height);
    else SDL_Vulkan_GetDrawableSize(window, &width, &height);
    return {width > 0 ? static_cast<std::uint32_t>(width) : 0u, height > 0 ? static_cast<std::uint32_t>(height) : 0u};
}

void* MetalLayerOf(void* context) {
    static SDL_MetalView view = nullptr;
    if (view == nullptr) view = SDL_Metal_CreateView(static_cast<SDL_Window*>(context));
    Require(view != nullptr, SDL_GetError());
    return SDL_Metal_GetLayer(view);
}

constexpr auto WindowMetalLayer = &MetalLayerOf;

void RequireOnScreen(SDL_Window* window, const char* what) {
    if (!MetalBackend()) return;
    const auto frames = AgcDriver::Metal::VulkanOnMetalPresentedFrames();
    const auto size = DrawableSize(window);
    Require(frames.count != 0, std::string(what) + ": no frame reached the window's Metal layer");
    Require(frames.width == size.first && frames.height == size.second, std::string(what) + ": the last frame on the Metal layer is " + std::to_string(frames.width) + "x" + std::to_string(frames.height) + ", the window's drawable is " + std::to_string(size.first) + "x" + std::to_string(size.second));
}

void CheckLayerPictures(const std::filesystem::path& directory, std::pair<std::uint32_t, std::uint32_t> size) {
    constexpr std::size_t Header = 54;
    int checked = 0;
    for (const auto& path : ListFiles(directory)) {
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> bmp((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Require(bmp.size() > Header, path.string() + " holds no picture");
        std::uint32_t width = 0;
        std::int32_t height = 0;
        std::memcpy(&width, bmp.data() + 18, sizeof(width));
        std::memcpy(&height, bmp.data() + 22, sizeof(height));
        if (width != size.first || height != -static_cast<std::int32_t>(size.second)) continue;
        Require(bmp.size() == Header + static_cast<std::size_t>(size.first) * size.second * 4u, path.string() + " does not hold the window's pixels");
        for (std::uint32_t y = 8; y < Height - 8; y += 4) {
            for (std::uint32_t x = 8; x < 248; x += 4) {
                const auto column = static_cast<std::size_t>(x) * size.first / Width;
                const auto row = static_cast<std::size_t>(y) * size.second / Height;
                const auto* pixel = reinterpret_cast<const unsigned char*>(bmp.data()) + Header + (row * size.first + column) * 4u;
                Require(std::abs(static_cast<int>(pixel[0]) - static_cast<int>(x)) <= 2 && std::abs(static_cast<int>(pixel[1]) - static_cast<int>(y)) <= 2, path.string() + " does not show the buffer scaled to the window at " + std::to_string(x) + "," + std::to_string(y));
            }
        }
        ++checked;
    }
    Require(checked != 0, "no layer picture has the resized window's size");
}

int Run(bool fileTrigger) {
    SetEnvironment("APS5_DUMP_FRAMES", "3");
    SetEnvironment("APS5_DUMP_SCALE", "1");
    VideoOutTestEnvironment environment;
    const auto screenshots = std::filesystem::current_path() / "screenshots";
    std::filesystem::create_directories(screenshots);
    SetEnvironment("ANYPS5_SCREENSHOTS", screenshots.string());
    const auto layerPictures = std::filesystem::current_path() / "layer-pictures";
    std::filesystem::create_directories(layerPictures);
    SetEnvironment("APS5_METAL_LAYER_PICTURES", layerPictures.string());
    SetEnvironment("APS5_METAL_LAYER_PICTURES_EVERY_MS", "1");
    const auto trigger = std::filesystem::current_path() / "screenshot.request";
    SetEnvironment("APS5_SCREENSHOT_TRIGGER", fileTrigger ? trigger.string() : "");

    SDL_SetMainReady();
    const auto noDisplay = [](const char* error) {
        if (std::getenv("ANYPS5_REQUIRE_DISPLAY") != nullptr) throw std::runtime_error(error);
        std::printf("skipped, no display: %s\n", error);
        return SkipReturnCode;
    };
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return noDisplay(SDL_GetError());
    AgcDriverLockVulkanLoader_nid_postfix();
    auto* window = SDL_CreateWindow("GCN display present", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, Width, Height, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | (MetalBackend() ? SDL_WINDOW_METAL : SDL_WINDOW_VULKAN));
    AgcDriverUnlockVulkanLoader_nid_postfix();
    if (window == nullptr) return noDisplay(SDL_GetError());
    std::vector<const char*> extensions{"VK_KHR_surface", "VK_EXT_metal_surface"};
    if (!MetalBackend()) {
        unsigned count = 0;
        Require(SDL_Vulkan_GetInstanceExtensions(window, &count, nullptr) == SDL_TRUE, SDL_GetError());
        extensions.resize(count);
        Require(SDL_Vulkan_GetInstanceExtensions(window, &count, extensions.data()) == SDL_TRUE, SDL_GetError());
    }
    const AgcDriver::PresentationWindow target{window, extensions, [](void* context, VkInstance instance) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        Require(SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(context), instance, &surface) == SDL_TRUE, SDL_GetError());
        return surface;
    }, [](void* context, std::uint32_t* width, std::uint32_t* height) {
        const auto size = DrawableSize(static_cast<SDL_Window*>(context));
        *width = size.first;
        *height = size.second;
    }, Width, Height, nullptr, WindowMetalLayer};
    try {
        AgcDriverAttachWindow_nid_postfix(target);
    } catch (const AgcDriver::VulkanUnavailable& error) {
        if (std::getenv("ANYPS5_REQUIRE_METAL") != nullptr) throw;
        std::printf("skipped, no usable Vulkan device: %s\n", error.what());
        return SkipReturnCode;
    }

    GuestBlock block;
    const auto srgb = Prepare(block.Data() + BufferOffset, Bgra8, Bgra8Texel);
    const auto pq = Prepare(block.Data() + BufferSpacing + BufferOffset, Rgb10Pq, PqTexel);
    const auto present = [&](const AgcDriver::DisplayBuffer& buffer) {
        bool ready = false;
        SDL_PumpEvents();
        AgcDriverPresentBuffer_nid_postfix(target, buffer, nullptr, [](void* context) { *static_cast<bool*>(context) = true; }, &ready);
        Require(ready, "the flip did not complete");
    };
    const auto takeScreenshot = [&](const AgcDriver::DisplayBuffer& buffer, const char* what) {
        const auto before = ListFiles(screenshots);
        if (fileTrigger) {
            std::ofstream request(trigger);
            Require(request.good(), "cannot create screenshot trigger");
        } else {
            AgcDriver::Screenshot::Request();
        }
        for (int attempt = 0; attempt < 400 && ListFiles(screenshots).size() == before.size(); ++attempt) {
            present(buffer);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (fileTrigger) Require(!std::filesystem::exists(trigger), "the native presentation did not consume its screenshot trigger");
        const auto after = ListFiles(screenshots);
        Require(after.size() == before.size() + 1u, std::string(what) + ": the screenshot was not written");
        return *std::find_if(after.begin(), after.end(), [&](const auto& path) { return std::find(before.begin(), before.end(), path) == before.end(); });
    };

    AgcDriverSetHostDisplayHdr_nid_postfix({});
    present(srgb);
    Require(!AgcDriverPresentingHdr10_nid_postfix(), "the SDR buffer reached an HDR10 swapchain");
    present(pq);
    Require(!AgcDriverPresentingHdr10_nid_postfix(), "a PQ buffer reached an HDR10 swapchain without HDR output");
    const auto sdrPq = ExpectedPq(AgcDriver::PqToSdrWhiteNits(AgcDriver::CurrentHostHdr()));

    const bool hdr = AgcDriver::CurrentHostHdr().surfaceHdr10 && std::getenv("APS5_FORCE_SDR") == nullptr;
    std::vector<std::byte> hdrPq;
    std::filesystem::path hdrScreenshot;
    if (hdr) {
        AgcDriverSetHostDisplayHdr_nid_postfix(AgcDriver::DisplayHdrFromOutput(true, 600.0f, 0.05f, 350.0f));
        present(pq);
        Require(AgcDriverPresentingHdr10_nid_postfix(), "the PQ buffer did not reach an HDR10 swapchain");
        hdrPq = ExpectedPq(AgcDriver::PqToSdrWhiteNits(AgcDriver::CurrentHostHdr()));
        hdrScreenshot = takeScreenshot(pq, "HDR10 presentation of the PQ buffer");
        Require(AgcDriverPresentingHdr10_nid_postfix(), "the HDR10 swapchain did not stay for its screenshot");
        AgcDriverSetHostDisplayHdr_nid_postfix({});
    } else {
        std::printf("the surface offers no HDR10 here: HDR10 presentation not exercised\n");
        present(srgb);
    }
    const auto sdrScreenshot = takeScreenshot(srgb, "SDR presentation of the 8-bit buffer");
    Require(!AgcDriverPresentingHdr10_nid_postfix(), "the SDR buffer did not bring the SDR swapchain back");

    RequireOnScreen(window, "the first window size");
    const auto firstSize = DrawableSize(window);
    SDL_SetWindowSize(window, Width * 2, Height * 2);
    for (int attempt = 0; attempt < 400 && DrawableSize(window) == firstSize; ++attempt) {
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    Require(DrawableSize(window) != firstSize, "the window did not take its new size");
    for (int frame = 0; frame < 8; ++frame) {
        SDL_PumpEvents();
        present(srgb);
    }
    RequireOnScreen(window, "the resized window");
    const auto resized = DrawableSize(window);

    AgcDriverReleaseWindow_nid_postfix(window);
    LibcRunShutdown_nid_postfix();
    SDL_DestroyWindow(window);
    SDL_Quit();

    CheckLayerPictures(layerPictures, resized);
    const auto dumps = ReadDumps();
    FindDump(dumps, ExpectedBgra8(), "SDR presentation of the 8-bit buffer");
    FindDump(dumps, sdrPq, "SDR presentation of the PQ buffer");
    CheckScreenshot(sdrScreenshot, ExpectedBgra8(), "SDR presentation of the 8-bit buffer");
    if (hdr) {
        FindDump(dumps, hdrPq, "CPU dump of the HDR10 presentation");
        CheckScreenshot(hdrScreenshot, hdrPq, "HDR10 presentation of the PQ buffer");
    }
    std::puts(hdr ? "PS4 display presentation tests passed, SDR and HDR10" : "PS4 display presentation tests passed, SDR only");
    return 0;
}

}

int main(int argc, char** argv) {
    try {
        Require(argc == 1 || (argc == 2 && std::string(argv[1]) == "trigger"), "usage: agc_driver_gcn_display_present_tests [trigger]");
        return Run(argc == 2);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        try {
            LibcRunShutdown_nid_postfix();
        } catch (const std::exception& shutdown) {
            std::fprintf(stderr, "shutdown: %s\n", shutdown.what());
        }
        return 1;
    }
}
