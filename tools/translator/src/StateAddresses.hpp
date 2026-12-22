#ifndef TOOLS_TRANSLATOR_STATEADDRESSES_HPP
#define TOOLS_TRANSLATOR_STATEADDRESSES_HPP

#include <llvm/IR/PassManager.h>

namespace Translator {

struct StateAddressPass : llvm::PassInfoMixin<StateAddressPass> {
    llvm::PreservedAnalyses run(llvm::Function& function, llvm::FunctionAnalysisManager& analyses);
};

}

#endif
