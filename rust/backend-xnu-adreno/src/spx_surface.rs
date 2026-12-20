// SPDX-License-Identifier: BSD-2-Clause-Patent
//! A6xx gen2 2D color pass. Private UBWC3 target -> linear IOSurface.
//! Never pair an A7xx UBWC4 companion with the SPX display.
use super::{Error, PAGE, Sq2Blit, VA_BASE, VA_END, XnuAdrenoTransport, pkt, request};
use metal_plan::GpuBackendPrimitives;
use native_metal_schema::{CoherencyMode, PixelFormat, ResourceKind};

const W: usize = 256;
const H: usize = 128;
const STRIDE: usize = W * 4;
const BYTES: usize = STRIDE * H;
const FLAGS: usize = PAGE;
const MARKER: u32 = 0x6805_0101;
const RGBA: u32 = 0x30; // WZYX; supply bytes in BGRA order to both sides
const UBWC3: u32 = (3 << 8) | (1 << 12);
const FLAG_PITCH: u32 = 1 | ((FLAGS as u32 >> 9) << 11);

fn range(a: u64, len: usize) -> Result<(), Error> {
    if !a.is_multiple_of(PAGE as u64)
        || a < VA_BASE
        || a.checked_add(len as u64).is_none_or(|e| e > VA_END)
    {
        return Err(Error::InvalidArgument("A680 surface aperture"));
    }
    Ok(())
}

fn regs(ib: &mut Vec<u32>, reg: u32, values: &[u32]) {
    let parity = |x: u32| 1 ^ (x.count_ones() & 1);
    let n = values.len() as u32;
    ib.push(0x4000_0000 | (parity(reg) << 27) | (reg << 8) | (parity(n) << 7) | n);
    ib.extend_from_slice(values);
}

fn addr(a: u64, pitch: u32) -> [u32; 3] {
    [a as u32, (a >> 32) as u32, pitch]
}

// A680: 4 CCUs, 64 KiB per depth/color cache. FDL6 one-layer,
// 1x BGRA8: 16x4 blocks, flags pitch 64, 32 rows rounded up to 4 KiB.
// No GMEM tiling, no debug/ECO register pokes, no display registers.
fn setup(dst: u64, compressed: bool, clear: bool) -> Vec<u32> {
    let mut ib = vec![pkt(0x26, 0), pkt(0x65, 1), 12]; // idle, RM6_BLIT2DSCALE
    regs(&mut ib, 0x8e07, &[64 << 23]); // RB_CCU_CNTL: sysmem
    regs(&mut ib, 0x8c01, &[0]);
    let control = (0xf << 20) | (RGBA << 8) | ((clear as u32) << 7);
    regs(&mut ib, 0x8c00, &[control]); // RB_A2D_BLT_CNTL
    regs(&mut ib, 0x8400, &[control]); // GRAS
    regs(&mut ib, 0xacc0, &[(0xf << 12) | (RGBA << 3)]); // A6xx SP_A2D_OUTPUT_INFO
    let offset = if compressed { FLAGS as u64 } else { 0 };
    regs(
        &mut ib,
        0x8c17,
        &[RGBA | if compressed { UBWC3 } else { 0 }],
    );
    regs(&mut ib, 0x8c18, &addr(dst + offset, (STRIDE >> 6) as u32));
    let flag = if compressed {
        addr(dst, FLAG_PITCH)
    } else {
        [0; 3]
    };
    regs(&mut ib, 0x8c20, &flag);
    ib
}
fn finish(ib: &mut Vec<u32>, status: u64) {
    // The CCU event writes to an owned scratch page, never into the image.
    // XNU emits the ring CACHE_FLUSH_TS. No user-supplied wait address.
    ib.extend([
        pkt(0x26, 0),
        pkt(0x46, 4),
        0x1d,
        status as u32,
        (status >> 32) as u32,
        MARKER,
        pkt(0x26, 0),
        pkt(0x12, 0),
        pkt(0x13, 0),
    ]);
}
const BANDS: [(u32, u32, [u8; 4]); 4] = [
    (0, 64, [66, 38, 26, 255]),
    (64, 128, [141, 199, 32, 255]),
    (128, 192, [48, 188, 255, 255]),
    (192, 256, [88, 76, 234, 255]),
];
fn clear_pass(dst: u64, status: u64, compressed: bool) -> Vec<u32> {
    let mut ib = setup(dst, compressed, true);
    for (x, right, c) in BANDS {
        regs(&mut ib, 0x8405, &[x, ((H as u32 - 1) << 16) | (right - 1)]);
        regs(&mut ib, 0x8c2c, &c.map(u32::from));
        ib.extend([pkt(0x26, 0), pkt(0x2c, 1), 3]); // CP_BLIT / BLIT_OP_SCALE
    }
    finish(&mut ib, status);
    ib
}
fn resolve(src: u64, dst: u64, status: u64) -> Vec<u32> {
    let mut ib = setup(dst, false, false);
    // A6xx TPL1_A2D registers (not the relocated A7xx 0xb2c0 bank).
    regs(
        &mut ib,
        0xb4c0,
        &[
            RGBA | UBWC3 | (1 << 20) | (1 << 22),
            W as u32 | ((H as u32) << 15),
        ],
    );
    regs(
        &mut ib,
        0xb4c2,
        &addr(src + FLAGS as u64, ((STRIDE >> 6) << 9) as u32),
    );
    regs(&mut ib, 0xb4ca, &addr(src, FLAG_PITCH));
    let x = W as u32 - 1;
    let y = H as u32 - 1;
    regs(&mut ib, 0x8401, &[0, x << 8, 0, y << 8, 0, x | (y << 16)]);
    ib.extend([pkt(0x26, 0), pkt(0x2c, 1), 3]);
    finish(&mut ib, status);
    ib
}

fn check_frame(frame: &[u8]) -> Result<(), Error> {
    if frame.len() != BYTES {
        return Err(Error::InvalidArgument("IOSurface size"));
    }
    for (i, pixel) in frame.chunks_exact(4).enumerate() {
        if pixel != BANDS[(i % W) / 64].2 {
            eprintln!("A680 mismatch at {},{}: {:?}", i % W, i / W, pixel);
            return Err(Error::InvalidArgument("IOSurface pixels"));
        }
    }
    Ok(())
}

impl<T: XnuAdrenoTransport> Sq2Blit<T> {
    // SAFETY: the caller owns an exclusive, locked, contiguous CPU mapping for
    // the exact extent. The connection and import are gone before unlock.
    unsafe fn present_test(mut self, address: u64, ubwc: bool) -> Result<u64, Error> {
        if address == 0 || address % 4096 != 0 || address.checked_add(BYTES as u64).is_none() {
            return Err(Error::InvalidArgument("unaligned IOSurface"));
        }
        let b = &mut self.inner;
        let before = b.poll_status()?;
        let mut req = request();
        req.kind = ResourceKind::ExternalIoSurface as u16;
        req.pixel_format = PixelFormat::Bgra8Unorm as u16;
        req.external_handle = Some(address);
        req.visibility.coherency_mode = CoherencyMode::HostImportExplicitMaint as u32;
        req.size_bytes = BYTES as u64;
        req.width = W as u32;
        req.height = H as u32;
        req.stride_bytes = STRIDE as u32;
        let dst = b.allocate_or_import(&req)?;
        let va = dst.gpu_addr.va;
        range(va, BYTES)?;
        if !b.is_imported_id(dst.token.id) || dst.gpu_addr.size_bytes < BYTES as u64 {
            return Err(Error::AbiMismatch("linear BGRA8 import"));
        }
        let stat = b.allocate_or_import(&request())?;
        let status = stat.gpu_addr.va;
        range(status, PAGE)?;
        if (va..va + BYTES as u64).contains(&status) {
            return Err(Error::InvalidArgument("status alias"));
        }
        b.make_gpu_visible(dst.token)?;
        let mut private = None;
        if ubwc {
            let mut own = request();
            let size = FLAGS + BYTES + PAGE;
            own.size_bytes = size as u64;
            own.width = size as u32;
            own.stride_bytes = size as u32;
            let image = b.allocate_or_import(&own)?;
            let base = image.gpu_addr.va;
            range(base, size)?;
            if image.gpu_addr.size_bytes < size as u64
                || (base < va + BYTES as u64 && va < base + size as u64)
                || (base..base + size as u64).contains(&status)
            {
                return Err(Error::InvalidArgument("UBWC range"));
            }
            let mut init = vec![0; size];
            init[..FLAGS].fill(0x1f);
            init[FLAGS + BYTES..].fill(0x5c);
            b.write_bo(image.token, 0, &init)?;
            b.make_gpu_visible(image.token)?;
            private = Some(image);
        }
        let mut passes = Vec::new();
        if let Some(ref image) = private {
            passes.push(clear_pass(image.gpu_addr.va, status, true));
            passes.push(resolve(image.gpu_addr.va, va, status));
        } else {
            passes.push(clear_pass(va, status, false));
        }
        let mut last = 0;
        for ib in passes {
            let mut marker = [0xa5; PAGE];
            b.write_bo(stat.token, 0, &marker)?;
            b.make_gpu_visible(stat.token)?;
            let f = b.submit_ibs(&[&ib], None, 0)?;
            if !b.wait(f, 1_000_000_000)? {
                return Err(Error::InvalidArgument("A2D fence timeout"));
            }
            let after = b.poll_status()?;
            if after.suspends != before.suspends {
                return Err(Error::GpuSuspended {
                    suspends_before: before.suspends,
                    suspends_after: after.suspends,
                });
            }
            b.make_cpu_visible(stat.token)?;
            marker[..4].copy_from_slice(&MARKER.to_le_bytes());
            if b.read_bo(stat.token, 0, PAGE)? != marker {
                return Err(Error::InvalidArgument("CCU marker/guard"));
            }
            b.retire(f)?;
            last = f.value;
        }
        if let Some(image) = private {
            b.make_cpu_visible(image.token)?;
            let flags = b.read_bo(image.token, 0, FLAGS)?;
            if flags.iter().all(|&x| x == 0x1f)
                || b.read_bo(image.token, (FLAGS + BYTES) as u64, PAGE)? != [0x5c; PAGE]
            {
                return Err(Error::InvalidArgument("UBWC flags or trailing guard"));
            }
            b.free_bo(image.token)?;
        }
        b.make_cpu_visible(dst.token)?;
        check_frame(&b.read_bo(dst.token, 0, BYTES)?)?;
        b.free_bo(stat.token)?;
        b.free_bo(dst.token)?;
        Ok(last)
    }
}

#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
#[unsafe(no_mangle)]
/// # Safety
/// Only called by the matched test frontend with an exclusively locked IOSurface.
pub unsafe extern "C" fn nm_spx_surface_pass(
    service: u32,
    base: *mut u8,
    bytes: usize,
    mode: u32,
) -> u64 {
    if base.is_null() || bytes != BYTES || mode > 1 || service == 0 {
        return 0;
    }
    let result = crate::transport::iokit::IoKitAdrenoTransport::open(service)
        .and_then(|t| Sq2Blit::open(t, 1))
        .and_then(|d| unsafe { d.present_test(base as u64, mode == 1) });
    match result {
        Ok(f) => f,
        Err(e) => {
            eprintln!("A680 surface: {e:?}");
            0
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn spx_color_and_resolve_contract() {
        let a = 0x1_0010_0000;
        let b = 0x1_0020_0000;
        let s = 0x1_0030_0000;
        assert!(range(0x1_ffff_f000, BYTES).is_err());
        assert!(range(a + 4, BYTES).is_err());
        let paint = clear_pass(a, s, true);
        assert_eq!(
            paint.windows(2).filter(|v| v == &[0x702c0001, 3]).count(),
            4
        );
        assert!(paint.windows(3).any(|v| v == [0x101000, 1, 16]));
        assert!(paint.windows(3).any(|v| v == [0x100000, 1, 0x4001]));
        let copy = resolve(a, b, s);
        assert!(copy.windows(3).any(|v| v == [0x101000, 1, 0x2000]));
        assert!(copy.windows(3).any(|v| v == [0x200000, 1, 16]));
        let mut buf = vec![0; BYTES];
        for row in buf.chunks_exact_mut(STRIDE) {
            for (left, right, c) in BANDS {
                for px in row[4 * left as usize..4 * right as usize].chunks_exact_mut(4) {
                    px.copy_from_slice(&c);
                }
            }
        }
        assert!(check_frame(&buf).is_ok());
        buf[BYTES - 1] ^= 1;
        assert!(check_frame(&buf).is_err());
        assert!(check_frame(&buf[..BYTES - 4]).is_err());
    }

    #[test]
    fn spx_a2d_packets_stay_in_gen6_registers() {
        let a = 0x1_0010_0000;
        let b = 0x1_0020_0000;
        let s = 0x1_0030_0000;
        for (batch, clears) in [(clear_pass(b, s, false), 4), (clear_pass(a, s, true), 4),
                                (resolve(a, b, s), 1)] {
            let mut rest = batch.as_slice();
            let mut draws = 0;
            let mut flushes = 0;
            while !rest.is_empty() {
                let h = rest[0];
                let n = match h >> 28 {
                    4 => {
                        let reg = (h >> 8) & 0x3ffff;
                        let count = h & 127;
                        assert_eq!((h & 255).count_ones() % 2, 1);
                        assert_eq!(((h >> 8) & 0xfffff).count_ones() % 2, 1);
                        assert!(matches!((reg,count),
                            (0x8e07|0x8c01|0x8c00|0x8400|0xacc0|0x8c17,1)
                            | (0x8c18|0x8c20|0xb4c2|0xb4ca,3)
                            | (0x8405|0xb4c0,2) | (0x8401,6) | (0x8c2c,4)));
                        count
                    }
                    7 => {
                        let count = h & 0x3fff;
                        assert_eq!((h & 65535).count_ones() % 2, 1);
                        assert_eq!(((h >> 16) & 255).count_ones() % 2, 1);
                        match ((h >> 16) & 127, count) {
                            (0x26|0x12|0x13,0) => (),
                            (0x65,1) => assert_eq!(rest[1],12),
                            (0x2c,1) => {assert_eq!(rest[1],3);draws+=1;},
                            (0x46,4) => {
                                flushes+=1;
                                assert_eq!(&rest[1..5], &[0x1d,0x300000,1,MARKER]);
                            }
                            _ => panic!("unexpected opcode"),
                        }
                        count
                    }
                    _ => panic!("unexpected packet"),
                };
                rest = &rest[n as usize + 1..];
            }
            assert_eq!((draws,flushes),(clears,1));
        }
    }
}
