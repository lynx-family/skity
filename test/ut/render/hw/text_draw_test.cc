// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <memory>
#include <skity/effect/shader.hpp>
#include <skity/graphic/image.hpp>
#include <skity/io/pixmap.hpp>
#include <skity/render/canvas.hpp>
#include <skity/render/precompile_context.hpp>
#include <skity/text/text_blob.hpp>
#include <type_traits>
#include <utility>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/hw/draw/hw_dynamic_text_draw.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "src/render/hw/hw_static_buffer.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "src/render/text/glyph_run.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"
#include "test/ut/text/emoji_test_glyph.hpp"
#include "test/ut/text/glyph_test_typeface.hpp"
#include "test/ut/text/recording_glyph_draw_target.hpp"

namespace skity::test {

TEST(HWTextDrawTest, GeometryBorrowsResources) {
  static_assert(
      std::is_constructible_v<WGSLTextGeometry, const TextGeometryData&>);
  static_assert(!std::is_constructible_v<WGSLTextGeometry, TextGeometryData&&>);
  static_assert(
      !std::is_constructible_v<WGSLTextGeometry, const TextGeometryData&&>);

  auto texture = std::make_shared<FakeGPUTexture>(GPUTextureDescriptor{});
  auto sampler = std::make_shared<FakeSampler>(GPUSamplerDescriptor{});
  TextGeometryData data;
  data.textures[0] = texture;
  data.sampler = sampler;
  WGSLTextGeometry geometry(data);

  // Geometry borrows the resource holders without copying or moving them.
  EXPECT_EQ(data.textures[0], texture);
  EXPECT_EQ(data.sampler, sampler);
  EXPECT_EQ(texture.use_count(), 2);
  EXPECT_EQ(sampler.use_count(), 2);
}

TEST(HWTextDrawTest, FillAndStrokeMergePreservingInstanceColors) {
  auto typeface = Typeface::MakeFromFile(SKITY_FONT_DIR
                                         "fonts/resources/Roboto-Regular.ttf");
  ASSERT_NE(typeface, nullptr);
  const GlyphID glyph = typeface->UnicharToGlyph('O');
  ASSERT_NE(glyph, 0);
  const float position = 0.f;
  for (auto style :
       {Paint::kStrokeAndFill_Style, Paint::kStrokeThenFill_Style}) {
    SCOPED_TRACE(static_cast<int>(style));
    FakeGPUContext context;
    ASSERT_TRUE(context.Init());
    ArenaAllocator arena;
    Paint paint;
    paint.SetStyle(style);
    paint.SetStrokeWidth(2.f);
    paint.SetFillColor(1.f, 0.f, 0.f, 0.5f);
    paint.SetStrokeColor(0.f, 0.f, 1.f, 0.75f);
    const Font font(typeface, 20.f);
    auto runs = GlyphRunBuilder::Build(
        {1, &glyph, Point{0.f, 0.f, 0.f, 1.f}, &position, &position, font},
        paint, {*context.GetAtlasManager(), arena, 1.f, Matrix{}});
    ASSERT_EQ(runs.size(), 2u);
    auto* first =
        RecordAtlasGlyphRun(*runs[0], {arena, Matrix{}, Matrix{}, false}).draw;
    auto* second =
        RecordAtlasGlyphRun(*runs[1], {arena, Matrix{}, Matrix{}, false}).draw;
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    first->SetScissorBox(Rect::MakeWH(32.f, 32.f));
    second->SetScissorBox(Rect::MakeWH(32.f, 32.f));
    auto plan = ResolveHWBlendPlan(BlendMode::kSrcOver, true, false,
                                   context.device()->GetCaps(), true);
    ASSERT_TRUE(plan.has_value());
    first->SetBlendPlan(*plan);
    second->SetBlendPlan(*plan);
    ASSERT_TRUE(first->MergeIfPossible(second));

    HWStageBuffer stage_buffer(context.device());
    HWStaticBuffer static_buffer(context.device());
    HWDrawContext draw_context{};
    draw_context.arena_allocator = &arena;
    draw_context.gpuContext = &context;
    draw_context.pipelineLib = context.GetPipelineLib();
    draw_context.stageBuffer = &stage_buffer;
    draw_context.static_buffer = &static_buffer;
    first->SetClipDepth(0);
    auto state = first->Prepare(&draw_context);
    first->GenerateCommand(&draw_context, state);
    std::vector<uint32_t> instance_counts;
    FakeRenderPass pass(GPURenderPassDescriptor{}, instance_counts);
    first->Draw(&pass, nullptr);
    ASSERT_EQ(pass.GetCommands().size(), 1u);
    const auto* command = pass.GetCommands().front();
    ASSERT_EQ(command->instance_count, 2u);
    EXPECT_EQ(command->pipeline->GetDescriptor().fragment_function->GetLabel(),
              "FS_SolidVertexColor_TextA8SinglePage");
    ASSERT_EQ(command->texture_bindings.size(), 4u);
    for (const auto& binding : command->texture_bindings) {
      EXPECT_EQ(binding.texture, command->texture_bindings.front().texture);
    }
    const auto& layout = command->pipeline->GetDescriptor().buffers->at(1);
    // The last instance attribute is color; merging must preserve both the
    // original draw order and each run's independently selected paint color.
    for (size_t i = 0; i < 2; ++i) {
      const auto* color = stage_buffer.ToInstance<Color4f>(
          command->instance_buffer.offset + i * layout.array_stride +
          layout.attributes.back().offset);
      const bool stroke =
          style == Paint::kStrokeThenFill_Style ? i == 0 : i == 1;
      EXPECT_EQ(*color, stroke ? paint.GetStrokeColor() : paint.GetFillColor());
    }
  }
}

TEST(HWTextDrawTest, RemapsSlotZeroOnlyForSinglePageAfterMerging) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto batch_for = [&](uint32_t page) {
    AtlasGlyphBatchBuilder builder(atlas);
    GlyphRegion region;
    region.index_in_group = page * atlas.GetConfig().max_num_bitmap_per_texture;
    region.loc = {1, 1, 8, 8};
    builder.Append(region, GlyphFormat::A8, Rect::MakeWH(8, 8));
    auto batches = builder.TakeBatches();
    return std::move(batches.at(0));
  };

  ArenaAllocator arena;
  HWStageBuffer stage(gpu.device());
  HWStaticBuffer statics(gpu.device());
  HWDrawContext ctx{};
  ctx.arena_allocator = &arena;
  ctx.gpuContext = &gpu;
  ctx.pipelineLib = gpu.GetPipelineLib();
  ctx.stageBuffer = &stage;
  ctx.static_buffer = &statics;
  ctx.total_clip_depth = 3;
  TextGeometryData::BatchedTexture textures{};
  GPUTextureDescriptor desc{};
  desc.width = desc.height = atlas.GetConfig().max_texture_size;
  for (auto& texture : textures) {
    texture = gpu.device()->CreateTexture(desc);
  }
  auto sampler = gpu.device()->CreateSampler(GPUSamplerDescriptor{});
  Paint paint;
  auto check = [&](uint32_t first, uint32_t second, bool direct,
                   const std::vector<uint32_t>& expected_pages) {
    SCOPED_TRACE(::testing::Message()
                 << first << "/" << second << " direct=" << direct);
    auto* draw = arena.Make<HWDynamicTextDraw>(
        Matrix{}, Matrix{}, batch_for(first), paint, textures, sampler,
        TextAtlasEffect::kA8Coverage, false);
    const auto incoming = batch_for(second);
    if (direct) {
      draw->SetDirectAppendEnabled(true);
      AtlasGlyphDrawParams params{};
      ASSERT_TRUE(
          draw->TryAppendDirect({params, incoming, paint, textures, sampler}));
    } else {
      HWDynamicTextDraw other(Matrix{}, Matrix{}, incoming, paint, textures,
                              sampler, TextAtlasEffect::kA8Coverage, false);
      ASSERT_TRUE(draw->MergeIfPossible(&other));
    }
    draw->SetScissorBox(Rect::MakeWH(32, 32));
    draw->SetClipDepth(1);
    const auto state = draw->Prepare(&ctx);
    draw->GenerateCommand(&ctx, state);
    std::vector<uint32_t> counts;
    FakeRenderPass pass(GPURenderPassDescriptor{}, counts);
    draw->Draw(&pass, nullptr);
    ASSERT_EQ(pass.GetCommands().size(), 1u);
    const auto* cmd = pass.GetCommands().front();
    EXPECT_EQ(cmd->instance_count, 2u);
    EXPECT_EQ(cmd->sampler_bindings.size(), 1u);
    ASSERT_EQ(cmd->uniform_bindings.size(), 1u);
    const auto& binding = cmd->uniform_bindings.front();
    ASSERT_EQ(binding.name, "common_slot");
    const auto* entry = cmd->pipeline->GetBindingGroup(0)->GetEntry(0);
    auto* common =
        static_cast<wgx::StructDefinition*>(entry->type_definition.get());
    const auto* extra = stage.ToInstance<Vec4>(
        binding.buffer.offset + common->GetMember("extraInfo")->offset);
    const auto& atlas_desc = textures[expected_pages[0]]->GetDescriptor();
    EXPECT_FLOAT_EQ(extra->x, 0.25f);
    EXPECT_FLOAT_EQ(extra->z, 1.f / atlas_desc.width);
    EXPECT_FLOAT_EQ(extra->w, 1.f / atlas_desc.height);
    ASSERT_EQ(cmd->texture_bindings.size(), expected_pages.size());
    uint32_t slot = 0;
    for (const auto& binding : cmd->texture_bindings) {
      EXPECT_EQ(binding.group, 3u);
      EXPECT_EQ(binding.binding, slot + 1);
      EXPECT_EQ(binding.texture, textures[expected_pages[slot]]);
      ++slot;
    }
  };
  for (bool direct : {true, false}) {
    check(0, 0, direct, {0, 1, 2, 3});
    check(1, 1, direct, {1, 1, 2, 3});
    check(3, 0, direct, {0, 1, 2, 3});
    check(2, 2, direct, {2, 1, 2, 3});
    check(3, 3, direct, {3, 1, 2, 3});
  }
  // The four-way shader still needs valid bindings for unallocated slots.
  textures[2].reset();
  textures[3].reset();
  check(1, 1, true, {1, 1, 1, 1});
  check(0, 1, true, {0, 1, 1, 1});
  check(1, 0, false, {0, 1, 1, 1});
  // Make the remapped page distinguishable from page zero and from its
  // transpose.
  desc.width = 512;
  desc.height = 256;
  textures[1] = gpu.device()->CreateTexture(desc);
  check(1, 1, false, {1, 1, 1, 1});
  EXPECT_EQ(gpu.device()->shader_function_count(), 3u);
  EXPECT_EQ(gpu.device()->render_pipeline_count(), 2u);
}

TEST(HWTextDrawTest, AdjacentRunsShareOneSourceSpaceReferencePerColorSpan) {
  AtlasGlyphBatch batch{0, GlyphFormat::A8, {}};
  batch.used_texture_mask = 1;
  batch.quads.assign(
      16, GlyphRect{Vec4{0.f, 0.f, 8.f, 8.f}, Vec2{}, Vec2{1.f, 1.f}});
  TextGeometryData::BatchedTexture textures{};
  textures[0] = std::make_shared<FakeGPUTexture>(GPUTextureDescriptor{});
  std::shared_ptr<GPUSampler> sampler =
      std::make_shared<FakeSampler>(GPUSamplerDescriptor{});
  HWDynamicTextDraw draw(Matrix{}, Matrix{}, batch, Paint{}, textures, sampler,
                         TextAtlasEffect::kA8Coverage, false);
  draw.SetDirectAppendEnabled(true);

  // Use a private space so only this test holds references to it.
  auto space = std::make_shared<const ColorSpace>(*ColorSpace::DisplayP3());
  Paint paint;
  paint.SetColor4f(Colors::kRed, space);
  const auto owners = space.use_count();
  AtlasGlyphDrawParams params{};
  const DirectGlyphDraw incoming{params, batch, paint, textures, sampler};
  ASSERT_TRUE(draw.TryAppendDirect(incoming));
  ASSERT_TRUE(draw.TryAppendDirect(incoming));
  {
    HWDynamicTextDraw other(Matrix{}, Matrix{}, batch, paint, textures, sampler,
                            TextAtlasEffect::kA8Coverage, false);
    ASSERT_TRUE(draw.MergeIfPossible(&other));
  }
  EXPECT_EQ(space.use_count(), owners + 1);

  paint.SetAlphaF(0.5f);
  ASSERT_TRUE(draw.TryAppendDirect(incoming));
  paint.SetAlphaF(1.f);
  ASSERT_TRUE(draw.TryAppendDirect(incoming));
  EXPECT_EQ(space.use_count(), owners + 3);
}

static void CheckMergedColors(bool direct,
                              const std::shared_ptr<const ColorSpace>& target) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  ArenaAllocator arena;
  TextGeometryData::BatchedTexture textures{};
  GPUTextureDescriptor desc{};
  desc.width = desc.height = 32;
  textures[0] = gpu.device()->CreateTexture(desc);
  auto sampler = gpu.device()->CreateSampler(GPUSamplerDescriptor{});
  auto plan = ResolveHWBlendPlan(BlendMode::kSrcOver, true, false,
                                 gpu.device()->GetCaps(), true);
  ASSERT_TRUE(plan);
  AtlasGlyphBatch batch{0, GlyphFormat::A8, {}};
  batch.used_texture_mask = 1;
  batch.quads = {{Vec4{0.f, 0.f, 8.f, 8.f}, Vec2{0.f, 0.f}, Vec2{1.f, 1.f}},
                 {Vec4{9.f, 0.f, 17.f, 8.f}, Vec2{2.f, 3.f}, Vec2{4.f, 5.f}}};
  auto make_draw = [&](const Paint& paint, float x) {
    auto* draw = arena.Make<HWDynamicTextDraw>(
        Matrix{}, Matrix::Translate(x, 0.f), batch, paint, textures, sampler,
        TextAtlasEffect::kA8Coverage, false);
    draw->SetScissorBox(Rect::MakeWH(32.f, 32.f));
    draw->SetClipDepth(0);
    draw->SetBlendPlan(*plan);
    return draw;
  };
  Paint paints[2];
  const Color4f color{0.8f, 0.3f, 0.5f, 0.7f};
  paints[0].SetColor4f(color, ColorSpace::DisplayP3());
  paints[1].SetColor4f(color, ColorSpace::SRGB());
  auto* draw = make_draw(paints[0], 1.f);
  if (direct) {
    AtlasGlyphDrawParams params{};
    params.quad_transform = Matrix::Translate(12.f, 0.f);
    const DirectGlyphDraw incoming{params, batch, paints[1], textures, sampler};
    EXPECT_FALSE(draw->TryAppendDirect(incoming));
    draw->SetDirectAppendEnabled(true);
    textures[1] = gpu.device()->CreateTexture(desc);
    EXPECT_FALSE(draw->TryAppendDirect(incoming));
    textures[1].reset();
    auto saved = sampler;
    sampler = std::make_shared<FakeSampler>(GPUSamplerDescriptor{});
    EXPECT_FALSE(draw->TryAppendDirect(incoming));
    sampler = saved;
    params.draw_transform = Matrix::Scale(1.5f, 1.f);
    EXPECT_FALSE(draw->TryAppendDirect(incoming));
    params.draw_transform = Matrix{};
    ASSERT_TRUE(draw->TryAppendDirect(incoming));
    params.quad_transform = Matrix{};
    ASSERT_TRUE(draw->TryAppendDirect(incoming));
  } else {
    ASSERT_TRUE(draw->MergeIfPossible(make_draw(paints[1], 12.f)));
    ASSERT_TRUE(draw->MergeIfPossible(make_draw(paints[1], 0.f)));
  }
  batch.quads.clear();

  HWStageBuffer stage(gpu.device());
  HWStaticBuffer statics(gpu.device());
  HWDrawContext ctx{};
  ctx.arena_allocator = &arena;
  ctx.gpuContext = &gpu;
  ctx.pipelineLib = gpu.GetPipelineLib();
  ctx.stageBuffer = &stage;
  ctx.static_buffer = &statics;
  auto state = draw->Prepare(&ctx);
  ctx.target_space = target;
  draw->GenerateCommand(&ctx, state);
  std::vector<uint32_t> counts;
  FakeRenderPass pass(GPURenderPassDescriptor{}, counts);
  draw->Draw(&pass, nullptr);
  ASSERT_EQ(pass.GetCommands().size(), 1u);
  const auto* cmd = pass.GetCommands().front();
  ASSERT_EQ(cmd->instance_count, 6u);
  const auto& layout = cmd->pipeline->GetDescriptor().buffers->at(1);
  const float expected_x[] = {1.f, 10.f, 12.f, 21.f, 0.f, 9.f};
  for (size_t i = 0; i < cmd->instance_count; ++i) {
    const size_t offset = cmd->instance_buffer.offset + i * layout.array_stride;
    EXPECT_EQ(
        *stage.ToInstance<Color4f>(offset + layout.attributes.back().offset),
        paints[i < 2 ? 0 : 1].GetColor4f(ctx.target_space));
    EXPECT_FLOAT_EQ(stage.ToInstance<Vec4>(offset)->x, expected_x[i]);
    EXPECT_EQ(*stage.ToInstance<Vec4>(offset + layout.attributes[1].offset),
              i % 2 ? Vec4(2.f, 3.f, 4.f, 5.f) : Vec4(0.f, 0.f, 1.f, 1.f));
  }
}

TEST(HWTextDrawTest, MergedGlyphsResolveEachSourceSpaceAtSubmission) {
  CheckMergedColors(false, ColorSpace::SRGBLinear());
  CheckMergedColors(false, ColorSpace::DisplayP3());
}

TEST(HWTextDrawTest, DirectAppendChecksBindingsBeforeWritingInstances) {
  CheckMergedColors(true, ColorSpace::SRGBLinear());
  CheckMergedColors(true, ColorSpace::DisplayP3());
}

TEST(HWTextDrawTest, DirectAppendHonorsMergingClipsAndDrawOrder) {
  Font font(std::make_shared<GlyphTestTypeface>(std::vector<TestGlyphSpec>(2)),
            20);
  auto blob = std::make_shared<TextBlob>(
      std::vector<TextRun>{TextRun(font, {0, 1}, {0, 18}, {0, 0})});
  Paint paint;
  paint.SetAntiAlias(true);
  paint.SetAlphaF(.5f);

  enum Case {
    kDisabled,
    kAdjacent,
    kScissor,
    kClip,
    kDisjoint,
    kOverlap,
    kLayer
  };
  for (auto test :
       {kDisabled, kAdjacent, kScissor, kClip, kDisjoint, kOverlap, kLayer}) {
    SCOPED_TRACE(test);
    FakeGPUContext context;
    ASSERT_TRUE(context.Init());
    context.SetEnableMergingDrawCall(test != kDisabled);
    GPUSurfaceDescriptor desc{};
    desc.width = desc.height = 200;
    auto surface = context.CreateSurface(&desc);
    ASSERT_TRUE(surface);
    for (int frame = 0; frame < 3; ++frame) {
      auto* canvas = surface->LockCanvas();
      if (test == kLayer) {
        canvas->SaveLayer(Rect::MakeWH(128, 128), paint);
      }
      canvas->DrawTextBlob(blob, 30, 60, paint);
      if (test == kScissor) {
        canvas->ClipRect(Rect::MakeWH(100, 100));
      } else if (test == kClip) {
        Path path;
        path.AddCircle(42, 55, 35);
        canvas->ClipPath(path);
      } else if (test == kDisjoint || test == kOverlap) {
        canvas->DrawRect(test == kDisjoint ? Rect::MakeXYWH(150, 150, 10, 10)
                                           : Rect::MakeWH(100, 100),
                         paint);
      }
      canvas->DrawTextBlob(blob, 30, 60, paint);
      if (test == kLayer) {
        canvas->Restore();
      }
      canvas->Flush();
      surface->Flush();
      const auto counts = context.device()->last_instance_counts();
      if (test == kAdjacent) {
        EXPECT_EQ(counts, std::vector<uint32_t>{4});
      } else if (test == kLayer) {
        // The sublayer may batch both runs, but must not cache root quads.
        ASSERT_GE(counts.size(), 2u);
        EXPECT_EQ(counts.front(), 4u);
        EXPECT_EQ(context.GetAtlasManager()->GetPreparedTextCache().BytesUsed(),
                  0u);
      } else if (test == kDisabled || test == kScissor) {
        EXPECT_EQ(counts, (std::vector<uint32_t>{2, 2}));
      } else if (test == kDisjoint) {
        ASSERT_FALSE(counts.empty());
        EXPECT_EQ(counts.front(), 4u);
      } else if (test == kOverlap || test == kClip) {
        ASSERT_GE(counts.size(), 3u);
        EXPECT_EQ(counts.front(), 2u);
        EXPECT_EQ(counts.back(), 2u);
      }
    }
  }
}

TEST(HWTextDrawTest, BlendRoutesKeepRunsWholeAndProtectDrawBoundaries) {
  struct TestCase {
    bool texture_copy;
    bool native_blend;
    bool coherent;
  };
  const TestCase cases[] = {{true, false, false},
                            {true, true, false},
                            {true, true, true},
                            {false, false, false}};
  struct DrawCase {
    bool second_draw;
    float offset_x;
  };
  const DrawCase draw_cases[] = {{false, 0.f}, {true, 0.f}, {true, 64.f}};
  for (bool emoji : {false, true}) {
    auto typeface = Typeface::MakeFromFile(
        emoji ? kTestEmoji.font_path
              : SKITY_FONT_DIR "fonts/resources/Roboto-Regular.ttf");
    ASSERT_NE(typeface, nullptr);
    const GlyphID glyph =
        typeface->UnicharToGlyph(emoji ? kTestEmoji.codepoint : 'O');
    ASSERT_NE(glyph, 0);
    std::vector<TextRun> runs;
    // Internal overlap is intentionally not split. FakeGPU only checks draw
    // structure and pipeline selection, not pixels on restricted blend routes.
    runs.emplace_back(Font(typeface, 20.f), std::vector<GlyphID>{glyph, glyph},
                      std::vector<float>{0.f, 0.f},
                      std::vector<float>{0.f, 0.f});
    TextBlob blob(std::move(runs));
    for (const auto& test : cases) {
      for (const auto& draw_case : draw_cases) {
        SCOPED_TRACE(::testing::Message()
                     << "emoji=" << emoji << " copy=" << test.texture_copy
                     << " native=" << test.native_blend
                     << " coherent=" << test.coherent
                     << " second_draw=" << draw_case.second_draw
                     << " offset=" << draw_case.offset_x);
        FakeGPUContext context;
        ASSERT_TRUE(context.Init());
        context.SetEnableMergingDrawCall(true);
        auto* device = context.device();
        auto caps = std::make_unique<GPUCaps>();
        caps->supports_native_advanced_blend = test.native_blend;
        caps->supports_native_advanced_blend_coherent = test.coherent;
        caps->native_blend_shader_variant = test.native_blend;
        device->InitCaps(std::move(caps));

        Paint paint;
        paint.SetBlendMode(BlendMode::kOverlay);
        paint.SetAlphaF(0.5f);
        context.CreatePrecompileContext(PrecompileColorType::kRGBA, false)
            ->PrecompileDraw(emoji ? PrecompileDrawType::kDrawEmojiText
                                   : PrecompileDrawType::kDrawText,
                             paint);
        const auto pipeline_count = device->render_pipeline_count();
        // Layer-specific no-copy fallbacks are created on demand, not
        // prewarmed.
        device->set_disallow_shader_pipeline_creation(test.texture_copy);
        GPUSurfaceDescriptor desc{};
        desc.width = 160;
        desc.height = 64;
        desc.sample_count = 1;
        auto surface = context.CreateSurface(&desc);
        static_cast<FakeGPUSurface*>(surface.get())
            ->SetSupportsTextureCopyDstRead(test.texture_copy);
        auto* canvas = surface->LockCanvas(true);
        canvas->DrawTextBlob(&blob, 8.f, 32.f, paint);
        if (draw_case.second_draw) {
          canvas->DrawTextBlob(&blob, 8.f + draw_case.offset_x, 32.f, paint);
        }
        canvas->Flush();
        surface->Flush();

        const bool needs_copy =
            test.texture_copy && !(emoji && test.native_blend);
        const bool non_coherent_native =
            emoji && test.native_blend && !test.coherent;
        const bool separate =
            needs_copy || (non_coherent_native && draw_case.offset_x == 0.f);
        EXPECT_EQ(device->last_instance_counts(),
                  !draw_case.second_draw ? (std::vector<uint32_t>{2u})
                  : separate             ? (std::vector<uint32_t>{2u, 2u})
                                         : (std::vector<uint32_t>{4u}));
        EXPECT_EQ(device->last_render_pass_count(),
                  needs_copy ? (draw_case.second_draw ? 3u : 2u) : 1u);
        EXPECT_EQ(device->render_pipeline_count() - pipeline_count,
                  test.texture_copy ? 0u : 1u);
        EXPECT_EQ(device->disallowed_shader_function_count(), 0u);
        EXPECT_EQ(device->disallowed_render_pipeline_count(), 0u);
        EXPECT_EQ(device->disallowed_clone_pipeline_count(), 0u);
      }
    }
  }
}

TEST(HWTextDrawTest, SnapshotsShaderLocalMatrix) {
  const Matrix matrices[] = {
      Matrix::Translate(3.f, 5.f) * Matrix::Scale(2.f, 4.f),
      Matrix::Translate(7.f, 11.f) * Matrix::Scale(4.f, 2.f)};
  for (bool image_shader : {false, true}) {
    for (auto effect :
         {TextAtlasEffect::kA8Coverage, TextAtlasEffect::kSDFCoverage}) {
      SCOPED_TRACE(::testing::Message()
                   << "image=" << image_shader
                   << " effect=" << static_cast<int>(effect));
      FakeGPUContext context;
      ASSERT_TRUE(context.Init());
      ArenaAllocator arena;
      Paint paint;
      if (image_shader) {
        auto pixmap = std::make_shared<Pixmap>(
            1, 1, AlphaType::kPremul_AlphaType, ColorType::kRGBA);
        paint.SetShader(Shader::MakeShader(Image::MakeImage(std::move(pixmap)),
                                           SamplingOptions{}, TileMode::kDecal,
                                           TileMode::kDecal, Matrix{}));
      } else {
        Point points[] = {{0.f, 0.f, 0.f, 1.f}, {16.f, 16.f, 0.f, 1.f}};
        Vec4 colors[] = {Colors::kRed, Colors::kBlue};
        paint.SetShader(Shader::MakeLinear(points, colors, nullptr, 2));
      }
      TextGeometryData::BatchedTexture textures{};
      GPUTextureDescriptor texture_desc{};
      texture_desc.width = texture_desc.height = 32;
      textures[0] = context.device()->CreateTexture(texture_desc);
      auto sampler = context.device()->CreateSampler(GPUSamplerDescriptor{});
      auto plan = ResolveHWBlendPlan(BlendMode::kSrcOver, true, false,
                                     context.device()->GetCaps(), true);
      ASSERT_TRUE(plan.has_value());
      std::vector<HWDynamicTextDraw*> draws;
      for (const auto& matrix : matrices) {
        paint.GetShader()->SetLocalMatrix(matrix);
        AtlasGlyphBatch batch{0, GlyphFormat::A8, {}};
        batch.used_texture_mask = 1;
        batch.quads.emplace_back(Vec4{0.f, 0.f, 16.f, 16.f}, Vec2{0.f, 0.f},
                                 Vec2{16.f, 16.f});
        auto* draw = arena.Make<HWDynamicTextDraw>(Matrix{}, Matrix{}, batch,
                                                   paint, textures, sampler,
                                                   effect, false, Matrix{});
        draw->SetScissorBox(Rect::MakeWH(32.f, 32.f));
        draw->SetClipDepth(0);
        draw->SetBlendPlan(*plan);
        draws.push_back(draw);
      }
      // Both draws are recorded before preparation, just as before Flush.
      paint.GetShader()->SetLocalMatrix(Matrix::Translate(99.f, 101.f));
      HWStageBuffer stage_buffer(context.device());
      HWStaticBuffer static_buffer(context.device());
      HWDrawContext draw_context{};
      draw_context.arena_allocator = &arena;
      draw_context.gpuContext = &context;
      draw_context.pipelineLib = context.GetPipelineLib();
      draw_context.stageBuffer = &stage_buffer;
      draw_context.static_buffer = &static_buffer;
      std::vector<uint32_t> instance_counts;
      FakeRenderPass pass(GPURenderPassDescriptor{}, instance_counts);
      for (auto* draw : draws) {
        auto state = draw->Prepare(&draw_context);
        draw->GenerateCommand(&draw_context, state);
        draw->Draw(&pass, nullptr);
      }
      ASSERT_EQ(pass.GetCommands().size(), 2u);
      // Matrix values must not introduce another shader/pipeline variant.
      EXPECT_EQ(pass.GetCommands()[0]->pipeline,
                pass.GetCommands()[1]->pipeline);
      for (size_t i = 0; i < draws.size(); ++i) {
        const auto* command = pass.GetCommands()[i];
        const auto* atlas_group = command->pipeline->GetBindingGroup(3);
        ASSERT_NE(atlas_group, nullptr);
        ASSERT_EQ(atlas_group->entries.size(), 6u);
        ASSERT_NE(atlas_group->GetEntry(5), nullptr);
        EXPECT_EQ(atlas_group->GetEntry(5)->name, "uTextLayerToLocal");
        const UniformBinding* matrix_binding = nullptr;
        for (const auto& binding : command->uniform_bindings) {
          if (binding.group == 0 && binding.binding == 1) {
            matrix_binding = &binding;
            break;
          }
        }
        ASSERT_NE(matrix_binding, nullptr);
        size_t offset = matrix_binding->buffer.offset;
        if (image_shader) {
          const auto* entry =
              command->pipeline->GetBindingGroup(0)->GetEntry(1);
          auto* info =
              static_cast<wgx::StructDefinition*>(entry->type_definition.get());
          offset += info->GetMember("inv_matrix")->offset;
        }
        Matrix expected;
        ASSERT_TRUE(matrices[i].Invert(&expected));
        EXPECT_EQ(*stage_buffer.ToInstance<Matrix>(offset), expected);
      }
    }
  }
}

}  // namespace skity::test
