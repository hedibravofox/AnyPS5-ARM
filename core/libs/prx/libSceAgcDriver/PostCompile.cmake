target_sources(libSceAgcDriver PRIVATE
        Graphics/src/BufferPool.cpp
        Graphics/src/TextureDetilerDescriptors.cpp
        Graphics/src/TextureCache.cpp
        Graphics/src/GpuColorTransfer.cpp)

if(TARGET agc_driver_bda_device_tests)
    target_sources(agc_driver_bda_device_tests PRIVATE tests/ColorTransferTests.cpp)
    target_include_directories(agc_driver_bda_device_tests PRIVATE ${agcTextureDetileGeneratedRoot})
endif()

# Upstream's GPU-resident draw path (RenderCache, DrawQueue, RenderTexture, PresentationImage,
# GraphicsPipelineCache) targets the single-target Pipeline/GpuColorTransfer API; the multi-target
# draw path in Draw.cpp does not use it yet, so those sources stay out of the build.
