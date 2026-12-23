foreach(agcTarget IN ITEMS libSceAgcDriver agc_driver_visual_test)
    if(TARGET ${agcTarget})
        target_sources(${agcTarget} PRIVATE Graphics/src/BufferPool.cpp)
    endif()
endforeach()

foreach(agcTarget IN ITEMS libSceAgcDriver agc_driver_visual_test)
    if(TARGET ${agcTarget})
        target_sources(${agcTarget} PRIVATE Graphics/src/TextureDetilerDescriptors.cpp Graphics/src/TextureCache.cpp)
    endif()
endforeach()

foreach(agcTarget IN ITEMS libSceAgcDriver agc_driver_visual_test)
    if(TARGET ${agcTarget})
        target_sources(${agcTarget} PRIVATE Graphics/src/GpuColorTransfer.cpp)
    endif()
endforeach()

if(TARGET agc_driver_bda_device_tests)
    target_sources(agc_driver_bda_device_tests PRIVATE tests/ColorTransferTests.cpp)
    target_include_directories(agc_driver_bda_device_tests PRIVATE ${agcTextureDetileGeneratedRoot})
endif()

if(TARGET agc_driver_visual_test)
    target_sources(agc_driver_visual_test PRIVATE Execution/src/DisplayBuffer.cpp)
endif()

# Upstream's GPU-resident draw path (RenderCache, DrawQueue, RenderTexture, PresentationImage,
# GraphicsPipelineCache) targets the single-target Pipeline/GpuColorTransfer API; the multi-target
# draw path in Draw.cpp does not use it yet, so those sources stay out of the build.
