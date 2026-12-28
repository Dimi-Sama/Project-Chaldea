//! The game's executable, as data: sections and bytes. Nothing in it is ever executed.
use crate::Result;

pub struct Section {
    pub name: String,
    pub rva: u32,
    pub raw: usize,
    pub raw_size: usize,
}

pub struct Image {
    pub data: Vec<u8>,
    pub base: u64,
    pub sections: Vec<Section>,
}

impl Image {
    pub fn parse(data: Vec<u8>) -> Result<Image> {
        let bad = || "not a 64-bit Windows program".to_string();
        let u16_at = |at: usize| data.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]));
        let u32_at = |at: usize| data.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
        let pe = u32_at(0x3c).ok_or_else(bad)? as usize;
        if data.get(pe..pe + 4) != Some(b"PE\0\0") || u16_at(pe + 24) != Some(0x20b) {
            return Err(bad());
        }
        let count = u16_at(pe + 6).ok_or_else(bad)? as usize;
        let optional = u16_at(pe + 20).ok_or_else(bad)? as usize;
        let base = u32_at(pe + 48).ok_or_else(bad)? as u64 | (u32_at(pe + 52).ok_or_else(bad)? as u64) << 32;
        let mut sections = Vec::new();
        for i in 0..count {
            let at = pe + 24 + optional + i * 40;
            let name = data.get(at..at + 8).ok_or_else(bad)?;
            sections.push(Section {
                name: String::from_utf8_lossy(name).trim_end_matches('\0').to_string(),
                rva: u32_at(at + 12).ok_or_else(bad)?,
                raw_size: u32_at(at + 16).ok_or_else(bad)? as usize,
                raw: u32_at(at + 20).ok_or_else(bad)? as usize,
            });
        }
        Ok(Image { data, base, sections })
    }

    /// Up to `len` bytes at an RVA; fewer at the end of a section.
    pub fn bytes(&self, rva: u32, len: usize) -> &[u8] {
        for s in &self.sections {
            if rva >= s.rva && ((rva - s.rva) as usize) < s.raw_size {
                let start = s.raw + (rva - s.rva) as usize;
                let end = (start + len).min(s.raw + s.raw_size).min(self.data.len());
                return self.data.get(start..end).unwrap_or(&[]);
            }
        }
        &[]
    }

    pub fn sha256(&self) -> String {
        hex(ring::digest::digest(&ring::digest::SHA256, &self.data).as_ref())
    }
}

pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}
