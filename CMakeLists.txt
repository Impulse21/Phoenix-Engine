cmake_minimum_required(VERSION 3.28)
project(PHX VERSION 0.1.0 LANGUAGES C CXX)

# -- Helpers ---
include(cmake/Compiler.cmake)
include(cmake/Platform.cmake)
include(cmake/Vendor.cmake)
include(cmake/SlangShader.cmake) # Shader compilation helper
include(cmake/App.cmake)         # phx_add_app() for Samples/Tests/Tools

# -- Options ---
option(PHX_BUILD_SAMPLES "Build sample applications" OFF)
option(PHX_BUILD_TESTS "Build test applications" OFF)
option(PHX_BUILD_TOOLS "Build offline tools (PhxCook)" OFF)

# -- Create LibraryW ---
add_library(PhxEngine STATIC)

target_include_directories(PhxEngine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
phx_apply_force_include(PhxEngine)

target_link_libraries(PhxEngine PRIVATE spdlog::spdlog)
set_target_properties(spdlog PROPERTIES SYSTEM TRUE)

target_link_libraries(PhxEngine PRIVATE glfw)
set_target_properties(glfw PROPERTIES SYSTEM TRUE)

target_link_libraries(PhxEngine PRIVATE slang::slang)
set_target_properties(slang::slang PROPERTIES SYSTEM TRUE)

# PUBLIC — CPU-side math (float4x4 etc.) is meant for every app, not just
# an engine-internal implementation detail like slang above.
target_link_libraries(PhxEngine PUBLIC hlslpp::hlslpp)

# PUBLIC — PhxEngine/Core/Profile.h's PHX_PROFILE_* macros expand to real
# Tracy calls (ZoneScoped etc.) wherever they're used, including in app code
# outside PhxEngine (Samples/...), so both TracyClient and the define below
# that turns the macros on need to reach those consumers too, not just
# PhxEngine's own .cpp files.
target_link_libraries(PhxEngine PUBLIC TracyClient)

target_compile_definitions(PhxEngine PUBLIC
    $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:PHX_PROFILING_ENABLED>
)

# PRIVATE — cgltf is a parse-only intermediate representation, not the
# engine's own mesh/scene format; consumers should go through whatever
# PhxEngine-owned loader eventually wraps it, not cgltf's types directly.
target_link_libraries(PhxEngine PRIVATE cgltf::cgltf)

# PRIVATE — all three are cooker/importer implementation details (image
# decode+resize, BC7/BC5/BC4 compression, mesh optimization), not something
# app code should ever call directly.
target_link_libraries(PhxEngine PRIVATE stb::stb)
target_link_libraries(PhxEngine PRIVATE bc7enc::bc7enc)
target_link_libraries(PhxEngine PRIVATE meshoptimizer)

target_compile_definitions(PhxEngine PRIVATE
    PHX_ENGINE_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/PhxEngine/Renderer/Shaders"
)

target_sources(PhxEngine PRIVATE
    "PhxEngine/Runtime.cpp"

    "PhxEngine/Core/BitSet.cpp"
    "PhxEngine/Core/Log.cpp"
    "PhxEngine/Core/UUID.cpp"
    "PhxEngine/Core/CVar.cpp"
    "PhxEngine/Core/CoreSystems.cpp"
    "PhxEngine/Core/Thread.cpp"
    "PhxEngine/Core/SystemTime.cpp"
    "PhxEngine/Core/Jobs.cpp"
    "PhxEngine/Core/cgltf_impl.cpp"
    "PhxEngine/Core/stb_impl.cpp"

    "PhxEngine/VFS/VFS.cpp"

    "PhxEngine/RHI/GpuMemory/BumpAllocator.cpp"
    "PhxEngine/RHI/GpuMemory/TextureAllocator.cpp"
    "PhxEngine/RHI/GpuMemory/HeapAllocator.cpp"
    "PhxEngine/RHI/GpuMemory/VirtualHeapCore.cpp"

    "PhxEngine/Memory/Memory.cpp"
    "PhxEngine/Memory/LinearAllocator.cpp"
    "PhxEngine/Memory/VirtualPageSource.cpp"
    "PhxEngine/Memory/FrameArena.cpp"

    "PhxEngine/Renderer/RenderGraph.cpp"
    "PhxEngine/Renderer/RenderGraphRegistry.cpp"
    "PhxEngine/Renderer/ShaderCompiler.cpp"
    "PhxEngine/Renderer/StandardSamplers.cpp"
    "PhxEngine/Renderer/Renderer.cpp"
    "PhxEngine/Renderer/Passes/FxaaPass.cpp"
    "PhxEngine/Renderer/Passes/ToneMapBlitPass.cpp"

    "PhxEngine/ECS/World.cpp"

    "PhxEngine/Resources/AssetImporters/GltfImporter.cpp"
    "PhxEngine/Resources/AssetImporters/ImageImporter.cpp"
    "PhxEngine/Resources/CookedPathBuilder.cpp"
    "PhxEngine/Resources/ResourceCache.cpp"
    "PhxEngine/Resources/MeshOptimizer.cpp"
    "PhxEngine/Resources/MeshResource.cpp"
    "PhxEngine/Resources/TextureResource.cpp"
    "PhxEngine/Resources/MaterialResource.cpp"
    "PhxEngine/Resources/Compiler/MeshCompiler.cpp"
    "PhxEngine/Resources/Compiler/TextureCompiler.cpp"
    "PhxEngine/Resources/Compiler/MaterialCompiler.cpp"
)

# -- Platform ---
if(PHX_PLATFORM_WINDOWS)
    target_sources(PhxEngine PRIVATE
        "PhxEngine/Platform/Windows/Main.cpp"
        "PhxEngine/Platform/Windows/VirtualMemory.cpp"
        "PhxEngine/Platform/Windows/OSWindow.cpp"
        "PhxEngine/Platform/Windows/Thread.cpp"
        "PhxEngine/Platform/Windows/SystemTime.cpp"
        "PhxEngine/PLatform/Windows/IO.cpp"
    )
    
elseif(PHX_PLATFORM_LINUX)
    target_sources(PhxEngine PRIVATE
        "PhxEngine/Platform/Linux/Main.cpp"
        "PhxEngine/Platform/Linux/VirtualMemory.cpp"
        "PhxEngine/Platform/Linux/OSWindow.cpp"
        "PhxEngine/Platform/Linux/Thread.cpp"
        "PhxEngine/Platform/Linux/SystemTime.cpp"
        "PhxEngine/Platform/Linux/IO.cpp"
    )
    
endif()

# -- RHI backend ---
if(PHX_RHI_BACKEND STREQUAL "VULKAN")

    target_sources(PhxEngine PRIVATE
        "PhxEngine/RHI/Vulkan/VulkanRHIInfo.cpp"
        "PhxEngine/RHI/Vulkan/VulkanSetup.cpp"
        "PhxEngine/RHI/Vulkan/VulkanSubmission.cpp"
        "PhxEngine/RHI/Vulkan/VulkanResources.cpp"
        "PhxEngine/RHI/Vulkan/VulkanViewport.cpp"
        "PhxEngine/RHI/Vulkan/VulkanGpuMemory.cpp"
        "PhxEngine/RHI/Vulkan/VulkanCmdBuffer.cpp"
    )

    # -- Vulkan platform specific units --
    if(PHX_PLATFORM_WINDOWS)
        target_sources(PhxEngine PRIVATE
            "PhxEngine/Platform/Windows/OSWindowVulkan.cpp"
        )
    
    elseif(PHX_PLATFORM_LINUX)
        target_sources(PhxEngine PRIVATE
            "PhxEngine/Platform/Linux/OSWindowVulkan.cpp"
        )
    
    endif()

    target_compile_definitions(PhxEngine PUBLIC 
        PHX_RHI_VULKAN
        VK_NO_PROTOTYPES
        VMA_STATIC_VULKAN_FUNCTIONS=0
        VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
    
    find_package(Vulkan REQUIRED)
    target_link_libraries(PhxEngine PRIVATE
        volk                        # replaces Vulkan::Vulkan -- loader stays internal to the backend
    )

    # Public: RHI/GpuMemory's allocators (TextureAllocator, GpuHeapAllocator) use
    # VMA's virtual-block sub-allocator directly and are meant to be used by app
    # code, not just internally -- vmaCreateVirtualBlock/vmaVirtualAllocate/etc.
    # never touch a real VkDevice or VmaAllocator, so this doesn't actually
    # commit consumers to the Vulkan backend the way volk would.
    target_link_libraries(PhxEngine PUBLIC
        Vulkan::Headers             # headers only, no loader lib -- needed for vk_mem_alloc.h's own <vulkan/vulkan.h>
        GPUOpen::VulkanMemoryAllocator
    )

    if(PHX_PLATFORM_LINUX)
        target_link_libraries(PhxEngine PRIVATE dl)   # dlopen for volk
    endif()

elseif(PHX_RHI_BACKEND STREQUAL "DX12")
    if(NOT PHX_PLATFORM_WINDOWS)
        message(FATAL_ERROR "PHX: DX12 backend is Windows only")
    endif()

    target_compile_definitions(PhxEngine PUBLIC PHX_RHI_DX12)
    target_link_libraries(PhxEngine PRIVATE d3d12.lib dxgi.lib dxguid.lib)

endif()

if(CMAKE_EXPORT_COMPILE_COMMANDS)
    execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink
        ${CMAKE_BINARY_DIR}/compile_commands.json
        ${CMAKE_SOURCE_DIR}/compile_commands.json
    )
endif()


if(PHX_BUILD_SAMPLES)
    add_subdirectory(Samples)
endif()

if(PHX_BUILD_TESTS)
    add_subdirectory(Tests)
endif()

if(PHX_BUILD_TOOLS)
    add_subdirectory(Tools)
endif()