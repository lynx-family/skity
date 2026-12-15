# Copyright 2021 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

include(ExternalProject)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_EXTENSIONS ON)

add_library(skity-codec SHARED)
add_library(skity::codec ALIAS skity-codec)
target_compile_definitions(skity-codec PRIVATE SKITY_CODEC_IMPLEMENTATION=1)

target_include_directories(skity-codec PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include)
target_include_directories(skity-codec PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(skity-codec PRIVATE ${SKITY_ROOT}/include)

option(SKITY_ENABLE_CODEC_WEBP "Enable WebP Codec" ON)
option(SKITY_ENABLE_CODEC_GIF "Enable GIF Codec" ON)
option(SKITY_ENABLE_CODEC_BMP "Enable BMP Codec" ON)

target_include_directories(
  skity-codec
  PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_PREFIX}/include>
)

# C ABI surface (shipped with the module, exported from libskity-codec)
target_sources(
  skity-codec
  PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include/skity/c/skity_codec.h
    ${CMAKE_CURRENT_LIST_DIR}/src/capi/codec_c.cpp

  PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/include/skity/codec/codec.hpp
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/codec.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/codec_priv.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/codec_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/multi_frame_decoder.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/data_stream.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/data_stream.hpp
)

if (SKITY_ENABLE_CODEC_BMP)
  target_sources(
    skity-codec
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/bmp_codec.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/bmp_codec.hpp
  )

  target_compile_definitions(skity-codec PRIVATE -DSKITY_ENABLE_CODEC_BMP=1)
endif()

if (SKITY_ENABLE_CODEC_WEBP)
  target_sources(
    skity-codec
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp_codec.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp_codec.hpp
  )

  target_compile_definitions(skity-codec PRIVATE -DSKITY_ENABLE_CODEC_WEBP=1)
endif()

if (SKITY_ENABLE_CODEC_GIF)
  target_sources(
    skity-codec
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/gif_codec.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/gif_codec.hpp
  )

  target_compile_definitions(skity-codec PRIVATE -DSKITY_ENABLE_CODEC_GIF=1)
endif()

target_compile_definitions(skity-codec PRIVATE -DDISABLE_SKITY_EXPERIMENTAL_WARNINGS)

target_link_libraries(skity-codec PUBLIC skity)
# the module's own C ABI surface shares the capi handle protocol
target_link_libraries(skity-codec PRIVATE skity-capi-internal)
# the module internals reach the core only through the C ABI
# (src/codec/core_bridge.hpp), so libskity-codec imports no core C++ symbol;
# in the normal build those entry points live in the standalone skity-capi
target_link_libraries(skity-codec PRIVATE skity::capi)
# capi paths must also be listed here directly: INTERFACE-library usage
# requirements do not survive cmake_to_gn, so "handle.hpp" and the shared
# skity/c headers would be unresolvable in the GN build
target_include_directories(skity-codec PRIVATE
  ${SKITY_ROOT}/module/capi/common
  ${SKITY_ROOT}/module/capi/include)

if (${SKITY_UNIFIED_LIB})
  # unified shape: the module exports its skity_codec_* C ABI only. The
  # legacy C++ surface is hidden as well — a still-exported skity::Codec
  # would capture the header-only wrapper's inline definitions at link time
  # the same way the core classes would.
  target_compile_definitions(skity-codec PRIVATE SKITY_HIDE_CXX_API=1)
  skity_export_c_abi_only(skity-codec)
endif()

if (SKITY_ENABLE_CODEC_GIF)

  # wuffs
  target_include_directories(skity-codec PRIVATE ${SKITY_ROOT}/third_party/wuffs/release/c)

  target_sources(
    skity-codec
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_codec_frame.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_codec_frame.hpp
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_codec.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_codec.hpp
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_module.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/wuffs/wuffs_module.hpp
  )

endif()

# libturbojpeg keeps its error string in thread-local storage. Compiled without
# -fPIC, both Clang and GCC emit local-exec TLS relocations
# (R_X86_64_TPOFF32) for it, and those cannot be linked into the shared
# skity-codec library. zlib and libpng already build with -fPIC on Linux.
set(SKITY_LIBJPEG_C_FLAGS "${CMAKE_C_FLAGS}")
if (LINUX OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
  string(APPEND SKITY_LIBJPEG_C_FLAGS " -fPIC")
endif()

set(SKITY_LIBJPEG_ARGS
  -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/third_party/libjpeg-turbo
  # Same lib64 default as libpng (ThirdPartyDep.cmake); consumers expect lib.
  -DCMAKE_INSTALL_LIBDIR=lib
  -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
  -DCMAKE_C_FLAGS=${SKITY_LIBJPEG_C_FLAGS}
  -DENABLE_SHARED=OFF
  -DCMAKE_INSTALL_MESSAGE=NEVER
  -DCMAKE_MESSAGE_LOG_LEVEL=ERROR
)

# libjpeg-turbo defaults to the static CRT (WITH_CRT_DLL=0), which linked a
# /MT jpeg-static.lib into the /MD skity-codec.dll - two run-times in one
# binary (LNK4098). Make it follow the outer runtime library: CMake's default
# and any "...DLL" value select the DLL runtime, an explicitly static outer
# setting keeps libjpeg static as well. MSVC only; the option is MSVC-only in
# libjpeg-turbo too.
if(MSVC AND ((NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY) OR (CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")))
  list(APPEND SKITY_LIBJPEG_ARGS -DWITH_CRT_DLL=1)
endif()

if (ANDROID)
  list(APPEND SKITY_LIBJPEG_ARGS
    -DANDROID_ABI=${ANDROID_ABI}
    -DANDROID_PLATFORM=${ANDROID_PLATFORM}
    -DANDROID_STL=${ANDROID_STL}
    -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
  )
endif()

# libjpeg-turbo
ExternalProject_Add(libjpeg-turbo
  SOURCE_DIR ${SKITY_ROOT}/third_party/libjpeg-turbo
  PREFIX ${CMAKE_CURRENT_BINARY_DIR}/third_party/libjpeg-turbo
  CMAKE_ARGS ${SKITY_LIBJPEG_ARGS}
)

if (SKITY_ENABLE_CODEC_WEBP)

  set(SKITY_LIBWEBP_ARGS
    -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/third_party/libwebp
    # Same lib64 default as libpng (ThirdPartyDep.cmake); consumers expect lib.
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}
    -DENABLE_SHARED=OFF
    -DBUILD_SHARED_LIBS=OFF
    # disable webp command line tools
    -DWEBP_BUILD_CWEBP=OFF
    -DWEBP_BUILD_DWEBP=OFF
    -DWEBP_BUILD_GIF2WEBP=OFF
    -DWEBP_BUILD_IMG2WEBP=OFF
    -DWEBP_BUILD_VWEBP=OFF
    -DWEBP_BUILD_WEBPINFO=OFF
    -DWEBP_BUILD_WEBPMUX=OFF
    -DWEBP_BUILD_ANIM_UTILS=OFF
    -DCMAKE_INSTALL_MESSAGE=NEVER
    -DCMAKE_MESSAGE_LOG_LEVEL=ERROR
  )

  if (ANDROID)
    list(APPEND SKITY_LIBWEBP_ARGS
      -DANDROID_ABI=${ANDROID_ABI}
      -DANDROID_PLATFORM=${ANDROID_PLATFORM}
      -DANDROID_STL=${ANDROID_STL}
      -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
    )
  endif()

  # libwebp
  ExternalProject_Add(libwebp
    SOURCE_DIR ${SKITY_ROOT}/third_party/libwebp
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/third_party/libwebp
    CMAKE_ARGS ${SKITY_LIBWEBP_ARGS}
  )

  add_dependencies(skity-codec libwebp)

  target_include_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libwebp/include)
  target_link_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libwebp/lib)


  target_sources(
    skity-codec
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp/webp_codec_frame.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp/webp_codec_frame.hpp
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp/webp_decoder.cc
    ${CMAKE_CURRENT_LIST_DIR}/src/codec/webp/webp_decoder.hpp
  )

  if (WIN32)
    # This link config may not work if using llvm clang under minGW or msys2
    # FIXME: use -llibwebp to solve name conflict with ExternalProject_Add(libwebp ...)
    target_link_libraries(skity-codec PRIVATE libwebpmux libwebpdemux libwebpdecoder -llibwebp libsharpyuv)
  else()
    # Keep dependency providers after dependents because these are raw library
    # names, not imported CMake targets with transitive link metadata.
    target_link_libraries(skity-codec PRIVATE webpmux webpdemux webpdecoder webp sharpyuv)
  endif()

endif()

# codec backends
target_sources(
  skity-codec
  PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/png_codec.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/png_codec.hpp
)

add_dependencies(skity-codec libpng)

target_include_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libpng/include)
target_link_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libpng/lib)

target_link_libraries(skity-codec PRIVATE ${SKITY_LIBPNG_NAME})

if (NOT USE_THIRD_PARTY_ZLIB)
  # link system zlib
  target_link_libraries(skity-codec PRIVATE z)
else()
  target_link_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/zlib/lib)
  target_link_libraries(skity-codec PRIVATE ${SKITY_ZLIB_NAME})
endif()

target_sources(
  skity-codec
  PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/jpeg_codec.cc
  ${CMAKE_CURRENT_LIST_DIR}/src/codec/jpeg_codec.hpp
)

add_dependencies(skity-codec libjpeg-turbo)

target_include_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libjpeg-turbo/include)
target_link_directories(skity-codec PRIVATE ${CMAKE_BINARY_DIR}/third_party/libjpeg-turbo/lib)

if (WIN32)
  target_link_libraries(skity-codec PRIVATE turbojpeg-static)
else()
  target_link_libraries(skity-codec PRIVATE turbojpeg)
endif()


if (${SKITY_BUILD_INSTALL})

  # install header
  # (unified shape: only the C ABI ships — the module's C++ API symbols are
  # hidden there, so codec.hpp is not part of the surface)
  if (NOT ${SKITY_UNIFIED_LIB})
    install(
      DIRECTORY
      "${CMAKE_CURRENT_LIST_DIR}/include/skity"
      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
      FILES_MATCHING PATTERN "*.hpp"
    )
  endif()

  install(
    DIRECTORY
    "${CMAKE_CURRENT_LIST_DIR}/include/skity"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
  )

  # install library
  install(
    TARGETS skity-codec EXPORT skity-codec-targets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  )

  # install config file
  install(
    EXPORT skity-codec-targets
    FILE skityCodecTargets.cmake
    NAMESPACE skity::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/skity
  )

endif()
