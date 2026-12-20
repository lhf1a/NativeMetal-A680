# NativeMetal-A680 · Surface Pro X SQ2

Experimental fork of [UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal)
at `24d15979cf470f90b312c2c5db42f41a80638e0b`. **Plain ARM64 from source,
not arm64e post-processing.** [Build, tests and current limits](tools/spx-a680/README.md).

实机基线：Surface Pro X / Adreno 680.1，macOS 27.3 (26C5035r)，§33
`spx-nvme-dma=0x17b`。独立用户态程序已经验证 AIR → NIR → IR3、带保护区的
GPU 写入与跨行复制，以及固定的 `scale_and_offset` 计算着色器。详见上方构建说明。
**尚不能切换系统桌面。** 没有面向 A680 的完整渲染、IOSurface 呈现或可安装的
`Metal.bundle`，不可将 A680 加进 A740/A750 的通用设备白名单。

## Upstream project

Mainline native **Metal -> Adreno 740/750** GPU driver for UniXNU on macOS 27 and iOS/iPadOS 27, with zero `metal2vulkan`, Vulkan/Turnip, or `libLLVM` dependency.

- **Pipeline**: `objc/NativeAdrenoMetalV2` -> `cpp/air-to-nir` (direct AIR 2.9 -> NIR -> IR3 + atomic v3 disk cache) -> `rust/metal-plan` -> `cpp/pm4-a740` -> `rust/backend-xnu-adreno` -> `UniXNU/Adreno740`.
- **Capabilities**: Hybrid 16 KiB/4 KiB CPU + 4 KiB GPU IOVA (2 MiB / 64 KiB aligned), Method 21 `SubmitManifestFlex`, UBWC 4.0 direct/companion DPU scanout, 120 Hz async WindowServer/backboardd pacing, and `tools/rust_arm64e_pac.cpp` for arm64e builds.

Build and interface details: [documentation](https://unixnu.com/drivers/native-metal). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).
