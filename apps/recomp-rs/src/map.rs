//! The map of one build of the game: where its functions, jump tables and catch continuations are. Addresses only, no
//! game code; it is made once by a developer (`fgo-recomp map`) and shipped with the launcher.
use std::io::{Read, Write};

use crate::Result;

#[derive(Default, Clone, PartialEq, Debug)]
pub struct Func {
    pub rva: u32,
    /// The instructions of the function: (address of the first, how many follow each other).
    pub runs: Vec<(u32, u32)>,
    /// Recovered jump tables: address of the jump, then its targets in order.
    pub switches: Vec<(u32, Vec<u32>)>,
    pub resume: Vec<u32>,
}

#[derive(Default, Clone, PartialEq, Debug)]
pub struct Set {
    pub name: String,
    pub chunks: Vec<Vec<Func>>,
}

#[derive(Default, Clone, PartialEq, Debug)]
pub struct Map {
    pub image_sha256: String,
    /// Import table and late-bound OpenGL table (RVA, end).
    pub imports: (u32, u32),
    pub gl: (u32, u32),
    /// Names of the opaque processor operations, by their SLEIGH number.
    pub userops: Vec<(u32, String)>,
    pub promoted: Vec<u32>,
    /// Instructions after which a function continues in the next function. Any other end of a run is a call that never
    /// returns (abort, throw), as the checked analysis found.
    pub falls: Vec<u32>,
    /// The one jump whose table the analysis missed; the runtime checks its target (`fgo_boot_repaired_switch`).
    pub repaired: Vec<u32>,
    pub sets: Vec<Set>,
}

const MAGIC: &[u8] = b"FGOMAP1\n";

struct Out(Vec<u8>);

impl Out {
    fn n(&mut self, mut v: u64) {
        while v >= 0x80 {
            self.0.push(v as u8 | 0x80);
            v >>= 7;
        }
        self.0.push(v as u8);
    }
    /// Signed distance from `from`, small when addresses are near each other.
    fn near(&mut self, v: u32, from: u32) {
        let d = v as i64 - from as i64;
        self.n(((d << 1) ^ (d >> 63)) as u64);
    }
    fn s(&mut self, s: &str) {
        self.n(s.len() as u64);
        self.0.extend_from_slice(s.as_bytes());
    }
}

struct In<'a>(&'a [u8]);

impl In<'_> {
    fn n(&mut self) -> Result<u64> {
        let (mut v, mut shift) = (0u64, 0);
        loop {
            let (&b, rest) = self.0.split_first().ok_or("the game map is cut short")?;
            self.0 = rest;
            v |= ((b & 0x7f) as u64) << shift;
            if b < 0x80 {
                return Ok(v);
            }
            shift += 7;
            if shift > 63 {
                return Err("the game map is damaged".into());
            }
        }
    }
    fn near(&mut self, from: u32) -> Result<u32> {
        let z = self.n()?;
        let d = (z >> 1) as i64 ^ -((z & 1) as i64);
        u32::try_from(from as i64 + d).map_err(|_| "the game map is damaged".into())
    }
    fn len(&mut self) -> Result<usize> {
        let n = self.n()? as usize;
        // every element takes a byte or more
        if n > self.0.len() { Err("the game map is damaged".into()) } else { Ok(n) }
    }
    fn s(&mut self) -> Result<String> {
        let n = self.len()?;
        let (a, b) = self.0.split_at(n);
        self.0 = b;
        String::from_utf8(a.to_vec()).map_err(|_| "the game map is damaged".into())
    }
}

impl Map {
    pub fn functions(&self) -> usize {
        self.sets.iter().flat_map(|s| &s.chunks).map(Vec::len).sum()
    }

    pub fn save(&self) -> Vec<u8> {
        let mut o = Out(Vec::new());
        o.s(&self.image_sha256);
        for v in [self.imports.0, self.imports.1, self.gl.0, self.gl.1] {
            o.n(v as u64);
        }
        o.n(self.userops.len() as u64);
        for (i, name) in &self.userops {
            o.n(*i as u64);
            o.s(name);
        }
        o.n(self.promoted.len() as u64);
        for p in &self.promoted {
            o.n(*p as u64);
        }
        o.n(self.falls.len() as u64);
        for p in &self.falls {
            o.n(*p as u64);
        }
        o.n(self.repaired.len() as u64);
        for p in &self.repaired {
            o.n(*p as u64);
        }
        o.n(self.sets.len() as u64);
        for set in &self.sets {
            o.s(&set.name);
            o.n(set.chunks.len() as u64);
            let mut last = 0;
            for chunk in &set.chunks {
                o.n(chunk.len() as u64);
                for f in chunk {
                    o.near(f.rva, last);
                    last = f.rva;
                    o.n(f.runs.len() as u64);
                    for &(at, count) in &f.runs {
                        o.near(at, last);
                        o.n(count as u64);
                        last = at;
                    }
                    o.n(f.switches.len() as u64);
                    for (site, targets) in &f.switches {
                        o.near(*site, last);
                        last = *site;
                        o.n(targets.len() as u64);
                        for &t in targets {
                            o.near(t, last);
                            last = t;
                        }
                    }
                    o.n(f.resume.len() as u64);
                    for &t in &f.resume {
                        o.near(t, last);
                        last = t;
                    }
                }
            }
        }
        let mut z = flate2::write::DeflateEncoder::new(MAGIC.to_vec(), flate2::Compression::best());
        z.write_all(&o.0).and_then(|()| z.finish()).expect("writing to memory")
    }

    pub fn load(bytes: &[u8]) -> Result<Map> {
        let packed = bytes.strip_prefix(MAGIC).ok_or("not a game map")?;
        let mut raw = Vec::new();
        flate2::read::DeflateDecoder::new(packed).read_to_end(&mut raw).map_err(|e| format!("the game map is damaged: {e}"))?;
        let mut i = In(&raw);
        let image_sha256 = i.s()?;
        let mut four = [0u32; 4];
        for v in &mut four {
            *v = i.n()? as u32;
        }
        let userops = (0..i.len()?).map(|_| Ok((i.n()? as u32, i.s()?))).collect::<Result<_>>()?;
        let promoted = (0..i.len()?).map(|_| Ok(i.n()? as u32)).collect::<Result<_>>()?;
        let falls = (0..i.len()?).map(|_| Ok(i.n()? as u32)).collect::<Result<_>>()?;
        let repaired = (0..i.len()?).map(|_| Ok(i.n()? as u32)).collect::<Result<_>>()?;
        let mut sets = Vec::new();
        for _ in 0..i.len()? {
            let name = i.s()?;
            let mut chunks = Vec::new();
            let mut last = 0;
            for _ in 0..i.len()? {
                let mut chunk = Vec::new();
                for _ in 0..i.len()? {
                    let mut f = Func { rva: i.near(last)?, ..Func::default() };
                    last = f.rva;
                    for _ in 0..i.len()? {
                        last = i.near(last)?;
                        f.runs.push((last, i.n()? as u32));
                    }
                    for _ in 0..i.len()? {
                        last = i.near(last)?;
                        let site = last;
                        let mut targets = Vec::new();
                        for _ in 0..i.len()? {
                            last = i.near(last)?;
                            targets.push(last);
                        }
                        f.switches.push((site, targets));
                    }
                    for _ in 0..i.len()? {
                        last = i.near(last)?;
                        f.resume.push(last);
                    }
                    chunk.push(f);
                }
                chunks.push(chunk);
            }
            sets.push(Set { name, chunks });
        }
        Ok(Map { image_sha256, imports: (four[0], four[1]), gl: (four[2], four[3]), userops, promoted, falls, repaired, sets })
    }
}
