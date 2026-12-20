# Surface Pro X SQ2 — NativeMetal ARM64 bring-up

This is a **user-mode driver prototype**, not a replacement for the installed Metal plugin.
It builds one thin macOS 27 library, not a device image. The normal Metal device path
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
* The first offscreen operation uses two dedicated 4 KiB pages. The only generated
  IB is a bounded 256-byte CP_MEM_WRITE + CP_WAIT_MEM_WRITES + CP_MEMCPY + wait/idle.
  The XNU ring owns the fence. Successful completion also requires exact readback of
  both pages, including all guard bytes, and no change to the suspend count.
  There is no external BO import, caller-selected GPU address or raw-IB API in this probe.
* The library exports the native AIR compile/free functions and
  `nm_spx_a680_blit_probe` (see [spx.h](spx.h)). Its argument is a retained accelerator
  service for this board. It is not a generic Apple GPU test. The hardware entry
  has **not** been run on an SQ2.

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
in-memory MTLB fixture. No AIR files, SDK, firmware or generated shader caches are shipped.

The SQ2 recipe starts at `arm64-apple-macos27.0` with branch protection disabled and
`aarch64-apple-darwin` Rust. No arm64e intermediate, PAC renaming, lowering, subtype
rewrite, post-link instruction patch or fallback to the legacy plugin is used. Do
not use the upstream arm64e plugin builder for SQ2. The audit checks Mach-O CPU type
and subtype, disassembled PAC-family instructions, and authenticated sections and
relocations reported by LLVM. It is a rejection gate, not a binary converter.

## Validation and limits

* The host workspace suite ran 134 tests successfully including 5 new SQ2 tests.
  The SQ2 peer executes only the expected test blit in memory; it checks the
  command packet header values, offsets, readback and failure handling.
* On the Apple Silicon build host, the six example shaders (vertex, fragment,
  compute) produced NIR, IR3 and disassembly on each of the A680.1, A740 and A750
  compiler targets. A680.0 remained unsupported. This does not establish shader
  execution or image correctness on a physical Adreno.
* Next: validate the private blit on a matched kernel, add an A6xx-specific compute
  dispatcher and descriptors, then SYSMEM draw state, cache and restore ordering,
  tiling/UBWC and display integration. The upstream A7xx Objective-C++ frontend is
  **not** enabled for SQ2. Do not install the test library into WindowServer.

Upstream: [NativeMetal](https://github.com/UniXNU/NativeMetal) and the
[UniXNU GPU porting guide](https://unixnu.com/porting/gpu). This fork is independent;
its board support is not an upstream verification claim.
