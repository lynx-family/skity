# Copyright 2021 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

include(GoogleTest)

enable_testing()

if (${SKITY_UNIFIED_LIB})
    # Unified-lib builds replace skity_unit_test — its legacy-API test sources
    # cannot link against a library that exports only the C ABI — with this
    # dedicated binary: the C ABI tests that need no legacy surface (the
    # header-only wrapper tests join here once they land).
    add_executable(skity_wrapper_unit_test
        capi/bitmap_c_test.cc
        capi/text_delegate_c_test.cc
        capi/serialization_c_test.cc
        capi/path_2d_c_test.cc
        capi/path_2d_c_smoke.c
        capi/path_builder_c_test.cc
        capi/path_builder_c_smoke.c
    )

    target_include_directories(skity_wrapper_unit_test PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/module/capi/include)

    if (${SKITY_VK_BACKEND})
        target_sources(skity_wrapper_unit_test PRIVATE
            capi/vulkan_c_test.cc
        )
        target_include_directories(skity_wrapper_unit_test PRIVATE
            ${CMAKE_SOURCE_DIR}/third_party/Vulkan-Headers/include
        )
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # CoreText typeface bridge (skity_text_ct.h): the real entry points
        # with SKITY_CT_FONT=ON, their portable NULL stubs otherwise.
        target_sources(skity_wrapper_unit_test PRIVATE
            capi/text_ct_c_test.cc
            capi/text_ct_c_smoke.c
        )
        target_compile_definitions(skity_wrapper_unit_test PRIVATE
            -DSKITY_TEST_CT_FONT=$<BOOL:${SKITY_CT_FONT}>)
        target_link_libraries(skity_wrapper_unit_test PRIVATE
            "-framework CoreText")
    endif()

    target_compile_definitions(skity_wrapper_unit_test PRIVATE
        -DSKITY_FONT_DIR="${CMAKE_SOURCE_DIR}/test/")
    if (CMAKE_SYSTEM_NAME MATCHES "Windows")
        target_compile_definitions(skity_wrapper_unit_test PRIVATE
            -DSKITY_TEST_FONT_ROOT="${CMAKE_SOURCE_DIR}/test/fonts/resources"
        )
    endif()

    if (MSVC)
        target_compile_options(skity_wrapper_unit_test PUBLIC /EHsc /GR-)
    else()
        target_compile_options(skity_wrapper_unit_test PUBLIC -fno-rtti)
    endif()

    target_link_libraries(skity_wrapper_unit_test PUBLIC skity::capi gmock_main)

    gtest_add_tests(skity_wrapper_unit_test "" AUTO)

    # the legacy-API binaries below cannot link against the unified library
    return()
endif()

# Test case list
add_executable(skity_unit_test
    base/lru_cache_test.cc
    effect/color_filter_test.cc
    effect/gradient_color_space_test.cc
    effect/image_filter_test.cc
    effect/mask_filter_test.cc
    effect/shader_test.cc
    geometry/geometry_test.cc
    geometry/math_test.cc
    geometry/matrix_test.cc
    geometry/quaternion_test.cc
    geometry/rect_test.cc
    geometry/rrect_test.cc
    geometry/scalar_test.cc
    geometry/vector_test.cc
    gpu/fake_gpu_context.cc
    graphic/bitmap_sampler_test.cc
    graphic/color_space_decode_review_test.cc
    graphic/bitmap_test.cc
    graphic/blend_mode_test.cc
    graphic/color_space_test.cc
    graphic/color_test.cc
    graphic/color_transform_test.cc
    graphic/image_test.cc
    graphic/paint_test.cc
    graphic/path_measure_test.cc
    graphic/path_2d_test.cc
    graphic/path_test.cc
    graphic/path_builder_test.cc
    graphic/texture_format_test.cc
    io/data_test.cc
    io/pixmap_test.cc
    render/canvas_state_test.cc
    render/sw_canvas_test.cc
    render/sw_accel_test.cc
    render/sw_coverage_test.cc
    render/sw_raster_clip_test.cc
    render/sw_stack_blur_test.cc
    render/hw/hw_buffer_layout_test.cc
    render/hw/blurred_rrect_test.cc
    render/hw/coverage_aa_line_encoder_test.cc
    render/hw/coverage_aa_path_tiler_test.cc
    render/hw/hw_blur_filter_test.cc
    render/hw/hw_pipeline_key_test.cc
    render/hw/hw_sub_layer_discard_test.cc
    render/hw/precompile_test.cc
    render/hw/text_draw_test.cc
    render/hw/dst_read_strategy_test.cc
    render/hw/hw_blend_plan_test.cc
    render/hw/hw_texture_copy_info_test.cc
    render/hw/draw/hw_wgsl_shader_writer_test.cc
    wgx/wgx_backend_name_resolution_test.cc
    wgx/wgx_parser_test.cc
    wgx/wgx_resolver_test.cc
    wgx/wgx_uniform_layout_test.cc
    wgx/wgx_runtime_array_test.cc
    render/resource_cache_test.cc
    render/shape_test.cc
    recorder/display_list_test.cc
    recorder/display_list_region_test.cc
    recorder/display_list_rtree_test.cc
    text/atlas_glyph_test.cc
    text/atlas_manager_test.cc
    text/blurred_glyph_test.cc
    text/glyph_image_test.cc
    text/glyph_fallback_test.cc
    text/glyph_run_test.cc
    text/drawable_glyph_run_test.cc
    text/prepared_text_cache_test.cc
    text/scaler_context_cache_test.cc
    text/text_blob_test.cc
    text/text_run_test.cc
    text/text_test.cc
    text/transformed_mask_glyph_run_test.cc
    utils/arena_allocator_test.cc
    utils/array_list_test.cc
)

if(${SKITY_GL_BACKEND})
    target_include_directories(skity_unit_test PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/glad/include
    )
    target_sources(skity_unit_test PRIVATE
        gpu/gl/gpu_buffer_gl_test.cc
        gpu/gl/gpu_driver_info_gl_test.cc
        gpu/gl/gpu_render_pass_gl_test.cc
        gpu/gl/gpu_texture_gl_test.cc
    )
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Windows")
    target_sources(skity_unit_test PRIVATE
        base/platform/win/str_conversion_test.cc
        text/a8_mask_gamma_test.cc
        text/dwrite_stability_test.cc
    )
    target_compile_definitions(skity_unit_test PRIVATE
        -DSKITY_TEST_FONT_ROOT="${CMAKE_SOURCE_DIR}/test/fonts/resources"
    )
endif()

target_compile_definitions(skity_unit_test PRIVATE
    -DSKITY_FONT_DIR="${CMAKE_SOURCE_DIR}/test/"
    -DSKITY_TEST_CT_FONT=$<BOOL:${SKITY_CT_FONT}>)

# Place the cases that depend on specific fonts here.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR (CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT SKITY_CT_FONT))
  target_compile_definitions(skity_unit_test PRIVATE
      -DFREETYPE_STATIC_LIB=1)
  target_include_directories(skity_unit_test PRIVATE
      ${CMAKE_SOURCE_DIR}/third_party/freetype2/include)

  target_sources(skity_unit_test PRIVATE text/typeface_test.cc)
  if(SKITY_FONTCONFIG)
    target_link_libraries(skity_unit_test PRIVATE skity_fontconfig)
    target_sources(skity_unit_test PRIVATE
      text/font_manager_fontconfig_test.cc
      ${CMAKE_SOURCE_DIR}/src/text/ports/test/font_manager_test.cc)
    set_property(SOURCE text/font_manager_fontconfig_test.cc APPEND PROPERTY
      COMPILE_DEFINITIONS
      SKITY_TEST_FONTCONFIG_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/text/fontconfig")
    target_compile_definitions(skity_unit_test PRIVATE
      SKITY_TEST_FONT_MANAGER_NO_DEFAULT=1
      SKITY_TEST_FONT_ROOT="${CMAKE_SOURCE_DIR}/test/fonts/resources")
  endif()
endif()

# Windows consumers import the accelerator entry points from skity.dll.
# Other shared builds hide them, so tests need the kernel objects directly.
if(TARGET skity_sw_accel AND NOT WIN32)
  target_link_libraries(skity_unit_test PRIVATE skity_sw_accel)
endif()

if(TARGET skity_sw_accel AND DEFINED skity_fp_contract_option)
  # The image span reference recomputes the uv chain the way the scalar
  # MapPoint's TU does (sw_span_brush.cc is on the same list in the root):
  # every product and sum rounds on its own, never contracted into fma.
  set_property(SOURCE render/sw_accel_test.cc
               APPEND PROPERTY COMPILE_OPTIONS "${skity_fp_contract_option}")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND SKITY_CT_FONT)
  target_sources(skity_unit_test PRIVATE text/coretext_typeface_test.cc)

  if(SKITY_MTL_BACKEND)
    target_sources(skity_unit_test PRIVATE render/hw/save_layer_pixel_grid_test.mm)
    set_source_files_properties(render/hw/save_layer_pixel_grid_test.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(skity_unit_test PRIVATE "-framework AppKit" "-framework Metal")
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND SKITY_GL_BACKEND)
  target_sources(skity_unit_test PRIVATE
      gpu/gl/initial_clear_test.cc
      ../bench/common/bench_gl_context_mac.mm)
  set_source_files_properties(../bench/common/bench_gl_context_mac.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_link_libraries(skity_unit_test PRIVATE "-framework AppKit" "-framework OpenGL")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND SKITY_MTL_BACKEND)
  target_sources(skity_unit_test PRIVATE render/hw/atlas_correctness_mtl_test.mm)
  set_source_files_properties(render/hw/atlas_correctness_mtl_test.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_sources(skity_unit_test PRIVATE render/hw/transformed_text_test.mm)
  target_sources(skity_unit_test PRIVATE render/hw/drawable_text_test.mm)
  set_source_files_properties(render/hw/drawable_text_test.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  set_source_files_properties(render/hw/transformed_text_test.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_link_libraries(skity_unit_test PRIVATE "-framework Metal")
endif()

target_include_directories(skity_unit_test
    PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/module/wgx
)

target_link_libraries(skity_unit_test
    PUBLIC
    skity::skity
    gmock_main
)

if (${SKITY_CODEC_MODULE})
    target_compile_definitions(skity_unit_test PRIVATE
        SKITY_ENABLE_CODEC_BMP=$<BOOL:${SKITY_ENABLE_CODEC_BMP}>
    )
    target_sources(skity_unit_test
        PUBLIC
        codec/bmp_codec_test.cc
        codec/codec_scale_test.cc
        codec/jpeg_codec_test.cc
        codec/png_codec_test.cc
        codec/gif_codec_test.cc
        codec/webp_codec_test.cc
    )

    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_PNG_FILE="${CMAKE_SOURCE_DIR}/example/images/firefox_64.png")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_JPEG_FILE="${CMAKE_SOURCE_DIR}/example/images/image1.jpg")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_CORRUPT_JPEG_FILE="${CMAKE_SOURCE_DIR}/example/images/corrupted.jpg")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_MF_GIF_FILE="${CMAKE_SOURCE_DIR}/example/images/alphabetAnim.gif")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_SF_GIF_FILE="${CMAKE_SOURCE_DIR}/example/images/color_wheel.gif")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_WEBP_FILE="${CMAKE_SOURCE_DIR}/example/images/blendBG.webp")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_SF_WEBP_FILE="${CMAKE_SOURCE_DIR}/example/images/color_wheel.webp")
    target_compile_definitions(skity_unit_test PRIVATE -DSKITY_TEST_SINGLE_ANIM_WEBP_FILE="${CMAKE_SOURCE_DIR}/example/images/single_frame_anim.webp")

    target_link_libraries(skity_unit_test PUBLIC skity::codec)
endif()

# C API wrapper tests (CPU-only; replay targets are recording canvases).
if (${SKITY_CAPI_MODULE})
    target_sources(skity_unit_test PRIVATE
        capi/bridge_c_test.cc
        capi/bitmap_c_test.cc
        capi/recorder_c_test.cc
        capi/text_delegate_c_test.cc
        capi/serialization_c_test.cc
        capi/path_2d_c_test.cc
        capi/path_2d_c_smoke.c
        capi/path_builder_c_test.cc
        capi/path_builder_c_smoke.c
    )
    if (${SKITY_VK_BACKEND})
        target_sources(skity_unit_test PRIVATE
            capi/vulkan_c_test.cc
        )
        target_include_directories(skity_unit_test PRIVATE
            ${CMAKE_SOURCE_DIR}/third_party/Vulkan-Headers/include
        )
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      # CoreText typeface bridge (skity_text_ct.h): the real entry points
      # with SKITY_CT_FONT=ON, their portable NULL stubs otherwise.
      # SKITY_TEST_CT_FONT is already defined for this target above.
      target_sources(skity_unit_test PRIVATE
          capi/text_ct_c_test.cc
          capi/text_ct_c_smoke.c
      )
      target_link_libraries(skity_unit_test PRIVATE "-framework CoreText")
    endif()

    target_include_directories(skity_unit_test PRIVATE
        ${CMAKE_SOURCE_DIR}/module/capi/include
    )

    target_link_libraries(skity_unit_test PUBLIC skity::capi)
endif()

# no-rtti
if (MSVC)
    target_compile_options(skity_unit_test PUBLIC /EHsc /GR-)
else()
    target_compile_options(skity_unit_test PUBLIC -fno-rtti)
endif()

if (${SKITY_TEST_COVERAGE} AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Coverage flags
    target_compile_options(skity PRIVATE --coverage -O0 -g)
    target_link_options(skity PRIVATE --coverage)

    target_compile_options(wgsl-cross PRIVATE --coverage -O0 -g)
    target_link_options(wgsl-cross PRIVATE --coverage)

    if (${SKITY_CODEC_MODULE})
        target_compile_options(skity-codec PRIVATE --coverage -O0 -g)
        target_link_options(skity-codec PRIVATE --coverage)
    endif()

    target_compile_options(skity_unit_test PRIVATE --coverage -O0 -g)
    target_link_options(skity_unit_test PRIVATE --coverage)
elseif (${SKITY_TEST_TSAN} AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(skity PRIVATE
        -fsanitize=thread
        -fno-omit-frame-pointer
        -g
    )
    target_link_options(skity PRIVATE
        -fsanitize=thread
    )

    target_compile_options(skity_unit_test PRIVATE
        -fsanitize=thread
        -fno-omit-frame-pointer
        -g
    )

    target_link_options(skity_unit_test PRIVATE
        -fsanitize=thread
    )
endif()

target_link_libraries(skity_unit_test PRIVATE glm::glm-header-only)
target_link_libraries(skity_unit_test PRIVATE wgsl-cross)

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND SKITY_MTL_BACKEND)
  target_sources(skity_unit_test PRIVATE
      gpu/mtl/gpu_storage_mtl_test.mm
      gpu/mtl/gpu_texture_mtl_test.mm
      wgx/wgx_metal_storage_test.mm)
  set_source_files_properties(
      gpu/mtl/gpu_storage_mtl_test.mm
      gpu/mtl/gpu_texture_mtl_test.mm
      wgx/wgx_metal_storage_test.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_link_libraries(skity_unit_test PRIVATE "-framework Metal")
endif()

if (${WGX_SPIRV_BACKEND})
    target_sources(skity_unit_test PRIVATE
        wgx/wgx_spirv_smoke_test.cc
        wgx/wgx_value_test.cc
    )
    target_compile_definitions(skity_unit_test PRIVATE
        -DWGX_SPIRV=1
        -DWGX_SPIRV_DUMP_DEFAULT_DIR="${CMAKE_BINARY_DIR}"
    )
    target_link_libraries(skity_unit_test PRIVATE
        SPIRV-Headers::SPIRV-Headers
    )
endif()

if(SKITY_ENABLE_FONT_HARNESS AND TARGET skity_font_harness)
    target_sources(skity_unit_test PRIVATE
        ${CMAKE_SOURCE_DIR}/harness/font/tests/unit/font_harness_self_test.cc
    )
    target_link_libraries(skity_unit_test PRIVATE skity_font_harness)
endif()

if (${SKITY_VK_BACKEND})
    set(SKITY_VK_TEST_LOADER_LIBRARIES)
    set(SKITY_VK_TEST_RPATH)
    if (${SKITY_VK_TEST_USE_SYSTEM_LOADER})
        find_package(Vulkan REQUIRED)
        list(APPEND SKITY_VK_TEST_LOADER_LIBRARIES Vulkan::Vulkan)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND SKITY_VK_TEST_LOADER_LIBRARIES
            ${CMAKE_SOURCE_DIR}/third_party/libSwiftShader/libvulkan.so.1
        )
        set(SKITY_VK_TEST_RPATH "${CMAKE_SOURCE_DIR}/third_party/libSwiftShader")
    else()
        list(APPEND SKITY_VK_TEST_LOADER_LIBRARIES
            ${CMAKE_SOURCE_DIR}/third_party/libSwAngle/lib/libvk_swiftshader.dylib
        )
        set(SKITY_VK_TEST_RPATH "${CMAKE_SOURCE_DIR}/third_party/libSwAngle/lib")
    endif()

    add_executable(skity_vulkan_unit_test
        gpu/vk/gpu_context_vk_test.cc
        wgx/wgx_vulkan_pipeline_test.cc
    )

    target_include_directories(skity_vulkan_unit_test
        PUBLIC
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/module/wgx
    )
    if (${SKITY_VK_TEST_USE_SYSTEM_LOADER})
        target_compile_definitions(skity_vulkan_unit_test PRIVATE -DSKITY_VK_TEST_USE_SYSTEM_LOADER=1)
    endif()
    target_include_directories(skity_vulkan_unit_test PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/Vulkan-Headers/include
        ${CMAKE_SOURCE_DIR}/third_party/VulkanMemoryAllocator/include
    )
    target_link_libraries(skity_vulkan_unit_test PRIVATE
        skity::skity
        gmock_main
        glm::glm-header-only
        wgsl-cross
        ${SKITY_VK_TEST_LOADER_LIBRARIES}
    )
    if (NOT USE_THIRD_PARTY_ZLIB)
        target_link_libraries(skity_vulkan_unit_test PRIVATE z)
    else()
        target_link_libraries(skity_vulkan_unit_test PRIVATE ${SKITY_ZLIB_NAME})
        target_link_directories(skity_vulkan_unit_test PRIVATE ${CMAKE_BINARY_DIR}/third_party/zlib/lib)
        add_dependencies(skity_vulkan_unit_test zlib)
    endif()
    if (MSVC)
        target_compile_options(skity_vulkan_unit_test PUBLIC /EHsc /GR-)
    else()
        target_compile_options(skity_vulkan_unit_test PUBLIC -fno-rtti)
    endif()
    if (${SKITY_TEST_COVERAGE} AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(skity_vulkan_unit_test PRIVATE --coverage -O0 -g)
        target_link_options(skity_vulkan_unit_test PRIVATE --coverage)
    endif()
    if (SKITY_VK_TEST_RPATH)
        set_target_properties(skity_vulkan_unit_test PROPERTIES
            BUILD_RPATH "${SKITY_VK_TEST_RPATH}"
        )
    endif()

    gtest_add_tests(skity_vulkan_unit_test "" AUTO)
endif()


gtest_add_tests(skity_unit_test "" AUTO)
