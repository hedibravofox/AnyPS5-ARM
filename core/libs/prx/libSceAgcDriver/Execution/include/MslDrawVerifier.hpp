#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLDRAWVERIFIER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLDRAWVERIFIER_HPP

#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include <functional>
#include <memory>

namespace AgcDriver::Metal {

void InstallMslDrawVerifier() noexcept;
void InstallMslDrawChecker() noexcept;
std::shared_ptr<Graphics::Buffer> RecordReferenceRestore(const Graphics::Context& context, VkCommandBuffer commands, const ReferenceRestore& restore, const Graphics::Buffer& before, const std::function<void(std::shared_ptr<Graphics::Buffer>)>& keep);

}

#endif
