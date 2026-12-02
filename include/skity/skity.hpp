// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef INCLUDE_SKITY_SKITY_HPP
#define INCLUDE_SKITY_SKITY_HPP

// all macros
#include <skity/macros.hpp>
// io
#include <skity/io/data.hpp>
#include <skity/io/logger.hpp>
#include <skity/io/pixmap.hpp>
// effect
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/path_effect.hpp>
#include <skity/effect/shader.hpp>
// geometry
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/point.hpp>
#include <skity/geometry/quaternion.hpp>
#include <skity/geometry/rect.hpp>
#include <skity/geometry/rrect.hpp>
#include <skity/geometry/stroke.hpp>
#include <skity/geometry/vector.hpp>
// graphic
#include <skity/graphic/alpha_type.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/blend_mode.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/color_type.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/graphic/path.hpp>
#include <skity/graphic/path_builder.hpp>
#include <skity/graphic/path_measure.hpp>
#include <skity/graphic/path_op.hpp>
#include <skity/graphic/sampling_options.hpp>
#include <skity/graphic/tile_mode.hpp>
// render
#include <skity/render/canvas.hpp>
// recorder
#include <skity/recorder/display_list.hpp>
#include <skity/recorder/display_list_storage_pool.hpp>
#include <skity/recorder/picture_recorder.hpp>
#include <skity/recorder/recording_canvas.hpp>
// text
#include <skity/text/font.hpp>
#include <skity/text/font_arguments.hpp>
#include <skity/text/font_descriptor.hpp>
#include <skity/text/font_manager.hpp>
#include <skity/text/font_metrics.hpp>
#include <skity/text/font_style.hpp>
#include <skity/text/text_blob.hpp>
#include <skity/text/text_run.hpp>
#include <skity/text/typeface.hpp>
#include <skity/text/utf.hpp>

#endif  // INCLUDE_SKITY_SKITY_HPP
