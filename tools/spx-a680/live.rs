// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offscreen A680.1 acceptance tool. No plugin registration or display access.
#[cfg(not(all(target_os = "macos", target_arch = "aarch64")))]
fn main() {
    eprintln!("requires arm64 macOS and a Surface Pro X Adreno 680.1");
    std::process::exit(78);
}

#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
fn main() -> Result<(), String> {
    use backend_xnu_adreno::spx_a680::Sq2Blit;
    use backend_xnu_adreno::transport::iokit::IoKitAdrenoTransport;
    use std::ffi::{c_char, c_void};

    #[link(name = "IOKit", kind = "framework")]
    unsafe extern "C" {
        fn IOServiceMatching(name: *const c_char) -> *mut c_void;
        fn IOServiceGetMatchingService(port: u32, matching: *mut c_void) -> u32;
        fn IORegistryEntryGetParentEntry(entry: u32, plane: *const c_char, parent: *mut u32)
        -> i32;
        fn IOObjectConformsTo(object: u32, class: *const c_char) -> u32;
        fn IOObjectRelease(object: u32) -> i32;
    }

    struct Service(u32);
    impl Drop for Service {
        fn drop(&mut self) {
            // SAFETY: each instance owns a single +1 IOKit object.
            unsafe {
                IOObjectRelease(self.0);
            }
        }
    }

    let args: Vec<_> = std::env::args().skip(1).collect();
    let mode = match args.as_slice() {
        [m] if matches!(m.as_str(), "--check" | "--blit" | "--tile") => m.as_str(),
        #[cfg(nm_spx_fixture)]
        [m] if m == "--scale" => m.as_str(),
        _ => {
            return Err(
                "usage: spx-a680 --check | --blit | --tile [or --scale on a fixture build]".into(),
            );
        }
    };
    // Check the provider before opening the accelerator. Apple's other AGX
    // services are not NativeAdreno devices. GetMatchingService consumes dict.
    let accelerator = unsafe {
        let dict = IOServiceMatching(c"AGXAccelerator".as_ptr());
        if dict.is_null() {
            return Err("missing matching dictionary".into());
        }
        let svc = IOServiceGetMatchingService(0, dict);
        if svc == 0 {
            return Err("no AGXAccelerator".into());
        }
        let svc = Service(svc);
        let mut parent = 0;
        if IORegistryEntryGetParentEntry(svc.0, c"IOService".as_ptr(), &mut parent) != 0
            || parent == 0
        {
            return Err("no accelerator parent".into());
        }
        let parent = Service(parent);
        if IOObjectConformsTo(parent.0, c"NativeAdrenoGpuPublished".as_ptr()) == 0 {
            return Err("not a NativeAdrenoGpuPublished child".into());
        }
        svc
    };
    let transport =
        IoKitAdrenoTransport::open(accelerator.0).map_err(|e| format!("IOKit open: {e:?}"))?;
    let device = Sq2Blit::open(transport, 1).map_err(|e| format!("ABI or queue: {e:?}"))?;
    let (p, d) = device.profile();
    println!(
        "driver=NativeMetal-A680 abi={} chip={:#010x} gmem={} ubwc={} input={} output={} params={:#x} device={:#x}",
        p.abi_version,
        d.chip_id,
        d.gmem_bytes,
        d.ubwc_version,
        p.input_bits,
        p.output_bits,
        p.flags,
        d.flags
    );
    let report = match mode {
        "--check" => {
            println!("profile=PASS submitted=0");
            return Ok(());
        }
        "--blit" => device.blit_readback().map_err(|e| format!("blit: {e:?}"))?,
        #[cfg(nm_spx_fixture)]
        "--scale" => {
            let (stats, values) = device
                .scale_and_offset()
                .map_err(|e| format!("scale: {e:?}"))?;
            println!(
                "shader=scale_and_offset samples={} first={} last={} match=YES",
                values.len(),
                values[0],
                values[values.len() - 1]
            );
            stats
        }
        "--tile" => {
            // Odd dimensions, independent source and destination padding.
            let pixels: Vec<u8> = (0..23u8)
                .flat_map(|y| (0..31u8).flat_map(move |x| [x * 7, y * 11, x ^ y, 255]))
                .collect();
            let (report, got) = device
                .copy_bgra8(&pixels, 31, 23)
                .map_err(|e| format!("tile: {e:?}"))?;
            if got != pixels {
                return Err("tile output mismatch".into());
            }
            println!(
                "bgra8=31x23 pixels={} payload={} match=YES",
                got.len() / 4,
                got.len()
            );
            report
        }
        _ => unreachable!(),
    };
    println!(
        "mode={mode} fence={} verified_bytes={} command_dwords={} guard=PASS",
        report.fence, report.verified_bytes, report.command_dwords
    );
    Ok(())
}
