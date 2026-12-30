# Build Skity from source

This document will guide you through the process of building the Skity project from source.

## Prerequisites

The third-party libraries used by Skity is managed by [habitat](https://github.com/lynx-family/habitat). A lightweight dependency management tool developed by [lynx-family](https://github.com/lynx-family). You can install it manually or use the helper script located in [tools/hab](../tools/hab) (Windows user can use [tools/hab.ps1](../tools/hab.ps1)) to sync the dependencies.

The Skity project use [CMake](https://cmake.org/) as the build system. Make sure you have CMake version 3.15 or higher installed on your system.

On Linux, the default Fontconfig backend additionally requires CMake 3.17 or
newer, Meson 1.6.1 or newer, Ninja, pkg-config, Python 3, and gperf. Habitat
provides the Fontconfig and Expat sources; system Fontconfig/Expat development
packages are not required. Install Ninja, pkg-config and gperf with your
distribution's package manager, and install a sufficiently recent Meson with
`python3 -m pip install 'meson>=1.6.1,<2'` in your build environment.

Although Skity supports CPU rendering, it is recommended to ensure that the GPU environment currently supported by Skity is installed.
This is the support GPU backends on different platforms:
* Windows and Linux:
    * OpenGL at least version 3.3
    * Vulkan (experimental) at least version 1.1
* MacOS:
    * Metal (recommend to use Metal since OpenGL is deprecated by Apple)
    * OpenGL at least version 3.3
* Android:
    * OpenGL ES at least version 3.0
    * Vulkan (experimental) at least version 1.1
* iOS (11.0 +):
    * Metal (recommend to use Metal since OpenGLES is deprecated by Apple)
    * OpenGL ES at least version 3.0

## Sync Dependencies

These three-party dependencies are divided into three parts:
* The core dependencies which are required to build the core library. These dependencies are located in [deps/](../hab/DEPS).
* Other dependencies which are only required when developing Skity (e.g. testing, example, etc.). These dependencies are located in [deps/dev/](../hab/DEPS.dev).
* CI dependencies which are only required when running CI. These dependencies are located in [deps/ci/](../hab/DEPS.ci).


As described above.

If only need to build the core library, you can sync the core dependencies by running the following command in the root directory of the project:
```bash
# Linux & MacOS
./tools/hab sync # sync core dependencies

# Windows
./tools/hab.ps1 sync
```

For developers, you can sync the dev dependencies by running the following command:
```bash
# Linux & MacOS
./tools/hab sync --target dev # sync dev dependencies

# Windows
./tools/hab.ps1 sync --target dev
```

## Build Skity

Use CMake to build the project.

```
cmake -B <build_dir> <options>
cmake --build <build_dir>
```

Replace `<build_dir>` with the path to the build directory you want to create.

For example:
```
cmake -B build
cmake --build build
```

For GCC and Clang, CMake compiles `src/render/text/atlas/blurred_glyph_x86.cc`
and `src/render/sw/sw_span_brush.cc` with `-ffp-contract=off`
(`/clang:-ffp-contract=off` on clang-cl). Rounding multiply and add separately
keeps scalar and SIMD results consistent at A8 coverage and nearest-texel boundaries.
The generated `skity.gni` exports target-wide flags. GN consumers can apply
the same option to these files in a separate `source_set`.

There are several options you can use to configure the build:

* Options for building Skity itself:
    * `SKITY_HW_RENDERER` - Option for GPU raster. Default is ON. Pass `-DSKITY_HW_RENDERER=OFF` in command line to disable it. (It is recommended not to turn this option off)
    * `SKITY_SW_RENDERER` - Option for CPU raster. Default is ON. Pass `-DSKITY_SW_RENDERER=OFF` in command line to disable it if does not needs the CPU raster pipeline.
    * `SKITY_HWY_EVEX512` - Whether the Highway-backed software accelerator requests the `evex512` target feature. Default is OFF on Clang older than 19, which does not know the feature, and ON otherwise. Pass `-DSKITY_HWY_EVEX512=OFF` on any other toolchain that lacks the feature.
    * `SKITY_GL_BACKEND` - Option for OpenGL backend. Default is ON. Pass `-DSKITY_GL_BACKEND=OFF` in command line to disable it. (OpenGL/GLES is almost supported by all platforms, so it is recommended not to turn this option off.)
    * `SKITY_MTL_BACKEND` - Option for Metal backend. Not available on Windows and Linux but open by default on Apple platform.
    * `SKITY_VK_BACKEND` - Option for Vulkan backend (experimental). Default is OFF. Pass `-DSKITY_VK_BACKEND=ON` in command line to enable it. Requires Vulkan at least version 1.1. Skity will attempt to create the highest available Vulkan version and leverage extensions such as dynamic rendering when supported.
    * `WGX_SPIRV_BACKEND` - Option for WGX SPIR-V generation. Defaults to the value of `SKITY_VK_BACKEND`, but can be enabled independently without a Vulkan runtime by passing `-DWGX_SPIRV_BACKEND=ON`.
    * `SKITY_FONTCONFIG` - Option for the native Linux Fontconfig font manager. Default is ON on Linux with the FreeType backend and OFF on other platforms. Fontconfig and Expat are built from Habitat-managed sources and linked statically into Skity, reusing its FreeType library. Runtime font discovery still reads `/etc/fonts/fonts.conf`, its includes and user configuration, and the configured system font directories. The build does not install or overwrite system font configuration or caches. Pass `-DSKITY_FONTCONFIG=OFF` to disable it.
    * `SKITY_FONT_DEPS_CMAKE_DIR` - Directory containing alternative `Expat.cmake` and `Fontconfig.cmake` build adapters. Defaults to Skity's `cmake/font_deps/`, which builds the sources pinned by Habitat. Set an absolute path to use dependencies with another layout or build system.
    * `SKITY_LOG` - Option for logging. Default is OFF since print log may slow down the performance. Pass `-DSKITY_LOG=ON` in command line to enable it.

* Options for build optional modules:
    * `SKITY_CAPI_MODULE` - Option for building the C API module. Default is ON.
    * `SKITY_CODEC_MODULE` - Option for building codec module. Default is ON for some historical reasons. Pass `-DSKITY_CODEC_MODULE=OFF` in command line to disable it. (Requires `SKITY_CAPI_MODULE`; so does `SKITY_IO_MODULE`.)
    * `SKITY_UNIFIED_LIB` - Option for the unified single-library shape. Default is OFF. Pass `-DSKITY_UNIFIED_LIB=ON` to compile the C API sources into `libskity`, hide the legacy C++ API (only the `skity_*` C ABI is exported) and make the header-only C++ wrapper under `module/capi/include/skity/hpp/` the C++ surface. In this shape the legacy-API tests, golden tests, benchmarks and legacy examples are not built; the unit test entry becomes `skity_wrapper_unit_test`. See [module/capi/README.md](../module/capi/README.md) for details.

* Options for build other development components (Make sure you sync dev dependencies):
    * `SKITY_EXAMPLE` - Option for building example code. Default is OFF. Pass `-DSKITY_EXAMPLE=ON` in command line to enable it.
    * `SKITY_TEST` - Option for building test code. Default is OFF. Pass `-DSKITY_TEST=ON` in command line to enable it.
    * `SKITY_TEST_UT` - Option for building unit tests when `SKITY_TEST=ON`. Default is ON.
    * `SKITY_TEST_BENCH` - Option for building benchmarks when `SKITY_TEST=ON`. Default is ON.
    * `SKITY_TEST_GOLDEN` - Option for building golden tests when `SKITY_TEST=ON`. Default is ON.

> Note: Other options not mentioned above are used internally and may be changed or removed in the future.

Font dependency adapters are loaded in order inside a function scope.
`Expat.cmake` must create the static `expat` target and set
`SKITY_EXPAT_INCLUDE_DIR` to the directory containing `expat.h`.
`Fontconfig.cmake` must create `skity_fontconfig`, including its public include
paths, transitive link libraries and build dependencies. It can use the shared
`skity_add_fontconfig(SOURCE_DIR ... LIBRARY_TARGET ... [GENERATED_HEADER]
[MESON_OPTIONS ...])` helper to build a static Meson library with Skity's
compiler, flags and dependency archives. Use separate build directories when
switching between providers.

## Run Examples

Make sure sync the dev dependencies and open `SKITY_EXAMPLE` option during cmake config stage.

After build, you can find all example executable in `<build_dir>/example/case` directory.
Windows user can find the executable in `<build_dir>/<Debug/Release>/` directory. Based on the build type you choose.

You can run the example code like this:
```bash
# run the basic example
<build_dir>/example/case/basic_example <backend> [--aa=<mode>]
```

The available backend name for `<backend>` is:
* `gl` - OpenGL backend
* `vulkan` - Vulkan backend (experimental)
* `metal` - Metal backend
* `software` - Software renderer backend

The optional AA mode can be:
* `native` - Use the platform-native display configuration. This is the same
  behavior as omitting `--aa`.
* `none` - Render at 1x with no MSAA and nearest presentation, useful for
  inspecting raw pixel edges.
* `contour` - Use the same 1x nearest presentation as `none`, but enable
  contour AA.
* `msaa` - Use the same 1x nearest presentation as `none`, but enable MSAA.

## Run Tests

Make sure sync the dev dependencies and open `SKITY_TEST` option during cmake config stage.

After build, you can find the  `<build_dir>/test/ut/skity_unit_test` executable. Windows user can find the executable in `<build_dir>/<Debug/Release>/skity_unit_test.exe` directory. Based on the build type you choose.

It can be run directly. For example:
```bash
# run the unit test
<build_dir>/test/ut/skity_unit_test
```

Or use `ctest` to run the test. For example:
```bash
# run the unit test
ctest --test-dir <build_dir>/test/ut
```

> Note: the golden test is only available on MacOS since it uses Metal backend.
> The detail of golden test can be found in [golden/README.md](../test/golden/README.md).


## Verify a relocated installed C++ package

Sync core, dev and module dependencies first. This test uses the existing
GoogleTest dependency only for its external consumer; installed core/codec
headers and libraries are the consumer's only Skity inputs.

```sh
cmake -S . -B build-product -G Ninja -DSKITY_TEST=OFF \
  -DSKITY_CAPI_MODULE=ON -DSKITY_CODEC_MODULE=ON -DSKITY_BUILD_INSTALL=ON \
  -DSKITY_CT_FONT=ON
python3 tools/test-installed-package.py --producer-build-dir build-product \
  --work-dir build-installed-package-default
python3 tools/test-installed-package.py --producer-build-dir build-product \
  --work-dir build-installed-package-custom --includedir include/skity-sdk
```

Each work directory must be new. The tool configures the producer's installation
prefix, builds and installs it, moves the prefix, verifies the old path is absent,
and configures a separate consumer through find_package. The public consumer
checks caller canvas state and exact PNG round-trip pixels through the unified
unit runner. Commands, logs, the runner's structured reports and result.json
stay in the work directory. A failed configure/build, missing case or skipped
case is not a passing installed-package test. Private IO is not an installed
SDK input and is outside this fixture's scope.
