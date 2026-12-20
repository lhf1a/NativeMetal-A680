# Surface Pro X SQ2 — NativeMetal ARM64 bring-up

This is a **user-mode driver prototype**, not a replacement for the installed Metal plugin.
The build outputs are diagnostic only, never a boot image. The normal Metal device path
still accepts only supported A7xx devices. Nothing registers an A680 MTLDevice or sends
the upstream A740 render IBs to a different generation.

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

Hardware evidence on §33, 26C5035r (2026-12-20):

* `spx-window BUNDLE --device` invokes the actual V2 backend constructor.
  It returned -2/null (client status 78). This is a hard release blocker:
  the default backend is A7xx only, not a portable A6xx command emitter.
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
* Next: implement the A680 render pipeline state and guarded VS/FS SYSMEM
  draw/restore path, then route the actual Metal frontend and validate
  IOSurface ownership/retirement under compositor load. Do not add A680
  to the A7xx allowlist, bypass the device gate, or publish test artifacts.

Upstream: [NativeMetal](https://github.com/UniXNU/NativeMetal) and the
[UniXNU GPU porting guide](https://unixnu.com/porting/gpu). This fork is independent;
its board support is not an upstream verification claim.
