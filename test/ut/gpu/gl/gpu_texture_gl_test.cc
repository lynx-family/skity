// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/gl/gpu_texture_gl.hpp"

#include <gtest/gtest.h>

#include <array>
#include <unordered_map>

#include "src/gpu/gl/formats_gl.h"
#include "src/gpu/gl/gl_interface.hpp"
#include "src/gpu/gl/gpu_blit_pass_gl.hpp"

namespace skity {

#if defined(_WIN32)
__declspec(dllimport)
#endif
    extern GLInterface* g_interface;

namespace {

class GPUTextureGLTest : public testing::Test {
 protected:
  void SetUp() override {
    saved_ = g_interface;
    g_interface = &gl_;
    ResetCalls();
    gl_.fGenTextures = [](GLsizei count, GLuint* textures) {
      for (GLsizei i = 0; i < count; ++i) {
        textures[i] = next_texture_++;
      }
    };
    gl_.fDeleteTextures = [](GLsizei, const GLuint*) {};
    gl_.fBindTexture = [](GLenum, GLuint) {};
    gl_.fPixelStorei = [](GLenum, GLint) {};
    gl_.fGetError = []() -> GLenum { return GL_NO_ERROR; };
    gl_.fTexParameteri = [](GLenum target, GLenum pname, GLint param) {
      if (target == GL_TEXTURE_2D) {
        tex_params_[pname] = param;
      }
    };
    gl_.fTexStorage2D = [](GLenum target, GLsizei levels, GLenum internalformat,
                           GLsizei width, GLsizei height) {
      storage_calls_++;
      last_target_ = target;
      last_levels_ = levels;
      last_internal_format_ = internalformat;
      last_width_ = width;
      last_height_ = height;
    };
    gl_.fTexImage2D = [](GLenum target, GLint, GLint internalformat,
                         GLsizei width, GLsizei height, GLint, GLenum format,
                         GLenum type, const void*) {
      image_calls_++;
      last_target_ = target;
      last_internal_format_ = internalformat;
      last_width_ = width;
      last_height_ = height;
      last_external_format_ = format;
      last_external_type_ = type;
    };
    gl_.fTexSubImage2D = [](GLenum target, GLint, GLint xoffset, GLint yoffset,
                            GLsizei width, GLsizei height, GLenum format,
                            GLenum type, const void* data) {
      sub_image_calls_++;
      last_target_ = target;
      last_xoffset_ = xoffset;
      last_yoffset_ = yoffset;
      last_width_ = width;
      last_height_ = height;
      last_external_format_ = format;
      last_external_type_ = type;
      last_data_ = data;
    };
  }

  void TearDown() override { g_interface = saved_; }

  static void ResetCalls() {
    tex_params_.clear();
    next_texture_ = 1;
    storage_calls_ = 0;
    image_calls_ = 0;
    sub_image_calls_ = 0;
    last_target_ = 0;
    last_levels_ = 0;
    last_internal_format_ = 0;
    last_external_format_ = 0;
    last_external_type_ = 0;
    last_xoffset_ = 0;
    last_yoffset_ = 0;
    last_width_ = 0;
    last_height_ = 0;
    last_data_ = nullptr;
  }

  static GPUTextureDescriptor MakeRGBA32FloatDesc() {
    GPUTextureDescriptor desc{};
    desc.width = 4;
    desc.height = 2;
    desc.mip_level_count = 1;
    desc.sample_count = 1;
    desc.format = GPUTextureFormat::kRGBA32Float;
    desc.usage =
        static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopyDst) |
        static_cast<GPUTextureUsageMask>(GPUTextureUsage::kTextureBinding);
    desc.storage_mode = GPUTextureStorageMode::kPrivate;
    return desc;
  }

  GLInterface gl_;
  GLInterface* saved_ = nullptr;
  inline static std::unordered_map<GLenum, GLint> tex_params_;
  inline static GLuint next_texture_ = 1;
  inline static int storage_calls_ = 0;
  inline static int image_calls_ = 0;
  inline static int sub_image_calls_ = 0;
  inline static GLenum last_target_ = 0;
  inline static GLsizei last_levels_ = 0;
  inline static GLint last_internal_format_ = 0;
  inline static GLenum last_external_format_ = 0;
  inline static GLenum last_external_type_ = 0;
  inline static GLint last_xoffset_ = 0;
  inline static GLint last_yoffset_ = 0;
  inline static GLsizei last_width_ = 0;
  inline static GLsizei last_height_ = 0;
  inline static const void* last_data_ = nullptr;
};

TEST_F(GPUTextureGLTest, RGBA32FloatFormatMapping) {
  EXPECT_EQ(ExternalFormatFrom(GPUTextureFormat::kRGBA32Float), GL_RGBA);
  EXPECT_EQ(ExternalTypeFrom(GPUTextureFormat::kRGBA32Float), GL_FLOAT);
  EXPECT_EQ(InternalFormatFrom(GPUTextureFormat::kRGBA32Float), GL_RGBA32F);
}

TEST_F(GPUTextureGLTest, RGBA32FloatUsesNearestAndTexStorage2D) {
  auto texture = GPUTextureGL::Create(MakeRGBA32FloatDesc());
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(texture->GetBytes(), 4u * 2u * 16u);
  EXPECT_EQ(tex_params_[GL_TEXTURE_MIN_FILTER], GL_NEAREST);
  EXPECT_EQ(tex_params_[GL_TEXTURE_MAG_FILTER], GL_NEAREST);
  EXPECT_EQ(storage_calls_, 1);
  EXPECT_EQ(image_calls_, 0);
  EXPECT_EQ(last_target_, static_cast<GLenum>(GL_TEXTURE_2D));
  EXPECT_EQ(last_levels_, 1);
  EXPECT_EQ(last_internal_format_, GL_RGBA32F);
  EXPECT_EQ(last_width_, 4);
  EXPECT_EQ(last_height_, 2);
}

TEST_F(GPUTextureGLTest, RGBA32FloatTexImage2DFallbackAndUpload) {
  gl_.fTexStorage2D = nullptr;
  auto texture = GPUTextureGL::Create(MakeRGBA32FloatDesc());
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(storage_calls_, 0);
  EXPECT_EQ(image_calls_, 1);
  EXPECT_EQ(last_internal_format_, GL_RGBA32F);
  EXPECT_EQ(last_external_format_, static_cast<GLenum>(GL_RGBA));
  EXPECT_EQ(last_external_type_, static_cast<GLenum>(GL_FLOAT));
  EXPECT_EQ(tex_params_[GL_TEXTURE_MIN_FILTER], GL_NEAREST);
  EXPECT_EQ(tex_params_[GL_TEXTURE_MAG_FILTER], GL_NEAREST);

  std::array<float, 4 * 2 * 4> data{};
  data[0] = -1024.5f;
  data[1] = 1024.5f;
  texture->UploadData(0, 0, 4, 2, data.data());
  EXPECT_EQ(sub_image_calls_, 1);
  EXPECT_EQ(last_xoffset_, 0);
  EXPECT_EQ(last_yoffset_, 0);
  EXPECT_EQ(last_width_, 4);
  EXPECT_EQ(last_height_, 2);
  EXPECT_EQ(last_external_format_, static_cast<GLenum>(GL_RGBA));
  EXPECT_EQ(last_external_type_, static_cast<GLenum>(GL_FLOAT));
  EXPECT_EQ(last_data_, data.data());

  GPUBlitPassGL blit;
  EXPECT_TRUE(blit.UploadTextureData(texture, 0, 0, 4, 2, data.data()));
  EXPECT_EQ(sub_image_calls_, 2);
  EXPECT_EQ(last_external_format_, static_cast<GLenum>(GL_RGBA));
  EXPECT_EQ(last_external_type_, static_cast<GLenum>(GL_FLOAT));
  EXPECT_EQ(last_data_, data.data());
}

}  // namespace
}  // namespace skity
