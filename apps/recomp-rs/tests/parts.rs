//! The parts of the recompiler that need no compiler.
use std::sync::atomic::{AtomicUsize, Ordering};

use fgo_recomp::{
    atomic::{lower, xchg_width},
    compile,
    image::Image,
    map::{Func, Map, Set},
    translate,
};

/// The headers of a 64-bit program with one section at 0x1000, whose bytes are at 0x200.
fn program(code: &[u8]) -> Vec<u8> {
    let mut d = vec![0u8; 0x200];
    let mut put = |at: usize, b: &[u8]| d[at..at + b.len()].copy_from_slice(b);
    put(0x3c, &0x40u32.to_le_bytes());
    put(0x40, b"PE\0\0");
    put(0x46, &1u16.to_le_bytes());
    put(0x54, &0xf0u16.to_le_bytes());
    put(0x58, &0x20bu16.to_le_bytes());
    put(0x70, &0x1_4000_0000u64.to_le_bytes());
    let section = 0x40 + 24 + 0xf0;
    put(section, b".text\0\0\0");
    put(section + 12, &0x1000u32.to_le_bytes());
    put(section + 16, &(code.len() as u32).to_le_bytes());
    put(section + 20, &0x200u32.to_le_bytes());
    d.extend_from_slice(code);
    d
}

#[test]
fn a_program_is_read_and_damage_is_noticed() {
    let data = program(&[1, 2, 3, 4]);
    let image = Image::parse(data.clone()).unwrap();
    assert_eq!((image.base, image.sections.len(), image.sections[0].name.as_str()), (0x1_4000_0000, 1, ".text"));
    assert_eq!(image.bytes(0x1001, 2), [2, 3]);
    assert_eq!(image.bytes(0x1002, 100), [3, 4], "stops at the end of the section");
    assert!(image.bytes(0x1004, 1).is_empty() && image.bytes(0, 1).is_empty() && image.bytes(u32::MAX, 1).is_empty());
    for cut in 0..0x158 {
        assert!(Image::parse(data[..cut].to_vec()).is_err(), "cut at {cut}");
    }
    let mut wrong = data;
    wrong[0x58] = 0x0b; // a 32-bit program
    wrong[0x59] = 1;
    assert!(Image::parse(wrong).is_err());
}

fn example() -> Map {
    let f = |rva| Func { rva, runs: vec![(rva, 3), (rva + 0x40, 1)], switches: vec![(rva + 4, vec![rva + 0x40, rva, rva + 0x40])], resume: vec![rva + 0x40] };
    let sets = vec![Set { name: "pool".into(), chunks: vec![vec![f(0x1000), f(0x90_0000)], vec![], vec![f(0x2000)]] }, Set { name: "extra".into(), chunks: vec![] }];
    Map { image_sha256: "ab".repeat(32), imports: (1, 2), gl: (3, 4), userops: vec![(0, "LOCK".into()), (300, "dpps".into())], promoted: vec![0x1000], falls: vec![5, 0xffff_ffff], repaired: vec![9], sets }
}

#[test]
fn a_map_reads_back_and_damage_is_noticed() {
    let map = example();
    let saved = map.save();
    assert_eq!(Map::load(&saved).unwrap(), map);
    assert_eq!(map.functions(), 3);
    assert!(Map::load(b"something else").is_err());
    for cut in 0..saved.len() {
        assert!(Map::load(&saved[..cut]).is_err(), "cut at {cut}");
    }
    for at in 8..saved.len() {
        let mut damaged = saved.clone();
        damaged[at] ^= 0x55;
        let _ = Map::load(&damaged); // an error or another map, never a crash
    }
}

#[test]
fn the_map_of_the_game_fits_this_program() {
    let map = compile::game_map().unwrap();
    assert_eq!(map.image_sha256, "852119518ebf1244ead307d1bd7e0ce5ce7a2efcd820136e03810419dd827240");
    let all: std::collections::HashSet<u32> = map.sets.iter().flat_map(|s| s.chunks.iter().flatten()).map(|f| f.rva).collect();
    assert_eq!(all.len(), map.functions(), "a function is in it twice");
    assert!(all.len() > 100_000 && map.promoted.iter().all(|p| all.contains(p)));
    assert_eq!(compile::build_id(), compile::build_id());
    assert_eq!(compile::build_id().len(), 16);
}

const LOCK: &str = "  { const void *av[] = {0}; callother(s, \"LOCK\", 0, 0, 0, av); }";
const UNLOCK: &str = "  { const void *av[] = {0}; callother(s, \"UNLOCK\", 0, 0, 0, av); }";

#[test]
fn a_locked_instruction_is_one_bracket_or_stops_the_game() {
    let label = " L_140001000: ;\n";
    let text = format!("{label}{LOCK}\n  U32(0) = LD32(R64(0x0));\n  if (LIFT_COND(FR(0x206))) goto L_140001010;\n  ST32(R64(0x0), U32(0));\n{UNLOCK}\n");
    let out = lower(text, 0x1000, 0x1_4000_0000, &[0xf0, 0x0f, 0xb1, 0x08]).unwrap();
    assert!(out.contains("fgo_lift_atomic_begin(s,lift_atomic_addr_1000,4,0x1000,1)") && !out.contains("LOCK\""), "{out}");
    assert!(out.contains("ST32(lift_atomic_addr_1000, U32(0));"), "{out}");
    // the way out of the instruction leaves the bracket first
    assert!(out.contains("fgo_lift_atomic_end(s); lift_atomic_live_1000=0; } goto L_140001010; }"), "{out}");
    let refused = |body: &str, why: &str| {
        let out = lower(format!("{label}{LOCK}\n{body}{UNLOCK}\n"), 0x1000, 0x1_4000_0000, &[0xf0, 0x01, 0x08]).unwrap();
        assert!(out.contains(&format!("unsupported: {why}")) && out.contains(",3);"), "{out}");
    };
    refused("  ST32(R64(0x0), 1);\n", "no-initial-load");
    refused("  U32(0) = LD32(R64(0x0));\n  ST32(R64(0x8), U32(0));\n", "multiple-addresses-or-widths-unproved");
    refused("  U128(0) = LD128(R64(0x0));\n", "128-bit-transaction-unproved");
    refused("  U32(0) = LD32(R64(0x0));\n  CALL_IND(s, 1, 2);\n", "call-inside-atomic-instruction");
    let plain = format!("{label}  GW32(0x140002000ULL) = R32(0x0);\n");
    assert_eq!(lower(plain, 0x1000, 0x1_4000_0000, &[0x89, 0x05]).unwrap(), format!("{label}  ST32(0x140002000ULL, R32(0x0));\n"));
}

#[test]
fn an_exchange_with_memory_is_found_by_its_bytes() {
    for (code, width) in [
        (&[0x86u8, 0x08][..], 1), (&[0x87, 0x08], 4), (&[0x48, 0x87, 0x08], 8), (&[0x66, 0x87, 0x08], 2), (&[0x65, 0x48, 0x87, 0x04, 0x25], 8),
        (&[0x87, 0xc8], 0), (&[0x89, 0x08], 0), (&[0x87], 0), (&[0x48], 0), (&[], 0), (&[0x48, 0x66, 0x87, 0x08], 2),
    ] {
        assert_eq!(xchg_width(code), width, "{code:x?}");
    }
}

#[test]
fn work_in_parallel_is_done_once_and_stops_at_an_error() {
    let items: Vec<usize> = (0..1000).collect();
    let sum = AtomicUsize::new(0);
    translate::parallel(&items, 8, || Ok(()), |(), i| {
        sum.fetch_add(*i, Ordering::Relaxed);
        Ok(())
    }).unwrap();
    assert_eq!(sum.into_inner(), 499_500);
    let done = AtomicUsize::new(0);
    let end = translate::parallel(&items, 1, || Ok(()), |(), i| {
        done.fetch_add(1, Ordering::Relaxed);
        if *i == 10 { Err("ten".into()) } else { Ok(()) }
    });
    assert_eq!((end, done.into_inner()), (Err("ten".into()), 11));
    assert_eq!(translate::parallel(&items, 4, || Err::<(), _>("start".into()), |(), _| Ok(())), Err("start".into()));
}
