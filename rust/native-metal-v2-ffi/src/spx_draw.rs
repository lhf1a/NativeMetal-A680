// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Single-attachment Gen6 path. The same checked device owns the code page,
//! bounded SYSMEM target, completion page and final linear IOSurface import.
use super::*;
use backend_xnu_adreno::spx_a680::SQ2_CHIP;
use native_metal_schema::NmResourceDescriptor;

const PAGE: usize = 4096;
const WIDTH: usize = 256;
const HEIGHT: usize = 128;
const FRAME: usize = WIDTH * HEIGHT * 4;
const CLEAR: u32 = 0xff211812;
const INK: u32 = 0xff00ff00;
const STAMP: u32 = 0x6805_d001;
type Backend = XnuAdrenoBackend<ActiveTransport>;
type ResultCode<T> = Result<T, i32>;

unsafe extern "C" {
    fn nm_spx_build_triangle(
        mtlb: *const u8,
        length: usize,
        page: *mut u8,
        code: u64,
        target: u64,
        status: u64,
        ib: *mut u32,
        cap: usize,
    ) -> usize;
}

fn request(size: usize) -> ResourceAllocRequest {
    ResourceAllocRequest {
        kind: ResourceKind::Buffer as u16,
        size_bytes: size as u64,
        align_bytes: PAGE as u32,
        layout: ImageLayout::Linear as u16,
        pixel_format: PixelFormat::None as u16,
        width: size as u32,
        height: 1,
        stride_bytes: size as u32,
        visibility: NmVisibilityContract {
            coherency_mode: CoherencyMode::OwnedCoherent as u32,
            cpu_access_mask: 3,
            gpu_access_mask: 3,
            capability_flags: 0,
        },
        external_handle: None,
    }
}

fn backend_error(e: backend_xnu_adreno::XnuAdrenoError) -> i32 {
    eprintln!("SPX Gen6: {e:?}");
    NM_V2_ERR_BACKEND
}

fn valid_allocation(desc: &NmResourceDescriptor, size: usize) -> bool {
    let a = desc.gpu_addr.va;
    a >= 1 << 32
        && a.is_multiple_of(4096)
        && a <= (2u64 << 32) - size as u64
        && desc.gpu_addr.size_bytes >= size as u64
}

fn submit(b: &mut Backend, words: &[u32], initial: u64) -> ResultCode<u64> {
    let fence = b.submit_ibs(&[words], None, 0).map_err(backend_error)?;
    if !b.wait(fence, 1_000_000_000).map_err(backend_error)? {
        return Err(NM_V2_ERR_TIMEOUT);
    }
    if b.poll_status().map_err(backend_error)?.suspends != initial {
        return Err(NM_V2_ERR_FAULT);
    }
    b.retire(fence).map_err(backend_error)?;
    Ok(fence.value)
}

// Screen-space vertices (32,112), (224,112), (128,16). The diagonal
// boundaries run through pixel centers. Allow either fill convention on
// the boundary, but never accept a third color, a blank frame or a box.
fn verify_pixels(frame: &[u8]) -> ResultCode<()> {
    if frame.len() != FRAME {
        return Err(NM_V2_ERR_INVALID_ARG);
    }
    let mut ink = 0;
    let mut bad = 0;
    for (idx, chunk) in frame.chunks_exact(4).enumerate() {
        let x = (idx % WIDTH) as i32;
        let y = (idx / WIDTH) as i32;
        let c = u32::from_le_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]);
        let edge = (2 * y + 1 - 32) - (2 * x + 1 - 256).abs();
        let on = y < 112 && edge > 0;
        let off = y >= 112 || edge < 0;
        ink += usize::from(c == INK);
        if (on && c != INK) || (off && c != CLEAR) || (c != INK && c != CLEAR) {
            if bad < 3 {
                eprintln!("SPX mismatch x={x} y={y} pixel={c:#010x}");
            }
            bad += 1;
        }
    }
    eprintln!("SPX SYSMEM pixels={} ink={ink} bad={bad}", frame.len() / 4);
    if bad != 0 {
        Err(NM_V2_ERR_FAULT)
    } else {
        Ok(())
    }
}

fn render(b: &mut Backend, cpu: u64, library: &[u8]) -> ResultCode<(u64, u64)> {
    if b.device_info().chip_id != SQ2_CHIP || b.device_info().ubwc_version != 3 {
        return Err(NM_V2_ERR_UNSUPPORTED);
    }
    let before = b.poll_status().map_err(backend_error)?.suspends;
    let code = b
        .allocate_or_import(&request(PAGE))
        .map_err(backend_error)?;
    let status = b
        .allocate_or_import(&request(PAGE))
        .map_err(backend_error)?;
    let rt = b
        .allocate_or_import(&request(FRAME + 2 * PAGE))
        .map_err(backend_error)?;
    let mut ios = request(FRAME);
    ios.kind = ResourceKind::ExternalIoSurface as u16;
    ios.pixel_format = PixelFormat::Bgra8Unorm as u16;
    ios.width = WIDTH as u32;
    ios.height = HEIGHT as u32;
    ios.stride_bytes = (WIDTH * 4) as u32;
    ios.external_handle = Some(cpu);
    ios.visibility.coherency_mode = CoherencyMode::HostImportExplicitMaint as u32;
    let dst = b.allocate_or_import(&ios).map_err(backend_error)?;
    if !b.is_imported_id(dst.token.id) {
        return Err(NM_V2_ERR_BACKEND);
    }
    let mut ranges = Vec::new();
    for (r, len) in [
        (&code, PAGE),
        (&status, PAGE),
        (&rt, FRAME + 2 * PAGE),
        (&dst, FRAME),
    ] {
        if !valid_allocation(r, len) {
            return Err(NM_V2_ERR_BACKEND);
        }
        let a = r.gpu_addr.va;
        let end = a + len as u64;
        if ranges.iter().any(|&(start, stop)| start < end && a < stop) {
            return Err(NM_V2_ERR_BACKEND);
        }
        ranges.push((a, end));
    }
    let mut program = [0u8; PAGE];
    let mut words = [0u32; 1024];
    let target = rt.gpu_addr.va + PAGE as u64;
    let n = unsafe {
        nm_spx_build_triangle(
            library.as_ptr(),
            library.len(),
            program.as_mut_ptr(),
            code.gpu_addr.va,
            target,
            status.gpu_addr.va,
            words.as_mut_ptr(),
            words.len(),
        )
    };
    if n == 0 || n > words.len() {
        return Err(NM_V2_ERR_EMIT);
    }
    let mut clear = vec![0x5a; FRAME + 2 * PAGE];
    for pixel in clear[PAGE..PAGE + FRAME].chunks_exact_mut(4) {
        pixel.copy_from_slice(&CLEAR.to_le_bytes());
    }
    let mut marker = [0xa5u8; PAGE];
    for (obj, data) in [
        (&code, program.as_slice()),
        (&status, marker.as_slice()),
        (&rt, clear.as_slice()),
    ] {
        b.write_bo(obj.token, 0, data).map_err(backend_error)?;
        b.make_gpu_visible(obj.token).map_err(backend_error)?;
    }
    let draw = submit(b, &words[..n], before)?;
    eprintln!("SPX draw fence={draw}");
    for r in [&status, &code, &rt] {
        b.make_cpu_visible(r.token).map_err(backend_error)?;
    }
    marker[..4].copy_from_slice(&STAMP.to_le_bytes());
    let result = b.read_bo(rt.token, 0, clear.len()).map_err(backend_error)?;
    if result[..PAGE] != clear[..PAGE]
        || result[PAGE + FRAME..] != clear[PAGE + FRAME..]
        || b.read_bo(status.token, 0, PAGE).map_err(backend_error)? != marker
        || b.read_bo(code.token, 0, PAGE).map_err(backend_error)? != program
    {
        eprintln!("SPX Gen6 guard/marker mismatch");
        return Err(NM_V2_ERR_FAULT);
    }
    let frame = &result[PAGE..PAGE + FRAME];
    verify_pixels(frame)?;
    // Only publish a verified target. Copy by CP, not via a CPU upload.
    b.make_gpu_visible(dst.token).map_err(backend_error)?;
    let dest = dst.gpu_addr.va;
    let copy = [
        0x70758005,
        (FRAME / 4) as u32,
        target as u32,
        (target >> 32) as u32,
        dest as u32,
        (dest >> 32) as u32,
        0x70928000,
        0x70268000,
    ];
    let copied = submit(b, &copy, before)?;
    b.make_cpu_visible(dst.token).map_err(backend_error)?;
    if b.read_bo(dst.token, 0, FRAME).map_err(backend_error)? != frame {
        return Err(NM_V2_ERR_FAULT);
    }
    for d in [dst, rt, status, code] {
        b.free_bo(d.token).map_err(backend_error)?;
    }
    Ok((draw, copied))
}

/// # Safety
/// The matched client owns the device, sealed test MTLB, and one locked
/// 256x128x4 BGRA8 IOSurface until the device is closed on any error.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nm_v2_spx_triangle(
    dev: *mut NmV2Device,
    pixels: *mut u8,
    bytes: usize,
    mtlb: *const u8,
    length: usize,
    fences: *mut u64,
) -> i32 {
    guard_ffi(|| {
        if dev.is_null()
            || pixels.is_null()
            || bytes != FRAME
            || pixels as usize % PAGE != 0
            || (pixels as usize).checked_add(bytes).is_none()
            || mtlb.is_null()
            || !(32..=65536).contains(&length)
            || fences.is_null()
        {
            return NM_V2_ERR_INVALID_ARG;
        }
        unsafe {
            fences.write(0);
            fences.add(1).write(0);
        }
        let d = unsafe { &*dev };
        let Ok(mut g) = d.inner.lock() else {
            return NM_V2_ERR_FAULT;
        };
        let blob = unsafe { std::slice::from_raw_parts(mtlb, length) };
        match render(&mut g.backend, pixels as u64, blob) {
            Ok((draw, copy)) => {
                unsafe {
                    fences.write(draw);
                    fences.add(1).write(copy);
                }
                NM_V2_OK
            }
            Err(e) => e,
        }
    })
}

// Allocation retained by the backend for exactly the queue lifetime.
pub(super) fn allocate_flush_page(b: &mut Backend) -> Result<u64, i32> {
    if b.device_info().chip_id != SQ2_CHIP { return Err(NM_V2_ERR_UNSUPPORTED); }
    let page = b.allocate_or_import(&request(PAGE)).map_err(backend_error)?;
    if !valid_allocation(&page, PAGE) { return Err(NM_V2_ERR_BACKEND); }
    b.write_bo(page.token, 0, &[0; PAGE]).map_err(backend_error)?;
    b.make_gpu_visible(page.token).map_err(backend_error)?;
    Ok(page.gpu_addr.va)
}
