#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/System/include/ThermalSensors.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>


extern "C" bool StorageDescriptorAllowsTemperatureQuery_nid_no_patch(const void* descriptor, std::size_t bytes) {
    constexpr std::size_t kBusTypeOffset = 28;
    constexpr std::uint32_t kBusTypeRaid = 8;
    std::uint32_t busType = 0;
    if (descriptor == nullptr || bytes < kBusTypeOffset + sizeof(busType)) return false;
    std::memcpy(&busType, static_cast<const char*>(descriptor) + kBusTypeOffset, sizeof(busType));
    return busType != kBusTypeRaid;
}

extern "C" int ExtractStorageTemperature_nid_no_patch(const void* descriptor, std::size_t bytes) {
    constexpr std::size_t kInfoCountOffset = 12;
    constexpr std::size_t kInformationOffset = 24;
    constexpr std::size_t kInformationSize = 16;
    constexpr std::size_t kTemperatureOffset = 2;
    constexpr std::size_t kMaxInfoCount = 16;
    if (descriptor == nullptr || bytes < kInformationOffset + kTemperatureOffset + sizeof(std::int16_t)) {
        return -1;
    }
    const auto* data = static_cast<const unsigned char*>(descriptor);
    std::uint16_t infoCount = 0;
    std::memcpy(&infoCount, data + kInfoCountOffset, sizeof(infoCount));
    const std::size_t count = std::min<std::size_t>(infoCount, kMaxInfoCount);
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t temperatureOffset = kInformationOffset + index * kInformationSize + kTemperatureOffset;
        if (temperatureOffset + sizeof(std::int16_t) > bytes) break;
        std::int16_t raw = 0;
        std::memcpy(&raw, data + temperatureOffset, sizeof(raw));
        int reading = raw;
        Plausible(reading);
        if (reading >= 0) return reading;
    }
    return -1;
}

namespace {


int Fail(int error) {
    *__error_nid_postfix() = error;
    return SceKernelError(error);
}

void ReadHostSensorsNow(int celsius[3]) {
#if defined(__linux__)
    ReadThermalSensors_nid_no_patch("/sys/class", celsius);
#else
    celsius[0] = celsius[1] = celsius[2] = -1;
#endif
}

void ReadHostSensors(int celsius[3]) {
    static std::mutex mutex;
    static std::optional<std::chrono::steady_clock::time_point> readAt;
    static int cached[3] = {-1, -1, -1};
    const std::lock_guard lock(mutex);
    if (!readAt || std::chrono::steady_clock::now() - *readAt >= std::chrono::seconds(1)) {
        ReadHostSensorsNow(cached);
        readAt = std::chrono::steady_clock::now();
    }
    std::copy(cached, cached + 3, celsius);
}

}

extern "C" {

int APS5_VABI sceKernelGetCpuTemperature(int* outCelsius) {
    if (outCelsius == nullptr) return Fail(14);
    int celsius[3];
    ReadHostSensors(celsius);
    if (celsius[0] < 0) return Fail(22);
    if (!GuestCopyOut_nid_no_patch(outCelsius, &celsius[0], sizeof(int))) return Fail(14);
    return 0;
}

int APS5_VABI sceKernelGetSocSensorTemperature(int sensorId, int* outCelsius) {
    if (sensorId < 0 || sensorId > 64) return Fail(22);
    if (outCelsius == nullptr) return Fail(14);
    if (sensorId == 64) {
        const int value = -49;
        if (!GuestCopyOut_nid_no_patch(outCelsius, &value, sizeof(value))) return Fail(14);
        return 0;
    }
    int celsius[3];
    ReadHostSensors(celsius);
    const int host = sensorId >= 3 ? 0 : sensorId;
    if (celsius[host] < 0) return Fail(22);
    if (!GuestCopyOut_nid_no_patch(outCelsius, &celsius[host], sizeof(int))) return Fail(14);
    return 0;
}

int APS5_VABI sceKernelGetSocPowerConsumption(void* consumption) {
    if (consumption == nullptr) return SCE_KERNEL_ERROR_EFAULT;
    return SCE_KERNEL_ERROR_EINVAL;
}

}
