// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Opt-in Surface Pro X SQ2 backend. This is not an A7xx Metal device.
//! Only driver-owned linear BOs and a bounded, synchronous A6xx blit are exposed.
use super::{XnuAdrenoBackend, XnuAdrenoError as Error};
use crate::abi::{NativeAdrenoAbiDeviceInfo, NativeAdrenoAbiParams, device_flags, params_flags};
use crate::transport::XnuAdrenoTransport;
use metal_plan::{GpuBackendPrimitives, ResourceAllocRequest};
use native_metal_schema::{
    CoherencyMode, ImageLayout, NmResourceDescriptor, NmVisibilityContract, PixelFormat,
    ResourceKind,
};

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
    if d.gmem_base != 0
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

fn emit(src: u64, dst: u64, data: &[u32; COUNT]) -> Result<Vec<u32>, Error> {
    // No caller-provided VA: these are the bases of two dedicated 4K pages.
    let page = |a: u64| (VA_BASE..VA_END).contains(&a) && a.is_multiple_of(PAGE as u64);
    if !page(src) || !page(dst) || src == dst {
        return Err(Error::InvalidArgument("invalid SQ2 blit pages"));
    }
    let s = src + OFFSET as u64;
    let d = dst + OFFSET as u64;
    let mut ib = Vec::with_capacity(COUNT + 12);
    ib.extend([pkt(0x3d, COUNT as u32 + 2), s as u32, (s >> 32) as u32]); // CP_MEM_WRITE
    ib.extend(data);
    ib.push(pkt(0x12, 0)); // CP_WAIT_MEM_WRITES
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

impl<T: XnuAdrenoTransport> Sq2Blit<T> {
    pub fn open(transport: T, generation: u64) -> Result<Self, Error> {
        if generation == 0 {
            return Err(Error::InvalidArgument("zero generation"));
        }
        let mut inner = XnuAdrenoBackend::open_checked(transport, generation, check_profile)?;
        inner.set_pm4_ring_enabled(false);
        Ok(Self { inner })
    }

    /// One shot by design: failed submits/waits cannot leave a reusable queue.
    /// A retired fence alone is not a pass. Check both full pages including guards.
    pub fn blit_readback(mut self) -> Result<Readback, Error> {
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
        let pages: [(&NmResourceDescriptor, u8); 2] = [(&src, 0x53), (&dst, 0xa9)];
        for (r, guard) in pages {
            if r.gpu_addr.size_bytes < PAGE as u64
                || r.visibility.coherency_mode != CoherencyMode::OwnedCoherent as u32
            {
                return Err(Error::AbiMismatch("SQ2 page allocation"));
            }
            b.write_bo(r.token, 0, &[guard; PAGE])?;
            b.make_gpu_visible(r.token)?;
        }
        let pattern: [u32; COUNT] =
            core::array::from_fn(|i| 0x68a0_0000 ^ (i as u32 * 0x0101_0101));
        let ib = emit(src.gpu_addr.va, dst.gpu_addr.va, &pattern)?;
        let fence = b.submit_ibs(&[&ib], None, 0)?;
        if !b.wait(fence, 1_000_000_000)? {
            return Err(Error::InvalidArgument("SQ2 command did not retire"));
        }
        check_restart(b)?;
        for (r, guard) in pages {
            b.make_cpu_visible(r.token)?;
            let got = b.read_bo(r.token, 0, PAGE)?;
            let mut expected = [guard; PAGE];
            for (i, x) in pattern.iter().enumerate() {
                expected[OFFSET + 4 * i..OFFSET + 4 * i + 4].copy_from_slice(&x.to_le_bytes());
            }
            if got != expected {
                return Err(Error::InvalidArgument("SQ2 blit readback mismatch"));
            }
        }
        check_restart(b)?;
        b.retire(fence)?;
        b.free_bo(dst.token)?;
        b.free_bo(src.token)?;
        Ok(Readback {
            fence: fence.value,
            verified_bytes: PAGE * 2,
            command_dwords: ib.len(),
        })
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
        assert_eq!(w.len(), 76);
    }
}
