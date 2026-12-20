// SPDX-License-Identifier: BSD-2-Clause-Patent
//! In-memory A6xx peer. Tests the actual submitted bytes, not GPU execution.
use super::{MockXnuTransport, XnuAdrenoTransport};
use crate::abi::{NativeAdrenoAbiDeviceInfo, as_bytes, device_flags, method, params_flags};
use crate::{
    XnuAdrenoBackend, XnuAdrenoError as Error,
    spx_a680::{SQ2_CHIP, Sq2Blit},
};

struct Peer {
    k: MockXnuTransport,
    info: NativeAdrenoAbiDeviceInfo,
    outcome: Outcome,
}
#[derive(Debug, Clone, Copy)]
enum Outcome {
    Complete,
    SkipCopy,
    Clobber,
    Suspend,
    FailSubmit,
}
impl Default for Peer {
    fn default() -> Self {
        let mut k = MockXnuTransport::default();
        k.params_flags = params_flags::OWNED_COHERENT;
        Self {
            k,
            info: NativeAdrenoAbiDeviceInfo {
                chip_id: SQ2_CHIP,
                gmem_bytes: 0x200000,
                gmem_base: 0,
                uche_trap_base: 0x1fffffffff000,
                va_start: 1 << 32,
                va_size: 1 << 32,
                highest_bank_bit: 16,
                ubwc_swizzle: 6,
                macrotile_mode: 1,
                ubwc_version: 3,
                flags: device_flags::CLIENT_IOVA | device_flags::CACHED_COHERENT,
                reserved: 0,
            },
            outcome: Outcome::Complete,
        }
    }
}
impl Peer {
    fn execute(&mut self) {
        assert_eq!(self.k.last_submitted_buffers.len(), 1);
        assert_eq!(self.k.manifest_flex_attempts, 0);
        let ib = self.k.last_submitted_buffers[0];
        let bo = &self.k.bos[&ib.handle];
        let off = (ib.iova - bo.iova.unwrap()) as usize;
        let raw = &bo.backing[off..off + ib.bytes as usize];
        let w: Vec<_> = raw
            .chunks_exact(4)
            .map(|b| u32::from_le_bytes(b.try_into().unwrap()))
            .collect();
        assert_eq!(w.len(), 76);
        // Independent constants from the A6xx Type-7 layout. Count is in DWORDs.
        assert_eq!(w[0], 0x703d8042);
        assert_eq!(w[67], 0x70928000);
        assert_eq!(&w[68..70], &[0x70758005, 64][..]);
        assert_eq!(&w[74..], &[0x70928000, 0x70268000][..]);
        let addr = |i: usize| u64::from(w[i]) | (u64::from(w[i + 1]) << 32);
        assert_eq!(addr(1), addr(70));
        assert_ne!(addr(1), addr(72));
        let find = |a: u64| {
            self.k
                .bos
                .iter()
                .find_map(|(id, b)| (b.iova == a.checked_sub(64)).then_some(*id))
                .unwrap()
        };
        let src = find(addr(1));
        let dst = find(addr(72));
        assert_ne!(ib.handle, src);
        assert_ne!(ib.handle, dst);
        let from_ib = raw[12..268].to_vec();
        self.k.bos.get_mut(&src).unwrap().backing[64..320].copy_from_slice(&from_ib);
        if !matches!(self.outcome, Outcome::SkipCopy) {
            let data = self.k.bos[&src].backing[64..320].to_vec();
            self.k.bos.get_mut(&dst).unwrap().backing[64..320].copy_from_slice(&data);
        }
        if matches!(self.outcome, Outcome::Clobber) {
            self.k.bos.get_mut(&dst).unwrap().backing[320] ^= 1;
        }
        if matches!(self.outcome, Outcome::Suspend) {
            self.k.suspends += 1;
        }
    }
}
impl XnuAdrenoTransport for Peer {
    fn call_tunnel(&mut self, m: u32, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
        if m == method::GET_DEVICE_INFO {
            output.copy_from_slice(as_bytes(&self.info));
            return Ok(output.len());
        }
        if m == method::SUBMIT && matches!(self.outcome, Outcome::FailSubmit) {
            return Err(Error::IoKitError {
                method: m,
                status: -1,
            });
        }
        let n = self.k.call_tunnel(m, input, output)?;
        if m == method::SUBMIT {
            self.execute();
        }
        Ok(n)
    }
    fn map_cpu_view(&mut self, t: u32) -> Result<(*mut u8, usize), Error> {
        self.k.map_cpu_view(t)
    }
    fn unmap_cpu_view(&mut self, t: u32, p: *mut u8) -> Result<(), Error> {
        self.k.unmap_cpu_view(t, p)
    }
}
#[test]
fn spx_a680_is_not_an_a7xx_device() {
    assert!(matches!(
        XnuAdrenoBackend::new(Peer::default(), 1),
        Err(Error::UnsupportedChip(SQ2_CHIP))
    ));
    assert!(Sq2Blit::open(MockXnuTransport::default(), 1).is_err());
    for id in [0, 0x06080000, 0x06080002, 0x43050a01, 0x43051401] {
        let mut p = Peer::default();
        p.info.chip_id = id;
        assert!(matches!(
            Sq2Blit::open(p, 1),
            Err(Error::UnsupportedChip(_))
        ));
    }
}
#[test]
fn spx_rejects_mismatched_board_or_coherency() {
    for i in 0..7 {
        let mut p = Peer::default();
        match i {
            0 => p.info.gmem_bytes += 1,
            1 => p.info.gmem_base = 0x1000000,
            2 => p.info.va_size += 4096,
            3 => p.info.ubwc_version = 4,
            4 => p.info.highest_bank_bit = 15,
            5 => p.info.flags = 1,
            _ => p.k.params_flags = 0,
        }
        assert!(matches!(Sq2Blit::open(p, 1), Err(Error::AbiMismatch(_))));
    }
}
#[test]
fn spx_private_blit() {
    let result = Sq2Blit::open(Peer::default(), 1)
        .unwrap()
        .blit_readback()
        .unwrap();
    assert!(result.fence > 0);
    assert_eq!((result.verified_bytes, result.command_dwords), (8192, 76));
    println!("SQ2 simulated CP: {result:?}");
}
#[test]
fn spx_fence_is_not_a_pixel_or_data_proof() {
    for outcome in [
        Outcome::SkipCopy,
        Outcome::Clobber,
        Outcome::Suspend,
        Outcome::FailSubmit,
    ] {
        let peer = Peer {
            outcome,
            ..Default::default()
        };
        let result = Sq2Blit::open(peer, 1).unwrap().blit_readback();
        match outcome {
            Outcome::SkipCopy | Outcome::Clobber => assert!(matches!(
                result,
                Err(Error::InvalidArgument("SQ2 blit readback mismatch"))
            )),
            Outcome::Suspend => assert!(matches!(result, Err(Error::GpuSuspended { .. }))),
            Outcome::FailSubmit => assert!(matches!(
                result,
                Err(Error::IoKitError {
                    method: method::SUBMIT,
                    ..
                })
            )),
            _ => unreachable!(),
        }
    }
}
