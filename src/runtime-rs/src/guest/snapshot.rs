//! The lists of a multi-draw, copied out of the game's memory once (contract: `src/guest/boot/executor/guest_snapshot.h`).
//! `drawing` checks and copies them; here is what is known of the memory they lie in, and the record.
use super::drawing::{Callbacks, Request, Section, Snapshot, Span, fgo_indexed_snapshot_take};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    fmt::Write,
    fs,
    path::PathBuf,
};

const SECTIONS: usize = 32;
/// The most regions that are remembered.
const REGIONS: usize = 8;
const READ_ONLY: u32 = 2;
const READ_WRITE: u32 = 4;
const EXECUTE_READ: u32 = 0x20;
/// The table of zeros in the image that its sprites give as places, and where their call returns.
const PLACES: u64 = 0x14d_86e0;
const CALLER: u64 = 0xbf_f82c;

/// `fgo_snapshots_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    directory: *const c_char,
    image: u64,
    stack_bytes: u64,
    sections: *const [u64; 2],
    section_count: u32,
    page: u32,
    log: unsafe extern "C" fn(*const c_char),
    region: unsafe extern "C" fn(u64, *mut u64, *mut u32) -> u32,
    memory: Callbacks,
    own_stack: u32,
}
/// `fgo_snapshot_call`
#[repr(C)]
pub struct Call {
    arguments: [u64; 6],
    sp: u64,
    return_rva: u64,
    stack: u64,
    range_bytes: u64,
    range_known: u32,
}

struct Part {
    base: u64,
    bytes: u64,
    /// Its protection was looked at: whether it is read-only.
    read_only: Option<bool>,
}
impl Part {
    fn has(&self, at: u64) -> bool {
        at.checked_sub(self.base).is_some_and(|from| from < self.bytes)
    }
}
/// Whether the bytes are within a range.
fn inside(at: u64, bytes: u64, base: u64, size: u64) -> bool {
    at.checked_sub(base).is_some_and(|from| from <= size && bytes <= size - from)
}
/// `VirtualQuery`'s answer about a region that stays as it is.
#[derive(Clone, Copy)]
struct Region {
    base: u64,
    bytes: u64,
    allocation: u64,
    protection: u32,
    page: u32,
}
impl Region {
    /// What the general probe would say, but only up to the region's end.
    fn span(&self, at: u64) -> Span {
        Span {
            address: at,
            readable_bytes: self.bytes - (at - self.base),
            region: self.base,
            region_bytes: self.bytes,
            allocation: self.allocation,
            mapped: 1,
            readable: 1,
            page: self.page,
            protection: self.protection,
            class: 0,
            cut: 1,
        }
    }
}

struct Known {
    host: Host,
    parts: Vec<Part>,
    /// How often a kept verdict was used, and the regions were looked at.
    verdicts: u32,
    looks: u32,
    regions: Vec<Region>,
    /// The calling thread's.
    stack: u64,
    probes: [u64; 2],
}
impl Known {
    fn all_read_only(&self, at: u64, bytes: u64) -> bool {
        let (mut at, mut end) = (at, at + bytes);
        let page = u64::from(self.host.page);
        if page > 4096 {
            /* the edge of a section shares a page with its neighbour, whose protection it then has */
            (at, end) = ((at + page - 1) & !(page - 1), end & !(page - 1));
            if end <= at {
                return false;
            }
        }
        while at < end {
            let (mut next, mut read_only) = (0, 0);
            // SAFETY: the host's function; it writes the two numbers.
            if unsafe { (self.host.region)(at, &mut next, &mut read_only) } == 0 || read_only == 0 || next <= at {
                return false;
            }
            at = next;
        }
        true
    }
    /// The image's protections are set before the game runs: a verdict is kept, and asked for again every 65536th time.
    fn read_only(&mut self, part: usize) -> bool {
        if let Some(verdict) = self.parts[part].read_only {
            self.verdicts = self.verdicts.wrapping_add(1);
            if self.verdicts & 0xffff != 0 {
                return verdict;
            }
        }
        let verdict = self.all_read_only(self.parts[part].base, self.parts[part].bytes);
        self.parts[part].read_only = Some(verdict);
        verdict
    }
    fn in_stack(&self, at: u64, bytes: u64) -> bool {
        self.stack != 0 && inside(at, bytes, self.stack, self.host.stack_bytes)
    }
    /// Memory whose mapping cannot change while the thread runs: its stack, a read-only section, or a read-only region inside
    /// one with its last page, as the system reports `.rdata`.
    fn stays(&mut self, span: &Span) -> bool {
        let (base, bytes) = (span.region, span.region_bytes);
        if bytes == 0 || base.checked_add(bytes).is_none() {
            return false;
        }
        if self.in_stack(base, bytes) {
            return true;
        }
        for k in 0..self.parts.len() {
            let (start, size) = (self.parts[k].base, self.parts[k].bytes);
            if inside(base, bytes, start, size) && self.read_only(k) {
                return true;
            }
            if inside(base, bytes, start, size.next_multiple_of(4096)) {
                return matches!(span.protection & 0xff, READ_ONLY | EXECUTE_READ);
            }
        }
        false
    }
    /// The general probe asks the system about up to 64 regions, thousands of times per battle frame: its first answer about a
    /// region that stays is used again. Every 4096th time all is forgotten.
    fn probe(&mut self, at: u64, bytes: u32) -> Result<Span, (u32, Span)> {
        self.looks = self.looks.wrapping_add(1);
        if self.looks & 4095 == 0 {
            self.regions.clear();
        }
        if let Some(r) = self.regions.iter().find(|r| at >= r.base && at - r.base < r.bytes && u64::from(bytes) <= r.bytes - (at - r.base)) {
            return Ok(r.span(at));
        }
        let in_stack = self.in_stack(at, 1);
        if self.host.own_stack != 0 && in_stack && self.in_stack(at, bytes.into()) {
            let whole = Region { base: self.stack, bytes: self.host.stack_bytes, allocation: self.stack, protection: READ_WRITE, page: 4096 };
            return Ok(whole.span(at));
        }
        let known = in_stack || self.parts.iter().any(|p| p.has(at));
        self.probes[usize::from(!known)] += 1;
        let mut span = Span::default();
        let memory = self.host.memory;
        // SAFETY: the host's function, with its own first argument.
        let status = memory.probe.map_or(crate::Status::Invalid as u32, |probe| unsafe { probe(memory.user, at, bytes, &mut span) });
        if status != 0 {
            return Err((status, span));
        }
        if span.mapped == 1 && span.readable == 1 && self.regions.len() < REGIONS && self.stays(&span) {
            let (base, bytes, allocation) = (span.region, span.region_bytes, span.allocation);
            self.regions.push(Region { base, bytes, allocation, protection: span.protection, page: span.page });
        }
        Ok(span)
    }
}

/// What the last refused call was.
struct Refusal {
    reason: u32,
    list: u32,
    entry: u32,
    draws: i32,
    lists: [u64; 3],
    sp: u64,
    from: u32,
}
#[derive(Default)]
struct Record {
    accepted: u64,
    refused: u64,
    /// By number of draws: 0, 1, up to 64, more.
    sizes: [u64; 4],
    /// Places that are not 0, counts that are not of quads, another table of places, another caller: seen, not refused.
    unusual: [u64; 4],
    most: i32,
    last: Option<Refusal>,
}
/// `fgo_snapshots`
pub struct Snapshots {
    known: Known,
    file: PathBuf,
    record: Record,
    /// The element range of the last call, if there was one.
    range: Option<u64>,
    last: Box<Snapshot>,
}
impl Snapshots {
    /// # Safety
    /// The host is as the header says, and stays.
    unsafe fn new(host: &Host) -> Self {
        // SAFETY: the caller's.
        let (directory, sections) = unsafe {
            let count = (host.section_count as usize).min(SECTIONS);
            let sections = if count == 0 { &[] } else { std::slice::from_raw_parts(host.sections, count) };
            (CStr::from_ptr(host.directory).to_string_lossy().into_owned(), sections)
        };
        let parts = sections.iter().map(|&[base, bytes]| Part { base, bytes, read_only: None }).collect();
        // SAFETY: numbers only.
        let last = Box::new(unsafe { std::mem::zeroed() });
        let known = Known { host: *host, parts, verdicts: 0, looks: 0, regions: Vec::new(), stack: 0, probes: [0; 2] };
        Self { known, file: PathBuf::from(directory).join("indexed-snapshot.json"), record: Record::default(), range: None, last }
    }
    fn take(&mut self, call: &Call) -> *const Snapshot {
        if self.known.stack != call.stack {
            self.known.stack = call.stack;
            self.known.regions.clear();
        }
        self.range = (call.range_known != 0).then_some(call.range_bytes);
        let mut sections = [Section::default(); SECTIONS];
        let count = self.known.parts.len();
        for (k, to) in sections[..count].iter_mut().enumerate() {
            let writable = !self.known.read_only(k);
            *to = Section { base: self.known.parts[k].base, bytes: self.known.parts[k].bytes, writable: writable.into(), zero: 0 };
        }
        let a = call.arguments;
        let request = Request {
            mode: a[0] as u32,
            index_type: a[2] as u32,
            draws: a[4],
            lists: [a[1], a[3], a[5]],
            stack_pointer: call.sp,
            stack: call.stack,
            stack_bytes: self.known.host.stack_bytes,
            sections: sections.as_ptr(),
            section_count: count as u32,
            range_known: call.range_known,
            range_bytes: call.range_bytes,
        };
        let memory = Callbacks { user: (&raw mut self.known).cast(), probe: Some(probe), read: Some(read) };
        // SAFETY: whole structures; the functions below get `known`, which nothing else uses meanwhile.
        unsafe { fgo_indexed_snapshot_take(&request, &memory, &mut *self.last) };
        if let Some(text) = self.note(call, [a[1], a[3], a[5]]) {
            if let Ok(text) = CString::new(text) {
                // SAFETY: the host's function.
                unsafe { (self.known.host.log)(text.as_ptr()) }
            }
            self.report();
        }
        &raw const *self.last
    }
    /// Adds the call to the record; what is new about it.
    fn note(&mut self, call: &Call, lists: [u64; 3]) -> Option<String> {
        let (s, r, from) = (&*self.last, &mut self.record, call.return_rva);
        let draws = s.draws;
        if s.status != 0 {
            r.refused += 1;
            r.last = Some(Refusal { reason: s.reason, list: s.list, entry: s.entry, draws, lists, sp: call.sp, from: from as u32 });
            let (rule, reason, list, entry) = (s.reason / 10, s.reason, s.list, s.entry);
            return Some(format!(
                "DEVICE indexed snapshot refused: rule {rule} (reason {reason}) array {list} entry {entry} drawcount {draws} ret={from:x}; no native draw"
            ));
        }
        let n = draws as usize;
        let unusual = [
            s.places[..n].iter().any(|p| *p != 0),
            s.counts[..n].iter().any(|c| c % 6 != 0),
            n != 0 && lists[1] != self.known.host.image + PLACES,
            from != CALLER,
        ];
        let mut new = r.accepted == 0 || draws > r.most;
        r.accepted += 1;
        r.most = r.most.max(draws);
        let size = match n {
            0 | 1 => n,
            2..=64 => 2,
            _ => 3,
        };
        for (count, seen) in r.sizes.iter_mut().enumerate().map(|(k, c)| (c, k == size)).chain(r.unusual.iter_mut().zip(unusual)) {
            if seen {
                new |= *count == 0;
                *count += 1;
            }
        }
        let (indices, probes, reads, bytes, most) = (s.indices, s.probes, s.reads, s.bytes_read, r.most);
        new.then(|| {
            format!(
                "DEVICE indexed snapshot accepted: drawcount {draws} indices {indices} ret={from:x} ({probes} probes, {reads} reads, {bytes} bytes; largest batch so far {most})"
            )
        })
    }
    /// A diagnostic: the run goes on without it.
    fn report(&self) {
        if self.record.accepted + self.record.refused != 0 {
            _ = fs::write(&self.file, self.text());
        }
    }
    fn text(&self) -> String {
        let Record { accepted, refused, sizes, unusual, most, last } = &self.record;
        let mut f = String::new();
        let limit = super::drawing::DRAWS;
        _ = write!(
            f,
            r#"{{"schema":"fgoac.indexed-snapshot/1","contractMaxDrawcount":{limit},"acceptedCalls":{accepted},"rejectedCalls":{refused},"maxDrawcount":{most},"#
        );
        _ = write!(f, r#""drawcountHistogram":{{"0":{},"1":{},"2..64":{},"65..512":{}}},"#, sizes[0], sizes[1], sizes[2], sizes[3]);
        _ = write!(
            f,
            r#""expectedNotEnforced":{{"callsWithNonZeroOffset":{},"callsWithCountNotMultipleOf6":{},"callsWithOtherIndexTable":{},"callsWithOtherReturnRva":{}}},"#,
            unusual[0], unusual[1], unusual[2], unusual[3]
        );
        _ = write!(f, r#""elementRange":{{"current":{},"bytes":{}}},"rejection":"#, self.range.is_some(), self.range.unwrap_or(0));
        let Some(Refusal { reason, list, entry, draws, lists: [count, places, added], sp, from }) = last else {
            return f + "null}\n";
        };
        _ = writeln!(
            f,
            r#"{{"reason":{reason},"rule":{},"array":{list},"entry":{entry},"drawcount":{draws},"count":"0x{count:x}","indices":"0x{places:x}","basevertex":"0x{added:x}","calleeRsp":"0x{sp:x}","returnRva":"0x{from:x}"}}}}"#,
            reason / 10
        );
        f
    }
}

/// # Safety
/// `take`'s: the `Known` it gave, and room for a span.
unsafe extern "C" fn probe(known: *mut c_void, at: u64, bytes: u32, out: *mut Span) -> u32 {
    // SAFETY: the caller's.
    let (known, out) = unsafe { (&mut *known.cast::<Known>(), &mut *out) };
    let (status, span) = known.probe(at, bytes).map_or_else(|e| e, |span| (0, span));
    *out = span;
    status
}
/// # Safety
/// As `probe`, with room for the bytes.
unsafe extern "C" fn read(known: *mut c_void, at: u64, to: *mut u8, bytes: u32) -> u32 {
    // SAFETY: the caller's; the host's function has its own first argument.
    unsafe {
        let memory = (*known.cast::<Known>()).host.memory;
        memory.read.map_or(crate::Status::Invalid as u32, |read| read(memory.user, at, to, bytes))
    }
}

/// The C functions of the header.
///
/// # Safety
/// As it says: what `fgo_snapshots_create` gave, one thread at a time.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_snapshots_create(host: &Host) -> *mut Snapshots {
        // SAFETY: see the module.
        Box::into_raw(Box::new(unsafe { Snapshots::new(host) }))
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_snapshots_destroy(it: *mut Snapshots) {
        if !it.is_null() {
            // SAFETY: see the module.
            drop(unsafe { Box::from_raw(it) });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_snapshots_take(it: &mut Snapshots, call: &Call) -> *const Snapshot {
        it.take(call)
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_snapshots_report(it: &Snapshots) {
        it.report();
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_snapshots_probes(it: &Snapshots, out: &mut [u64; 2]) {
        *out = it.known.probes;
    }
}
