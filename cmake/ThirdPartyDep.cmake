# Copyright 2021 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

# glm
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "enable GLM_BUILD_LIBRARY")
set(GLM_BUILD_INSTALL OFF CACHE BOOL "enable GLM_BUILD_INSTALL")
add_subdirectory(third_party/glm)
target_link_libraries(skity PRIVATE glm::glm-header-only)
target_include_directories(skity PRIVATE third_party/glm)

# pugixml
set(PUGIXML_INSTALL OFF CACHE BOOL "disable PUGIXML_INSTALL")
set(PUGIXML_NO_EXCEPTIONS ON CACHE BOOL "enable PUGIXML_NO_EXCEPTIONS")
add_subdirectory(third_party/pugixml)
if (NOT MSVC)
  target_compile_options(pugixml-static PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
endif()
target_link_libraries(skity PRIVATE pugixml::pugixml)

# spdlog
if(${SKITY_LOG})
  add_subdirectory(third_party/fmt)
  target_link_libraries(skity PRIVATE fmt::fmt-header-only)
endif()


# OpenGL header file
if(${SKITY_GL_BACKEND})
  target_include_directories(skity PRIVATE third_party/OpenGL)
endif()

# Vulkan deps
if(${SKITY_VK_BACKEND})
  target_include_directories(skity PRIVATE third_party/Vulkan-Headers/include)
  # set vulkan headers
  target_include_directories(skity PRIVATE third_party/VulkanMemoryAllocator/include)

  # Detect Linux display server headers for Vulkan platform extensions
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(CheckIncludeFile)
    check_include_file("xcb/xcb.h" SKITY_VK_HAS_XCB)
    check_include_file("X11/Xlib.h" SKITY_VK_HAS_XLIB)
    check_include_file("wayland-client.h" SKITY_VK_HAS_WAYLAND)
    if(SKITY_VK_HAS_XCB)
      target_compile_definitions(skity PRIVATE SKITY_VK_USE_XCB)
    endif()
    if(SKITY_VK_HAS_XLIB)
      target_compile_definitions(skity PRIVATE SKITY_VK_USE_XLIB)
    endif()
    if(SKITY_VK_HAS_WAYLAND)
      target_compile_definitions(skity PRIVATE SKITY_VK_USE_WAYLAND)
    endif()
  endif()
elseif(${SKITY_HW_RENDERER})
  # Only Vulkan headers are needed for stub compilation when VK backend is off
  target_include_directories(skity PRIVATE third_party/Vulkan-Headers/include)
endif()

if(${WGX_SPIRV_BACKEND})
  add_subdirectory(third_party/SPIRV-Headers)
endif()

# json parser
if(CMAKE_SYSTEM_NAME STREQUAL "OHOS" OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR EMSCRIPTEN OR
    (CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT SKITY_CT_FONT))
  message("SKITY_HARMONY")
  set(JSONCPP_WITH_TESTS OFF)
  add_subdirectory(third_party/jsoncpp)

  if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(TARGET jsoncpp_static)
      target_compile_options(jsoncpp_static PRIVATE -fPIC)
    elseif(TARGET jsoncpp_lib)
      target_compile_options(jsoncpp_lib PRIVATE -fPIC)
    endif()
  endif()

  if(TARGET jsoncpp_static)
    target_compile_options(jsoncpp_static PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    target_link_libraries(skity PUBLIC jsoncpp_static)
  elseif(TARGET jsoncpp_lib)
    target_compile_options(jsoncpp_lib PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    target_link_libraries(skity PUBLIC jsoncpp_lib)
  endif()

endif()

# zlib
# not iOS or not macOS and not Android and not OHOS
if (NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_SYSTEM_NAME STREQUAL "OHOS" AND NOT SKITY_USE_SELF_LIBCXX AND NOT EMSCRIPTEN)
  include(ExternalProject)

  # zlib and libpng are plain C libraries consumed as static archives. Under
  # the ClangCL toolset their nested builds use the generator's default
  # (MSVC) toolset instead: ClangCL prepends clang's resource headers to
  # IncludePath, MSBuild exports that as INCLUDE, and rc.exe cannot parse
  # them - zlib1.rc dies with RC1012 in __stddef_ptrdiff_t.h. The archives
  # are ABI-compatible with the clang-cl built skity (same CRT, /MD).
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_GENERATOR MATCHES "^Visual Studio")
    set(SKITY_TP_GENERATOR
        CMAKE_GENERATOR "${CMAKE_GENERATOR}"
        CMAKE_GENERATOR_PLATFORM "${CMAKE_GENERATOR_PLATFORM}"
        CMAKE_GENERATOR_TOOLSET ""
        CMAKE_GENERATOR_INSTANCE "${CMAKE_GENERATOR_INSTANCE}")
  else()
    set(SKITY_TP_GENERATOR)
  endif()

  set(SKITY_ZLIB_C_FLAGS "")

  # check if build on linux
  if (LINUX OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(SKITY_ZLIB_C_FLAGS "-fPIC")
  endif()

  ExternalProject_Add(zlib
    SOURCE_DIR ${CMAKE_SOURCE_DIR}/third_party/zlib
    PREFIX ${CMAKE_BINARY_DIR}/third_party/zlib_build
    ${SKITY_TP_GENERATOR}
    CMAKE_ARGS
    -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/third_party/zlib
    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -DCMAKE_C_FLAGS=${SKITY_ZLIB_C_FLAGS}
  )

  target_include_directories(skity PRIVATE ${CMAKE_BINARY_DIR}/third_party/zlib/include)
  target_link_directories(skity PRIVATE ${CMAKE_BINARY_DIR}/third_party/zlib/lib)

  set(SKITY_ZLIB_NAME "z")

  if (WIN32)
    # zlib's static library carries a "d" postfix in Debug configurations
    # (MSVC, and the Debug CRT that comes with it). Pick the name per
    # configuration rather than from CMAKE_BUILD_TYPE: the multi-config VS
    # generators leave CMAKE_BUILD_TYPE empty even for Release builds, which
    # pinned the Debug libraries into the Release binaries - and left a fresh
    # tree unable to link Release at all until a Debug build had been made.
    set(SKITY_ZLIB_NAME "$<IF:$<CONFIG:Debug>,zlibstaticd,zlibstatic>")
  endif()

  set(USE_THIRD_PARTY_ZLIB ON)
endif()

# trace
if (SKITY_TRACE)
  message("Open Skity trace")
  target_compile_definitions(skity PRIVATE SKITY_ENABLE_TRACING=1)
endif()

if (NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "OHOS" AND NOT ${SKITY_CT_FONT} OR ${SKITY_CODEC_MODULE})

  include(ExternalProject)

  set(PNG_CONFIG_ARGS
    -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/third_party/libpng
    # libpng installs into GNUInstallDirs' CMAKE_INSTALL_LIBDIR, which
    # defaults to lib64 on 64-bit non-Debian Linux; consumers expect lib.
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -DPNG_EXECUTABLES=OFF
    -DPNG_SHARED=OFF
    -DPNG_STATIC=ON
    -DPNG_FRAMEWORK=OFF
    -DPNG_TESTS=OFF
    -DCMAKE_INSTALL_MESSAGE=NEVER
    -DCMAKE_MESSAGE_LOG_LEVEL=ERROR
  )

  if (LINUX OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND PNG_CONFIG_ARGS -DCMAKE_C_FLAGS="-fPIC")
  endif()

  if (ANDROID)
    list(APPEND PNG_CONFIG_ARGS
      -DANDROID_ABI=${ANDROID_ABI}
      -DANDROID_PLATFORM=${ANDROID_PLATFORM}
      -DANDROID_STL=${ANDROID_STL}
      -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
    )
  endif()

  if (${USE_THIRD_PARTY_ZLIB})
    list(APPEND PNG_CONFIG_ARGS -DZLIB_ROOT=${CMAKE_BINARY_DIR}/third_party/zlib)
  endif()

  # libpng is required by codec module and freetype on windows
  ExternalProject_Add(libpng
    SOURCE_DIR ${SKITY_ROOT}/third_party/libpng
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/third_party/libpng_build
    ${SKITY_TP_GENERATOR}
    CMAKE_ARGS
    ${PNG_CONFIG_ARGS}
  )

  if (${USE_THIRD_PARTY_ZLIB})
    add_dependencies(libpng zlib)
  endif()

  set(SKITY_LIBPNG_NAME "png")

  if (WIN32)
    # Same "d" postfix logic as SKITY_ZLIB_NAME above.
    set(SKITY_LIBPNG_NAME
        "$<IF:$<CONFIG:Debug>,libpng16_staticd,libpng16_static>")
  endif()

endif()
