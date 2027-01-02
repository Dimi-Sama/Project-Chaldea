//! What the title server says when a player starts. Of all of it only the events are given: the past ones that the installation
//! still has the files of, in the answer's own lists, through the game's own readers.
use super::{IMAGE, Play, Turn, image, quests::LAST_SKIPPED, say};
use crate::{
    boot_files::ffi::*,
    local_chapter::{self, Boss},
    local_event::{Descriptor, Policy, Quest, archive, force_rows, open_rows, singularity_of_set},
    local_quest,
};
use std::{
    ffi::{CStr, CString},
    fmt::Write,
    mem::MaybeUninit,
};

const MANAGER: u64 = image(0x1c9_0280);
/// The table of the events' descriptions, sorted, and what one of them takes.
const TABLE: u64 = image(0x1c7_a490);
const ENTRY: u64 = 0x1e0;
const MOST_ENTRIES: u64 = 512;
const MOST_QUESTS: usize = 2048;
const MOST_TEXT: usize = 0x60000;

/// A list of the answer: the game's functions that read it, put it in place, and end the one that was read.
struct List {
    name: &'static str,
    read: u64,
    assign: u64,
    end: u64,
    at: u64,
    /// The bytes of an element, when it is a plain array.
    element: Option<u64>,
}
/// What the player has done in the chapters, and their bosses.
const CHAPTERS: [List; 3] = [
    List { name: "quest_boss_info_list", read: 0xe7_a460, assign: 0xad_b210, end: 0xaf_aac0, at: 0x418, element: Some(0x68) },
    List { name: "quest_boss_progress_list", read: 0xe7_a5b0, assign: 0xad_b2a0, end: 0xaf_ab30, at: 0x448, element: Some(0x18) },
    List { name: "quest_progress_list", read: 0xe7_aa50, assign: 0xe5_fdd0, end: 0x57_1070, at: 0x4b8, element: None },
];
/// The game's quests, and its functions that attach the chapters' quests to the player's, look at which are open, and open what
/// follows a skipped chapter.
const QUESTS: u64 = image(0x1c5_3660);
const ATTACH: u64 = 0x79_7a40;
const LOOK: u64 = 0x7a_aa50;
const SKIP: u64 = 0x7a_a740;
const LISTS: [List; 3] = [
    List { name: "tlf_open_setting_list", read: 0xe8_2410, assign: 0xe6_0ae0, end: 0x57_11d0, at: 0x4a0, element: None },
    List { name: "quest_force_setting_list", read: 0xe7_a900, assign: 0xad_b540, end: 0xaf_ac30, at: 0x470, element: Some(0x58) },
    List { name: "tlf_banner_setting_list", read: 0xe8_22c0, assign: 0xad_d630, end: 0x60_c480, at: 0x518, element: Some(0x60) },
];
/// Reads the list from a JSON array into the answer, as the game reads a server's.
fn give(t: Turn, list: &List, text: &[u8]) {
    if !(1..=MOST_TEXT).contains(&text.len()) {
        if text.len() > MOST_TEXT {
            say!(t, "portable.event.answer {}: {} byte(s) of JSON exceeds MOST_TEXT ({MOST_TEXT}); list dropped", list.name, text.len());
        }
        return;
    }
    let bytes = text.len() as u64;
    let to = MANAGER + 0x98 + list.at;
    t.with_room(bytes + 0x80, |room| {
        let (json, read, copy) = (room, room + 0x20, room + 0x80);
        t.clear(room, 0x80);
        t.write(copy, text);
        t.call(0x16_a5e0, &[json, copy, bytes]);
        t.call(list.read, &[read, json]);
        t.call(list.assign, &[to, read]);
        if let Some(element) = list.element {
            let (first, room_end) = (t.get64(read), t.get64(read + 0x10));
            if first != 0 {
                t.call(list.end, &[read, first, room_end.wrapping_sub(first) / element]);
            }
        } else {
            t.call(list.end, &[read]);
        }
        t.call(0x12_16a0, &[json]);
    });
    let elements = list.element.map(|element| {
        let (first, end) = (t.get64(to), t.get64(to + 8));
        if first != 0 && end >= first { ((end - first) / element) as u32 } else { 0 }
    });
    say!(
        t,
        "portable.event.answer {}: {bytes} byte(s) of JSON read by the image's reader 0x{:x} into the start answer +0x{:x}{}{} element(s)",
        list.name,
        list.read,
        list.at,
        if elements.is_some() { ": " } else { " (container), " },
        elements.unwrap_or(0)
    );
}

/// A `std::string` of the game, up to a first 0.
fn string(t: Turn, at: u64) -> Vec<u8> {
    let (bytes, room) = (t.get64(at + 0x10), t.get64(at + 0x18));
    if bytes > 256 {
        return Vec::new();
    }
    let text = if room >= 16 { t.get64(at) } else { at };
    (text..text + bytes).map(|a| t.get8(a)).take_while(|&c| c != 0).collect()
}
fn descriptor(t: Turn, entry: u64) -> Descriptor {
    let d = entry + 8;
    Descriptor {
        event_id: t.get32(entry) as i32,
        image_data_set_id: t.get32(d + 0x20) as i32,
        shop_id: t.get32(d + 0x24) as i32,
        singularity_id: singularity_of_set(&string(t, d + 0x28)).unwrap_or(-1),
        direct_quest_list: (t.get32(d + 0x98) != 0).into(),
        zero: [0; 3],
    }
}

/// The installation's quests, read the way the game reads its files.
fn read_quests(play: &Play) -> (Vec<Quest>, Vec<Boss>) {
    let files = play.host.files;
    if files.is_null() {
        say!(play, "portable.event.archive no file provider: no quest read");
        return Default::default();
    }
    let (mut quests, mut bosses) = (Vec::new(), Vec::new());
    // SAFETY: the promise of `fgo_play_create`: the files are there, and no other thread uses them with their lock held.
    let found = unsafe {
        (play.host.files_lock)(1);
        let mut entry = MaybeUninit::uninit();
        let search = fgo_boot_files_find_first(files, c"rom/single/quest_prop_*.txt".as_ptr(), entry.as_mut_ptr());
        if !search.is_null() {
            let mut text = vec![0u8; 16384];
            loop {
                let name = CStr::from_bytes_until_nul(&entry.assume_init_ref().name).unwrap_or_default();
                let path = CString::new([b"rom/single/", name.to_bytes()].concat()).unwrap_or_default();
                let file = fgo_boot_files_open(files, path.as_ptr(), c"rb".as_ptr());
                if !file.is_null() {
                    let bytes = fgo_boot_files_read(file, text.as_mut_ptr().cast(), 1, text.len() as u64);
                    fgo_boot_files_close(file);
                    quests.extend(Quest::parse(&text[..bytes as usize]));
                    bosses.extend(Boss::parse(&text[..bytes as usize]));
                }
                if quests.len() >= MOST_QUESTS || fgo_boot_files_find_next(search, entry.as_mut_ptr()) != 0 {
                    break;
                }
            }
            fgo_boot_files_find_close(search);
        }
        (play.host.files_lock)(0);
        !search.is_null()
    };
    if found {
        say!(play, "portable.event.archive {} quest_prop file(s) read from the installation", quests.len());
    } else {
        say!(play, "portable.event.archive no rom/single/quest_prop file in the installation");
    }
    (quests, bosses)
}

/// The chapters as the player has left them. Without it the Terminal knows only the first one after a start, and no pillar.
fn give_chapters(t: Turn) {
    let play = t.play;
    let (_, bosses) = play.quests.get_or_init(|| read_quests(play));
    if !bosses.is_empty() {
        give(t, &CHAPTERS[0], local_chapter::info_rows(bosses).as_bytes());
        give(t, &CHAPTERS[1], local_chapter::progress_rows(bosses).as_bytes());
    }
    let Some(storage) = play.stored() else { return };
    match local_quest::load(storage).map(local_chapter::results) {
        Ok(records) if !records.is_empty() => give(t, &CHAPTERS[2], local_quest::json(&records).as_bytes()),
        Ok(_) => {}
        Err(e) => say!(t, "portable.chapters the stored results cannot be read (status {})", e as u32),
    }
}
/// The game has taken them: it looks at which quests and chapters are open now.
fn open_chapters(t: Turn) {
    for singularity in 0..=local_chapter::LAST as u64 {
        t.call(ATTACH, &[QUESTS, singularity]);
        t.call(LOOK, &[QUESTS, singularity]);
    }
    match t.play.stored().map(|storage| local_chapter::skipped(storage)) {
        Some(Ok(Some(singularity))) => {
            t.set32(LAST_SKIPPED, singularity as u32);
            t.call(SKIP, &[QUESTS, singularity as u64]);
            say!(t, "portable.chapters skipped up to {singularity}");
        }
        Some(Err(e)) => say!(t, "portable.chapters the skipped chapter cannot be read (status {})", e as u32),
        _ => {}
    }
}

fn give_archive(t: Turn) {
    let play = t.play;
    if play.choices.rows.iter().any(Option::is_some) {
        say!(t, "portable.event.archive DIAGNOSTIC rows from the environment replace the archive");
        for (list, rows) in LISTS.iter().zip(&play.choices.rows) {
            if let Some(rows) = rows {
                give(t, list, rows);
            }
        }
        return;
    }
    let Ok(policy) = Policy::parse(&play.choices.events) else {
        return say!(t, "portable.event.archive FGO_PORTABLE_EVENTS is not all, off or a list of singularities: no event held");
    };
    if policy == Policy::Only(Vec::new()) {
        return say!(t, "portable.event.archive off (FGO_PORTABLE_EVENTS=off): no event held");
    }
    let table = t.get64(TABLE);
    if table == 0 {
        return say!(t, "portable.event.archive the event descriptor table is not loaded: no event held");
    }
    let (first, end) = (t.get64(table + 0x18), t.get64(table + 0x20));
    if first == 0 || end < first || (end - first) % ENTRY != 0 || (end - first) / ENTRY > MOST_ENTRIES {
        return say!(t, "portable.event.archive event descriptor table not readable ({first:x}..{end:x}): no event held");
    }
    let descriptors: Vec<_> = (first..end).step_by(ENTRY as usize).map(|entry| descriptor(t, entry)).collect();
    let (quests, _) = play.quests.get_or_init(|| read_quests(play));
    let Ok(held) = archive(&descriptors, quests, &policy) else {
        return say!(t, "portable.event.archive build refused: no event held");
    };
    let mut names = String::new();
    for (event, count) in &held {
        if names.len() < 500 {
            let _ = write!(names, " {}(id {}, {count} quests)", event.singularity_id, event.event_id);
        }
    }
    say!(
        t,
        "portable.event.archive {} event descriptor(s) in the game's table, {} shipped quest(s); held: {} event(s):{}",
        descriptors.len(),
        quests.len(),
        held.len(),
        if names.is_empty() { " none" } else { &names }
    );
    if held.is_empty() {
        return;
    }
    let events: Vec<_> = held.iter().map(|h| h.0).collect();
    let rows = open_rows(&events);
    if rows.len() < MOST_TEXT {
        give(t, &LISTS[0], rows.as_bytes());
    }
    let rows = force_rows(&events, quests);
    if rows.len() < MOST_TEXT {
        give(t, &LISTS[1], rows.as_bytes());
    } else {
        say!(t, "portable.event.archive quest schedule rows do not fit: quests stay as the client's own dates");
    }
}

/// A registered player starts: the request is not sent, the next question is answered.
pub(super) fn ask(t: Turn) -> bool {
    if t.this() != MANAGER || !t.play.registered() {
        return false;
    }
    t.call_slot(MANAGER, 8, &[MANAGER]);
    t.set32(MANAGER + 0x84, 600);
    t.set8(MANAGER + 0x88, 0);
    t.play.start_asked.set(true);
    say!(t, "portable.start.start net_mgr::start request armed locally (no module-5 request sent); pass={}", t.pass());
    t.answer(1)
}
/// Success, and the events. The other members of the answer stay what they were: nothing is known about what they should be.
pub(super) fn answer(t: Turn) -> bool {
    if t.this() != MANAGER || !t.play.start_asked.replace(false) {
        return false;
    }
    let table = t.get64(MANAGER);
    t.set32(MANAGER + 0x98, 1);
    give_archive(t);
    if t.play.keeps_chapters() {
        give_chapters(t);
    }
    t.call(t.get64(table + 0x48).wrapping_sub(IMAGE), &[MANAGER]);
    if t.play.keeps_chapters() {
        open_chapters(t);
    }
    super::growth::give(t);
    t.call(t.get64(table + 0x50).wrapping_sub(IMAGE), &[MANAGER]);
    say!(t, "portable.start.answer EXPERIMENTAL net_mgr::start local code 1; response/progression contract unvalidated; pass={}", t.pass());
    t.answer(1)
}
