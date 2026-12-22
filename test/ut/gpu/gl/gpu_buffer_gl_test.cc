// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/gl/gpu_buffer_gl.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "src/gpu/gl/gpu_device_gl.hpp"

namespace skity {

#if defined(_WIN32)
__declspec(dllimport)
#endif
    extern GLInterface* g_interface;

namespace {

class GPUBufferGLTest : public testing::Test {
 protected:
  void SetUp() override {
    saved_ = g_interface;
    g_interface = &gl_;
    deleted_.clear();
    next_name_ = 1;
    gl_.fGenBuffers = [](GLsizei count, GLuint* buffers) {
      for (GLsizei i = 0; i < count; ++i) {
        buffers[i] = next_name_++;
      }
    };
    gl_.fDeleteBuffers = [](GLsizei count, const GLuint* buffers) {
      for (GLsizei i = 0; i < count; ++i) {
        deleted_.push_back(buffers[i]);
      }
    };
    gl_.fGetIntegerv = [](GLenum, GLint* value) { *value = 3; };
    gl_.fGetString = [](GLenum name) {
      const char* value = name == GL_VENDOR     ? "Mesa/X.org"
                          : name == GL_RENDERER ? "virgl"
                                                : "OpenGL ES 3.2 Mesa 20.2.3";
      return reinterpret_cast<const GLubyte*>(value);
    };
    gl_.fGetError = []() -> GLenum { return GL_NO_ERROR; };
  }

  void TearDown() override { g_interface = saved_; }

  static GLuint BufferId(const GPUBuffer& buffer) {
    return static_cast<const GPUBufferGL&>(buffer).GetBufferId();
  }

  GLInterface gl_;
  GLInterface* saved_ = nullptr;
  static std::vector<GLuint> deleted_;
  static GLuint next_name_;
};

std::vector<GLuint> GPUBufferGLTest::deleted_;
GLuint GPUBufferGLTest::next_name_;

class StorageBufferGLTest : public GPUBufferGLTest {
 protected:
  void SetUp() override {
    GPUBufferGLTest::SetUp();
    limits_ = {{GL_MAJOR_VERSION, 3},
               {GL_MINOR_VERSION, 1},
               {GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, 4},
               {GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, 4},
               {GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, 256}};
    block_size_ = 128 << 20;
    gl_.fGetString = [](GLenum) {
      return reinterpret_cast<const GLubyte*>("OpenGL ES 3.1");
    };
    gl_.fGetIntegerv = [](GLenum name, GLint* value) {
      ASSERT_TRUE(limits_.count(name)) << name;
      *value = limits_.at(name);
    };
    gl_.fGetInteger64v = [](GLenum name, GLint64* value) {
      EXPECT_EQ(name, GL_MAX_SHADER_STORAGE_BLOCK_SIZE);
      *value = block_size_;
    };
    gl_.fBindBufferRange = [](GLenum, GLuint, GLuint, GLintptr, GLsizeiptr) {};
    gl_.fCreateShader = [](GLenum) -> GLuint { return 1; };
    gl_.fShaderSource = [](GLuint, GLsizei, const GLchar* const* source,
                           const GLint*) { glsl_ = *source; };
    gl_.fCompileShader = gl_.fDeleteShader = [](GLuint) {};
    gl_.fGetShaderiv = [](GLuint, GLenum, GLint* value) { *value = GL_TRUE; };
    glsl_.clear();
  }

  static std::shared_ptr<GPUShaderFunction> CreateVertexShader(
      GPUDeviceGL& device, uint32_t first_slot = 0) {
    GPUShaderSourceWGX source;
    source.module = device.CreateShaderModule({{}, R"(
      @group(0) @binding(3) var<storage, read> points: array<vec4<f32>>;
      @vertex fn vs() -> @builtin(position) vec4<f32> { return points[0]; }
    )"});
    source.entry_point = "vs";
    source.context.last_storage_binding = first_slot;
    GPUShaderFunctionDescriptor shader;
    shader.source_type = GPUShaderSourceType::kWGX;
    shader.shader_source = &source;
    return device.CreateShaderFunction(shader);
  }

  void UseDesktopGL(GLint minor) {
    limits_[GL_MAJOR_VERSION] = 4;
    limits_[GL_MINOR_VERSION] = minor;
    gl_.fGetString = [](GLenum) {
      return reinterpret_cast<const GLubyte*>("Desktop GL");
    };
  }

  inline static std::unordered_map<GLenum, GLint> limits_;
  inline static GLint64 block_size_;
  inline static std::string glsl_;
};

TEST_F(StorageBufferGLTest, SkipsStorageQueriesOnGLES30AndGL42) {
  limits_ = {{GL_MAJOR_VERSION, 3}, {GL_MINOR_VERSION, 0}};
  gl_.fGetInteger64v = [](GLenum, GLint64*) { FAIL(); };
  for (bool desktop : {false, true}) {
    if (desktop) {
      UseDesktopGL(2);
    }
    GPUDeviceGL device;
    EXPECT_FALSE(device.GetCaps().supports_vertex_storage_buffer);
    EXPECT_FALSE(device.GetCaps().supports_fragment_storage_buffer);
    EXPECT_EQ(device.GetCaps().max_storage_buffer_binding_size, 0u);
    EXPECT_NE(device.CreateBuffer({GPUBufferUsage::kUniformBuffer}), nullptr);
  }
}

TEST_F(StorageBufferGLTest, GLES31SupportsFragmentOnlyStorage) {
  limits_[GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS] = 0;
  GPUDeviceGL device;
  const auto& caps = device.GetCaps();
  EXPECT_FALSE(caps.supports_vertex_storage_buffer);
  EXPECT_TRUE(caps.supports_fragment_storage_buffer);
  EXPECT_EQ(caps.max_storage_buffer_binding_size, 128u << 20);
  EXPECT_GE(caps.max_buffer_size, caps.max_storage_buffer_binding_size);
  EXPECT_EQ(caps.min_storage_buffer_offset_alignment, 256u);
  EXPECT_NE(device.CreateBuffer({GPUBufferUsage::kStorageBuffer}), nullptr);
}

TEST_F(StorageBufferGLTest, GLES31SupportsVertexOnlyStorage) {
  limits_[GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS] = 0;
  GPUDeviceGL device;
  EXPECT_TRUE(device.GetCaps().supports_vertex_storage_buffer);
  EXPECT_FALSE(device.GetCaps().supports_fragment_storage_buffer);
  ASSERT_NE(CreateVertexShader(device), nullptr);
  EXPECT_NE(glsl_.find("#version 310 es"), std::string::npos);
  EXPECT_NE(glsl_.find("binding = 0, std430"), std::string::npos);
}

TEST_F(StorageBufferGLTest, DesktopCoreUsesFlatSlotsAndClampsLargeBlocks) {
  UseDesktopGL(3);
  block_size_ = GLint64{1} << 32;
  GPUDeviceGL device;
  const auto& caps = device.GetCaps();
  EXPECT_TRUE(caps.supports_vertex_storage_buffer);
  EXPECT_TRUE(caps.supports_fragment_storage_buffer);
  EXPECT_GT(caps.max_buffer_size, 0u);
  EXPECT_EQ(caps.max_storage_buffer_binding_size, caps.max_buffer_size);
  ASSERT_NE(CreateVertexShader(device, 7), nullptr);
  EXPECT_NE(glsl_.find("#version 430 core"), std::string::npos);
  EXPECT_NE(glsl_.find("binding = 7, std430"), std::string::npos);
  EXPECT_EQ(glsl_.find("#extension"), std::string::npos);
}

TEST_F(StorageBufferGLTest, RejectsMissingEntrypointsAndUnusableLimits) {
  block_size_ = 0;
  EXPECT_FALSE(GPUDeviceGL().GetCaps().supports_vertex_storage_buffer);
  block_size_ = 128 << 20;
  gl_.fBindBufferRange = nullptr;
  EXPECT_FALSE(GPUDeviceGL().GetCaps().supports_fragment_storage_buffer);
}

TEST_F(GPUBufferGLTest, OnlyLastDrawnIndexResourceIsRetained) {
  GPUDeviceGL device;
  ASSERT_TRUE(device.GetDriverWorkarounds().retain_last_index_buffer);
  std::shared_ptr<GPUBuffer> first = device.CreateBuffer({});
  const auto first_name = BufferId(*first);
  device.DidDrawIndexedBuffer(first);
  device.DidDrawIndexedBuffer(first);
  first.reset();
  EXPECT_TRUE(deleted_.empty());

  auto unused = device.CreateBuffer({});
  const auto unused_name = BufferId(*unused);
  unused.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{unused_name}));

  std::shared_ptr<GPUBuffer> next = device.CreateBuffer({});
  device.DidDrawIndexedBuffer(next);
  EXPECT_EQ(deleted_, (std::vector<GLuint>{unused_name, first_name}));
  next.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{unused_name, first_name}));
}

TEST_F(GPUBufferGLTest, ReplacingDeviceReferenceDoesNotDeleteLiveBuffer) {
  auto device = std::make_unique<GPUDeviceGL>();
  std::shared_ptr<GPUBuffer> first = device->CreateBuffer({});
  std::shared_ptr<GPUBuffer> second = device->CreateBuffer({});
  const auto first_name = BufferId(*first);
  const auto second_name = BufferId(*second);
  device->DidDrawIndexedBuffer(first);
  device->DidDrawIndexedBuffer(second);
  EXPECT_TRUE(deleted_.empty());
  first.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{first_name}));
  second.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{first_name}));
  device.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{first_name, second_name}));
}

TEST_F(GPUBufferGLTest, DeviceCanBeDestroyedBeforeLastDrawnBuffer) {
  auto device = std::make_unique<GPUDeviceGL>();
  std::shared_ptr<GPUBuffer> buffer = device->CreateBuffer({});
  const auto name = BufferId(*buffer);
  device->DidDrawIndexedBuffer(buffer);
  device.reset();
  EXPECT_TRUE(deleted_.empty());
  buffer.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{name}));
}

TEST_F(GPUBufferGLTest, DeviceDestructionReleasesLastDrawnBuffer) {
  auto device = std::make_unique<GPUDeviceGL>();
  std::shared_ptr<GPUBuffer> buffer = device->CreateBuffer({});
  const auto name = BufferId(*buffer);
  std::weak_ptr<GPUBuffer> weak_buffer = buffer;
  device->DidDrawIndexedBuffer(buffer);
  buffer.reset();
  EXPECT_TRUE(deleted_.empty());
  EXPECT_FALSE(weak_buffer.expired());
  device.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{name}));
  EXPECT_TRUE(weak_buffer.expired());
}

TEST_F(GPUBufferGLTest, RetentionIsBoundedAcrossFrames) {
  auto device = std::make_unique<GPUDeviceGL>();
  for (GLuint i = 1; i <= 1000; ++i) {
    std::shared_ptr<GPUBuffer> buffer = device->CreateBuffer({});
    device->DidDrawIndexedBuffer(buffer);
    buffer.reset();
    ASSERT_EQ(deleted_.size(), i - 1u);
    if (i > 1) {
      EXPECT_EQ(deleted_.back(), i - 1u);
    }
  }
  device.reset();
  ASSERT_EQ(deleted_.size(), 1000u);
  EXPECT_EQ(deleted_.back(), 1000u);
}

TEST_F(GPUBufferGLTest, DevicesHaveIndependentRetainedResources) {
  auto first_device = std::make_unique<GPUDeviceGL>();
  auto second_device = std::make_unique<GPUDeviceGL>();
  std::shared_ptr<GPUBuffer> first = first_device->CreateBuffer({});
  std::shared_ptr<GPUBuffer> second = second_device->CreateBuffer({});
  const auto first_name = BufferId(*first);
  const auto second_name = BufferId(*second);
  first_device->DidDrawIndexedBuffer(first);
  second_device->DidDrawIndexedBuffer(second);
  first.reset();
  second.reset();
  EXPECT_TRUE(deleted_.empty());
  second_device.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{second_name}));
  first_device.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{second_name, first_name}));
}

TEST_F(GPUBufferGLTest, NonIndexBuffersDeleteImmediately) {
  GPUDeviceGL device;
  GPUBufferDescriptor desc;
  desc.usage = GPUBufferUsage::kVertexBuffer | GPUBufferUsage::kUniformBuffer;
  auto vertex = device.CreateBuffer(desc);
  const auto name = BufferId(*vertex);
  vertex.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{name}));
}

TEST_F(GPUBufferGLTest, UnaffectedDeviceDeletesDrawnIndexImmediately) {
  gl_.fGetString = [](GLenum) {
    return reinterpret_cast<const GLubyte*>("OpenGL ES 3.2 Mali-G72");
  };
  GPUDeviceGL device;
  ASSERT_FALSE(device.GetDriverWorkarounds().retain_last_index_buffer);
  std::shared_ptr<GPUBuffer> buffer = device.CreateBuffer({});
  const auto name = BufferId(*buffer);
  device.DidDrawIndexedBuffer(buffer);
  buffer.reset();
  EXPECT_EQ(deleted_, (std::vector<GLuint>{name}));
}

}  // namespace
}  // namespace skity
