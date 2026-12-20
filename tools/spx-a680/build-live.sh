#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build just the offscreen runner, never a system Metal.bundle.
set -euo pipefail
[[ ( $# == 1 || $# == 2 ) && -d "$1" && ! -L "$1" && $(uname -sm) == 'Darwin arm64' ]] || exit 64
out=$(cd "$1" && pwd -P)
[[ ! -e "$out/spx-a680" && ! -L "$out/spx-a680" ]] || exit 73
cd "$(dirname "$0")/../.."
work=$(mktemp -d "$out/.spx-live.XXXXXXXX")
trap 'python3 -IB -c "import shutil,sys;shutil.rmtree(sys.argv[1])" "$work"' EXIT
export TMPDIR="$work" CLANG_MODULE_CACHE_PATH="$work/modules" CARGO_HOME="$work/cargo"
export CARGO_TARGET_DIR="$work/obj" CARGO_INCREMENTAL=0 CARGO_NET_OFFLINE=true
export CARGO_PROFILE_RELEASE_PANIC=abort CARGO_PROFILE_RELEASE_LTO=false
export MACOSX_DEPLOYMENT_TARGET=27.0 RUSTFLAGS='-C target-cpu=generic'
if [[ $# == 2 ]]; then
  # Only the declared A680.1 AIR fixture is allowed. Never ship an API that
  # takes a shader, a command stream or an address from the CLI.
  cp "$2" "$work/scale.ir3"
  test "$(shasum -a 256 "$work/scale.ir3" | cut -d' ' -f1)" = eca5c79e27225cf9e93fd551044e1b537e5494e9fc9a6b584d75dccc9e9bbe5a
  export NM_SPX_SCALE_BIN="$work/scale.ir3" RUSTFLAGS="$RUSTFLAGS --cfg nm_spx_fixture"
fi
unset RUSTC_WRAPPER RUSTC_WORKSPACE_WRAPPER CARGO_ENCODED_RUSTFLAGS
SDKROOT=$(xcrun --sdk macosx --show-sdk-path)
export SDKROOT
triple=aarch64-apple-darwin
cargo build --locked --offline --release --target "$triple" -p backend-xnu-adreno \
  --features spx-a680 --example spx-a680
exe="$CARGO_TARGET_DIR/$triple/release/examples/spx-a680"
python3 -B tools/spx-a680/audit.py "$exe"
otool -L "$exe" > "$work/deps"
cat "$work/deps"
if grep -Eiq 'turnip|vulkan|libllvm|Metal.framework|@rpath|@loader_path' "$work/deps"; then exit 65; fi
codesign --verify --strict "$exe"
shasum -a 256 "$exe"
mv "$exe" "$out/spx-a680"
