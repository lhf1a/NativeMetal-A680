// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Opt-in Surface Pro X SQ2 backend. This is not an A7xx Metal device.
//! Separate, checked A6xx queue for SPX graphics, transfer and compute paths.
use super::{XnuAdrenoBackend, XnuAdrenoError as Error};
use crate::abi::{NativeAdrenoAbiDeviceInfo, NativeAdrenoAbiParams, device_flags, params_flags};
use crate::transport::XnuAdrenoTransport;
use metal_plan::{GpuBackendPrimitives, ResourceAllocRequest};
use native_metal_schema::{
    CoherencyMode, ImageLayout, NmVisibilityContract, PixelFormat, ResourceKind,
};

#[cfg(any(test, nm_spx_fixture))]
#[path = "spx_scale.rs"]
mod scale;

pub const SQ2_CHIP: u32 = 0x0608_0001;
const VA_BASE: u64 = 1 << 32;
const VA_END: u64 = 2 << 32;
const PAGE: usize = 4096;
const OFFSET: usize = 64;
const COUNT: usize = 64;

fn check_profile(p: &NativeAdrenoAbiParams, d: &NativeAdrenoAbiDeviceInfo) -> Result<(), Error> {
    if d.chip_id != SQ2_CHIP {
        return Err(Error::UnsupportedChip(d.chip_id));
    }
    // Kernel-published values, not a generic Snapdragon assumption.
    if d.uche_trap_base != 0x0001_ffff_ffff_f000
        || d.gmem_base != 0
        || d.gmem_bytes != 0x20_0000
        || d.ubwc_version != 3
        || d.highest_bank_bit != 16
        || d.ubwc_swizzle != 6
        || d.macrotile_mode != 1
        || d.va_start != VA_BASE
        || d.va_size != VA_END - VA_BASE
        || d.reserved != 0
        || !(33..=48).contains(&p.input_bits)
        || p.output_bits != 40
        || p.max_bo_bytes < PAGE as u64
        || d.flags & device_flags::CLIENT_IOVA == 0
        || p.flags & params_flags::OWNED_COHERENT == 0
        || d.flags & device_flags::CACHED_COHERENT == 0
    {
        return Err(Error::AbiMismatch(
            "SQ2 GPU geometry, aperture or coherent-BO contract",
        ));
    }
    Ok(())
}

// Adreno PM4 Type 7: the count and opcode have independent odd parity.
fn pkt(op: u32, n: u32) -> u32 {
    let parity = |v: u32| 1 ^ (v.count_ones() & 1);
    0x7000_0000 | (op << 16) | (parity(op) << 23) | n | (parity(n) << 15)
}

fn validate_pages(src: u64, dst: u64) -> Result<(), Error> {
    let page = |a: u64| (VA_BASE..VA_END).contains(&a) && a.is_multiple_of(PAGE as u64);
    if !page(src) || !page(dst) || src == dst {
        return Err(Error::InvalidArgument("invalid SQ2 blit pages"));
    }
    Ok(())
}

fn emit(src: u64, dst: u64, data: &[u32; COUNT]) -> Result<Vec<u32>, Error> {
    validate_pages(src, dst)?;
    let s = src + OFFSET as u64;
    let d = dst + OFFSET as u64;
    let mut ib = Vec::with_capacity(COUNT + 13);
    ib.extend([pkt(0x3d, COUNT as u32 + 2), s as u32, (s >> 32) as u32]); // CP_MEM_WRITE
    ib.extend(data);
    // SQ2: order CP writes before the dependent CP read. WAIT_MEM_WRITES
    // alone can retire the fence with old data in the destination.
    ib.extend([pkt(0x12, 0), pkt(0x13, 0)]); // WAIT_MEM_WRITES, WAIT_FOR_ME
    ib.extend([
        pkt(0x75, 5),
        COUNT as u32,
        s as u32,
        (s >> 32) as u32,
        d as u32,
        (d >> 32) as u32,
    ]);
    ib.extend([pkt(0x12, 0), pkt(0x26, 0)]); // wait writes, idle; kernel owns the fence
    Ok(ib)
}

// A single bounded tile. Different pitches expose mistaken row addressing.
// The source and destination have an untouched guard on every side.
#[derive(Clone, Copy)]
struct Tile {
    row: usize,
    rows: usize,
}

impl Tile {
    const SRC_PITCH: usize = 128;
    const DST_PITCH: usize = 160;
    fn new(width: usize, height: usize, len: usize) -> Result<Self, Error> {
        if !(1..=31).contains(&width) || !(1..=24).contains(&height) || len != width * height * 4 {
            return Err(Error::InvalidArgument(
                "expected a packed 1..31 by 1..24 BGRA8 tile",
            ));
        }
        Ok(Self {
            row: width * 4,
            rows: height,
        })
    }

    fn rows_at(self, pitch: usize) -> impl Iterator<Item = std::ops::Range<usize>> {
        (0..self.rows).map(move |y| {
            let start = OFFSET + y * pitch;
            start..start + self.row
        })
    }

    fn emit(self, src: u64, dst: u64) -> Result<Vec<u32>, Error> {
        validate_pages(src, dst)?;
        let mut ib = Vec::with_capacity(self.rows * 6 + 2);
        for (s, d) in self
            .rows_at(Self::SRC_PITCH)
            .zip(self.rows_at(Self::DST_PITCH))
        {
            let a = src + s.start as u64;
            let b = dst + d.start as u64;
            ib.extend([
                pkt(0x75, 5),
                (self.row / 4) as u32,
                a as u32,
                (a >> 32) as u32,
                b as u32,
                (b >> 32) as u32,
            ]);
        }
        ib.extend([pkt(0x12, 0), pkt(0x26, 0)]);
        Ok(ib)
    }
}

fn request() -> ResourceAllocRequest {
    ResourceAllocRequest {
        kind: ResourceKind::Buffer as u16,
        size_bytes: PAGE as u64,
        align_bytes: PAGE as u32,
        layout: ImageLayout::Linear as u16,
        pixel_format: PixelFormat::None as u16,
        width: PAGE as u32,
        height: 1,
        stride_bytes: PAGE as u32,
        visibility: NmVisibilityContract {
            coherency_mode: CoherencyMode::OwnedCoherent as u32,
            cpu_access_mask: 3,
            gpu_access_mask: 3,
            capability_flags: 0,
        },
        external_handle: None,
    }
}

struct Transfer {
    src: [u8; PAGE],
    dst: [u8; PAGE],
    expected_src: [u8; PAGE],
    expected_dst: [u8; PAGE],
    ib: Vec<u32>,
}

/// Intentionally does not expose the generic A740 command path or raw address submission.
pub struct Sq2Blit<T: XnuAdrenoTransport> {
    inner: XnuAdrenoBackend<T>,
}

#[derive(Debug, PartialEq, Eq)]
pub struct Readback {
    pub fence: u64,
    pub verified_bytes: usize,
    pub command_dwords: usize,
}

impl<T: XnuAdrenoTransport> XnuAdrenoBackend<T> {
    /// Board-specific construction, never an alias for the A7xx emitter.
    pub fn open_a680(transport: T, generation: u64) -> Result<Self, Error> {
        if generation == 0 {
            return Err(Error::InvalidArgument("zero generation"));
        }
        let mut inner = Self::open_checked(transport, generation, check_profile)?;
        if inner.queue_id() == 0 {
            return Err(Error::AbiMismatch("missing A680 queue"));
        }
        inner.set_pm4_ring_enabled(false);
        Ok(inner)
    }
}

impl<T: XnuAdrenoTransport> Sq2Blit<T> {
    pub fn open(transport: T, generation: u64) -> Result<Self, Error> {
        let inner = XnuAdrenoBackend::open_a680(transport, generation)?;
        Ok(Self { inner })
    }

    pub fn profile(&self) -> (NativeAdrenoAbiParams, NativeAdrenoAbiDeviceInfo) {
        (self.inner.params(), self.inner.device_info())
    }

    /// Exercise both CP_MEM_WRITE and CP_MEMCPY before trying pitched copies.
    pub fn blit_readback(self) -> Result<Readback, Error> {
        let pattern: [u32; COUNT] =
            core::array::from_fn(|i| 0x68a0_0000 ^ (i as u32 * 0x0101_0101));
        let src = [0x53; PAGE];
        let mut expected_src = src;
        let mut expected_dst = [0xa9; PAGE];
        for (i, word) in pattern.iter().enumerate() {
            let start = OFFSET + i * 4;
            expected_src[start..start + 4].copy_from_slice(&word.to_le_bytes());
            expected_dst[start..start + 4].copy_from_slice(&word.to_le_bytes());
        }
        self.execute(|a, b| {
            Ok(Transfer {
                src,
                dst: [0xa9; PAGE],
                expected_src,
                expected_dst,
                ib: emit(a, b, &pattern)?,
            })
        })
        .map(|(stats, _)| stats)
    }

    /// Input and result are packed BGRA8. Only the two private, padded pages
    /// ever reach the device. No IOSurface, external addresses or raw IBs.
    pub fn copy_bgra8(
        self,
        pixels: &[u8],
        width: usize,
        height: usize,
    ) -> Result<(Readback, Vec<u8>), Error> {
        let tile = Tile::new(width, height, pixels.len())?;
        let mut src = [0x53; PAGE];
        let mut expected = [0xa9; PAGE];
        let mut initial_dst = expected;
        for (row, (s, d)) in pixels.chunks_exact(tile.row).zip(
            tile.rows_at(Tile::SRC_PITCH)
                .zip(tile.rows_at(Tile::DST_PITCH)),
        ) {
            src[s].copy_from_slice(row);
            // Poison each payload byte, even when pixels equal guard bytes.
            for (byte, value) in initial_dst[d.clone()].iter_mut().zip(row) {
                *byte = !*value;
            }
            expected[d].copy_from_slice(row);
        }
        let (stats, page) = self.execute(|a, b| {
            Ok(Transfer {
                src,
                dst: initial_dst,
                expected_src: src,
                expected_dst: expected,
                ib: tile.emit(a, b)?,
            })
        })?;
        let mut output = Vec::with_capacity(pixels.len());
        for row in tile.rows_at(Tile::DST_PITCH) {
            output.extend_from_slice(&page[row]);
        }
        Ok((stats, output))
    }

    /// One shot by design: failed submits/waits cannot leave a reusable queue.
    fn execute(
        mut self,
        prepare: impl FnOnce(u64, u64) -> Result<Transfer, Error>,
    ) -> Result<(Readback, Vec<u8>), Error> {
        let b = &mut self.inner;
        let before = b.poll_status()?;
        let check_restart = |b: &mut XnuAdrenoBackend<T>| {
            let after = b.poll_status()?;
            if after.suspends != before.suspends {
                // A recoverable reset need not kill other clients. It still
                // invalidates this one-shot test, even when the fence advanced.
                return Err(Error::GpuSuspended {
                    suspends_before: before.suspends,
                    suspends_after: after.suspends,
                });
            }
            Ok(())
        };
        let src = b.allocate_or_import(&request())?;
        let dst = b.allocate_or_import(&request())?;
        let batch = prepare(src.gpu_addr.va, dst.gpu_addr.va)?;
        let (expected_src, expected_dst) = (&batch.expected_src, &batch.expected_dst);
        let ib = &batch.ib;
        for (r, data) in [(&src, &batch.src), (&dst, &batch.dst)] {
            if r.gpu_addr.size_bytes < PAGE as u64
                || r.visibility.coherency_mode != CoherencyMode::OwnedCoherent as u32
            {
                return Err(Error::AbiMismatch("SQ2 page allocation"));
            }
            b.write_bo(r.token, 0, data)?;
            b.make_gpu_visible(r.token)?;
        }
        let fence = b.submit_ibs(&[ib], None, 0)?;
        if !b.wait(fence, 1_000_000_000)? {
            return Err(Error::InvalidArgument("SQ2 command did not retire"));
        }
        check_restart(b)?;
        b.make_cpu_visible(src.token)?;
        b.make_cpu_visible(dst.token)?;
        let from = b.read_bo(src.token, 0, PAGE)?;
        let to = b.read_bo(dst.token, 0, PAGE)?;
        if from.as_slice() != expected_src || to.as_slice() != expected_dst {
            for (page, got, expected) in [("src", &from, expected_src), ("dst", &to, expected_dst)]
            {
                let mut bad = got
                    .iter()
                    .zip(expected)
                    .enumerate()
                    .filter(|(_, (a, b))| a != b);
                if let Some((first, _)) = bad.next() {
                    eprintln!(
                        "A680 fence={} page={page} mismatch_bytes={} first_offset={first} ib_dwords={}",
                        fence.value,
                        1 + bad.count(),
                        ib.len()
                    );
                }
            }
            return Err(Error::InvalidArgument("SQ2 blit readback mismatch"));
        }
        check_restart(b)?;
        b.retire(fence)?;
        b.free_bo(dst.token)?;
        b.free_bo(src.token)?;
        Ok((
            Readback {
                fence: fence.value,
                verified_bytes: PAGE * 2,
                command_dwords: ib.len(),
            },
            to,
        ))
    }
}

// Apple ARM64 only. The caller owns a retained SPX accelerator service.
// This entry does not register an MTLDevice or replace WindowServer.
#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
#[unsafe(no_mangle)]
pub extern "C" fn nm_spx_a680_blit_probe(service: u32) -> i32 {
    if service == 0 {
        return -1;
    }
    let Ok(t) = crate::transport::iokit::IoKitAdrenoTransport::open(service) else {
        return -2;
    };
    let Ok(d) = Sq2Blit::open(t, 1) else {
        return -3;
    };
    match d.blit_readback() {
        Ok(_) => 0,
        Err(_) => -4,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bounded_pages_and_type7() {
        assert_eq!(pkt(0x26, 0), 0x70268000);
        let v = [0x68; COUNT];
        assert!(emit(VA_BASE, VA_END, &v).is_err());
        assert!(emit(VA_BASE, VA_BASE, &v).is_err());
        assert!(emit(VA_BASE + 1, VA_BASE + PAGE as u64, &v).is_err());
        let w = emit(VA_BASE, VA_END - PAGE as u64, &v).unwrap();
        assert_eq!((w[1], w[2]), (64, 1));
        assert_eq!(w.len(), 77);
    }
}

#[cfg(any(test, all(target_os = "macos", target_arch = "aarch64")))]
#[path = "spx_surface.rs"]
mod surface;
