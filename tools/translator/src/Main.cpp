#include "Elf.hpp"
#include "Lifter.hpp"
#include "StateAddresses.hpp"

#include <llvm/CodeGen/LiveIntervals.h>
#include <llvm/CodeGen/MachineFunctionPass.h>
#include <llvm/CodeGen/MachineRegisterInfo.h>
#include <llvm/CodeGen/SlotIndexes.h>
#include <llvm/CodeGen/Passes.h>
#include <llvm/CodeGen/TargetPassConfig.h>
#include <llvm/Target/RegisterTargetPassConfigCallback.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Transforms/Scalar/ADCE.h>
#include <llvm/IR/PassInstrumentation.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/thread.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>
#include <exception>
#include <sstream>
#include <stdexcept>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

struct PassTimer {
    struct Running {
        std::string function;
        std::string pass;
        std::chrono::steady_clock::time_point start;
        bool parent = false;
    };
    std::vector<Running> stack;
    std::size_t functionDepth = 0;
    std::map<std::string, double> byFunction;
    std::map<std::string, double> byPass;

    void Begin(llvm::StringRef pass, llvm::Any ir) {
        if (!stack.empty()) stack.back().parent = true;
        Running running{{}, pass.str(), std::chrono::steady_clock::now()};
        if (const auto* const* function = llvm::any_cast<const llvm::Function*>(&ir)) running.function = (*function)->getName().str();
        if (!running.function.empty()) ++functionDepth;
        stack.push_back(std::move(running));
    }

    void End() {
        if (stack.empty()) return;
        auto running = std::move(stack.back());
        stack.pop_back();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - running.start).count();
        if (!running.function.empty() && --functionDepth == 0) byFunction[running.function] += seconds;
        if (!running.parent) byPass[running.pass] += seconds;
    }

    static void Print(const char* title, const std::map<std::string, double>& totals, std::size_t limit) {
        std::vector<std::pair<double, std::string>> sorted;
        for (const auto& [name, seconds] : totals) sorted.emplace_back(seconds, name);
        std::sort(sorted.rbegin(), sorted.rend());
        double sum = 0;
        for (const auto& [seconds, name] : sorted) sum += seconds;
        std::fprintf(stderr, "timing %s: %.1f s over %zu\n", title, sum, sorted.size());
        for (std::size_t i = 0; i < std::min(limit, sorted.size()); ++i) std::fprintf(stderr, "  %9.1f s %s\n", sorted[i].first, sorted[i].second.c_str());
    }
};

struct CodegenTimer {
    static constexpr unsigned LargeBlocks = 10000;
    std::optional<std::chrono::steady_clock::time_point> previousEnd;
    std::map<std::string, double> byFunction;

    double SincePreviousEnd(std::chrono::steady_clock::time_point now) {
        if (!previousEnd) previousEnd = now;
        return std::chrono::duration<double>(now - *previousEnd).count();
    }
};

struct CodegenSelected : llvm::MachineFunctionPass {
    static inline char ID = 0;
    CodegenTimer& timer;

    explicit CodegenSelected(CodegenTimer& timer) : llvm::MachineFunctionPass(ID), timer(timer) {}

    void getAnalysisUsage(llvm::AnalysisUsage& usage) const override {
        usage.setPreservesAll();
        llvm::MachineFunctionPass::getAnalysisUsage(usage);
    }

    bool runOnMachineFunction(llvm::MachineFunction& function) override {
        const auto seconds = timer.SincePreviousEnd(std::chrono::steady_clock::now());
        if (function.size() >= CodegenTimer::LargeBlocks) std::fprintf(stderr, "codegen selected %s: %u blocks after %.1f s\n", function.getName().str().c_str(), static_cast<unsigned>(function.size()), seconds);
        return false;
    }
};

struct CodegenEmitted : llvm::FunctionPass {
    static inline char ID = 0;
    CodegenTimer& timer;

    explicit CodegenEmitted(CodegenTimer& timer) : llvm::FunctionPass(ID), timer(timer) {}

    void getAnalysisUsage(llvm::AnalysisUsage& usage) const override { usage.setPreservesAll(); }

    bool runOnFunction(llvm::Function& function) override {
        const auto now = std::chrono::steady_clock::now();
        timer.byFunction[function.getName().str()] += timer.SincePreviousEnd(now);
        timer.previousEnd = now;
        return false;
    }
};

struct RegionSplitLimit : llvm::MachineFunctionPass {
    static inline char ID = 0;
    static constexpr const char* Option = "grow-region-complexity-budget";
    static constexpr const char* Budget = "1000";
    static constexpr std::size_t MaxLiveIns = 3000000;
    bool limited = false;

    RegionSplitLimit() : llvm::MachineFunctionPass(ID) {}

    void getAnalysisUsage(llvm::AnalysisUsage& usage) const override {
        usage.addRequired<llvm::LiveIntervalsWrapperPass>();
        usage.addRequired<llvm::SlotIndexesWrapperPass>();
        usage.setPreservesAll();
        llvm::MachineFunctionPass::getAnalysisUsage(usage);
    }

    bool runOnMachineFunction(llvm::MachineFunction& function) override {
        const auto liveIns = LiveIns(function);
        const bool limit = liveIns >= MaxLiveIns;
        if (limit) std::fprintf(stderr, "register allocation limited in %s: %zu live-in values over %u blocks\n", function.getName().str().c_str(), liveIns, static_cast<unsigned>(function.size()));
        if (limit == limited) return false;
        auto& options = llvm::cl::getRegisteredOptions();
        const auto option = options.find(Option);
        if (option == options.end()) throw std::runtime_error(std::string("LLVM has no option ") + Option);
        option->second->reset();
        if (limit && option->second->addOccurrence(0, Option, Budget)) throw std::runtime_error(std::string("LLVM rejects a value for ") + Option);
        limited = limit;
        return false;
    }

    std::size_t LiveIns(const llvm::MachineFunction& function) {
        const auto& intervals = getAnalysis<llvm::LiveIntervalsWrapperPass>().getLIS();
        const auto& indexes = getAnalysis<llvm::SlotIndexesWrapperPass>().getSI();
        const auto& registers = function.getRegInfo();
        std::size_t total = 0;
        for (unsigned index = 0; index < registers.getNumVirtRegs(); ++index) {
            const auto reg = llvm::Register::index2VirtReg(index);
            if (registers.reg_nodbg_empty(reg) || !intervals.hasInterval(reg)) continue;
            for (const auto& segment : intervals.getInterval(reg)) total += indexes.getMBBLowerBound(segment.end) - indexes.getMBBLowerBound(segment.start);
        }
        return total;
    }
};

void Optimize(llvm::Module& module, llvm::TargetMachine& machine, PassTimer* timer) {
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager cgscc;
    llvm::ModuleAnalysisManager modules;
    llvm::PassInstrumentationCallbacks callbacks;
    if (timer != nullptr) {
        callbacks.registerBeforeNonSkippedPassCallback([timer](llvm::StringRef pass, llvm::Any ir) { timer->Begin(pass, ir); });
        callbacks.registerAfterPassCallback([timer](llvm::StringRef, llvm::Any, const llvm::PreservedAnalyses&) { timer->End(); });
        callbacks.registerAfterPassInvalidatedCallback([timer](llvm::StringRef, const llvm::PreservedAnalyses&) { timer->End(); });
    }
    llvm::PassBuilder builder(&machine, llvm::PipelineTuningOptions(), std::nullopt, timer != nullptr ? &callbacks : nullptr);
    builder.registerModuleAnalyses(modules);
    builder.registerCGSCCAnalyses(cgscc);
    builder.registerFunctionAnalyses(functions);
    builder.registerLoopAnalyses(loops);
    builder.crossRegisterProxies(loops, functions, cgscc, modules);
    auto pipeline = builder.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O2);
    llvm::FunctionPassManager addresses;
    addresses.addPass(Translator::StateAddressPass());
    addresses.addPass(llvm::ADCEPass());
    pipeline.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(addresses)));
    pipeline.run(module, modules);
}

class DetachedInitializers {
public:
    explicit DetachedInitializers(llvm::Module& module) {
        std::vector<llvm::GlobalVariable*> variables;
        for (auto& variable : module.globals()) {
            if (variable.hasInitializer() && !variable.isConstant() && variable.hasExternalLinkage()) variables.push_back(&variable);
        }
        for (auto* variable : variables) {
            auto* contents = llvm::ConstantStruct::getAnon({variable->getInitializer(), variable});
            auto* holder = new llvm::GlobalVariable(module, contents->getType(), false, llvm::GlobalValue::ExternalLinkage, contents, variable->getName() + "_contents");
            variable->setInitializer(nullptr);
            detached.emplace_back(variable, holder);
        }
    }

    ~DetachedInitializers() {
        for (const auto& [variable, holder] : detached) {
            variable->setInitializer(llvm::cast<llvm::Constant>(holder->getInitializer()->getOperand(0)));
            holder->eraseFromParent();
        }
    }

    DetachedInitializers(const DetachedInitializers&) = delete;
    DetachedInitializers& operator=(const DetachedInitializers&) = delete;

private:
    std::vector<std::pair<llvm::GlobalVariable*, llvm::GlobalVariable*>> detached;
};

void PrintUnmatchedTables(const Translator::Statistics& stats) {
    std::fprintf(stderr, "jump tables no jump was matched to: %zu\n", stats.unmatchedTables.size());
    for (const auto& [function, table] : stats.unmatchedTables) std::fprintf(stderr, "unmatched jump table 0x%llx in function 0x%llx\n", static_cast<unsigned long long>(table), static_cast<unsigned long long>(function));
}

void PrintCensus(const Translator::Statistics& stats, double discoverSeconds, double liftSeconds) {
    std::printf("functions %zu\ninstructions_lifted %zu\ndiscover_s %.1f\nlift_s %.1f\n", stats.functions, stats.instructions, discoverSeconds, liftSeconds);
    std::size_t unsupported = 0;
    for (const auto& [what, count] : stats.unsupported) unsupported += count;
    std::printf("unwind_functions %zu\nseeds_rejected %zu\nlanding_pads %zu\nroutines %zu\n", stats.unwindFunctions, stats.seedsRejected, stats.landingPads, stats.routines);
    std::printf("unsupported_total %zu\nfunctions_with_unsupported %zu\ninstructions_in_those_functions %zu\n", unsupported, stats.functionsWithUnsupported,
                stats.instructionsInFunctionsWithUnsupported);
    std::printf("memory_stack %zu\nmemory_rip %zu\nmemory_other %zu\nmemory_other_loads %zu\nmemory_other_stores %zu\n", stats.memoryStack, stats.memoryRip, stats.memoryOther,
                stats.memoryLoadsOther, stats.memoryStoresOther);
    std::printf("functions_without_frame %zu\nmemory_rbp_general %zu\nmemory_rbp_general_loads %zu\n", stats.functionsWithoutFrame, stats.memoryRbpGeneral, stats.memoryRbpGeneralLoads);
    std::printf("locked %zu\nfences %zu\nxchg_memory %zu\nindirect_calls %zu\nindirect_jumps %zu\nproven_switches %zu\nproven_targets %zu\nrep_strings %zu\n", stats.locked, stats.fences, stats.xchgMemory,
                stats.indirectCalls, stats.indirectJumps, stats.provenSwitches, stats.provenTargets, stats.strings);
    for (const auto& [size, entry] : stats.largest) std::printf("largest 0x%llx %zu\n", static_cast<unsigned long long>(entry), size);
    std::vector<std::pair<std::size_t, std::string>> sorted;
    for (const auto& [what, count] : stats.unsupported) sorted.emplace_back(count, what);
    std::sort(sorted.rbegin(), sorted.rend());
    for (const auto& [count, what] : sorted) std::printf("unsupported %zu %s first=0x%llx\n", count, what.c_str(), static_cast<unsigned long long>(stats.unsupportedFirst.count(what) ? stats.unsupportedFirst.at(what) : 0));
    for (const auto& [entry, whats] : stats.unsupportedByFunction) {
        std::printf("function_unsupported 0x%llx", static_cast<unsigned long long>(entry));
        for (const auto& what : whats) std::printf(" %s", what.c_str());
        std::printf("\n");
    }
    sorted.clear();
    for (const auto& [what, count] : stats.mnemonics) sorted.emplace_back(count, what);
    std::sort(sorted.rbegin(), sorted.rend());
    for (const auto& [count, what] : sorted) std::printf("mnemonic %zu %s\n", count, what.c_str());
}

}

int Translate(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <guest.elf> <output.o> [--emit-llvm]\n", argv[0]);
        return 2;
    }
    if (const char* extra = std::getenv("APS5_TRANSLATOR_LLVM_ARGS")) {
        static std::vector<std::string> words{argv[0]};
        std::istringstream split(extra);
        for (std::string word; split >> word;) words.push_back(word);
        std::vector<const char*> arguments;
        for (const auto& word : words) arguments.push_back(word.c_str());
        if (!llvm::cl::ParseCommandLineOptions(static_cast<int>(arguments.size()), arguments.data(), "", &llvm::errs())) return 2;
    }
    const bool emitLlvm = argc > 3 && std::string(argv[3]) == "--emit-llvm";
    const bool census = argc > 3 && std::string(argv[3]) == "--census";
    try {
        const Translator::Elf elf(argv[1]);
        llvm::LLVMContext context;
        Translator::Lifter lifter(elf, context);
        if (const char* shard = std::getenv("APS5_TRANSLATOR_SHARD")) {
            const std::string text(shard);
            const auto slash = text.find('/');
            lifter.SetShard(std::stoul(text.substr(0, slash)), std::stoul(text.substr(slash + 1)));
        }
        const auto started = std::chrono::steady_clock::now();
        if (argc > 3 && std::string(argv[3]) == "--discover") {
            lifter.Discover();
            lifter.SaveDiscovery(argv[2]);
            std::fprintf(stderr, "%.1f s: discovered %zu functions\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(), lifter.Stats().functions);
            PrintUnmatchedTables(lifter.Stats());
            return 0;
        }
        if (const char* discovery = std::getenv("APS5_TRANSLATOR_DISCOVERY")) lifter.LoadDiscovery(discovery);
        else lifter.Discover();
        const auto discovered = std::chrono::steady_clock::now();
        if (census) {
            lifter.Lift(true);
            const auto lifted = std::chrono::steady_clock::now();
            PrintCensus(lifter.Stats(), std::chrono::duration<double>(discovered - started).count(), std::chrono::duration<double>(lifted - discovered).count());
            PrintUnmatchedTables(lifter.Stats());
            return 0;
        }
        auto module = lifter.Lift();
        if (llvm::verifyModule(*module, &llvm::errs())) {
            if (emitLlvm) module->print(llvm::errs(), nullptr);
            std::fprintf(stderr, "lifted module does not verify\n");
            return 1;
        }

        LLVMInitializeAArch64TargetInfo();
        LLVMInitializeAArch64Target();
        LLVMInitializeAArch64TargetMC();
        LLVMInitializeAArch64AsmPrinter();
        const llvm::Triple triple("arm64-apple-macosx13.0.0");
        std::string error;
        const auto* target = llvm::TargetRegistry::lookupTarget(triple, error);
        if (target == nullptr) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::unique_ptr<llvm::TargetMachine> machine(target->createTargetMachine(triple, "apple-m1", "", {}, llvm::Reloc::PIC_));
        module->setTargetTriple(triple);
        module->setDataLayout(machine->createDataLayout());
        const bool timing = std::getenv("APS5_TRANSLATOR_TIMING") != nullptr;
        PassTimer timer;
        CodegenTimer codegenTimer;
        const auto optimizing = std::chrono::steady_clock::now();
        {
            const DetachedInitializers detached(*module);
            Optimize(*module, *machine, timing ? &timer : nullptr);
        }
        const auto optimized = std::chrono::steady_clock::now();

        std::error_code code;
        llvm::raw_fd_ostream output(argv[2], code, llvm::sys::fs::OF_None);
        if (code) {
            std::fprintf(stderr, "cannot write %s: %s\n", argv[2], code.message().c_str());
            return 1;
        }
        if (emitLlvm) {
            module->print(output, nullptr);
        } else {
            const llvm::RegisterTargetPassConfigCallback limitRegionSplits([&](auto&, auto&, llvm::TargetPassConfig* config) {
                config->insertPass(&llvm::MachineSchedulerID, new RegionSplitLimit());
                if (timing) config->insertPass(&llvm::FinalizeISelID, new CodegenSelected(codegenTimer));
            });
            llvm::legacy::PassManager passes;
            if (machine->addPassesToEmitFile(passes, output, nullptr, llvm::CodeGenFileType::ObjectFile)) {
                std::fprintf(stderr, "the target cannot emit an object file\n");
                return 1;
            }
            if (timing) passes.add(new CodegenEmitted(codegenTimer));
            passes.run(*module);
        }
        if (timing) {
            auto since = [](auto from, auto to) { return std::chrono::duration<double>(to - from).count(); };
            std::fprintf(stderr, "timing discover+lift %.1f s, optimize %.1f s, codegen %.1f s\n", since(started, optimizing), since(optimizing, optimized), since(optimized, std::chrono::steady_clock::now()));
            PassTimer::Print("optimized functions", timer.byFunction, 25);
            PassTimer::Print("passes", timer.byPass, 25);
            if (!emitLlvm) PassTimer::Print("codegen functions", codegenTimer.byFunction, 25);
        }

        const auto& stats = lifter.Stats();
        std::fprintf(stderr, "%.1f s: %zu functions, %zu instructions lifted\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(), stats.functions, stats.instructions);
        for (const auto& [what, count] : stats.unsupported) std::fprintf(stderr, "  unsupported: %s (%zu)\n", what.c_str(), count);
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "%s\n", exception.what());
        return 1;
    }
    return 0;
}

int main(int argc, char** argv) {
    constexpr unsigned StackBytes = 3u << 30;
    int result = 1;
    llvm::thread worker(std::optional<unsigned>(StackBytes), [&] { result = Translate(argc, argv); });
    worker.join();
    return result;
}
