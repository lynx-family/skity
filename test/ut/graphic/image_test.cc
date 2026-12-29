// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <memory>
#include <skity/graphic/image.hpp>
#include <skity/io/pixmap.hpp>
#include <type_traits>
#include <utility>
#include <vector>

#include "src/gpu/gpu_texture.hpp"

using namespace skity;

namespace {

// A GetPromiseTexture2 callback that never actually produces a texture. This
// keeps MakePromiseTextureImage2IsLazy fully GPU-free: no Texture or
// GPUContext is ever constructed there.
std::shared_ptr<Texture> NullPromiseTexture(PromiseTextureContext,
                                            GPUContext*) {
  return nullptr;
}

void NoopReleaseCallback(ReleaseUserData) {}

// Minimal GPUTexture that never touches a GPU. The release tests need a real
// one so that the callback hand-off and the GPUTexture destructor path are
// both exercised.
class StubGPUTexture : public GPUTexture {
 public:
  StubGPUTexture() : GPUTexture(MakeDescriptor()) {}

  size_t GetBytes() const override { return 0; }

  void UploadData(uint32_t, uint32_t, uint32_t, uint32_t, void*) override {}

 private:
  static GPUTextureDescriptor MakeDescriptor() {
    GPUTextureDescriptor desc;
    desc.width = 1;
    desc.height = 1;
    desc.format = GPUTextureFormat::kRGBA8Unorm;
    desc.usage =
        static_cast<GPUTextureUsageMask>(GPUTextureUsage::kTextureBinding);
    desc.storage_mode = GPUTextureStorageMode::kPrivate;
    return desc;
  }
};

// Texture the getter hands to the image. One without a GPU texture stands for
// a promise that resolved to nothing usable, which the image treats as a
// failure.
class StubTexture : public Texture {
 public:
  explicit StubTexture(std::shared_ptr<GPUTexture> gpu_texture)
      : gpu_texture_(std::move(gpu_texture)) {}

  size_t Width() override { return 1; }

  size_t Height() override { return 1; }

  AlphaType GetAlphaType() override { return AlphaType::kPremul_AlphaType; }

  TextureFormat GetFormat() const override { return TextureFormat::kRGBA; }

  size_t GetTextureSize() override { return 0; }

  void DeferredUploadImage(std::shared_ptr<Pixmap>) override {}

  void UploadImage(std::shared_ptr<Pixmap>) override {}

  std::shared_ptr<GPUTexture> GetGPUTexture() override { return gpu_texture_; }

 private:
  std::shared_ptr<GPUTexture> gpu_texture_;
};

// Drives the getter and counts release callbacks. The same pointer serves as
// the promise context and as the release user data.
struct PromiseState {
  // Textures the getter hands out, one per call and as-is, so a null entry
  // is an attempt that fails. Once empty every attempt fails.
  std::vector<std::shared_ptr<Texture>> textures;
  int get_calls = 0;
  int release_calls = 0;
};

std::shared_ptr<Texture> PopPromiseTexture(PromiseTextureContext context) {
  auto* state = static_cast<PromiseState*>(context);
  state->get_calls++;
  if (state->textures.empty()) {
    return nullptr;
  }
  auto texture = state->textures.front();
  state->textures.erase(state->textures.begin());
  return texture;
}

std::shared_ptr<Texture> PopPromiseTexture2(PromiseTextureContext context,
                                            GPUContext*) {
  return PopPromiseTexture(context);
}

void CountRelease(ReleaseUserData user_data) {
  static_cast<PromiseState*>(user_data)->release_calls++;
}

// Both promise factories build the same image type, so they share the
// destructor under test; they only differ in how the promise is resolved.
enum class PromiseApi { kV1, kV2 };

const char* PromiseApiName(PromiseApi api) {
  return api == PromiseApi::kV1 ? "MakePromiseTextureImage"
                                : "MakePromiseTextureImage2";
}

std::shared_ptr<PromiseTextureImage> MakePromiseImage(PromiseApi api,
                                                      ReleaseCallback release,
                                                      PromiseState* state) {
  if (api == PromiseApi::kV1) {
    return Image::MakePromiseTextureImage(TextureFormat::kRGBA, 1, 1,
                                          AlphaType::kPremul_AlphaType,
                                          &PopPromiseTexture, release, state);
  }
  return Image::MakePromiseTextureImage2(TextureFormat::kRGBA, 1, 1,
                                         AlphaType::kPremul_AlphaType,
                                         &PopPromiseTexture2, release, state);
}

// Resolves the image the way its own API does: GetTexture() for v1 and
// GetTextureByContext() for v2. Returns the texture it resolved to, if any.
std::shared_ptr<Texture> ResolvePromiseImage(PromiseApi api,
                                             PromiseTextureImage* image) {
  if (api == PromiseApi::kV1) {
    const std::shared_ptr<Texture>* texture = image->GetTexture();
    return texture ? *texture : nullptr;
  }
  return image->GetTextureByContext(nullptr);
}

std::shared_ptr<Texture> MakeResolvableTexture() {
  return std::make_shared<StubTexture>(std::make_shared<StubGPUTexture>());
}

}  // namespace

TEST(ImageTest, MakeImageFromCpuPixmap) {
  auto pixmap = std::make_shared<Pixmap>(100, 200);

  auto image = Image::MakeImage(pixmap);

  ASSERT_NE(image, nullptr);
  EXPECT_FALSE(image->IsTextureBackend());
  EXPECT_EQ(image->GetTexture(), nullptr);

  auto image_pixmap = image->GetPixmap();
  ASSERT_NE(image_pixmap, nullptr);
  ASSERT_NE(*image_pixmap, nullptr);
  EXPECT_EQ((*image_pixmap)->Width(), pixmap->Width());
  EXPECT_EQ((*image_pixmap)->Height(), pixmap->Height());

  EXPECT_EQ(image->Width(), pixmap->Width());
  EXPECT_EQ(image->Height(), pixmap->Height());
  EXPECT_EQ(image->GetAlphaType(), pixmap->GetAlphaType());
  EXPECT_EQ(image->GetImageType(), ImageType::kPixmap);
  EXPECT_FALSE(image->IsLazy());
}

TEST(ImageTest, MakeDeferredTextureImage) {
  auto image = Image::MakeDeferredTextureImage(TextureFormat::kRGBA, 64, 128,
                                               AlphaType::kPremul_AlphaType);

  ASSERT_NE(image, nullptr);
  EXPECT_TRUE(image->IsTextureBackend());
  EXPECT_EQ(image->GetPixmap(), nullptr);
  // No texture has been set yet, so GetTexture() must report null.
  EXPECT_EQ(image->GetTexture(), nullptr);

  EXPECT_EQ(image->Width(), 64u);
  EXPECT_EQ(image->Height(), 128u);
  EXPECT_EQ(image->GetAlphaType(), AlphaType::kPremul_AlphaType);
  EXPECT_EQ(image->GetFormat(), TextureFormat::kRGBA);
  EXPECT_EQ(image->GetImageType(), ImageType::kDeferredTexture);
  EXPECT_FALSE(image->IsLazy());
}

TEST(ImageTest, MakePromiseTextureImage2IsLazy) {
  auto image = Image::MakePromiseTextureImage2(
      TextureFormat::kRGBA, 32, 32, AlphaType::kPremul_AlphaType,
      &NullPromiseTexture, &NoopReleaseCallback, nullptr);

  ASSERT_NE(image, nullptr);
  EXPECT_TRUE(image->IsTextureBackend());
  EXPECT_TRUE(image->IsLazy());
  EXPECT_EQ(image->GetImageType(), ImageType::kPromiseTexture);
  EXPECT_EQ(image->GetPixmap(), nullptr);

  // Resolving the promise texture with a null GPUContext should simply
  // forward to the callback (which returns nullptr) without crashing.
  auto texture = image->GetTextureByContext(nullptr);
  EXPECT_EQ(texture, nullptr);
}

TEST(ImageTest, PromiseTextureImageReleasesContextWhenNeverResolved) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    auto image = MakePromiseImage(api, &CountRelease, &state);
    ASSERT_NE(image, nullptr);

    // The image dies without ever having been asked for its texture.
    image.reset();
    EXPECT_EQ(state.get_calls, 0);
    EXPECT_EQ(state.release_calls, 1);
  }
}

TEST(ImageTest, PromiseTextureImageReleasesContextAfterRepeatedFailures) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    auto image = MakePromiseImage(api, &CountRelease, &state);

    for (int attempt = 0; attempt < 3; attempt++) {
      EXPECT_EQ(ResolvePromiseImage(api, image.get()), nullptr);
    }
    // A failed attempt keeps the context so the promise can be retried.
    EXPECT_EQ(state.get_calls, 3);
    EXPECT_EQ(state.release_calls, 0);

    image.reset();
    EXPECT_EQ(state.release_calls, 1);
  }
}

TEST(ImageTest, PromiseTextureImageRetriesAfterFailedResolve) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    // The first attempt gets nothing, the second a texture without a GPU
    // texture; both fail. The third succeeds.
    state.textures.push_back(nullptr);
    state.textures.push_back(std::make_shared<StubTexture>(nullptr));
    state.textures.push_back(MakeResolvableTexture());
    auto image = MakePromiseImage(api, &CountRelease, &state);

    EXPECT_EQ(ResolvePromiseImage(api, image.get()), nullptr);
    EXPECT_EQ(ResolvePromiseImage(api, image.get()), nullptr);
    EXPECT_EQ(state.get_calls, 2);
    EXPECT_EQ(state.release_calls, 0);

    auto texture = ResolvePromiseImage(api, image.get());
    ASSERT_NE(texture, nullptr);
    // A resolved promise is not asked again.
    EXPECT_EQ(ResolvePromiseImage(api, image.get()), texture);
    EXPECT_EQ(state.get_calls, 3);
    EXPECT_EQ(state.release_calls, 0);

    // The texture now owns the release callback and outlives the image.
    image.reset();
    EXPECT_EQ(state.release_calls, 0);
    texture.reset();
    EXPECT_EQ(state.release_calls, 1);
  }
}

TEST(ImageTest, PromiseTextureImageLeavesReleaseToResolvedTexture) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    state.textures.push_back(MakeResolvableTexture());
    auto image = MakePromiseImage(api, &CountRelease, &state);
    auto texture = ResolvePromiseImage(api, image.get());
    ASSERT_NE(texture, nullptr);

    image.reset();
    // The GPU texture is still alive, so the context must outlive the image.
    EXPECT_EQ(state.release_calls, 0);
    texture.reset();
    EXPECT_EQ(state.release_calls, 1);
  }
}

TEST(ImageTest, PromiseTextureImageReleasesContextOnceWithLastTextureRef) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    state.textures.push_back(MakeResolvableTexture());
    auto image = MakePromiseImage(api, &CountRelease, &state);
    auto texture = ResolvePromiseImage(api, image.get());
    ASSERT_NE(texture, nullptr);
    texture.reset();

    // Destroying the image destroys the GPU texture with it: exactly one
    // release, coming from the GPU texture and none added by the image.
    image.reset();
    EXPECT_EQ(state.release_calls, 1);
  }
}

TEST(ImageTest, PromiseTextureImageToleratesMissingReleaseCallback) {
  for (PromiseApi api : {PromiseApi::kV1, PromiseApi::kV2}) {
    SCOPED_TRACE(PromiseApiName(api));

    PromiseState state;
    auto unresolved = MakePromiseImage(api, nullptr, &state);
    unresolved.reset();

    state.textures.push_back(MakeResolvableTexture());
    auto resolved = MakePromiseImage(api, nullptr, &state);
    auto texture = ResolvePromiseImage(api, resolved.get());
    ASSERT_NE(texture, nullptr);
    texture.reset();
    resolved.reset();
  }
}

TEST(ImageTest, PromiseTextureImageIsNotCopyable) {
  // Each copy would resolve the same promise context on its own and release
  // it on its own.
  static_assert(!std::is_copy_constructible_v<PromiseTextureImage>,
                "PromiseTextureImage must not be copied");
  static_assert(!std::is_copy_assignable_v<PromiseTextureImage>,
                "PromiseTextureImage must not be copy assigned");

  // Sharing the image through its shared_ptr stays allowed.
  auto image = Image::MakePromiseTextureImage2(
      TextureFormat::kRGBA, 1, 1, AlphaType::kPremul_AlphaType,
      &NullPromiseTexture, &NoopReleaseCallback, nullptr);
  std::shared_ptr<PromiseTextureImage> shared = image;
  EXPECT_EQ(shared.get(), image.get());
}
