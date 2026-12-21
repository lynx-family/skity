# Copyright 2021 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

option(SKITY_GOLDEN_GUI "Option to open GUI for golden test" ON)

if (NOT APPLE)
  message(FATAL_ERROR "Currently golden test only support Metal environment")
endif()

if (NOT ${SKITY_MTL_RENDERER})
  message(FATAL_ERROR "Currently golden test only support Metal renderer")
endif()

set(CMAKE_OBJCXX_FLAGS "${CMAKE_OBJCXX_FLAGS} -fobjc-arc", "-std=c++17")

set(SKITY_GOLDEN_TEST_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_test_check.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_test_check.hpp
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_test_env.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_test_env.hpp
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_texture.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/golden_texture.hpp

  # Metal backend code
  ${CMAKE_CURRENT_LIST_DIR}/common/mtl/golden_test_env_mtl.h
  ${CMAKE_CURRENT_LIST_DIR}/common/mtl/golden_test_env_mtl.mm
  ${CMAKE_CURRENT_LIST_DIR}/common/mtl/golden_texture_mtl.h
  ${CMAKE_CURRENT_LIST_DIR}/common/mtl/golden_texture_mtl.mm

  # GL backend code
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/golden_test_env_gl.hpp
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/golden_test_env_gl.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/golden_texture_gl.hpp
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/gpu_clear_draw_gl_test.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/storage_buffer_gl_test.cc
  ${CMAKE_CURRENT_LIST_DIR}/common/gl/stroke_depth_gl_test.cc
)

# Vulkan backend code
if (${SKITY_VK_BACKEND})
  list(APPEND SKITY_GOLDEN_TEST_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/common/vk/golden_test_env_vk.hpp
    ${CMAKE_CURRENT_LIST_DIR}/common/vk/golden_test_env_vk.cc
    ${CMAKE_CURRENT_LIST_DIR}/common/vk/golden_texture_vk.hpp
  )
endif()

add_library(skity_golden_test OBJECT
  ${SKITY_GOLDEN_TEST_SOURCES}
)

target_include_directories(skity_golden_test
  PUBLIC
  ${CMAKE_CURRENT_LIST_DIR}
)

target_include_directories(skity_golden_test
  PRIVATE
  ${CMAKE_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/module/wgx/include
  ${CMAKE_SOURCE_DIR}/third_party/glm
  ${CMAKE_SOURCE_DIR}/third_party/glad/include
  ${CMAKE_SOURCE_DIR}/third_party/libSwAngle/include
)

target_link_directories(skity_golden_test
  PUBLIC
  ${CMAKE_SOURCE_DIR}/third_party/libSwAngle/lib
)

target_link_libraries(skity_golden_test
  gtest
  skity::skity
  skity::codec
  skity::io
  skity-capi-internal
  "-framework Metal"
  "-framework CoreGraphics"
  "-framework ImageIO"
  "-framework CoreServices"
  EGL
  GLESv2
)

# Vulkan backend dependencies
if (${SKITY_VK_BACKEND})
  set(SKITY_GOLDEN_VK_LOADER_LIBRARIES)
  set(SKITY_GOLDEN_VK_RPATH)
  if (${SKITY_VK_TEST_USE_SYSTEM_LOADER})
    find_package(Vulkan REQUIRED)
    list(APPEND SKITY_GOLDEN_VK_LOADER_LIBRARIES Vulkan::Vulkan)
  else()
    list(APPEND SKITY_GOLDEN_VK_LOADER_LIBRARIES
      ${CMAKE_SOURCE_DIR}/third_party/libSwAngle/lib/libvk_swiftshader.dylib
    )
    set(SKITY_GOLDEN_VK_RPATH "${CMAKE_SOURCE_DIR}/third_party/libSwAngle/lib")
  endif()

  target_include_directories(skity_golden_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/Vulkan-Headers/include
    ${CMAKE_SOURCE_DIR}/third_party/VulkanMemoryAllocator/include
  )
  target_compile_definitions(skity_golden_test PUBLIC -DSKITY_GOLDEN_VK=1)
  target_link_libraries(skity_golden_test
    ${SKITY_GOLDEN_VK_LOADER_LIBRARIES}
    SPIRV-Headers::SPIRV-Headers
    wgsl-cross
  )

  if (SKITY_GOLDEN_VK_RPATH)
    set_target_properties(skity_golden_test PROPERTIES
      BUILD_RPATH "${SKITY_GOLDEN_VK_RPATH}"
    )
  endif()
endif()

target_compile_definitions(skity_golden_test PUBLIC -DDISABLE_SKITY_EXPERIMENTAL_WARNINGS)

# no-rtti
if (MSVC)
  target_compile_options(skity_golden_test PUBLIC /EHsc /GR-)
else()
  target_compile_options(skity_golden_test PUBLIC -fno-rtti)
endif()


if (${SKITY_GOLDEN_GUI})
  add_subdirectory(playground)
endif()

set(SKITY_GOLDEN_TEST_DIR ${CMAKE_CURRENT_LIST_DIR})

add_executable(skity_golden_test_shape ${CMAKE_CURRENT_LIST_DIR}/golden_test.cc)
target_link_libraries(skity_golden_test_shape PRIVATE skity_golden_test)

add_executable(skity_golden_test_text ${CMAKE_CURRENT_LIST_DIR}/golden_test.cc)
target_link_libraries(skity_golden_test_text PRIVATE skity_golden_test)

### add golden test case to skity_golden_test
###
### @param NAME test case name
### @param SOURCES test case source files
### @param INCLUDES test case include directories
### @param LIBS test case link libraries
### @param DEFINES test case compile definitions
###
### @example
### add_golden_test(
###   NAME      <case name>
###   SOURCES   <source files>
###   INCLUDES  <custom include path if needed>
###   LIBS      <other library if needs>
###   DEFINES   <other compile definitions>
### )
###
function(add_golden_test TARGET_NAME GOLDEN_DIR_POSTFIX)
  set(options )
  set(oneValueArgs NAME)
  set(multiValueArgs SOURCES INCLUDES LIBS DEFINES)

  cmake_parse_arguments(
    PARSE_ARGV 0
    ARG
    "${options}"
    "${oneValueArgs}"
    "${multiValueArgs}"
  )

  if (NOT ARG_NAME)
    message(FATAL_ERROR "add_golden_test: NAME is required")
  endif()

  message(STATUS "add_golden_test: ${ARG_NAME}")

  if (NOT ARG_SOURCES)
    message(FATAL_ERROR "add_golden_test: SOURCES is required")
  endif()

  add_library(${ARG_NAME} OBJECT
    ${ARG_SOURCES}
  )

  if (ARG_INCLUDES)
    target_include_directories(${ARG_NAME}
      PRIVATE
      ${ARG_INCLUDES}
    )
  endif()

  target_link_libraries(${ARG_NAME} PRIVATE gtest skity::skity skity::io skity-capi-internal)
  target_include_directories(${ARG_NAME} PRIVATE ${SKITY_GOLDEN_TEST_DIR})

  if (ARG_LIBS)
    target_link_libraries(${ARG_NAME}
      ${ARG_LIBS}
    )
  endif()

  target_compile_definitions(${ARG_NAME}
    PRIVATE
    CASE_NAME="${ARG_NAME}"
    CASE_DIR="${CMAKE_CURRENT_LIST_DIR}/${GOLDEN_DIR_POSTFIX}"
    RESOURCES_DIR="${SKITY_ROOT}/resources"
  )

  # append other user defined defines
  if (ARG_DEFINES)
    target_compile_definitions(${ARG_NAME}
      PRIVATE
      ${ARG_DEFINES}
    )
  endif()

  target_link_libraries(${TARGET_NAME} PRIVATE
    $<TARGET_OBJECTS:${ARG_NAME}>
  )

endfunction(add_golden_test)

function(add_golden_test_shape)
  add_golden_test(skity_golden_test_shape "" ${ARGV})
endfunction()

function(add_golden_test_text)
if (NOT ${SKITY_CT_FONT})
  add_golden_test(skity_golden_test_text "ft" ${ARGV})
else()
  add_golden_test(skity_golden_test_text "ct" ${ARGV})
endif()
endfunction()

add_subdirectory(cases)
