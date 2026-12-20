# NativeMetal-A680 · Surface Pro X SQ2

Experimental fork of [UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal)
at `24d15979cf470f90b312c2c5db42f41a80638e0b`. **Plain ARM64 from source,
not arm64e post-processing.** [Build, tests and current limits](tools/spx-a680/README.md).

实机基线：Surface Pro X / Adreno 680.1，macOS 27.3 (26C5035r)，§33
`spx-nvme-dma=0x17b`。独立用户态程序已经验证 AIR → NIR → IR3、带保护区的
GPU 写入与跨行复制，以及固定的 `scale_and_offset` 计算着色器。详见上方构建说明。
纯原生 `NativeAdrenoMetal.bundle` 诊断构建现已在 A680.1 上加载。A6xx 二维色带绘制、
UBWC 3 私有目标解压到 IOSurface，以及跨进程将同一 IOSurface 交给可见窗口均已实测。
在同一基线上已通过 `nm_v2_device_create`、真实 Metal 库和 PSO 创建、标准
`MTLRenderCommandEncoder` 的单次三角形绘制，以及线性 BGRA8 IOSurface 读回与窗口显示。
已扩展基于反射的 Gen6 SYSMEM 多绘制、独立 RGB/Alpha 混合、纹理采样、
索引与多通道绘制。实机显式加载候选驱动，通过了仓库所带 `nm-gpubench` 的七项测试。
新版使用有上限的稀疏 IR3 溢出分配、Gen6 私有暂存和分段预载，已经在实机编译出
3,525 块的 QuartzCore 通用片元着色器。非纹理 CARenderer 已通过，但纹理场景曾在
fence 6274 触发 GPU 自动恢复。后续 PC/VPC 及 VFD 状态修正必须重新验收。
**不是桌面替换版**。该结果仅覆盖测试场景；尚未通过纯原生 WindowServer 接管验收。
禁止把 A680 当 A740 或加入 Turnip 回退路径。

## Upstream project

Mainline native **Metal -> Adreno 740/750** GPU driver for UniXNU on macOS 27 and iOS/iPadOS 27, with zero `metal2vulkan`, Vulkan/Turnip, or `libLLVM` dependency.

- **Pipeline**: `objc/NativeAdrenoMetalV2` -> `cpp/air-to-nir` (direct AIR 2.9 -> NIR -> IR3 + atomic v3 disk cache) -> `rust/metal-plan` -> `cpp/pm4-a740` -> `rust/backend-xnu-adreno` -> `UniXNU/Adreno740`.
- **Capabilities**: Hybrid 16 KiB/4 KiB CPU + 4 KiB GPU IOVA (2 MiB / 64 KiB aligned), Method 21 `SubmitManifestFlex`, UBWC 4.0 direct/companion DPU scanout, 120 Hz async WindowServer/backboardd pacing, and `tools/rust_arm64e_pac.cpp` for arm64e builds.

Build and interface details: [documentation](https://unixnu.com/drivers/native-metal). Component sources and dependencies: [catalog](https://unixnu.com/reference/components).
