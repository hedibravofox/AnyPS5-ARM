#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLREFERENCE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLREFERENCE_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::Metal {

struct ReferenceRecords {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::size_t record = 0;
};

struct ReferenceTarget {
    std::size_t offset = 0;
    std::size_t bytes = 0;
    std::vector<ReferenceRecords> records;
};

enum class ReferenceKind { Dispatch, Draw };
enum class ReferenceOrder { Fixed, Reordered, Varying };

struct ReferenceRun {
    ReferenceKind kind = ReferenceKind::Dispatch;
    std::uint64_t number = 0;
    std::uint64_t program = 0;
    std::vector<std::uint64_t> modules;
    std::vector<ReferenceTarget> targets;
    std::span<const std::byte> before;
    std::span<const std::byte> spirv;
    std::span<const std::byte> again;
    std::span<const std::byte> metal;
};

[[nodiscard]] std::uint64_t ReferenceHash(std::span<const std::byte> bytes, std::span<const ReferenceRecords> records = {});
[[nodiscard]] ReferenceOrder ClassifyReference(const ReferenceRun& run);
[[nodiscard]] std::vector<std::byte> ReferenceChange(std::span<const std::byte> before, std::span<const std::byte> after);
void ApplyReferenceChange(std::span<const std::byte> change, std::span<std::byte> bytes);

class ReferenceRecorder {
public:
    static constexpr std::uint64_t KeptLimit = std::uint64_t{1} << 30u;

    ReferenceRecorder(const std::string& path, const std::string& gpu, std::uint64_t keptLimit = KeptLimit);
    [[nodiscard]] std::uint64_t Next(ReferenceKind kind);
    void Record(const ReferenceRun& run);
    void Skip(ReferenceKind kind, std::string_view reason);
    [[nodiscard]] std::string Summary();

private:
    void write(const std::string& line);

    std::mutex mutex;
    std::ofstream lines;
    std::ofstream kept;
    std::uint64_t keptBytes = 0;
    std::uint64_t keptLimit;
    std::atomic<std::uint64_t> dispatches{0};
    std::atomic<std::uint64_t> draws{0};
    std::uint64_t fixed = 0;
    std::uint64_t reordered = 0;
    std::uint64_t varying = 0;
    std::uint64_t different = 0;
    std::uint64_t skipped = 0;
};

[[nodiscard]] bool ReferenceRequested();
void InstallReferenceRecorder(const std::string& gpu);
[[nodiscard]] ReferenceRecorder* InstalledReferenceRecorder() noexcept;

}

#endif
