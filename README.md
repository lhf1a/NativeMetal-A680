# NativeMetal-A680 · Surface Pro X SQ2

Experimental fork of [UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal)
at `24d15979cf470f90b312c2c5db42f41a80638e0b`. **Plain ARM64 from source,
not arm64e post-processing.** [Build, tests and current limits](tools/spx-a680/README.md).

当前进度：SQ2 / Adreno 680.1 原生 AIR → NIR → IR3 编译目标，以及独立的
XNU 缓冲区写入与复制验证后端。已在 Apple Silicon 构建机编译、加载用户态原型库，
未在 SQ2 上验证执行。尚不提供可替换现有系统插件的 Metal.bundle。

The upstream A740/A750 path is preserved. The SQ2 target is separate and has no
full render, compute dispatch or display support yet.

## Upstream project

Mainline native **Metal -> Adreno 740/750** GPU driver for UniXNU on macOS 27 and iOS/iPadOS 27, with zero `metal2vulkan`, Vulkan/Turnip, or `libLLVM` dependency.

- **Pipeline**: `objc/NativeAdrenoMetalV2` -> `cpp/air-to-nir` (direct AIR 2.9 -> NIR -> IR3 + atomic v3 disk cache) -> `rust/metal-plan` -> `cpp/pm4-a740` -> `rust/backend-xnu-adreno` -> `UniXNU/Adreno740`.
- **Capabilities**: Hybrid 16 KiB/4 KiB CPU + 4 KiB GPU IOVA (2 MiB / 64 KiB aligned), Method 21 `SubmitManifestFlex`, UBWC 4.0 direct/companion DPU scanout, 120 Hz async WindowServer/backboardd pacing, and `tools/rust_arm64e_pac.cpp` for arm64e builds.

Build and interface details: [documentation](https://unixnu.com/drivers/native-metal). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).
