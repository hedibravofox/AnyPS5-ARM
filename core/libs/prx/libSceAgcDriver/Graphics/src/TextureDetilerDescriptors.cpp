#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"

namespace AgcDriver::Graphics {

void TextureDetiler::BeginBatch() {
    GuestMemory::AssertGpuLockHeld("TextureDetiler::BeginBatch");
}

void TextureDetiler::BeginStandaloneBatch() {
    standaloneBatches.fetch_add(1, std::memory_order_acq_rel);
}

void TextureDetiler::EndStandaloneBatch() {
    const auto previous = standaloneBatches.fetch_sub(1, std::memory_order_acq_rel);
    Require(previous != 0, "a standalone texture-detiler batch was ended without a begin");
}

}
