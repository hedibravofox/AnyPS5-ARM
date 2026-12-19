#include "StateAddresses.hpp"

#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <cstdint>
#include <optional>

namespace Translator {

llvm::PreservedAnalyses StateAddressPass::run(llvm::Function& function, llvm::FunctionAnalysisManager&) {
    if (function.arg_empty() || !function.getArg(0)->getType()->isPointerTy()) return llvm::PreservedAnalyses::all();
    auto* state = function.getArg(0);
    const auto& layout = function.getDataLayout();

    llvm::DenseMap<llvm::Value*, std::int64_t> offsets{{state, 0}};
    llvm::SmallVector<llvm::Value*> work{state};
    auto settle = [&](auto visit) {
        while (!work.empty()) {
            auto* value = work.pop_back_val();
            for (auto* user : value->users()) visit(value, user);
        }
    };
    settle([&](llvm::Value* value, llvm::User* user) {
        std::optional<std::int64_t> offset;
        if (auto* address = llvm::dyn_cast<llvm::GetElementPtrInst>(user); address != nullptr && address->getPointerOperand() == value && address->getType()->isPointerTy()) {
            llvm::APInt constant(layout.getIndexTypeSizeInBits(address->getType()), 0);
            if (address->accumulateConstantOffset(layout, constant)) offset = offsets.lookup(value) + constant.getSExtValue();
        } else if (llvm::isa<llvm::PHINode>(user)) {
            offset = offsets.lookup(value);
        }
        if (offset && offsets.try_emplace(user, *offset).second) work.push_back(user);
    });
    for (const auto& [value, offset] : offsets) {
        if (llvm::isa<llvm::PHINode>(value)) work.push_back(value);
    }
    while (!work.empty()) {
        auto* merge = llvm::cast<llvm::PHINode>(work.pop_back_val());
        const auto known = offsets.find(merge);
        if (known == offsets.end()) continue;
        const bool same = llvm::all_of(merge->incoming_values(), [&](llvm::Value* incoming) {
            const auto found = offsets.find(incoming);
            return found != offsets.end() && found->second == known->second;
        });
        if (same) continue;
        llvm::SmallVector<llvm::Value*> dropped{merge};
        while (!dropped.empty()) {
            auto* value = dropped.pop_back_val();
            if (!offsets.erase(value)) continue;
            for (auto* user : value->users()) {
                if (llvm::isa<llvm::PHINode>(user)) work.push_back(user);
                else if (llvm::isa<llvm::GetElementPtrInst>(user) && offsets.contains(user)) dropped.push_back(user);
            }
        }
    }

    bool changed = false;
    for (auto& block : function) {
        for (auto& instruction : block) {
            if (llvm::isa<llvm::PHINode>(instruction) || offsets.contains(&instruction)) continue;
            for (auto& operand : instruction.operands()) {
                const auto found = offsets.find(operand.get());
                if (found == offsets.end() || operand.get() == state) continue;
                llvm::IRBuilder<> builder(&instruction);
                operand.set(builder.CreatePtrAdd(state, builder.getInt64(found->second)));
                changed = true;
            }
        }
    }
    if (!changed) return llvm::PreservedAnalyses::all();
    llvm::PreservedAnalyses preserved;
    preserved.preserveSet<llvm::CFGAnalyses>();
    return preserved;
}

}
