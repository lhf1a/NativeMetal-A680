# Surface Pro X SQ2 — NativeMetal ARM64 bring-up

This is a **user-mode driver prototype**, not a replacement for the installed Metal plugin.
The build outputs are diagnostic only, never a boot image. The SPX-specific build uses checked Gen6 device creation and an independent
SYSMEM emitter. The general A7xx chip allowlist remains unchanged. There is
no system-wide registration by the diagnostic client.

## Architecture

* The native C++ AIR compiler recognizes **only** the SQ2 revision 0x06080001 in the
  new family. It requires Mesa to resolve generation 6, and leaves A7xx preamble UBO
  pushing off for SQ2. Shader compilation is separate from command execution.
* The optional Rust feature `spx-a680` reuses NativeMetal's ABI-v2 transport, allocator,
  visibility operations, submission, wait and retirement. The private Sq2Blit adapter
  expects the SPX board contract: 2 MiB GMEM at 0, UBWC 3, HBB 16, swizzle 6,
  macrotile 1, a 4 GiB VA window starting at 4 GiB, and coherent owned BOs.
  These are checks against the board profile, not defaults to impose on other hardware.
* The first offscreen operation uses two dedicated 4 KiB pages. The 256-byte probe uses
  CP_MEM_WRITE + CP_WAIT_MEM_WRITES + CP_WAIT_FOR_ME + CP_MEMCPY + wait/idle.
  The XNU ring owns the fence. Successful completion also requires exact readback of
  both pages, including all guard bytes, and no change to the suspend count.
  There is no external BO import, caller-selected GPU address or raw-IB API in this probe.
* The library exports the native AIR compile/free functions and
  `nm_spx_a680_blit_probe` (see [spx.h](spx.h)). Its argument is a retained accelerator
  service for this board. It is not a generic Apple GPU test. The standalone Rust runner calls the same checked
  backend directly, not the dylib entry or the Objective-C++ plugin.

## Build directly for plain arm64

Use an Apple Silicon host with macOS 27 SDK, Homebrew LLVM (clang++, llvm-nm,
llvm-objdump), Python 3.11+, rustc/cargo with the standard aarch64-apple-darwin
target and a matching plain-arm64 Mesa compiler build. The tested Mesa source
base is `85fda3b36405bcaea8bffc64aa4f2651dc90770d` with the SPX platform changes.
Use the matching generated headers and archives. All build locations must be on
the approved build volume. The library links the compiler archives, not a Vulkan runtime.

From the checkout root, with the environment pointing to those inputs:

```sh
python3 -B tools/spx-a680/test_audit.py
cargo test --workspace --locked --offline --features backend-xnu-adreno/spx-a680
python3 -B tools/spx-a680/build.py \
  --mesa-src "$MESA_SRC" --mesa-build "$MESA_ARM64_BUILD" \
  --out "$BUILD_DIR/libNativeMetalA680.dylib"
```

The output directory must exist. The script refuses an existing output and removes
temporary objects. Supply `--air-dir DIR` only if you have the two example inputs
`runtime_examples.air` and `scanout_convert.air` with the functions in
[air_smoke.cpp](air_smoke.cpp). The smoke harness wraps each local AIR input in an
in-memory MTLB fixture. No AIR files, SDK, firmware or generated shader caches are checked in.

The SQ2 recipe starts at `arm64-apple-macos27.0` with branch protection disabled and
`aarch64-apple-darwin` Rust. No arm64e intermediate, PAC renaming, lowering, subtype
rewrite, post-link instruction patch or fallback to the legacy plugin is used. Do
not use the upstream arm64e plugin builder for SQ2. The audit checks Mach-O CPU type
and subtype, disassembled PAC-family instructions, and authenticated sections and
relocations reported by LLVM. It is a rejection gate, not a binary converter.

## Bare-metal acceptance (offscreen only)

Build on the NFS Mac host after checking both volumes. Set `BUILD_DIR` to the
empty `stage4-gpu-fw/next` slot. Build and test **one** output at a time;
remove the verified temporary output and its AppleDouble metadata before reuse.

- `bash tools/spx-a680/build-live.sh "$BUILD_DIR"` builds the transfer tests
  without Mesa. The runner accepts `--check` (open, validate and close; no IB),
  `--blit` (write then dependent copy), or `--tile` (31×23 packed BGRA8,
  source/destination pitches 128/160 B). Its only dependencies are system
  IOKit and libSystem. Check the provider is NativeAdrenoGpuPublished before
  opening the AGXAccelerator child. No global registration takes place.
- For a standalone compiler test add `--standalone-air` to the Python command
  above and pass `--air-dir "$AIR_DIR" --out "$BUILD_DIR/spx-air"` instead of
  the dylib output. It embeds two local AIR inputs for testing; never publish
  this binary. Run it with `--air`. IR3 hashes and reflection must agree
  between Mac and SPX. This tests compilation, not execution.
- For the transfer tests **and** a real, fixed compute dispatch, use:

```sh
python3 -Bu tools/spx-a680/build.py --scale-runner \
  --mesa-src "$MESA_SRC" --mesa-build "$MESA_ARM64_BUILD" \
  --air-dir "$AIR_DIR" --out "$BUILD_DIR/spx-a680"
```

This build checks the compiler reflection and pins the 256-byte IR3 output of
`scale_and_offset` before embedding it. The optional `--scale` mode takes no
other input. It uses A6xx gen2 SP/HLSQ bindless bases, two 64-byte R32_UINT
descriptors, 8 vec4 constants including workgroup size and promoted scale, and
one direct CP_EXEC_CS dispatch of 64 lanes. The first page contains the shader,
table and input; the second contains a guarded output span. For lane i the
input is 2i+3 and the output must be 5i+6. The returned floats come from the
GPU-visible destination, not the reference array. **Do not change the pinned
hash to make a changed compiler pass** without reviewing the new IR3 and ABI.

Only transfer a SHA-256 verified runner to an explicitly authorized temporary
location. Run `--check`, then `--blit`, `--tile`, `--scale` in order. Stop if
the boot identity, GPU or SMMU status changes unexpectedly, any command fails,
or WindowServer restarts. Remove the temporary file even after failure.
Do not copy this tool into a boot payload.

## Results and limits

- The §33 boot (26C5035r, `spx-nvme-dma=0x17b`) returned ABI 2,
  chip 0x06080001, UBWC 3, 2 MiB GMEM and 48/40 input/output bits.
- The original 76-dword probe passed its mock but failed physical readback.
  At fence 1060, only the destination differed (255 bytes starting at offset
  64). The 77-dword probe includes CP_WAIT_FOR_ME before the dependent read.
- Six AIR functions produced identical IR3 hashes on both hosts. The final
  runner passed 4 write/copy, 4 pitched BGRA8 and 7 compute submissions on
  this boot, each checking all 8192 bytes. WindowServer PID remained 167.
  This is not a long-duration or multi-board result.
- At the offscreen checkpoint, 139 workspace tests passed, including 10 focused tests. The in-memory peer
  models the transfers only; the compute unit tests check packets, descriptors
  and expected bytes, not GPU execution.

## SPX native graphics / bundle checkpoint

The port follows UniXNU Adreno740 (kernel ABI) + NativeMetal (userspace).
Use the NFS port entry `python3 -B scripts/spx-graphics.py status` to compare
the actual board fork and reference gitlinks; these are not interchangeable.
After both space checks, `build` on the Mac calls `build-bundle.py`. It compiles
the real Objective-C++ frontend, Rust FFI, command planner, Mesa compiler
libraries, PM4 and AIR translation units directly for plain arm64. No PAC
conversion, host mock or Vulkan runtime. The 4 KiB signed diagnostic MH_BUNDLE
and small window client belong only in the empty `next` slot.

Historical surface checkpoint (4dbafcf, §33, 26C5035r):

* `spx-window BUNDLE --device` invokes the actual V2 backend constructor.
  It previously returned -2/null (client status 78) because the default
  backend only opened A7xx. That failure is resolved in the SPX build below.
* `--linear` and `--ubwc` use a separate test entry in the same loaded image.
  An A6xx 2D pass clears four bands. The second case uses a private, single
  mip UBWC 3 image and resolves to a linear, locked BGRA8 IOSurface.
  Each result passed 32,768 pixel comparisons after unlock and relock.
  Never send compressed pixels directly to the SPX display controller.
* The app child receives only the IOSurface right through an unused inherited
  Mach port slot. This isolates the system AppKit renderer from the candidate
  plugin class. The existing WindowServer displayed both client windows;
  23 of 24 samples per window reported visible. This is **not** a claim of
  pixel-perfect panel capture, system plugin registration, a native desktop
  compositor or a general render pipeline. AppKit still uses the installed
  system graphics stack. Neither the legacy dylib nor a second renderer is
  linked into the new plugin.

## Historical A680.1 V2 SYSMEM and Metal API checkpoint (125b54c)

Use the NFS Mac host with the §33 plain arm64 baseline. Rust must include
`rust-src` and the local sparse registry inputs for its locked std dependencies.
The build copies only the necessary cached inputs into its temporary NFS
directory and runs Cargo offline. Both Clang and Rust (including std) target
Cortex-A76. The unmodified Apple Rust std contained unsupported RCpc2 atomics.
The gate rejects LDAPUR/STLUR variants as well as PAC and authenticated metadata.

The `native-metal-v2-ffi/spx-a680` feature opens a real A680 ABI-v2 queue after
profile validation. A single 4 KiB completion page lives as long as the device.
A7xx SDS and binning PSOs are not used. The SPX branch selects Gen6 before
any A7xx restore/PM4 commands. The initial implementation accepts one validated
256×128 linear BGRA8Unorm target (load/store), one triangle list with three
vertices, the inspected `colored_vertex`/`colored_fragment` AIR pair, and no
depth, MSAA or blending. The PSO uses the AIR linker's VPC output mapping.
A680 uses R32_UINT vertex descriptors: 6 position components and 12 color
components; the A7xx 16-bit descriptor produced a completed but blank frame.

Run the SHA-verified test client against the candidate bundle from an isolated
temporary directory, as the console user. The application-only publish opt-in
does not write a marker to the system. Never install this client or its AIR input.

- `--device`: actual V2 device, chip ID, coherent memory, aperture and generation.
- `--triangle`: guarded PSO/IB reference path using the exact Gen6 backend and
  private SYSMEM target. Checks two guard pages and the command-completion stamp.
- `--metal`, `--metal-alt`: instantiate the plugin principal class, compile
  a Metal library and graphics PSO, bind two buffers, submit a draw through the
  standard command queue and render encoder into the imported IOSurface. Verify
  all pixels independently before handing the same surface to a display child.
  The reference and standard paths use separate entry points. No CPU triangle.
  Alternate inputs yielded 9,216 green and 4,096 red pixels respectively;
  boundaries allow either valid rasterization convention.
- `--linear` and `--ubwc`: previous 2D surface regression tests.

The isolated Metal render process reported no legacy driver images. The
separate AppKit client and the existing WindowServer still use the installed
desktop driver. This does NOT establish compositor replacement. Do not promote
an image on the basis of structural bundle checks or visible client windows.

## Gen6 multi-draw and application compositor

* Rebuild using the same NFS entry with an empty `next`. An optional
  `SPX_SESSION_CACHE=1` retains a single marked, disposable Cargo directory
  on NFS between builds. Remove this build-only cache at session end.
* Render PSOs use vertex and fragment reflection, not a shader name list.
  The initial triangle emitter remains an independent reference. The regular
  NMCB path supports bounded triangle lists/strips, indexed draws, VFD, UBO
  and texture tables, separate RGB/alpha factors and operations, scissor
  and viewport, clear/load/store and color feedback. Passes and draws share the
  4096-command budget and one bounded IB (at most 262144 DWORDs, or less
  when requested by the caller). A late rejection publishes no segment.
  Host tests model the counts from WindowServer, not its actual pixels.
  One linear BGRA8/RGBA8Unorm target (at most 4096 per dimension), optional
  D32Float tiled depth, one sample. No MRT, stencil, general UBWC 3 rendering
  or A7xx UBWC 4. The UBWC smoke path is separate.
* Use direct ST6_UBO rather than the compiler's promoted-uniform convention.
  Reject unsupported PSOs instead of switching to another driver.
* `--texture`, `--linear-filter`, `--blend`, `--multi-pass`, `--layers`
  run actual Metal encoder work. The 512x256 tests compare all 131072 pixels
  against a separate CPU reference on iterations 0 and 9, then hand the
  IOSurface to a display-only client. No CPU rendering into the output.
* `--bench` uses this checkout's [nm-gpubench](../nm-gpubench/README.md).
  The temporary adapter supplies the selected device in place of the system
  default; no changes to the original test file, shaders, scoring or readback.
  Full mode initializes all PSOs, uses 5 warmups/60 timed samples for the
  timed scenes and runs all 7 checks. Only the per-case diagnostic modes
  lazily initialize a subset of PSOs; do not use them as release evidence.
  Wall-clock times on the SPX are not comparisons to a reference A7xx device.
* `--ca` and `--ca-texture` request Apple's CARenderer with the candidate's
  queue and IOSurface, moving a translucent layer over an sRGB background
  or striped source surface. Validate each frame and include teardown;
  account for asynchronous pipeline compilation separately. The test process
  has a time and footprint guard. It is **not WindowServer**.
* Only per-candidate evidence from a genuinely native desktop can satisfy
  `native_compositor`. The installed compositor and the display child still
  use the old stack. Never mark the diagnostic bundle desktop-qualified.

Upstream: [NativeMetal](https://github.com/UniXNU/NativeMetal) and the
[UniXNU GPU porting guide](https://unixnu.com/porting/gpu). This fork is independent;
its board support is not an upstream verification claim.

Historical 1b56489 result (0x17b, 26C5035r, A680.1): the 7 benchmark cases and five
application modes above passed. Both CA modes **failed**. The sRGB case
produced eight correct moving frames and a visible window, but asynchronous
creation of the generic `fixed_frag_lph_cpf` fragment function aborted the
client. The textured CA case never completed a frame. The generic input
had 4,840 blocks and 28,925 definitions. The unconstrained attempt entered
IR3 spill, reached a 2.4 GiB physical footprint and stalled on renderer
destruction. Disabling private scratch alone exposed an RA failure; the
SQ2 budget now rejects that shader before finalization. This is not a fix
for that shader. Do not remove the guard to bypass the failure. Remaining:
reduce generic IR pressure / support bounded scratch and large programs,
pass both CA cases including teardown, then demonstrate actual native
WindowServer operation independently of the application renderer.

## Gen6 large programs and private memory

The bundle uses `sparse_ir3.py` to rebuild two SHA-pinned Mesa IR3 objects
in the temporary NFS slot. The original checkout, archives and build files
stay untouched. The original instruction transfer, loop cost and phi handling
are retained, but the next-use tables store only live-in/out names. The
sparse tables have a 64 MiB limit. The real IR3 liveness bitsets are
limited to 112 MiB at each allocation before and after spilling. The NIR
block/definition estimate has separate pre/post limits of 224/192 Mi pairs
only for this backend. Large fragment programs avoid speculative clones
and aggressive uniform hoisting, use one wave size, and keep AIR half types.

- A680 has four SPs with 8192 fibers each. Private memory is a checked,
  read/write leased BO, rounded to a power of two from 512 to 4096 B/item,
  no more than 128 MiB per BO and 192 MiB retained per device. Program the
  per-SP size, not the BO size, into both the size and stack-offset registers.
- Validate all shader bytes; SP instruction size is the full length while
  CP_LOAD_STATE6 preloads at most 64 blocks. Cap at 8192 blocks/program.
  The combined VS+FS constant file is limited to 512 aligned vec4s.
- `test-quartz.py` compiles the build host's installed QuartzCore library,
  not the board's. `spx-window BUNDLE --quartz-half` uses the SPX library in
  a private process with fc_generic=1, other constants zero and native half
  types. `--quartz` is a widening comparison, **not** the production mode.
  The separate real `--ca` and `--ca-texture` cases select more complex
  pipeline variants than the synthetic choice of constants. These use the
  CPU/footprint watchdog and the same rendering queue as the candidate.
- A pre-fix SPX bundle compiled the real 451200 B, 3525-block fragment
  variant (48 registers, 1536 B private, 412 vec4s). The non-textured
  CARenderer completed eight exact frames and normal teardown. The stress
  test `IR3_SHADER_DEBUG=spillall` with `--layers` exercised VS scratch on
  hardware; this variable must **not** be set for ordinary tests.
- The following textured trial linked the generic PSO (including 3D LUT
  bindings), submitted 3 draws and failed the first frame at fence 6274.
  GPU recovery recorded one hang and one recovery, no replay. Do not count
  command-buffer completion as success. The observed RBBM status 0xc10005
  included VPC_BUSY. A host reproducer showed the PC PSIZE bit missing
  despite a VPC point-size export, and stale VFD attributes after switching
  to vertex-ID processing. The packet changes now agree on PSIZE and reset
  the per-pipeline fetch state; a new clean-boot board test is required
  to establish causality or claim a fix. Revalidate the whole benchmark,
  scratch stress, both CA modes, desktop and GPU health on the exact build.

No desktop release: a client-owned Metal texture passed to AppKit is not
an exclusively native WindowServer. No system marker, firmware changes
or desktop qualification report are produced by the tests.

## SkyLight PSO and prefetch, SQ2

The 0x07b boot experiment changed only NVMe parallel verification. With
the previous native executable, WindowServer activated the Metal compositor
but aborted on SkyLight SimpleVertex + SimpleTextureFragment. An isolated
probe of the device's own library linked these stages and reported one
initial texture prefetch, which the former A680 path explicitly rejected.
Gen6 now emits the hardware load control, up to four validated bindless
commands and index words, and resets them when the PSO changes. Use A6xx
bit positions (not A7xx). Linear centroid and sample IDs follow ir3_bary.
The render path handles linear BGRA/RGBA sRGB, RGB/BGR10A2 and RGBA16Float
alongside 8-bit UNORM. Private WindowServer BGR10_XR uses the same internal
FP16 convention as private BGRA10_XR; no new packed IOSurface interpretation.
These changes do not declare extended XR capability or desktop acceptance.
Require measured WindowServer stability, new boot identity, live image hash,
GPU diagnostics, and per-build application tests. The build baseline stays
0x17b; do not label the diagnostic 0x07b boot as 0x17b.

### Post-SkyLight compositor state

The previous 0x07b trial reached WindowServer with scanout activity but later
froze with a cursor. Early zero recovery counters do not diagnose the freeze.
Gen6 now handles explicit zero UBO descriptors, empty/outside clips, draw
parameter constants and linear staging copies. Texture prefetch indices are
checked against the active descriptor slice, not the backing allocation.
Use the actual SPX capabilities (one sample, no Apple3/4-specific compositor
overrides). Match the R32 SSBO descriptor for graphics reads independently
of half arithmetic. The bounded SPX native submit log records fence, draw
and target counts, not addresses or frame contents.

Qualification still requires the complete on-device desktop and hardware
tests. A launcher process, a visible pointer or DPU flips alone do not pass.
