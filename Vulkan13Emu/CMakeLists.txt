cmake_minimum_required(VERSION 3.24)
project(Vulkan13Emu VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

option(V13E_BUILD_TESTS "Build the unit/integration tests" ON)
option(V13E_BUILD_TOOLS "Build the v13e_info driver audit tool" ON)
option(V13E_STATIC_CRT "Link the MSVC runtime statically (no vcruntime dependency)" ON)
option(V13E_FETCH_VULKAN_HEADERS "Download Vulkan-Headers if no package is found" ON)
set(V13E_VULKAN_INCLUDE_DIR "" CACHE PATH "Directory that contains vulkan/vulkan.h (overrides everything else)")

if(MSVC AND V13E_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# --- Vulkan headers (headers only: the layer never links the Vulkan loader) -----
add_library(v13e_vulkan_headers INTERFACE)
if(V13E_VULKAN_INCLUDE_DIR)
    target_include_directories(v13e_vulkan_headers SYSTEM INTERFACE "${V13E_VULKAN_INCLUDE_DIR}")
else()
    find_package(VulkanHeaders CONFIG QUIET)
    if(TARGET Vulkan::Headers)
        target_link_libraries(v13e_vulkan_headers INTERFACE Vulkan::Headers)
    elseif(V13E_FETCH_VULKAN_HEADERS)
        include(FetchContent)
        FetchContent_Declare(vulkan_headers
            GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
            GIT_TAG v1.3.290)
        FetchContent_MakeAvailable(vulkan_headers)
        target_link_libraries(v13e_vulkan_headers INTERFACE Vulkan::Headers)
    else()
        message(FATAL_ERROR "Vulkan headers not found. Set -DV13E_VULKAN_INCLUDE_DIR=<dir with vulkan/vulkan.h>")
    endif()
endif()
# We define the exported loader symbols ourselves; never pull in prototypes.
target_compile_definitions(v13e_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

# --- core library -----------------------------------------------------------------
add_library(v13e_core STATIC
    src/log.cpp src/dispatch.cpp src/capabilities.cpp src/context.cpp src/tracking.cpp
    src/chain.cpp src/rp_cache.cpp
    src/sync2_translate.cpp src/sync2_hooks.cpp
    src/push_descriptor.cpp src/dynamic_rendering.cpp
    src/copy2_hooks.cpp src/private_data.cpp src/private_data_hooks.cpp
    src/resource_hooks.cpp src/layer_instance.cpp src/layer_procaddr.cpp)
target_include_directories(v13e_core PUBLIC include)
target_link_libraries(v13e_core PUBLIC v13e_vulkan_headers)
set_target_properties(v13e_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(v13e_core PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(v13e_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(v13e_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
find_package(Threads REQUIRED)
target_link_libraries(v13e_core PUBLIC Threads::Threads)

# --- the layer itself -------------------------------------------------------------------
add_library(VkLayer_Vulkan13Emu SHARED src/layer_exports.cpp)
target_link_libraries(VkLayer_Vulkan13Emu PRIVATE v13e_core)
if(MSVC)
    # The .def file exports the plain (undecorated) names the loader looks up; this
    # matters for 32-bit builds where VKAPI_CALL is __stdcall.
    target_sources(VkLayer_Vulkan13Emu PRIVATE layer/VkLayer_Vulkan13Emu.def)
    target_compile_options(VkLayer_Vulkan13Emu PRIVATE /W4 /permissive- /utf-8)
elseif(NOT WIN32)
    target_link_options(VkLayer_Vulkan13Emu PRIVATE -Wl,--exclude-libs,ALL)
endif()
set_target_properties(VkLayer_Vulkan13Emu PROPERTIES PREFIX "")

# Manifest next to the binary (library_path is relative to the manifest).
# The checked-in manifest is the Windows one; other platforms only differ in library_path.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/layer/VkLayer_Vulkan13Emu.json" V13E_MANIFEST)
if(NOT WIN32)
    string(REPLACE [[.\\VkLayer_Vulkan13Emu.dll]] "./$<TARGET_FILE_NAME:VkLayer_Vulkan13Emu>"
           V13E_MANIFEST "${V13E_MANIFEST}")
endif()
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:VkLayer_Vulkan13Emu>/VkLayer_Vulkan13Emu.json"
     CONTENT "${V13E_MANIFEST}")

# --- diagnostics tool -----------------------------------------------------------------
if(V13E_BUILD_TOOLS)
    add_executable(v13e_info tools/v13e_info.cpp)
    target_link_libraries(v13e_info PRIVATE v13e_core ${CMAKE_DL_LIBS})
    if(MSVC)
        target_compile_options(v13e_info PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(v13e_info PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

# `cmake --install <build> --prefix dist/x64` produces a folder that can be used as VK_LAYER_PATH.
install(TARGETS VkLayer_Vulkan13Emu RUNTIME DESTINATION . LIBRARY DESTINATION .)
install(FILES "$<TARGET_FILE_DIR:VkLayer_Vulkan13Emu>/VkLayer_Vulkan13Emu.json" DESTINATION .)
if(V13E_BUILD_TOOLS)
    install(TARGETS v13e_info RUNTIME DESTINATION .)
endif()

if(V13E_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
