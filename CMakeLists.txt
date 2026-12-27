cmake_minimum_required(VERSION 3.20)
project(RayTracedGL1 CXX C)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

string(TOUPPER "${CMAKE_BUILD_TYPE}" BUILD_TYPE )

include(CheckIPOSupported)
check_ipo_supported()
if (BUILD_TYPE STREQUAL "RELEASE")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
else()
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
endif()

# Vulkan
message(STATUS "Adding Vulkan. VulkanSDK: $ENV{VULKAN_SDK}")
find_package(Vulkan REQUIRED)
add_library(Vulkan INTERFACE)
target_include_directories(Vulkan INTERFACE ${Vulkan_INCLUDE_DIRS})
target_link_libraries(Vulkan INTERFACE ${Vulkan_LIBRARIES})

set(PublicHeaders 
    Include/RTGL1/RTGL1.h
)

set(Sources
    "Source/RTGL1.cpp"
    "Source/RTGL1A.cpp"
    "Source/VulkanDevice.cpp"
    "Source/VulkanDevice_Init.cpp"
    "Source/Buffer.cpp"
    "Source/Scene.cpp"
    "Source/PhysicalDevice.cpp"
    "Source/Queues.cpp"
    "Source/Swapchain.cpp"
    "Source/GlobalUniform.cpp"
    "Source/CommandBufferManager.cpp"
    "Source/ShaderManager.cpp"
    "Source/RayTracingPipeline.cpp"
    "Source/VertexCollector.cpp"
    "Source/ASManager.cpp"
    "Source/VertexCollectorFilter.cpp"
    "Source/ASBuilder.cpp"
    "Source/ScratchBuffer.cpp"
    "Source/Utils.cpp"
    "Source/PathTracer.cpp"
    "Source/Common.cpp"
    "Source/Matrix.cpp"
    "Source/Rasterizer.cpp"
    "Source/RasterizedDataCollector.cpp"
    "Source/Vma/vk_mem_alloc_imp.cpp"
    "Source/ImageLoader.cpp" 
    "Source/TextureManager.cpp" 
    "Source/MemoryAllocator.cpp" 
    "Source/SamplerManager.cpp" 
    "Source/TextureOverrides.cpp"
    "Source/TextureDescriptors.cpp" 
    "Source/TextureUploader.cpp"
    "Source/VertexCollectorFilterType.cpp"
    "Source/Generated/ShaderCommonCFramebuf.cpp" 
    "Source/Framebuffers.cpp"
    "Source/BlueNoise.cpp"
    "Source/ImageComposition.cpp"
    "Source/Tonemapping.cpp"
    "Source/LightManager.cpp"
    "Source/AutoBuffer.cpp"
    "Source/ASComponent.cpp"
    "Source/CubemapManager.cpp"
    "Source/CubemapUploader.cpp"
    "Source/GeomInfoManager.cpp"
    "Source/VertexPreprocessing.cpp"
    "Source/Denoiser.cpp"
    "Source/RasterizerPipelines.cpp"
    "Source/RenderCubemap.cpp"
    "Source/DepthCopying.cpp"
    "Source/RasterPass.cpp"
    "Source/SwapchainPass.cpp"
    "Source/RgException.cpp"
    "Source/Bloom.cpp"
    "Source/Sharpening.cpp"
    "Source/DLSS.cpp"
    "Source/HaltonSequence.cpp"
    "Source/LensFlares.cpp"
    "Source/DecalManager.cpp"
    "Source/EffectBase.cpp"
    "Source/LightGrid.cpp"
    "Source/FSR3FrameGeneration.cpp"
    "Source/DLSSGFrameGeneration.cpp"
    "Source/Stb/stb_image.cpp"
    "Source/Stb/stb_image_write.cpp"
    "Source/ImageLoaderDev.cpp"
    "Source/PortalList.cpp"
    "Source/RestirBuffers.cpp"
    "Source/Volumetric.cpp"
    "Source/ScratchImmediate.cpp"
    "Source/GltfExporter.cpp"
    "Source/BspLightEstimator.cpp"
    "Source/GltfImporter.cpp"
    "Source/TextureExporter.cpp"
    "Source/TextureMeta.cpp"
    "Source/JsonParser.cpp"
    "Source/SceneMeta.cpp"
)



set(KTXSourceFolder Source/KTX/lib)

set(KTXSources
    "${KTXSourceFolder}/texture.c"
    "${KTXSourceFolder}/texture1.c"
    "${KTXSourceFolder}/texture2.c"
    "${KTXSourceFolder}/hashlist.c"
    "${KTXSourceFolder}/checkheader.c"
    "${KTXSourceFolder}/swap.c"
    "${KTXSourceFolder}/memstream.c"
    "${KTXSourceFolder}/filestream.c"
    "${KTXSourceFolder}/vkloader.c"
    "${KTXSourceFolder}/vk_funcs.c"
    "${KTXSourceFolder}/basisu/zstd/zstd.c"
    "${KTXSourceFolder}/dfdutils/createdfd.c"
    "${KTXSourceFolder}/dfdutils/interpretdfd.c"
    "${KTXSourceFolder}/dfdutils/queries.c"
    "${KTXSourceFolder}/dfdutils/vk2dfd.c"
)

option(RG_WITH_EXPORTS          "Compile library for export"                ON)

if (WIN32)
    option(RG_WITH_SURFACE_WIN32    "Build with Win32 VkSurfaceKHR support"   ON)
    option(RG_WITH_SURFACE_WAYLAND  "Build with Wayland VkSurfaceKHR support" OFF)
    option(RG_WITH_SURFACE_XLIB     "Build with Xlib VkSurfaceKHR support"    OFF)
else()
    option(RG_WITH_SURFACE_WIN32    "Build with Win32 VkSurfaceKHR support"   OFF)
    option(RG_WITH_SURFACE_WAYLAND  "Build with Wayland VkSurfaceKHR support" ON)
    option(RG_WITH_SURFACE_XLIB     "Build with Xlib VkSurfaceKHR support"    ON)
endif()
option(RG_WITH_SURFACE_METAL    "Build with Metal VkSurfaceKHR support"     OFF)
option(RG_WITH_SURFACE_XCB      "Build with Xcb VkSurfaceKHR support"       OFF)

option(RG_WITH_NVIDIA_DLSS      "Build RTGL1 with Nvidia DLSS"              ON)
option(RG_WITH_DEVMODE          "Build RTGL1 with developer mode"           ON)
option(RG_WITH_AMD_FSR3 "Build RTGL1 with AMD FSR3 Upscaling" ON)
option(RG_WITH_NVIDIA_NRD       "Build RTGL1 with NVIDIA Real-Time Denoisers (NRD)" ON)

option(RG_WITH_EXAMPLES         "Build with examples executable"            ON)
option(RG_WITH_SHADERS          "Compile shaders during build"              ON)


# for KTX-Software
add_definitions(-DKHRONOS_STATIC -DLIBKTX)


# options to definitions
if (RG_WITH_EXPORTS)
    message(STATUS "RG_WITH_EXPORTS enabled. RTGL1 functions are exported.")
    add_definitions(-DRG_LIBRARY_EXPORTS)
endif()

if (RG_WITH_SURFACE_WIN32 OR RG_USE_SURFACE_WIN32)
    message(STATUS "RG_WITH_SURFACE_WIN32 enabled")
    add_definitions(-DNOMINMAX)
endif()
if (RG_WITH_SURFACE_METAL)
    message(STATUS "RG_WITH_SURFACE_METAL enabled")
endif()
if (RG_WITH_SURFACE_WAYLAND)
    message(STATUS "RG_WITH_SURFACE_WAYLAND enabled")
endif()
if (RG_WITH_SURFACE_XCB)
    message(STATUS "RG_WITH_SURFACE_XCB enabled")
endif()
if (RG_WITH_SURFACE_XLIB)
    message(STATUS "RG_WITH_SURFACE_XLIB enabled")
endif()


if (RG_WITH_DEVMODE)
    message(STATUS "RG_WITH_DEVMODE enabled")
    add_definitions(-DRG_USE_DEVMODE)
    set(ImGuiSourceFolder Source/imgui)
    add_library(ImGui STATIC)
    target_sources(ImGui PRIVATE 
        ${ImGuiSourceFolder}/imgui_demo.cpp
        ${ImGuiSourceFolder}/imgui_draw.cpp
        ${ImGuiSourceFolder}/imgui_tables.cpp
        ${ImGuiSourceFolder}/imgui_widgets.cpp
        ${ImGuiSourceFolder}/imgui.cpp
        ${ImGuiSourceFolder}/backends/imgui_impl_vulkan.cpp
        ${ImGuiSourceFolder}/backends/imgui_impl_glfw.cpp
    )
    target_include_directories(ImGui PUBLIC ${ImGuiSourceFolder} ${ImGuiSourceFolder}/backends)
    # Use Vulkan and GLFW as ImGui backend
    target_link_libraries(ImGui PUBLIC Vulkan)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(Source/glfw)
    target_link_libraries(ImGui PRIVATE glfw)
    target_include_directories(ImGui PRIVATE glfw)
    target_compile_definitions(ImGui PRIVATE GLFW_INCLUDE_NONE)
endif()


add_library(RayTracedGL1 SHARED  
    ${Sources}
    ${KTXSources}
    ${PublicHeaders}
)

if (RG_WITH_SURFACE_WIN32 OR RG_USE_SURFACE_WIN32)
    target_compile_definitions(RayTracedGL1 PUBLIC RG_USE_SURFACE_WIN32 VK_USE_PLATFORM_WIN32_KHR)
endif()
if (RG_WITH_SURFACE_METAL)
    target_compile_definitions(RayTracedGL1 PUBLIC RG_USE_SURFACE_METAL VK_USE_PLATFORM_METAL_EXT)
endif()
if (RG_WITH_SURFACE_WAYLAND)
    target_compile_definitions(RayTracedGL1 PUBLIC RG_USE_SURFACE_WAYLAND VK_USE_PLATFORM_WAYLAND_KHR)
endif()
if (RG_WITH_SURFACE_XCB)
    target_compile_definitions(RayTracedGL1 PUBLIC RG_USE_SURFACE_XCB VK_USE_PLATFORM_XCB_KHR)
endif()
if (RG_WITH_SURFACE_XLIB)
    target_compile_definitions(RayTracedGL1 PUBLIC RG_USE_SURFACE_XLIB VK_USE_PLATFORM_XLIB_KHR)
endif()

# KTX
target_include_directories(RayTracedGL1 PRIVATE "Source/KTX/include")
target_include_directories(RayTracedGL1 PRIVATE "Source/KTX/include" "Source/KTX/other_include" "Source/KTX/lib/basisu/zstd")

# DLSS
if (RG_WITH_NVIDIA_DLSS)
    message(STATUS "RG_WITH_NVIDIA_DLSS enabled")
    add_definitions(-DRG_USE_NVIDIA_DLSS)

    set(DLSS_SDK_DIR "$ENV{DLSS_SDK_PATH}")
    if (NOT DLSS_SDK_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS")
        set(DLSS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS")
    endif()

    if (NOT DLSS_SDK_DIR AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS")
        message(STATUS "DLSS SDK not found. Cloning https://github.com/NVIDIA/DLSS...")
        find_package(Git QUIET)
        if (Git_FOUND)
            execute_process(
                COMMAND ${GIT_EXECUTABLE} clone --depth 1 https://github.com/NVIDIA/DLSS.git "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS"
                RESULT_VARIABLE GIT_CLONE_DLSS_RESULT
            )
            if (GIT_CLONE_DLSS_RESULT EQUAL 0 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS")
                set(DLSS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/DLSS")
            endif()
        endif()
    endif()

    if (DLSS_SDK_DIR)
        message(STATUS "Found DLSS SDK: ${DLSS_SDK_DIR}")
        target_include_directories(RayTracedGL1 PRIVATE "${DLSS_SDK_DIR}/include")
        if (WIN32)
            add_definitions(-DNV_WINDOWS)
            set(DLSS_LIB_DIR "${DLSS_SDK_DIR}/lib/Windows_x86_64/x64")
            if (NOT EXISTS "${DLSS_LIB_DIR}/nvsdk_ngx_d.lib")
                set(DLSS_LIB_DIR "${DLSS_SDK_DIR}/lib/Windows_x86_64/x86_64")
            endif()
            if (BUILD_TYPE STREQUAL "DEBUG")
                target_link_libraries(RayTracedGL1 PRIVATE "${DLSS_LIB_DIR}/nvsdk_ngx_d_dbg.lib")
            else()
                target_link_libraries(RayTracedGL1 PRIVATE "${DLSS_LIB_DIR}/nvsdk_ngx_d.lib")
            endif()
            set(DLSS_BIN_DIR "${DLSS_SDK_DIR}/lib/Windows_x86_64/rel")
            if (BUILD_TYPE STREQUAL "DEBUG" AND EXISTS "${DLSS_SDK_DIR}/lib/Windows_x86_64/dev/nvngx_dlss.dll")
                set(DLSS_BIN_DIR "${DLSS_SDK_DIR}/lib/Windows_x86_64/dev")
            endif()
            if (EXISTS "${DLSS_BIN_DIR}/nvngx_dlss.dll")
                add_custom_command(TARGET RayTracedGL1 POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${DLSS_BIN_DIR}/nvngx_dlss.dll"
                        "$<TARGET_FILE_DIR:RayTracedGL1>"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${DLSS_BIN_DIR}/nvngx_dlssg.dll"
                        "$<TARGET_FILE_DIR:RayTracedGL1>")
            endif()
        else()
            target_link_libraries(RayTracedGL1 PRIVATE "${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
            target_link_libraries(RayTracedGL1 PRIVATE ${CMAKE_DL_LIBS})
            if (EXISTS "${DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.310.9.16")
                add_custom_command(TARGET RayTracedGL1 POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.310.9.16"
                        "$<TARGET_FILE_DIR:RayTracedGL1>"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlssd.so.310.9.16"
                        "$<TARGET_FILE_DIR:RayTracedGL1>"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlssg.so.310.9.16"
                        "$<TARGET_FILE_DIR:RayTracedGL1>")
            endif()
        endif()
    else()
        message(FATAL_ERROR 
            "Can't find DLSS_SDK_PATH environment variable or Source/External/DLSS. "
            "Please, provide the path to https://github.com/NVIDIA/DLSS, to configure the library")
    endif()
endif()

# Vulkan
target_link_libraries(RayTracedGL1 PUBLIC Vulkan)
target_include_directories(RayTracedGL1 PUBLIC "Include")

# FSR3 / FSR4
if (WIN32)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/Streamline/include")
        target_include_directories(RayTracedGL1 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/Streamline/include")
        set(SL_BIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/External/Streamline/bin/x64")
        if (EXISTS "${SL_BIN_DIR}/sl.interposer.dll")
            add_custom_command(TARGET RayTracedGL1 POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/sl.interposer.dll" "$<TARGET_FILE_DIR:RayTracedGL1>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/sl.common.dll" "$<TARGET_FILE_DIR:RayTracedGL1>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/sl.dlss_g.dll" "$<TARGET_FILE_DIR:RayTracedGL1>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/sl.reflex.dll" "$<TARGET_FILE_DIR:RayTracedGL1>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/sl.pcl.dll" "$<TARGET_FILE_DIR:RayTracedGL1>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SL_BIN_DIR}/NvLowLatencyVk.dll" "$<TARGET_FILE_DIR:RayTracedGL1>")
        endif()
    else()
        message(FATAL_ERROR
            "Can't find Source/External/Streamline/include. "
            "Please clone https://github.com/NVIDIA-RTX/Streamline (v2.14.16) into Source/External/Streamline")
    endif()
endif()

if (RG_WITH_AMD_FSR3)
    message(STATUS "RG_WITH_AMD_FSR3 enabled")
    add_definitions(-DRG_USE_AMD_FSR3)
    if (WIN32)
        target_sources(RayTracedGL1 PRIVATE "Source/UpscalerFSR4.cpp")
        target_include_directories(RayTracedGL1 PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/api/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/upscalers/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/framegeneration/include")
        add_custom_command(TARGET RayTracedGL1 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll"
                "$<TARGET_FILE_DIR:RayTracedGL1>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll"
                "$<TARGET_FILE_DIR:RayTracedGL1>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/Source/FSR4/Kits/FidelityFX/signedbin/amd_fidelityfx_framegeneration_vk.dll"
                "$<TARGET_FILE_DIR:RayTracedGL1>")
    else()
        set(FFX_API_BACKEND "VK_X64" CACHE STRING "" FORCE)
        set(FFX_FSR3UPSCALER ON CACHE BOOL "" FORCE)
        set(FFX_FSR3 ON CACHE BOOL "" FORCE)
        set(FFX_FI ON CACHE BOOL "" FORCE)
        set(FFX_OF ON CACHE BOOL "" FORCE)
        set(FFX_AUTO_COMPILE_SHADERS OFF CACHE BOOL "" FORCE)
        add_subdirectory(Source/FSR3/sdk)
        add_subdirectory(Source/FSR3/ffx-api)
        target_include_directories(RayTracedGL1 PRIVATE "Source/FSR3/sdk/include" "Source/FSR3/ffx-api/include")
        target_sources(RayTracedGL1 PRIVATE "Source/UpscalerFSR3.cpp")
        target_link_libraries(RayTracedGL1 PRIVATE ffx_fsr3upscaler_x64 ffx_frameinterpolation_x64 ffx_opticalflow_x64 ffx_backend_vk_x64 amd_fidelityfx_vk)
        add_custom_command(TARGET RayTracedGL1 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:amd_fidelityfx_vk>"
                "$<TARGET_FILE_DIR:RayTracedGL1>")
    endif()
endif()

if (RG_WITH_NVIDIA_NRD)
    message(STATUS "RG_WITH_NVIDIA_NRD enabled")
    add_definitions(-DRG_USE_NVIDIA_NRD)
    set(NRD_STATIC_LIBRARY ON CACHE BOOL "" FORCE)
    set(NRD_NRI ON CACHE BOOL "" FORCE)
    set(NRD_NORMAL_ENCODING "2" CACHE STRING "" FORCE)
    set(NRD_ROUGHNESS_ENCODING "1" CACHE STRING "" FORCE)
    set(NRD_SUPPORTS_CHECKERBOARD OFF CACHE BOOL "" FORCE)
    set(NRD_SUPPORTS_DISOCCLUSION_THRESHOLD_MIX OFF CACHE BOOL "" FORCE)
    set(NRD_EMBEDS_SPIRV_SHADERS ON CACHE BOOL "" FORCE)
    set(NRD_EMBEDS_DXIL_SHADERS OFF CACHE BOOL "" FORCE)
    set(NRD_EMBEDS_DXBC_SHADERS OFF CACHE BOOL "" FORCE)
    add_subdirectory(Source/External/NRD)
    if (CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        foreach(nri_target NRI NRI_Shared NRI_VK NRI_Validation NRI_NONE)
            if (TARGET ${nri_target})
                target_compile_options(${nri_target} PRIVATE -Wno-error=maybe-uninitialized -Wno-error=uninitialized)
            endif()
        endforeach()
    elseif (MSVC AND TARGET NRD)
        target_compile_options(NRD PRIVATE /wd4834)
    endif()
    target_include_directories(RayTracedGL1 PRIVATE 
        "Source/External/NRD/Include" 
        "Source/External/NRD/Integration"
        "${nri_SOURCE_DIR}/Include"
    )
    target_link_libraries(RayTracedGL1 PRIVATE NRD NRDIntegration NRI)

    add_custom_command(TARGET RayTracedGL1 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:NRI>"
            "$<TARGET_FILE_DIR:RayTracedGL1>")
endif()

if (RG_WITH_DEVMODE)
    target_sources(RayTracedGL1 PRIVATE
        "Source/DebugWindows.cpp"
        "Source/FolderObserver.cpp"
        "Source/VulkanDevice_Dev.cpp"
    )
    target_link_libraries(RayTracedGL1 PRIVATE ImGui)
    target_include_directories(RayTracedGL1 PRIVATE ImGui)
    target_link_libraries(RayTracedGL1 PRIVATE glfw)
    target_include_directories(RayTracedGL1 PRIVATE glfw)
endif()

# Json parser - glaze
add_subdirectory(Source/glaze)
target_link_libraries(RayTracedGL1 PRIVATE glaze::glaze)

if (RG_WITH_EXAMPLES)
    message(STATUS "RG_WITH_EXAMPLES enabled")
    if (NOT TARGET glfw)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory(Source/glfw)
    endif()
    add_definitions(-DASSET_DIRECTORY="../")
    add_executable(RtglExample Tests/RtglTest.cpp)
    set_property(TARGET RtglExample PROPERTY CXX_STANDARD 20)
    target_link_libraries(RtglExample RayTracedGL1)
    target_link_libraries(RtglExample glfw)
    target_include_directories(RtglExample PUBLIC Tests/Libs/glm)
endif()

if (MSVC)
    target_compile_options(RayTracedGL1 PRIVATE /Zi /arch:AVX2 /fp:fast)
    target_link_options(RayTracedGL1 PRIVATE /DEBUG /OPT:REF /OPT:ICF)
elseif (UNIX AND NOT APPLE)
    target_compile_options(RayTracedGL1 PRIVATE -mavx2 -mfma -mf16c -fno-math-errno -funsafe-math-optimizations -ffp-contract=fast)
    target_link_libraries(RayTracedGL1 PRIVATE ${CMAKE_DL_LIBS} pthread)
    set_target_properties(RayTracedGL1 PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endif()

if (RG_WITH_SHADERS)
    message(STATUS "RG_WITH_SHADERS enabled")
    # Build shaders as custom target
    add_custom_target(Shaders
                      COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/Source/Shaders/GenerateShaders.py -builddir ${CMAKE_CURRENT_BINARY_DIR}/shaders
                      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/Source/Shaders)

    add_dependencies(RayTracedGL1 Shaders)
endif()


