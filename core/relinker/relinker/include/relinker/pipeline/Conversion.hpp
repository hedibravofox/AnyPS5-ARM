#pragma once

#include <domain/IProgress.hpp>
#include <relinker/domain/RelinkResult.hpp>
#include <relinker/guest/GuestImage.hpp>
#include <relinker/patching/GamePatch.hpp>
#include <optional>

namespace Relinker {

enum class TargetSystem { Linux, MacOs };

struct ConversionOptions {
    TargetSystem Target = TargetSystem::Linux;
    std::uint32_t UnusedFilterLevel = 0;
    bool ToIntel = false;
    bool ToRosetta = false;
    bool ToAvx = false;
    bool SkipSyscallCheck = false;
    bool TrapSdkSyscallStubs = false;
    bool FunctionSymbolRoots = false;
    bool LazyBinding = false;
    bool OmitUnavailableDependencies = false;
    bool TraceImports = false;
    std::optional<std::uint64_t> LinuxFixedBase;
    std::optional<std::uint64_t> MacosFixedBase;
    std::string RunPath = "$ORIGIN/libs";
    std::set<std::string> ExcludedModules;
    std::set<std::string> ExecutableModules;
    std::vector<GamePatch::PatchEntry> Patches;
    std::string TargetName;
};

struct ConversionInput {
    std::vector<std::uint8_t> Executable;
    std::filesystem::path InputPath;
    std::filesystem::path OutputPath;
    std::filesystem::path ModuleRoot;
    std::vector<GuestModuleInput> Modules;
    std::vector<std::filesystem::path> RuntimeDirectories;
};

struct ConversionOutput {
    std::vector<std::uint8_t> Executable;
    std::vector<GuestArtifact> Modules;
    RelinkResult Analysis;
    std::vector<GamePatch::AppliedPatch> AppliedPatches;
    std::optional<std::uint64_t> LinuxBase;
};

class Conversion {
public:
    explicit Conversion(Domain::IProgress& progress);
    ConversionOutput Convert(ConversionInput input, const ConversionOptions& options) const;

private:
    Domain::IProgress& progress;
};

}
