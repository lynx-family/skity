# Copyright 2021 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

target_sources(
  skity
  PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/base/hash.cc
  ${CMAKE_CURRENT_LIST_DIR}/base/hash.hpp
  ${CMAKE_CURRENT_LIST_DIR}/base/lru_cache.hpp
  ${CMAKE_CURRENT_LIST_DIR}/base/mapping.cc
  ${CMAKE_CURRENT_LIST_DIR}/base/unique_fd.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/color_filter.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/color_filter_base.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/dash_path_effect.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/dash_path_effect.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/discrete_path_effect.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/discrete_path_effect.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/gradient_fallback.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/gradient_fallback.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/gradient_shader.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/gradient_shader.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/image_filter.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/mask_filter.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/path_effect.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/pixmap_shader.cc
  ${CMAKE_CURRENT_LIST_DIR}/effect/pixmap_shader.hpp
  ${CMAKE_CURRENT_LIST_DIR}/effect/shader.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/camera.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/conic.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/conic.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/cubic.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/cubic.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/geometry.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/geometry.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/glm_helper.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/math.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/matrix.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/quaternion.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/point_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/geometry/rect.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/rrect.cc
  ${CMAKE_CURRENT_LIST_DIR}/geometry/stroke.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/bitmap_sampler.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/bitmap_sampler.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/bitmap.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/blend_mode.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/blend_mode_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_priv.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_priv_neon.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_priv_sse2.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_space.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_space_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_transform.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/color_transform.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/contour_measure.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/contour_measure.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/image.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/paint.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_builder.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_measure.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_op.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_priv.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_priv.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_scanner.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_scanner.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_visitor.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/path_visitor.hpp
  ${CMAKE_CURRENT_LIST_DIR}/graphic/pathop/clipper2/core.h
  ${CMAKE_CURRENT_LIST_DIR}/graphic/pathop/clipper2/engine.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/pathop/clipper2/engine.h
  ${CMAKE_CURRENT_LIST_DIR}/graphic/pathop/path_op_engine.cc
  ${CMAKE_CURRENT_LIST_DIR}/graphic/pathop/path_op_engine.hpp
  ${CMAKE_CURRENT_LIST_DIR}/io/data.cc
  ${CMAKE_CURRENT_LIST_DIR}/io/pixmap.cc
  ${CMAKE_CURRENT_LIST_DIR}/logging.cc
  ${CMAKE_CURRENT_LIST_DIR}/logging.hpp
  ${CMAKE_CURRENT_LIST_DIR}/tracing.cc
  ${CMAKE_CURRENT_LIST_DIR}/tracing.hpp
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list_builder.hpp
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list.cc
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list_region.cc
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list_region.hpp
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list_rtree.cc
  ${CMAKE_CURRENT_LIST_DIR}/recorder/display_list_rtree.hpp
  ${CMAKE_CURRENT_LIST_DIR}/recorder/picture_recorder.cc
  ${CMAKE_CURRENT_LIST_DIR}/recorder/recorded_op.hpp
  ${CMAKE_CURRENT_LIST_DIR}/recorder/recording_canvas.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/canvas.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/canvas_state.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/canvas_state.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/shape.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_allocator.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_allocator.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_bitmap.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_bitmap.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_glyph.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_manager.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_manager.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/blurred_glyph.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/blurred_glyph.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/blurred_glyph_neon.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/blurred_glyph_x86.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_texture.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas/atlas_texture.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/atlas_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/direct_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/direct_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/drawable_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/drawable_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/path_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/path_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/prepared_text_cache.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/prepared_text_cache.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/sdf_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/sdf_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/glyph_position.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/glyph_run_fallback.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/glyph_run_fallback.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/transformed_mask_glyph_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/transformed_mask_glyph_run.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/sdf_gen.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/sdf_gen.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/text_render_control.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/text_render_control.hpp
  ${CMAKE_CURRENT_LIST_DIR}/render/text/text_transform.cc
  ${CMAKE_CURRENT_LIST_DIR}/render/text/text_transform.hpp
  ${CMAKE_CURRENT_LIST_DIR}/text/font.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/font_style.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/font_manager.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/packed_glyph_id.hpp
  ${CMAKE_CURRENT_LIST_DIR}/text/glyph_drawable.hpp
  ${CMAKE_CURRENT_LIST_DIR}/text/scaler_context_cache.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/scaler_context_container.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/scaler_context_desc.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/scaler_context.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/text_blob.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/text_run.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/typeface.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/utf.cc
  ${CMAKE_CURRENT_LIST_DIR}/text/sfnt_header.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/xml/xml_parser.cc
  ${CMAKE_CURRENT_LIST_DIR}/utils/annotation_mutex.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/arena_allocator.cc
  ${CMAKE_CURRENT_LIST_DIR}/utils/arena_allocator.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/array_list.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/batch_group.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/list.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/settings.cc
  ${CMAKE_CURRENT_LIST_DIR}/utils/thread_annotations.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/unique_id.cc
  ${CMAKE_CURRENT_LIST_DIR}/utils/unique_id.hpp
  ${CMAKE_CURRENT_LIST_DIR}/utils/vector_cache.hpp
)

if(CMAKE_SYSTEM_NAME MATCHES "Windows")
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/base/platform/win/file_win.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/platform/win/handle_result.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/platform/win/mapping_win.cc
  )
  target_link_libraries(skity PRIVATE Shlwapi)
else()
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/base/platform/posix/file_posix.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/platform/posix/mapping_posix.cc
  )
endif()

# text rendering
add_definitions(-DENABLE_TEXT_RENDER=1)
add_definitions(-D_SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING)

if (NOT ${SKITY_CT_FONT})

  set(FREETYPE_DIR ${CMAKE_CURRENT_LIST_DIR}/../third_party/freetype2)
  set(ROOT_DIR ${CMAKE_CURRENT_LIST_DIR}/../)
  message("Freetype Dir")
  message(${FREETYPE_DIR})
  message("current path ${CMAKE_CURRENT_LIST_DIR}")
  include(${FREETYPE_DIR}/CMakeLists-Skity.txt)

  target_link_libraries(skity PRIVATE freetype2)

  target_include_directories(skity SYSTEM BEFORE PRIVATE ${FREETYPE_DIR}/include)

  if (NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "OHOS" AND NOT EMSCRIPTEN)
    # png needed by freetype2 from lynx
    add_dependencies(skity libpng)

    target_include_directories(skity PRIVATE $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/third_party/libpng/include>)
    target_link_directories(skity PRIVATE $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/third_party/libpng/lib>)

    target_link_libraries(skity PRIVATE ${SKITY_LIBPNG_NAME})
  else()
    # use nanopng in android
    target_include_directories(skity PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../third_party/nanopng/include)
    target_sources(skity PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../third_party/nanopng/src/nanopng16.cc)
  endif()

  # Keep zlib after its dependents for linkers that process libraries in order.
  if (NOT USE_THIRD_PARTY_ZLIB)
    # link system zlib
    target_link_libraries(skity PRIVATE z)
  else()
    target_link_libraries(skity PRIVATE ${SKITY_ZLIB_NAME})
  endif()

  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/color_freetype.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/color_freetype.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/freetype_face.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/freetype_face.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/path_freetype.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/path_freetype.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/scaler_context_freetype.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/scaler_context_freetype.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/typeface_freetype.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/typeface_freetype.hpp
  )

endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/android/ndk_font_api.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/android_fonts_parser.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/android_fonts_parser.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/font_manager_android.cc
  )
elseif((CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "iOS") AND SKITY_CT_FONT)
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/font_manager_darwin.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/font_manager_darwin.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/scaler_context_darwin.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/scaler_context_darwin.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/typeface_darwin.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/typeface_darwin.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/types_darwin.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/types_darwin.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/darwin/types_darwin_font_weights.mm
  )

  target_link_libraries(skity PRIVATE "-framework CoreText" "-framework CoreGraphics")

  string(TOLOWER "${CMAKE_OSX_SYSROOT}" skity_apple_sysroot)
  if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR skity_apple_sysroot MATCHES "iphone")
    target_link_libraries(skity PRIVATE "-framework UIKit")
  else()
    target_link_libraries(skity PRIVATE "-framework AppKit")
  endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "OHOS")
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/harmony/harmony_fonts_parser.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/harmony/harmony_fonts_parser.hpp
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/harmony/font_manager_harmony.cc
  )
elseif(CMAKE_SYSTEM_NAME MATCHES "Windows")
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/win/font_manager_win.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/win/font_manager_win2.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/win/scaler_context_win.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/win/typeface_win.cc
  )
elseif(SKITY_FONTCONFIG)
  include(${SKITY_ROOT}/cmake/Fontconfig.cmake)
  set(SKITY_FONTCONFIG_CJK_RULES_FILE
    "${CMAKE_CURRENT_LIST_DIR}/text/ports/linux/fontconfig_cjk_rules.conf")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SKITY_FONTCONFIG_CJK_RULES_FILE}")
  file(READ "${SKITY_FONTCONFIG_CJK_RULES_FILE}" SKITY_FONTCONFIG_CJK_RULES)
  configure_file(
    text/ports/linux/fontconfig_cjk_rules.hpp.in
    text/ports/linux/fontconfig_cjk_rules.hpp
    @ONLY)
  target_sources(skity PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/linux/font_manager_fontconfig.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/linux/font_manager_fontconfig.hpp)
  target_link_libraries(skity PRIVATE skity_fontconfig)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR EMSCRIPTEN)
  target_sources(skity PRIVATE ${CMAKE_CURRENT_LIST_DIR}/text/ports/test/font_manager_test.cc)
  target_sources(skity PRIVATE ${CMAKE_CURRENT_LIST_DIR}/text/ports/test/font_manager_test.hpp)
  target_compile_definitions(skity PRIVATE -DSKITY_FONT_DIR="${CMAKE_SOURCE_DIR}/test/")
else()
  message(STATUS "typeface empty system: ${CMAKE_SYSTEM_NAME}")
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/font_manager_empty.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/typeface_empty.cc
    ${CMAKE_CURRENT_LIST_DIR}/text/ports/typeface_empty.hpp
  )
endif()

# hardware backends
if(${SKITY_HW_RENDERER})
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/gpu/backend_cast.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_buffer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_device.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_device.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_context_impl.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_context_impl.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_render_pipeline.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_render_pipeline.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_render_target.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_sampler.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_sampler.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_shader_function.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_surface_impl.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_surface_impl.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/precompile_context.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_texture.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_texture.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/texture_impl.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/texture_impl.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/texture_manager.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/texture_manager.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_frame_data.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_line_encoder.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_line_encoder.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_renderer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_renderer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_tiler.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_tiler.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/coverage_aa_types.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_blur_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_blur_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_color_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_color_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_down_sampler_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_down_sampler_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_filters.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_filters.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_matrix_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_matrix_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_merge_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/filters/hw_merge_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_filter_layer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_filter_layer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_root_layer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_root_layer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_sub_layer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/layer/hw_sub_layer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/dst_read_strategy.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/dst_read_strategy.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_blend_plan.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_blend_plan.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_buffer_layout_map.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_buffer_layout_map.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_canvas.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_canvas.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_draw_pass.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_geometry_raster.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_geometry_raster.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_layer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_layer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_layer_state.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_layer_state.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_aa_outline.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_aa_outline.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_raster.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_raster.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_visitor.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_path_visitor.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_pipeline_key.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_pipeline_key.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_pipeline_lib.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_pipeline_lib.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_render_pass_builder.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_render_pass_builder.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_render_target_cache.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_resource_cache.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_stage_buffer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_stage_buffer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_static_buffer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/hw_static_buffer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/native_blend.hpp
  )

  # Dynamic shader
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_shader_module.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/gpu_shader_module.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/coverage/wgsl_coverage_aa_common.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_blur_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_blur_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_gradient_fragment.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_gradient_fragment.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_image_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_image_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_solid_color.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_solid_color.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_solid_vertex_color.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_solid_vertex_color.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_stencil_fragment.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_stencil_fragment.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_texture_fragment.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/fragment/wgsl_texture_fragment.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_clip_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_clip_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_coverage_aa_tile_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_coverage_aa_tile_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_filter_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_filter_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_path_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_path_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_rect_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_rect_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_rrect_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_rrect_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_tess_path_fill_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_tess_path_fill_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_tess_path_stroke_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_tess_path_stroke_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_text_geometry.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/geometry/wgsl_text_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_draw_step.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_draw_step.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_blurred_rrect_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_blurred_rrect_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_coverage_path_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_coverage_path_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_path_clip.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_path_clip.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_path_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_path_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_rect_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_rect_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_rrect_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_rrect_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_text_draw.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_dynamic_text_draw.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_wgsl_fragment.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_wgsl_geometry.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_wgsl_shader_writer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/hw_wgsl_shader_writer.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/clip_step.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/clip_step.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/color_step.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/color_step.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/stencil_step.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/step/stencil_step.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_filter.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_filter.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_programmable_blending.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_programmable_blending.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_utils.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/draw/wgx_utils.hpp
  )

  target_link_libraries(skity PRIVATE wgsl-cross)

  # OpenGL backends
  if(${SKITY_GL_BACKEND})

    target_include_directories(skity PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../third_party/glad/include)

    target_sources(
      skity
      PRIVATE
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gl_interface.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gl_interface.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_blit_pass_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_blit_pass_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_buffer_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_buffer_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_command_buffer_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_command_buffer_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_device_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_device_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_driver_info_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_driver_info_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_context_impl_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_context_impl_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_render_pass_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_render_pass_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_render_pipeline_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_render_pipeline_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_sampler_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_sampler_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_shader_function_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_shader_function_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_surface_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_surface_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_texture_gl.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/gl/gpu_texture_gl.hpp
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/gl/gl_root_layer.cc
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/gl/gl_root_layer.hpp
    )
  endif()

  # Metal backend
  if(${SKITY_MTL_BACKEND})
    target_sources(
      skity
      PRIVATE
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/formats_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/formats_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_blit_pass_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_blit_pass_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_buffer_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_buffer_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_command_buffer_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_command_buffer_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_context_impl_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_context_impl_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_device_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_device_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_render_pass_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_render_pass_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_render_pipeline_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_render_pipeline_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_sampler_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_sampler_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_shader_function_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_shader_function_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_surface_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_surface_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_texture_mtl.h
      ${CMAKE_CURRENT_LIST_DIR}/gpu/mtl/gpu_texture_mtl.mm
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/mtl/mtl_root_layer.h
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/mtl/mtl_root_layer.mm
    )

    target_link_libraries(skity PUBLIC
      "-framework Metal"
      "-framework Foundation"
    )
  endif()

  # Vulkan backend
  if(${SKITY_VK_BACKEND})
    target_sources(
      skity
      PRIVATE
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_blit_pass_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_blit_pass_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_buffer_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_buffer_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_command_buffer_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_command_buffer_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_device_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_device_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_presenter_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_presenter_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_context_impl_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_context_impl_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_native_window_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_semaphore_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_semaphore_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_render_pass_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_render_pass_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_render_pipeline_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_render_pipeline_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_sampler_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_sampler_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_shader_function_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_shader_function_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_surface_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_surface_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_texture_vk.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_texture_vk.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_external_texture_ahb.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_external_texture_ahb.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_debug_runtime_state.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_render_pass_cache.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_render_pass_cache.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_pending_submission.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_pending_submission.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_platform_extensions.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_platform_extensions.hpp
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_context_state.cc
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/vulkan_context_state.hpp
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/vk/vk_root_layer.cc
      ${CMAKE_CURRENT_LIST_DIR}/render/hw/vk/vk_root_layer.hpp
    )
  else()
    # Stub implementations so Vulkan symbols remain available when the backend
    # is disabled, preventing link errors and runtime SO loading failures.
    target_sources(
      skity
      PRIVATE
      ${CMAKE_CURRENT_LIST_DIR}/gpu/vk/gpu_context_vk_stub.cc
    )
  endif()
endif()

if(${SKITY_SW_RENDERER})
  target_sources(
    skity
    PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_a8_drawable.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_a8_drawable.hpp
      ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_canvas.cc
      ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_canvas.hpp
      ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_coverage_row_buffer.cc
      ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_coverage_row_buffer.hpp
      ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_edge.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_edge.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_glyph_atlas.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_glyph_atlas.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_raster.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_raster.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_raster_clip.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_raster_clip.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_render_target.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_render_target.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_span_brush.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_span_brush.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_stack_blur.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_stack_blur.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/sw/sw_subpixel.hpp
  )
endif()

if(EMSCRIPTEN)
  target_sources(skity PRIVATE
    # webgpu backend
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/format_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_blit_pass_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_blit_pass_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_buffer_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_buffer_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_command_buffer_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_command_buffer_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_context_impl_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_context_impl_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_device_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_device_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_render_pass_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_render_pass_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_render_pipeline_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_render_pipeline_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_sampler_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_sampler_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_shader_function_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_shader_function_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_shader_module_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_shader_module_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_surface_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_surface_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_texture_web.cc
    ${CMAKE_CURRENT_LIST_DIR}/gpu/web/gpu_texture_web.hpp
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/web/web_root_layer.cc
    ${CMAKE_CURRENT_LIST_DIR}/render/hw/web/web_root_layer.hpp
  )

  target_compile_options(skity PUBLIC "--use-port=emdawnwebgpu")
endif()
