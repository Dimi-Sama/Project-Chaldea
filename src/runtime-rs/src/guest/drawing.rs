//! The lists that the game gives with one call for many draws (contracts: `src/guest/boot/indexed_diagnostic.h`,
//! `indexed_snapshot.h`): how many indices each draw has, where they begin, and what is added to them.
//!
//! The three lists are addresses in the game's memory. `take` accepts exactly what the game's own sprite code gives: two lists
//! in the caller's stack, one in the program file. It checks everything first, reads each list once, and from there only the
//! copy counts. `capture` notes what a refused call pointed to, for the report. What can be read is asked through functions of the caller (`regions`).
use crate::Status;
use std::ffi::c_void;

/// The most that is read at once.
pub(super) const READ: usize = 16;
/// The widths of the three lists: counts, places, what is added.
const WIDTHS: [u64; 3] = [4, 8, 4];

/// `fgo_indexed_diagnostic_span`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Span {
    pub(super) address: u64,
    pub(super) readable_bytes: u64,
    pub(super) region: u64,
    pub(super) region_bytes: u64,
    pub(super) allocation: u64,
    pub(super) mapped: u32,
    pub(super) readable: u32,
    pub(super) page: u32,
    pub(super) protection: u32,
    pub(super) class: u32,
    /// `readable_bytes` is at least that: the end was not looked for.
    pub(super) cut: u32,
}
/// The highest `class`; the system cannot tell whose memory it is, so `regions` always says 0.
const LAST_CLASS: u32 = 3;

/// `fgo_indexed_diagnostic_callbacks`: how the memory is asked for and read. A status is any number here: it goes back as it came.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Callbacks {
    pub(super) user: *mut c_void,
    pub(super) probe: Option<unsafe extern "C" fn(*mut c_void, u64, u32, *mut Span) -> u32>,
    pub(super) read: Option<unsafe extern "C" fn(*mut c_void, u64, *mut u8, u32) -> u32>,
}
#[derive(Clone, Copy)]
struct Source {
    user: *mut c_void,
    probe: unsafe extern "C" fn(*mut c_void, u64, u32, *mut Span) -> u32,
    read: unsafe extern "C" fn(*mut c_void, u64, *mut u8, u32) -> u32,
}
impl Source {
    fn new(callbacks: Option<&Callbacks>) -> Option<Self> {
        callbacks.and_then(|c| Some(Self { user: c.user, probe: c.probe?, read: c.read? }))
    }
    fn probe(&self, at: u64, bytes: u32, span: &mut Span) -> u32 {
        // SAFETY: the caller's function, with its own first argument; it writes no more than a span.
        unsafe { (self.probe)(self.user, at, bytes, span) }
    }
    /// The next part of a list.
    fn read(&self, at: u64, bytes: usize) -> Result<[u8; READ], u32> {
        let mut copy = [0; READ];
        // SAFETY: the same; `bytes` is at most `READ`.
        match unsafe { (self.read)(self.user, at, copy.as_mut_ptr(), bytes as u32) } {
            0 => Ok(copy),
            status => Err(status),
        }
    }
}
const OK: u32 = Status::Ok as u32;
const INVALID: u32 = Status::Invalid as u32;
const UNAVAILABLE: u32 = Status::Unavailable as u32;

/* ---- the report on a refused call */

const ENTRIES: usize = 100;
/// `fgo_indexed_diagnostic_request`
#[repr(C)]
pub struct Refused {
    profile: u32,
    mode: u32,
    index_type: u32,
    draws: u32,
    lists: [u64; 3],
    outcome: u32,
    zero: u32,
}
/// `fgo_indexed_diagnostic_array`
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct List {
    span: Span,
    wanted_bytes: u32,
    width: u32,
    aligned: u32,
    bytes_read: u32,
    probe_status: u32,
    span_status: u32,
    read_status: u32,
    zero: u32,
}
/// `fgo_indexed_diagnostic`
#[repr(C)]
pub struct Report {
    outcome: u32,
    status: u32,
    probes: u32,
    reads: u32,
    lists: [List; 3],
    count_bytes: [u8; 4 * ENTRIES],
    place_bytes: [u8; 8 * ENTRIES],
    added_bytes: [u8; 4 * ENTRIES],
    counts: [i32; ENTRIES],
    places: [u64; ENTRIES],
    added: [i32; ENTRIES],
}
/// Whether an answer of `probe` can be true, and covers the bytes.
fn believable(span: &Span, at: u64, bytes: u64) -> u32 {
    if span.mapped > 1 || span.readable > 1 || span.cut > 1 || span.class > LAST_CLASS || span.address != at {
        return INVALID;
    }
    if span.mapped == 0 || span.readable == 0 {
        return UNAVAILABLE;
    }
    let region_end = span.region.checked_add(span.region_bytes).filter(|_| span.region != 0 && span.region_bytes != 0);
    let good = at.checked_add(bytes).is_some()
        && region_end.is_some_and(|end| span.region <= at && at < end)
        && span.page != 0
        && span.allocation != 0
        && span.allocation <= span.region
        && span.readable_bytes >= bytes
        && at.checked_add(span.readable_bytes).is_some();
    if good { OK } else { INVALID }
}
fn capture(request: &Refused, source: Option<Source>, report: &mut Report) -> Result<(), u32> {
    let entries = request.draws.min(ENTRIES as u32);
    let bytes = WIDTHS.map(|w| entries * w as u32);
    for (i, list) in report.lists.iter_mut().enumerate() {
        list.span.address = request.lists[i];
        list.wanted_bytes = bytes[i];
        list.width = WIDTHS[i] as u32;
        list.aligned = request.lists[i].is_multiple_of(WIDTHS[i]).into();
        (list.probe_status, list.span_status, list.read_status) = (UNAVAILABLE, UNAVAILABLE, UNAVAILABLE);
    }
    // the only kind of call that this explains: triangles with 16-bit indices, more of them than the renderer took once
    if (request.profile, request.mode, request.index_type) != (3, MODE, INDEX_TYPE) || !(65..=i32::MAX as u32).contains(&request.draws) {
        return Err(UNAVAILABLE);
    }
    let source = source.ok_or(INVALID)?;
    if request.lists.iter().zip(bytes).any(|(at, bytes)| *at == 0 || at.checked_add(bytes.into()).is_none()) {
        return Err(INVALID);
    }
    let mut failure = OK;
    for (i, list) in report.lists.iter_mut().enumerate() {
        report.probes += 1;
        list.probe_status = source.probe(request.lists[i], bytes[i], &mut list.span);
        list.span_status = if list.probe_status == OK { believable(&list.span, request.lists[i], bytes[i].into()) } else { list.probe_status };
        if failure == OK {
            failure = list.span_status
        }
    }
    if failure != OK {
        return Err(failure);
    }
    let copies: [&mut [u8]; 3] = [&mut report.count_bytes, &mut report.place_bytes, &mut report.added_bytes];
    for (i, (list, copy)) in report.lists.iter_mut().zip(copies).enumerate() {
        for (n, part) in copy[..bytes[i] as usize].chunks_mut(READ).enumerate() {
            report.reads += 1;
            let read = source.read(request.lists[i] + (READ * n) as u64, part.len());
            list.read_status = read.err().unwrap_or(OK);
            part.copy_from_slice(&read?[..part.len()]);
            list.bytes_read += part.len() as u32;
        }
    }
    for i in 0..entries as usize {
        report.counts[i] = i32::from_le_bytes(report.count_bytes.as_chunks().0[i]);
        report.places[i] = u64::from_le_bytes(report.place_bytes.as_chunks().0[i]);
        report.added[i] = i32::from_le_bytes(report.added_bytes.as_chunks().0[i]);
    }
    Ok(())
}

/* ---- the lists of a call that is drawn */

/// The most draws in one call: the game's own limit (0xd46270).
pub(super) const DRAWS: usize = 512;
/// `GL_TRIANGLES`, `GL_UNSIGNED_SHORT`
const MODE: u32 = 4;
const INDEX_TYPE: u32 = 0x1403;
const INDEX_BYTES: u64 = 2;
const COUNTS: usize = 0;
const PLACES: usize = 1;
const ADDED: usize = 2;
const NO_LIST: usize = 3;

/// Why a call is refused, by the number in the header.
#[derive(Clone, Copy, PartialEq)]
#[repr(u32)]
enum Reason {
    Request = 1,
    ModeType = 10,
    DrawCount = 20,
    Null = 40,
    Unaligned = 41,
    AddressOverflow = 42,
    NotInStack = 50,
    BelowStackPointer = 51,
    NotInImage = 52,
    WritableSection = 53,
    Unreadable = 60,
    ReadFailed = 61,
    NegativeCount = 70,
    CountSum = 71,
    NoElementRange = 80,
    OddPlace = 81,
    ElementRange = 82,
}
/// The reason, the list, and the entry in it.
type Refusal = (Reason, usize, usize);

/// `fgo_indexed_snapshot_section`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(super) struct Section {
    pub(super) base: u64,
    pub(super) bytes: u64,
    pub(super) writable: u32,
    pub(super) zero: u32,
}
/// `fgo_indexed_snapshot_request`
#[repr(C)]
pub struct Request {
    pub(super) mode: u32,
    pub(super) index_type: u32,
    /// Only the low half is the number: the game leaves what was in the other.
    pub(super) draws: u64,
    pub(super) lists: [u64; 3],
    pub(super) stack_pointer: u64,
    pub(super) stack: u64,
    pub(super) stack_bytes: u64,
    pub(super) sections: *const Section,
    pub(super) section_count: u32,
    pub(super) range_known: u32,
    pub(super) range_bytes: u64,
}
/// `fgo_indexed_snapshot`
#[repr(C)]
pub struct Snapshot {
    pub(super) status: u32,
    pub(super) reason: u32,
    pub(super) list: u32,
    pub(super) entry: u32,
    pub(super) draws: i32,
    pub(super) probes: u32,
    pub(super) reads: u32,
    pub(super) zero: u32,
    pub(super) bytes_read: u64,
    pub(super) indices: u64,
    pub(super) counts: [i32; DRAWS],
    pub(super) places: [u64; DRAWS],
    pub(super) added: [i32; DRAWS],
}
/// Whether the bytes are in the range; no end is computed, so nothing overflows.
fn inside(at: u64, bytes: u64, base: u64, size: u64) -> bool {
    at >= base && bytes <= size && at - base <= size - bytes
}
fn take(request: &Request, sections: Option<&[Section]>, source: Option<Source>, out: &mut Snapshot) -> Result<(), Refusal> {
    if (request.mode, request.index_type) != (MODE, INDEX_TYPE) {
        return Err((Reason::ModeType, NO_LIST, 0));
    }
    out.draws = request.draws as i32;
    let draws = request.draws as u32 as usize;
    if draws > DRAWS {
        return Err((Reason::DrawCount, NO_LIST, 0));
    }
    if draws == 0 {
        return Ok(());
    }
    let (Some(source), Some(sections)) = (source, sections) else {
        return Err((Reason::Request, NO_LIST, 0));
    };
    let lists = [COUNTS, PLACES, ADDED].map(|i| (i, request.lists[i], WIDTHS[i] * draws as u64));
    for (i, at, bytes) in lists {
        if at == 0 {
            return Err((Reason::Null, i, 0));
        }
        if !at.is_multiple_of(WIDTHS[i]) {
            return Err((Reason::Unaligned, i, 0));
        }
        if at.checked_add(bytes).is_none() {
            return Err((Reason::AddressOverflow, i, 0));
        }
    }
    let (stack, stack_bytes) = (request.stack, request.stack_bytes);
    if stack == 0 || stack_bytes == 0 || stack.checked_add(stack_bytes).is_none() || !inside(request.stack_pointer, 8, stack, stack_bytes) {
        return Err((Reason::NotInStack, NO_LIST, 0));
    }
    for (i, at, bytes) in [lists[COUNTS], lists[ADDED]] {
        if !inside(at, bytes, stack, stack_bytes) {
            return Err((Reason::NotInStack, i, 0));
        }
        if at < request.stack_pointer {
            return Err((Reason::BelowStackPointer, i, 0));
        }
    }
    let (_, at, bytes) = lists[PLACES];
    let holds = |s: &&Section| s.bytes != 0 && s.base.checked_add(s.bytes).is_some() && inside(at, bytes, s.base, s.bytes);
    match sections.iter().find(holds) {
        None => return Err((Reason::NotInImage, PLACES, 0)),
        Some(s) if s.writable != 0 => return Err((Reason::WritableSection, PLACES, 0)),
        Some(_) => {}
    }
    for (i, at, bytes) in lists {
        let mut span = Span::default();
        out.probes += 1;
        let status = source.probe(at, bytes as u32, &mut span);
        if status != OK || span.address != at || (span.mapped, span.readable) != (1, 1) || span.readable_bytes < bytes {
            return Err((Reason::Unreadable, i, 0));
        }
    }
    // each list once; the game's memory is not read again after this
    let mut read = |i: usize, first: usize, most: usize| {
        let (_, at, bytes) = lists[i];
        let offset = first as u64 * WIDTHS[i];
        let part = (bytes - offset).min(most as u64);
        out.reads += 1;
        let copy = source.read(at + offset, part as usize).map_err(|_| (Reason::ReadFailed, i, first))?;
        out.bytes_read += part;
        Ok(copy)
    };
    for (n, part) in out.counts[..draws].chunks_mut(READ / 4).enumerate() {
        let copy = read(COUNTS, n * (READ / 4), READ)?;
        part.iter_mut().zip(copy.as_chunks().0).for_each(|(to, from)| *to = i32::from_le_bytes(*from));
    }
    for (n, part) in out.places[..draws].chunks_mut(READ / 8).enumerate() {
        let copy = read(PLACES, n * (READ / 8), READ)?;
        part.iter_mut().zip(copy.as_chunks().0).for_each(|(to, from)| *to = u64::from_le_bytes(*from));
    }
    for (n, part) in out.added[..draws].chunks_mut(READ / 4).enumerate() {
        let copy = read(ADDED, n * (READ / 4), READ)?;
        part.iter_mut().zip(copy.as_chunks().0).for_each(|(to, from)| *to = i32::from_le_bytes(*from));
    }
    let mut indices = 0;
    for (i, count) in out.counts[..draws].iter().enumerate() {
        indices += u64::try_from(*count).map_err(|_| (Reason::NegativeCount, COUNTS, i))?;
    }
    if indices > u32::MAX.into() {
        return Err((Reason::CountSum, COUNTS, 0));
    }
    if request.range_known == 0 {
        return Err((Reason::NoElementRange, PLACES, 0));
    }
    for (i, (place, count)) in out.places[..draws].iter().zip(&out.counts).enumerate() {
        if !place.is_multiple_of(INDEX_BYTES) {
            return Err((Reason::OddPlace, PLACES, i));
        }
        if !inside(*place, INDEX_BYTES * *count as u64, 0, request.range_bytes) {
            return Err((Reason::ElementRange, PLACES, i));
        }
    }
    out.indices = indices;
    Ok(())
}

pub(super) use ffi::fgo_indexed_snapshot_take;
/// The C functions of the two headers.
///
/// # Safety
/// As they say: a structure is null or whole; the functions given do what the header says of them.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_indexed_diagnostic_capture(request: *const Refused, callbacks: *const Callbacks, out: *mut Report) -> u32 {
        // SAFETY: see the module.
        let (Some(request), callbacks, false) = (unsafe { (request.as_ref(), callbacks.as_ref(), out.is_null()) }) else {
            return INVALID;
        };
        // SAFETY: numbers only: all 0 is a report.
        let mut report: Report = unsafe { std::mem::zeroed() };
        report.outcome = request.outcome;
        let status = capture(request, Source::new(callbacks), &mut report).err().unwrap_or(OK);
        report.status = status;
        // SAFETY: not null; the caller's room for a report.
        unsafe { out.write(report) };
        status
    }
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_indexed_snapshot_take(request: *const Request, callbacks: *const Callbacks, out: *mut Snapshot) -> u32 {
        // SAFETY: see the module.
        let Some(out) = (unsafe { out.as_mut() }) else { return INVALID };
        (out.draws, out.probes, out.reads, out.bytes_read, out.indices) = (0, 0, 0, 0, 0);
        // SAFETY: the same.
        let taken = match unsafe { request.as_ref() } {
            None => Err((Reason::Request, NO_LIST, 0)),
            Some(request) => {
                let sections = match (request.section_count as usize, request.sections.is_null()) {
                    (0, _) => Some(&[][..]),
                    (_, true) => None,
                    // SAFETY: that many sections.
                    (n, _) => Some(unsafe { std::slice::from_raw_parts(request.sections, n) }),
                };
                // SAFETY: see the module.
                take(request, sections, Source::new(unsafe { callbacks.as_ref() }), out)
            }
        };
        let (status, reason, list, entry) = match taken {
            Ok(()) => (OK, 0, NO_LIST, 0),
            Err((reason, list, entry)) => {
                (out.counts, out.places, out.added) = ([0; DRAWS], [0; DRAWS], [0; DRAWS]);
                (if reason == Reason::ModeType { UNAVAILABLE } else { INVALID }, reason as u32, list, entry)
            }
        };
        (out.status, out.reason, out.list, out.entry) = (status, reason, list as u32, entry as u32);
        status
    }
}
