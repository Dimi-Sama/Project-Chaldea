//! The translated modules of earlier runs: `<directory>/<key>.spv`, a module as glslang made it (what follows is done again
//! on every load) with what the translation said about it.
//!
//! The key is of the stage, the guest's source, the options and this translator (its own source text and glslang's version),
//! so a changed translator finds none of its old entries. An entry repeats a second hash and the length of the source. It is
//! written whole under another name, then renamed.
use super::{Rules, Stage, glslang, source::Translation};
use std::{
    fs,
    path::PathBuf,
    sync::{
        Mutex, PoisonError,
        atomic::{AtomicU64, Ordering::Relaxed},
    },
};

const MAGIC: u32 = 0x3156_5053; /* "SPV1" */

#[derive(Default)]
struct Directories {
    /// `None`: no cache.
    own: Option<PathBuf>,
    /// FGO_SHADER_CACHE_SEED: entries that came with the program, only read, when the other has none.
    seed: Option<PathBuf>,
}
static DIRECTORIES: Mutex<Directories> = Mutex::new(Directories { own: None, seed: None });
static HITS: AtomicU64 = AtomicU64::new(0);
static MISSES: AtomicU64 = AtomicU64::new(0);

pub fn set_directory(directory: &str) {
    let own = (!directory.is_empty()).then(|| PathBuf::from(directory));
    if let Some(own) = &own {
        let _ = fs::create_dir(own); /* it may be there */
    }
    let seed = super::option("FGO_SHADER_CACHE_SEED").map(PathBuf::from);
    *DIRECTORIES.lock().unwrap_or_else(PoisonError::into_inner) = Directories { own, seed };
}
/// Entries found and not found since the start.
pub fn stats() -> (u64, u64) {
    (HITS.load(Relaxed), MISSES.load(Relaxed))
}

const fn hash(mut h: u64, bytes: &[u8]) -> u64 {
    let mut k = 0;
    while k < bytes.len() {
        h = (h ^ bytes[k] as u64).wrapping_mul(0x100_0000_01b3);
        k += 1;
    }
    h
}
/// This translator. Computed by the compiler; the texts are not in the program.
#[allow(long_running_const_eval)]
const TRANSLATOR: u64 = {
    let parts: [&[u8]; 6] = [
        include_bytes!("glslang.rs"),
        include_bytes!("interface.rs"),
        include_bytes!("pointers.rs"),
        include_bytes!("source.rs"),
        include_bytes!("tokens.rs"),
        include_bytes!("../../../render/vulkan/vk_glslang.cpp"),
    ];
    let (mut h, mut k) = (0xcbf2_9ce4_8422_2325, 0);
    while k < parts.len() {
        h = hash(h, parts[k]);
        k += 1;
    }
    h
};

pub struct Entry {
    path: PathBuf,
    seed: Option<PathBuf>,
    /// Both hashes and the length of the source.
    id: [u64; 3],
}
impl Entry {
    /// `None` when there is no cache.
    pub fn new(stage: Stage, source: &str, rules: &Rules) -> Option<Self> {
        let directories = DIRECTORIES.lock().unwrap_or_else(PoisonError::into_inner);
        let own = directories.own.as_ref()?;
        let options = [rules.emulate_float_atomics.into(), rules.uniform_handles.into(), rules.interface];
        let salt = format!("{TRANSLATOR:x}|{}|{}|{options:?}|", glslang::version(), stage as u32);
        let key = |start| hash(hash(start, salt.as_bytes()), source.as_bytes());
        let id = [key(0xcbf2_9ce4_8422_2325), key(0x8422_2325_cbf2_9ce4), source.len() as u64];
        let name = format!("{:016x}.spv", id[0]);
        Some(Self { path: own.join(&name), seed: directories.seed.as_ref().map(|d| d.join(&name)), id })
    }

    pub fn load(&self) -> Option<(Translation, Vec<u32>)> {
        let bytes = fs::read(&self.path).or_else(|e| self.seed.as_ref().map_or(Err(e), fs::read)).ok();
        let found = bytes.and_then(|b| self.parse(&b));
        if found.is_some() { &HITS } else { &MISSES }.fetch_add(1, Relaxed);
        found
    }
    fn parse(&self, bytes: &[u8]) -> Option<(Translation, Vec<u32>)> {
        let mut r = Reader(bytes);
        if r.word()? != MAGIC || self.id.iter().any(|v| r.long() != Some(*v)) {
            return None;
        }
        let flags = r.word()?;
        let mut t = Translation {
            uses_draw_id: flags & 1 != 0,
            writes_clip_distance: flags & 2 != 0,
            uses_pointers: flags & 4 != 0,
            interface: flags >> 8 & 0xff,
            ..Default::default()
        };
        for _ in 0..r.word()? {
            t.bindless.push(r.text()?);
        }
        for _ in 0..r.word()? {
            t.locations.push((r.text()?, r.word()? as i32));
        }
        let count = r.word()? as usize;
        let words: Vec<u32> = r.0.as_chunks().0.iter().map(|c| u32::from_le_bytes(*c)).collect();
        (count != 0 && r.0.len() == count.checked_mul(4)?).then_some((t, words))
    }

    /// Without an entry the stage is translated again next time, so a failure is no matter.
    pub fn store(&self, t: &Translation, words: &[u32]) {
        let mut b = Vec::with_capacity(words.len() * 4 + 256);
        let word = |b: &mut Vec<u8>, v: u32| b.extend(v.to_le_bytes());
        let text = |b: &mut Vec<u8>, s: &str| {
            word(b, s.len() as u32);
            b.extend(s.as_bytes());
        };
        word(&mut b, MAGIC);
        self.id.iter().for_each(|v| b.extend(v.to_le_bytes()));
        let flags = [t.uses_draw_id, t.writes_clip_distance, t.uses_pointers, !t.bindless.is_empty()];
        word(&mut b, (0..).zip(flags).fold((t.interface & 0xff) << 8, |all, (bit, on)| all | u32::from(on) << bit));
        word(&mut b, t.bindless.len() as u32);
        t.bindless.iter().for_each(|s| text(&mut b, s));
        word(&mut b, t.locations.len() as u32);
        for (name, location) in &t.locations {
            text(&mut b, name);
            word(&mut b, *location as u32);
        }
        word(&mut b, words.len() as u32);
        words.iter().for_each(|w| word(&mut b, *w));
        /* two threads may translate the same source */
        static WRITTEN: AtomicU64 = AtomicU64::new(0);
        let part = self.path.with_extension(format!("spv.{}-{}.tmp", std::process::id(), WRITTEN.fetch_add(1, Relaxed)));
        if fs::write(&part, b).and_then(|()| fs::rename(&part, &self.path)).is_err() {
            let _ = fs::remove_file(&part);
        }
    }
}

struct Reader<'a>(&'a [u8]);
impl Reader<'_> {
    fn take(&mut self, count: usize) -> Option<&[u8]> {
        let (taken, rest) = self.0.split_at_checked(count)?;
        self.0 = rest;
        Some(taken)
    }
    fn word(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn long(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn text(&mut self) -> Option<String> {
        let length = self.word()? as usize;
        String::from_utf8(self.take(length)?.to_vec()).ok()
    }
}
