// SPDX-License-Identifier: BSD-2-Clause-Patent
//! A680.1 only: one inspected AIR function, one 64x1x1 workgroup, two private
//! coherent pages. No user-supplied shader, descriptor, grid, VA or PM4.
use super::{Error, PAGE, Transfer, pkt, validate_pages};

const TABLE: usize = 512;
const INPUT: usize = 1024;
const OUTPUT: usize = 64;
const LANES: usize = 64;

fn write_words(page: &mut [u8; PAGE], offset: usize, words: &[u32]) {
    for (slot, w) in page[offset..].chunks_exact_mut(4).zip(words) {
        slot.copy_from_slice(&w.to_le_bytes());
    }
}

// fdl6_buffer_view_init(A6XX, R32_UINT): linear WZYX, X/Y/Z/ONE,
// 64-byte base alignment, 1 texel per structure, 64 dwords in bounds.
fn buffer(address: u64) -> [u32; 16] {
    let mut d = [0; 16];
    d[0] = (0x4b << 22) | (1 << 7) | (2 << 10) | (5 << 13);
    d[1] = LANES as u32;
    d[2] = (4 << 29) | (1 << 4);
    d[4] = address as u32;
    d[5] = (address >> 32) as u32;
    d
}

// Type 4 uses distinct odd-parity fields for count and register.
fn regs(ib: &mut Vec<u32>, reg: u32, values: &[u32]) {
    let n = values.len() as u32;
    let parity = |x: u32| 1 ^ (x.count_ones() & 1);
    ib.push(0x4000_0000 | (parity(reg) << 27) | (reg << 8) | (parity(n) << 7) | n);
    ib.extend_from_slice(values);
}

fn prepare(a: u64, b: u64, program: &[u8; 256]) -> Result<Transfer, Error> {
    validate_pages(a, b)?;
    let mut src = [0u8; PAGE];
    let dst = [0xa9; PAGE];
    let mut expected_dst = dst;
    src[..program.len()].copy_from_slice(program);
    write_words(&mut src, TABLE, &buffer(a + INPUT as u64));
    write_words(&mut src, TABLE + 64, &buffer(b + OUTPUT as u64));
    for i in 0..LANES {
        // Distinct from all-zero, copy, scaled-only, and local-ID-only output.
        let x = 2.0 * i as f32 + 3.0;
        write_words(&mut src, INPUT + i * 4, &[x.to_bits()]);
        let y = x * 2.0 + i as f32;
        write_words(&mut expected_dst, OUTPUT + i * 4, &[y.to_bits()]);
    }

    // A6xx gen2 (not A7xx): freedreno computerator/a6xx.cc, tu_shader.cc,
    // tu_cmd_buffer.cc and registers/adreno/{a6xx,adreno_pm4}.xml.
    // The XNU ring performs cache invalidation at entry and CACHE_FLUSH_TS
    // on retirement. Leave the ring, VM, timestamps and display to the kernel.
    let mut ib = vec![pkt(0x26, 0)]; // WFI
    regs(&mut ib, 0xab00, &[5]); // SP_MODE_CNTL: ISAMMODE_GL, no shared constants
    regs(&mut ib, 0xbb08, &[0x60]); // SP_UPDATE_CNTL: CS state + UAV
    regs(&mut ib, 0xb987, &[0x102]); // 8 vec4, enabled
    regs(&mut ib, 0xa9bb, &[0x104, 1]); // CS enabled, bindless UAV, 1 instruction block
    regs(
        &mut ib,
        0xa9b0,
        &[
            0x8010_0100,
            1,
            0,
            0, // merged, thread128, 2 full registers, no branch stack
            a as u32,
            (a >> 32) as u32,
            0,
            0,
            0,
            0, // code base, no private memory
        ],
    );
    regs(&mut ib, 0xb997, &[0x00fc_fcc0, 0x2fc]); // WGID=r48.x; local ID=r0.x
    let table = (a + TABLE as u64) | 3; // 64-byte descriptors
    let halves = [table as u32, (table >> 32) as u32];
    regs(&mut ib, 0xa9e8, &halves); // SP_CS_BINDLESS_BASE[0]
    regs(&mut ib, 0xb9c0, &halves); // A6xx HLSQ mirror
    regs(&mut ib, 0xbb08, &[1 << 9]); // invalidate CS descriptor set 0

    // SB6_CS_SHADER indirect preload, then direct ST6_CONSTANTS.
    let cs = 0xd << 18;
    ib.extend([
        pkt(0x34, 3),
        (1 << 22) | cs | (2 << 16),
        a as u32,
        (a >> 32) as u32,
    ]);
    let mut constants = [0; 32];
    constants[..3].copy_from_slice(&[1, 1, 1]);
    constants[8..11].copy_from_slice(&[LANES as u32, 1, 1]); // c2.x = workgroup size
    constants[16] = 2.0f32.to_bits(); // c4.x = promoted [[buffer(2)]] scalar
    ib.extend([pkt(0x34, 35), (8 << 22) | cs | (1 << 14), 0, 0]);
    ib.extend(constants);
    ib.extend([pkt(0x65, 1), 8]); // RM6_COMPUTE
    regs(
        &mut ib,
        0xb990,
        &[3 | ((LANES as u32 - 1) << 2), LANES as u32, 0, 1, 0, 1, 0],
    );
    regs(&mut ib, 0xb999, &[1, 1, 1]);
    ib.extend([pkt(0x33, 4), 0, 1, 1, 1, pkt(0x26, 0)]); // EXEC_CS, WFI
    Ok(Transfer {
        src,
        dst,
        expected_src: src,
        expected_dst,
        ib,
    })
}

#[cfg(nm_spx_fixture)]
impl<T: super::XnuAdrenoTransport> super::Sq2Blit<T> {
    pub fn scale_and_offset(self) -> Result<(super::Readback, Vec<f32>), Error> {
        // build-live.sh checks the A680.1 compiler output against a pinned digest.
        const CODE: &[u8; 256] = include_bytes!(env!("NM_SPX_SCALE_BIN"));
        let (stats, page) = self.execute(|a, b| prepare(a, b, CODE))?;
        let values = page[OUTPUT..OUTPUT + 4 * LANES]
            .chunks_exact(4)
            .map(|v| f32::from_le_bytes([v[0], v[1], v[2], v[3]]))
            .collect();
        Ok((stats, values))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn spx_scale_descriptor_guards_and_oracle() {
        let a = 1u64 << 32;
        let b = (2u64 << 32) - 4096;
        for (x, y) in [(a, a), (a + 4, b), (a, b + 4096), (0, b)] {
            assert!(prepare(x, y, &[0; 256]).is_err());
        }
        let t = prepare(a, b, &[0x52; 256]).unwrap();
        let word = |p: &[u8], i: usize| u32::from_le_bytes(p[i..i + 4].try_into().unwrap());
        assert_eq!(&t.src[..256], &[0x52; 256]);
        assert_eq!(t.src, t.expected_src);
        for (base, lo) in [(512, 1024), (576, 0xffff_f040)] {
            assert_eq!(word(&t.src, base), 0x12c0_a880);
            assert_eq!(word(&t.src, base + 4), 64);
            assert_eq!(word(&t.src, base + 8), 0x80000010);
            assert_eq!((word(&t.src, base + 16), word(&t.src, base + 20)), (lo, 1));
        }
        for i in 0..64 {
            assert_eq!(word(&t.src, 1024 + i * 4), ((2 * i + 3) as f32).to_bits());
            assert_eq!(
                word(&t.expected_dst, 64 + i * 4),
                ((5 * i + 6) as f32).to_bits()
            );
        }
        assert_eq!(t.dst, [0xa9; 4096]);
        assert_eq!(&t.dst[..64], &t.expected_dst[..64]);
        assert_eq!(&t.dst[320..], &t.expected_dst[320..]);
    }

    #[test]
    fn spx_scale_whitelist_and_packet_lengths() {
        let t = prepare(0x1_0000_0000, 0x1_0000_1000, &[0; 256]).unwrap();
        let mut ib = t.ib.as_slice();
        let mut ops = Vec::new();
        let mut regs = Vec::new();
        while !ib.is_empty() {
            let h = ib[0];
            let n = match h >> 28 {
                4 => {
                    assert_eq!((h & 255).count_ones() % 2, 1);
                    assert_eq!(((h >> 8) & 0xfffff).count_ones() % 2, 1);
                    regs.push(((h >> 8) & 0x3ffff, h & 127));
                    h & 127
                }
                7 => {
                    assert_eq!((h & 65535).count_ones() % 2, 1);
                    assert_eq!(((h >> 16) & 255).count_ones() % 2, 1);
                    let op = (h >> 16) & 127;
                    ops.push((op, h & 0x3fff));
                    match op {
                        0x33 => assert_eq!(&ib[1..5], &[0, 1, 1, 1]),
                        0x34 if h & 0x3fff == 3 => assert_eq!(&ib[1..4], &[0x760000, 0, 1]),
                        0x34 => assert_eq!((ib[1], ib[12], ib[20]), (0x2344000, 64, 0x40000000)),
                        _ => {}
                    }
                    h & 0x3fff
                }
                _ => panic!("unexpected PM4 packet"),
            };
            ib = &ib[n as usize + 1..];
        }
        assert_eq!(
            ops,
            [
                (0x26, 0),
                (0x34, 3),
                (0x34, 35),
                (0x65, 1),
                (0x33, 4),
                (0x26, 0)
            ]
        );
        assert_eq!(
            regs,
            [
                (0xab00, 1),
                (0xbb08, 1),
                (0xb987, 1),
                (0xa9bb, 2),
                (0xa9b0, 10),
                (0xb997, 2),
                (0xa9e8, 2),
                (0xb9c0, 2),
                (0xbb08, 1),
                (0xb990, 7),
                (0xb999, 3)
            ]
        );
        println!("A680.1 fixed CS PM4: {} dwords", t.ib.len());
    }
}
