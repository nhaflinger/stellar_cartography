cmake_minimum_required(VERSION 3.24)
project(StellarCartography LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(SC_DEFAULT_DATA "${CMAKE_CURRENT_SOURCE_DIR}/../data/build/hyg41/stars.scst"
    CACHE FILEPATH "Star file loaded when --data is not given")

add_executable(stellar
    src/app/BlackHoleDetails.cpp
    src/app/BlackHoleSystems.cpp
    src/app/BodyDetails.cpp
    src/app/NebulaDetails.cpp
    src/app/Hud.cpp
    src/app/PanelFormat.cpp
    src/app/Reticle.cpp
    src/app/StarDetails.cpp
    src/app/SolarBodies.cpp
    src/app/SystemPanel.cpp
    src/app/StarSearch.cpp
    src/app/main.cpp
    src/data/BlackHoles.cpp
    src/data/Labels.cpp
    src/data/Nebulae.cpp
    src/data/SkyDome.cpp
    src/data/SolarSystem.cpp
    src/data/ExoPlanets.cpp
    src/data/StarExtras.cpp
    src/data/StarInfo.cpp
    src/data/StarCatalog.cpp
    src/data/StarTree.cpp
    src/render/BlackHoleLens.cpp
    src/render/Bloom.cpp
    src/render/Camera.cpp
    src/render/GridLayer.cpp
    src/render/LabelLayer.cpp
    src/render/LineRenderer.cpp
    src/render/FlightPath.cpp
    src/render/FlightRibbon.cpp
    src/render/Picking.cpp
    src/render/PlanetRenderer.cpp
    src/render/ResolvedStars.cpp
    src/render/StarRenderer.cpp
    src/render/StarTreeStream.cpp
    src/render/TextRenderer.cpp
    src/rhi/RHIFactory.cpp
)
target_include_directories(stellar PRIVATE src shaders)

# Prints the Solar System ephemeris for a date (tools/ephem_check.py compares it with JPL Horizons).
add_executable(ephem_dump tools/ephem_dump.cpp src/data/SolarSystem.cpp)
target_include_directories(ephem_dump PRIVATE src)
target_compile_definitions(stellar PRIVATE SC_DEFAULT_DATA="${SC_DEFAULT_DATA}")
target_compile_options(stellar PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    target_sources(stellar PRIVATE
        src/rhi/metal/MetalRHI.mm
        src/platform/macos/CocoaWindow.mm
        src/platform/macos/MacFont.mm
        src/platform/macos/MacMovie.mm
        src/platform/macos/MacPlatform.mm
    )
    target_compile_definitions(stellar PRIVATE SC_RHI_METAL=1)
    target_compile_options(stellar PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(stellar PRIVATE
        "-framework Cocoa" "-framework Metal" "-framework QuartzCore"
        "-framework CoreGraphics" "-framework CoreText" "-framework ImageIO"
        "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework IOSurface")

    # ---- Metal shaders -> shaders.metallib next to the executable ------------------------
    set(SHADER_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Stars.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Surface.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Planet.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Ribbon.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Text.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Lines.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Sky.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Nebula.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Post.metal
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/Lens.metal)
    set(SHADER_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ShaderShared.h)
    set(METALLIB ${CMAKE_CURRENT_BINARY_DIR}/shaders.metallib)
    set(AIR_FILES)
    foreach(src ${SHADER_SOURCES})
        get_filename_component(name ${src} NAME_WE)
        set(air ${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.air)
        add_custom_command(
            OUTPUT ${air}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
            # -fno-fast-math: fast-math lets the compiler regroup (pos - camHigh) - camLow into
            # pos - (camHigh + camLow), losing the two-float camera precision near stars (jitter).
            COMMAND xcrun -sdk macosx metal -std=metal3.0 -fno-fast-math -Wall -gline-tables-only -frecord-sources
                    -I ${CMAKE_CURRENT_SOURCE_DIR}/shaders -c ${src} -o ${air}
            DEPENDS ${src} ${SHADER_HEADERS}
            COMMENT "Compiling Metal shader ${name}.metal"
            VERBATIM)
        list(APPEND AIR_FILES ${air})
    endforeach()
    add_custom_command(
        OUTPUT ${METALLIB}
        COMMAND xcrun -sdk macosx metallib ${AIR_FILES} -o ${METALLIB}
        DEPENDS ${AIR_FILES}
        COMMENT "Linking shaders.metallib"
        VERBATIM)
    add_custom_target(shaders ALL DEPENDS ${METALLIB})
    add_dependencies(stellar shaders)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Vulkan REQUIRED)
    find_package(PkgConfig REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_package(PNG REQUIRED)
    find_package(JPEG REQUIRED)
    find_package(Threads REQUIRED)
    pkg_check_modules(SC_LINUX REQUIRED IMPORTED_TARGET glfw3 gtk+-3.0 freetype2 fontconfig x11)
    find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)

    target_sources(stellar PRIVATE
        src/rhi/vulkan/VulkanRHI.cpp
        src/platform/linux/LinuxWindow.cpp
        src/platform/linux/LinuxFont.cpp
        src/platform/linux/LinuxPlatform.cpp
    )
    target_compile_definitions(stellar PRIVATE SC_RHI_VULKAN=1)
    # GCC warns on aggregate initialisers that name only some members ({.width = ...}, and Vulkan's
    # {VK_STRUCTURE_TYPE_...} idiom), which Clang does not; both leave the rest zeroed, as intended.
    target_compile_options(stellar PRIVATE -Wno-missing-field-initializers)
    target_link_libraries(stellar PRIVATE Vulkan::Vulkan PkgConfig::SC_LINUX PNG::PNG JPEG::JPEG Threads::Threads)

    # ---- GLSL shaders -> shaders/<entry>.spv next to the executable ------------------------
    # The GLSL files are hand ports of the Metal shaders (see shaders/vulkan/Common.glsl), one per
    # entry point; ShaderShared.glsl is generated from the C++/Metal ShaderShared.h.
    set(VK_SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders/vulkan)
    set(SPIRV_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders_gen)
    set(SHARED_GLSL ${GEN_DIR}/ShaderShared.glsl)
    add_custom_command(
        OUTPUT ${SHARED_GLSL}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GEN_DIR}
        COMMAND Python3::Interpreter -I ${VK_SHADER_DIR}/gen_shared.py
                ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ShaderShared.h ${SHARED_GLSL}
        DEPENDS ${VK_SHADER_DIR}/gen_shared.py ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ShaderShared.h
        COMMENT "Generating ShaderShared.glsl"
        VERBATIM)
    file(GLOB VK_SHADER_SOURCES CONFIGURE_DEPENDS ${VK_SHADER_DIR}/*.vert ${VK_SHADER_DIR}/*.frag)
    file(GLOB VK_SHADER_INCLUDES CONFIGURE_DEPENDS ${VK_SHADER_DIR}/*.glsl)
    set(SPIRV_FILES)
    foreach(src ${VK_SHADER_SOURCES})
        get_filename_component(name ${src} NAME_WE)
        set(spv ${SPIRV_DIR}/${name}.spv)
        add_custom_command(
            OUTPUT ${spv}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${SPIRV_DIR}
            COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.3 --quiet -g
                    -I${VK_SHADER_DIR} -I${GEN_DIR} ${src} -o ${spv}
            DEPENDS ${src} ${VK_SHADER_INCLUDES} ${SHARED_GLSL}
            COMMENT "Compiling GLSL shader ${name}"
            VERBATIM)
        list(APPEND SPIRV_FILES ${spv})
    endforeach()
    add_custom_target(shaders ALL DEPENDS ${SPIRV_FILES})
    add_dependencies(stellar shaders)
else()
    message(FATAL_ERROR "Stellar Cartography builds on macOS (Metal) and Linux (Vulkan).")
endif()
