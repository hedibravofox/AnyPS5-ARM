#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdexcept>
#include <sys/sysctl.h>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint64_t Multiplier = 0x9e3779b97f4a7c15ull;
constexpr std::size_t StripeLanes = 8u;
constexpr std::size_t StripeBytes = StripeLanes * sizeof(std::uint64_t);
constexpr std::size_t ChangeBlockBytes = 64u;

std::uint64_t Finish(std::uint64_t hash) {
    hash ^= hash >> 33u;
    hash *= 0xff51afd7ed558ccdull;
    hash ^= hash >> 33u;
    hash *= 0xc4ceb9fe1a85ec53ull;
    return hash ^ (hash >> 33u);
}

std::uint64_t Mix(std::uint64_t hash, std::uint64_t chunk) {
    chunk *= 0xff51afd7ed558ccdull;
    chunk ^= chunk >> 32u;
    hash = (hash ^ chunk) * Multiplier;
    return (hash << 27u) | (hash >> 37u);
}

std::uint64_t HashBytes(std::uint64_t hash, std::span<const std::byte> bytes) {
    hash = Mix(hash, bytes.size());
    std::size_t at = 0;
    if (bytes.size() >= StripeBytes) {
        std::array<std::uint64_t, StripeLanes> lanes;
        for (std::size_t lane = 0; lane < StripeLanes; ++lane) lanes[lane] = Finish(hash + lane);
        for (; at + StripeBytes <= bytes.size(); at += StripeBytes) {
            std::array<std::uint64_t, StripeLanes> chunks;
            std::memcpy(chunks.data(), bytes.data() + at, StripeBytes);
            for (std::size_t lane = 0; lane < StripeLanes; ++lane) lanes[lane] = Mix(lanes[lane], chunks[lane]);
        }
        for (const auto lane : lanes) hash = Mix(hash, lane);
    }
    for (; at + sizeof(std::uint64_t) <= bytes.size(); at += sizeof(std::uint64_t)) {
        std::uint64_t chunk;
        std::memcpy(&chunk, bytes.data() + at, sizeof(chunk));
        hash = Mix(hash, chunk);
    }
    if (at < bytes.size()) {
        std::uint64_t chunk = 0;
        std::memcpy(&chunk, bytes.data() + at, bytes.size() - at);
        hash = Mix(hash, chunk);
    }
    return hash;
}

std::string Hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "%016" PRIx64, value);
    return text;
}

std::string ImageIdentity(const void* image) {
    const auto* header = static_cast<const mach_header_64*>(image);
    if (header == nullptr) return "unknown";
    const auto* command = reinterpret_cast<const load_command*>(header + 1);
    for (std::uint32_t index = 0; index < header->ncmds; ++index) {
        if (command->cmd == LC_UUID) {
            std::string text;
            for (const auto value : reinterpret_cast<const uuid_command*>(command)->uuid) {
                char byte[3];
                std::snprintf(byte, sizeof(byte), "%02x", value);
                text += byte;
            }
            return text;
        }
        command = reinterpret_cast<const load_command*>(reinterpret_cast<const std::byte*>(command) + command->cmdsize);
    }
    return "unknown";
}

std::string SystemBuild() {
    char build[64] = {};
    std::size_t size = sizeof(build);
    if (sysctlbyname("kern.osversion", build, &size, nullptr, 0) != 0) return "unknown";
    return build;
}

std::string DriverIdentity() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&SystemBuild), &info) == 0) return "unknown";
    return ImageIdentity(info.dli_fbase);
}

const char* Name(ReferenceKind kind) {
    return kind == ReferenceKind::Dispatch ? "dispatch" : "draw";
}

const char* Name(ReferenceOrder order) {
    return order == ReferenceOrder::Fixed ? "fixed" : order == ReferenceOrder::Reordered ? "reordered" : "varying";
}

std::span<const std::byte> Part(std::span<const std::byte> bytes, const ReferenceTarget& target) {
    return bytes.subspan(target.offset, target.bytes);
}

bool Same(std::span<const std::byte> left, std::span<const std::byte> right) {
    return left.size() == right.size() && (left.empty() || std::memcmp(left.data(), right.data(), left.size()) == 0);
}

ReferenceRecorder* installed = nullptr;

}

std::uint64_t ReferenceHash(std::span<const std::byte> bytes, std::span<const ReferenceRecords> records) {
    std::uint64_t hash = Mix(Multiplier, bytes.size());
    std::size_t at = 0;
    for (const auto& range : records) {
        if (range.record == 0u || range.begin < at || range.end < range.begin || range.end > bytes.size() || (range.end - range.begin) % range.record != 0u) throw std::runtime_error("reference record: a range of appended records does not fit its buffer");
        hash = HashBytes(hash, bytes.subspan(at, range.begin - at));
        std::uint64_t sum = 0;
        for (auto record = range.begin; record < range.end; record += range.record) sum += Finish(HashBytes(Multiplier, bytes.subspan(record, range.record)));
        hash = Mix(hash, sum);
        at = range.end;
    }
    return Finish(HashBytes(hash, bytes.subspan(at)));
}

ReferenceOrder ClassifyReference(const ReferenceRun& run) {
    auto order = ReferenceOrder::Fixed;
    for (const auto& target : run.targets) {
        const auto spirv = Part(run.spirv, target);
        const auto again = run.again.empty() ? spirv : Part(run.again, target);
        const auto metal = Part(run.metal, target);
        const bool repeated = Same(spirv, again);
        if (repeated && Same(spirv, metal)) continue;
        const auto expected = ReferenceHash(spirv, target.records);
        if (!repeated && ReferenceHash(again, target.records) != expected) return ReferenceOrder::Varying;
        if (!repeated || ReferenceHash(metal, target.records) == expected) order = ReferenceOrder::Reordered;
    }
    return order;
}

std::vector<std::byte> ReferenceChange(std::span<const std::byte> before, std::span<const std::byte> after) {
    if (before.size() != after.size()) throw std::runtime_error("reference record: a run changed the size of its result");
    std::vector<std::byte> change;
    const auto append = [&](std::span<const std::byte> bytes) { change.insert(change.end(), bytes.begin(), bytes.end()); };
    const auto block = [&](std::size_t at) { return std::min(ChangeBlockBytes, after.size() - at); };
    const auto same = [&](std::size_t at) { return Same(before.subspan(at, block(at)), after.subspan(at, block(at))); };
    for (std::size_t at = 0; at < after.size();) {
        if (same(at)) {
            at += block(at);
            continue;
        }
        const auto begin = at;
        while (at < after.size() && !same(at)) at += block(at);
        const std::array<std::uint64_t, 2> range{begin, at - begin};
        append(std::as_bytes(std::span(range)));
        append(after.subspan(begin, at - begin));
    }
    return change;
}

void ApplyReferenceChange(std::span<const std::byte> change, std::span<std::byte> bytes) {
    while (!change.empty()) {
        std::array<std::uint64_t, 2> range;
        if (change.size() < sizeof(range)) throw std::runtime_error("reference record: a kept result is cut off");
        std::memcpy(range.data(), change.data(), sizeof(range));
        change = change.subspan(sizeof(range));
        if (range[1] == 0u || range[1] > change.size() || range[0] > bytes.size() || range[1] > bytes.size() - range[0]) throw std::runtime_error("reference record: a kept result does not fit its target");
        std::memcpy(bytes.data() + range[0], change.data(), static_cast<std::size_t>(range[1]));
        change = change.subspan(static_cast<std::size_t>(range[1]));
    }
}

ReferenceRecorder::ReferenceRecorder(const std::string& path, const std::string& gpu, std::uint64_t keptLimit) : keptLimit(keptLimit) {
    const auto keptPath = path + ".kept";
    if (std::filesystem::exists(path) || std::filesystem::exists(keptPath)) throw std::runtime_error("reference record: " + path + " already exists");
    lines.open(path, std::ios::binary);
    kept.open(keptPath, std::ios::binary);
    if (!lines || !kept) throw std::runtime_error("reference record: cannot create " + path);
    write("anyps5-reference 1");
    write("macos " + SystemBuild());
    write("gpu " + gpu);
    write("program " + ImageIdentity(_dyld_get_image_header(0)));
    write("driver " + DriverIdentity());
}

void ReferenceRecorder::write(const std::string& line) {
    lines << line << '\n' << std::flush;
    if (!lines) throw std::runtime_error("reference record: writing the record failed");
}

std::uint64_t ReferenceRecorder::Next(ReferenceKind kind) {
    return (kind == ReferenceKind::Dispatch ? dispatches : draws).fetch_add(1, std::memory_order_relaxed);
}

void ReferenceRecorder::Record(const ReferenceRun& run) {
    const auto order = ClassifyReference(run);
    std::string results;
    std::uint64_t before = Multiplier;
    bool differs = false;
    for (const auto& target : run.targets) {
        before = Mix(before, ReferenceHash(Part(run.before, target)));
        const auto spirv = ReferenceHash(Part(run.spirv, target), target.records);
        const auto metal = Same(Part(run.spirv, target), Part(run.metal, target)) ? spirv : ReferenceHash(Part(run.metal, target), target.records);
        differs = differs || spirv != metal;
        results += ' ' + std::to_string(target.bytes) + ':' + Hex(spirv) + ':' + Hex(metal);
    }
    std::string modules;
    for (const auto module : run.modules) modules += (modules.empty() ? "" : ",") + Hex(module);
    std::lock_guard lock(mutex);
    std::string range = "-";
    if (order != ReferenceOrder::Fixed) {
        std::vector<std::vector<std::byte>> changes;
        std::uint64_t total = 0;
        range = std::to_string(keptBytes);
        for (const auto& target : run.targets) {
            changes.push_back(ReferenceChange(Part(run.before, target), Part(run.metal, target)));
            total += changes.back().size();
            range += '+' + std::to_string(changes.back().size());
        }
        if (total > keptLimit - keptBytes) throw std::runtime_error("reference record: the results that depend on thread order take more than " + std::to_string(keptLimit) + " bytes");
        for (const auto& bytes : changes) kept.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        kept.flush();
        if (!kept) throw std::runtime_error("reference record: writing the kept results failed");
        keptBytes += total;
    }
    write(std::string(Name(run.kind)) + ' ' + std::to_string(run.number) + ' ' + Name(order) + " program " + Hex(run.program) + " modules " + (modules.empty() ? "-" : modules) + " before " + Hex(Finish(before)) + " kept " + range + " results" + results);
    ++(order == ReferenceOrder::Fixed ? fixed : order == ReferenceOrder::Reordered ? reordered : varying);
    if (differs && order != ReferenceOrder::Varying) ++different;
}

void ReferenceRecorder::Skip(ReferenceKind kind, std::string_view reason) {
    const auto number = Next(kind);
    std::lock_guard lock(mutex);
    write(std::string(Name(kind)) + ' ' + std::to_string(number) + " skipped " + std::string(reason));
    ++skipped;
}

std::string ReferenceRecorder::Summary() {
    std::lock_guard lock(mutex);
    return "[msl-reference] " + std::to_string(dispatches.load()) + " dispatches and " + std::to_string(draws.load()) + " draws: " + std::to_string(fixed) + " with a fixed result, " + std::to_string(reordered) + " with records in any order, " + std::to_string(varying) + " that differ between two SPIR-V runs, " + std::to_string(skipped) + " skipped; Metal differs from SPIR-V in " + std::to_string(different) + "; " + std::to_string(keptBytes) + " bytes kept";
}

bool ReferenceRequested() {
    static const bool requested = [] {
        const char* path = std::getenv("APS5_RECORD_REFERENCE");
        return path != nullptr && *path != '\0';
    }();
    return requested;
}

void InstallReferenceRecorder(const std::string& gpu) {
    static const bool created = [&] {
        installed = new ReferenceRecorder(std::getenv("APS5_RECORD_REFERENCE"), gpu);
        std::atexit([] { std::fprintf(stderr, "%s\n", installed->Summary().c_str()); });
        return true;
    }();
    static_cast<void>(created);
}

ReferenceRecorder* InstalledReferenceRecorder() noexcept {
    return installed;
}

}
