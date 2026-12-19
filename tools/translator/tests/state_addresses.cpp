#include "StateAddresses.hpp"

#include <llvm/Analysis/ValueTracking.h>
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Scalar/ADCE.h>
#include <cstdint>
#include <cstdio>
#include <set>

namespace {

constexpr const char* Source = R"(
define i64 @equal(ptr %state, i1 %way) {
entry:
  br i1 %way, label %left, label %right
left:
  %a = getelementptr inbounds i8, ptr %state, i64 64
  store i64 1, ptr %a
  br label %join
right:
  %b = getelementptr inbounds i8, ptr %state, i64 64
  store i64 2, ptr %b
  br label %join
join:
  %merged = phi ptr [ %a, %left ], [ %b, %right ]
  %value = load i64, ptr %merged
  ret i64 %value
}
define i64 @nested(ptr %state, i1 %way) {
entry:
  %a = getelementptr inbounds i8, ptr %state, i64 32
  br i1 %way, label %join, label %other
other:
  %b = getelementptr inbounds i8, ptr %state, i64 32
  br label %join
join:
  %merged = phi ptr [ %a, %entry ], [ %b, %other ]
  %further = getelementptr inbounds i8, ptr %merged, i64 8
  br label %last
last:
  %value = load i64, ptr %further
  ret i64 %value
}
define i64 @loops(ptr %state, i1 %way) {
entry:
  %a = getelementptr inbounds i8, ptr %state, i64 56
  br i1 %way, label %first, label %second
first:
  %one = phi ptr [ %a, %entry ], [ %two, %second ]
  store i64 1, ptr %one
  br i1 %way, label %second, label %last
second:
  %two = phi ptr [ %a, %entry ], [ %one, %first ]
  store i64 2, ptr %two
  br i1 %way, label %first, label %last
last:
  %three = phi ptr [ %one, %first ], [ %two, %second ]
  %value = load i64, ptr %three
  ret i64 %value
}
define i64 @different(ptr %state, i1 %way) {
entry:
  %a = getelementptr inbounds i8, ptr %state, i64 64
  %b = getelementptr inbounds i8, ptr %state, i64 72
  br i1 %way, label %left, label %join
left:
  br label %join
join:
  %merged = phi ptr [ %a, %left ], [ %b, %entry ]
  %further = getelementptr inbounds i8, ptr %merged, i64 8
  br label %last
last:
  %value = load i64, ptr %further
  ret i64 %value
}
define i64 @advancing(ptr %state, i1 %way) {
entry:
  br label %loop
loop:
  %at = phi ptr [ %state, %entry ], [ %next, %loop ]
  %next = getelementptr inbounds i8, ptr %at, i64 8
  br i1 %way, label %loop, label %last
last:
  %value = load i64, ptr %at
  ret i64 %value
}
define i64 @guest(ptr %state, i1 %way, i64 %address) {
entry:
  %a = getelementptr inbounds i8, ptr %state, i64 64
  %b = inttoptr i64 %address to ptr
  br i1 %way, label %left, label %join
left:
  br label %join
join:
  %merged = phi ptr [ %a, %left ], [ %b, %entry ]
  %value = load i64, ptr %merged
  ret i64 %value
}
)";

struct Expected {
    const char* function;
    unsigned merges;
    std::set<std::int64_t> offsets;
};

}

int main() {
    llvm::LLVMContext context;
    llvm::SMDiagnostic problem;
    const auto module = llvm::parseAssemblyString(Source, problem, context);
    if (!module) {
        problem.print("state-addresses-test", llvm::errs());
        return 1;
    }
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager cgscc;
    llvm::ModuleAnalysisManager modules;
    llvm::PassBuilder builder;
    builder.registerModuleAnalyses(modules);
    builder.registerCGSCCAnalyses(cgscc);
    builder.registerFunctionAnalyses(functions);
    builder.registerLoopAnalyses(loops);
    builder.crossRegisterProxies(loops, functions, cgscc, modules);
    llvm::FunctionPassManager passes;
    passes.addPass(Translator::StateAddressPass());
    passes.addPass(llvm::ADCEPass());
    int failures = 0;
    for (const auto& [name, merges, offsets] : {Expected{"equal", 0, {64}}, Expected{"nested", 0, {40}}, Expected{"loops", 0, {56}}, Expected{"different", 1, {}}, Expected{"advancing", 1, {}}, Expected{"guest", 1, {}}}) {
        auto& function = *module->getFunction(name);
        passes.run(function, functions);
        unsigned found = 0;
        std::set<std::int64_t> accessed;
        bool local = true;
        for (auto& block : function) {
            for (auto& instruction : block) {
                if (llvm::isa<llvm::PHINode>(instruction)) ++found;
                const auto* pointer = llvm::getLoadStorePointerOperand(&instruction);
                if (pointer == nullptr) continue;
                std::int64_t offset = 0;
                const auto* base = llvm::GetPointerBaseWithConstantOffset(pointer, offset, module->getDataLayout());
                if (base != function.getArg(0)) continue;
                accessed.insert(offset);
                const auto* address = llvm::dyn_cast<llvm::Instruction>(pointer);
                local = local && address != nullptr && address->getParent() == &block;
            }
        }
        if (found == merges && accessed == offsets && local && !llvm::verifyFunction(function, &llvm::errs())) continue;
        std::fprintf(stderr, "%s: %u merges, expected %u; %zu addresses, expected %zu; %s\n", name, found, merges, accessed.size(), offsets.size(), local ? "all next to their use" : "not next to their use");
        ++failures;
    }
    return failures != 0;
}
