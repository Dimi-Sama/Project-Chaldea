//! Dates: `time_t` with 64 bits, Microsoft's `struct tm`, and the "C" locale's texts.
use super::*;
use crate::host_date::{self, Date, HostDate};
use error::*;
use std::{
    sync::OnceLock,
    time::{Instant, SystemTime, UNIX_EPOCH},
};

mod host {
    use super::*;
    unsafe extern "C" {
        #[cfg_attr(windows, link_name = "_mktime64")]
        pub fn mktime(date: *mut HostDate) -> i64;
        pub fn strftime(to: *mut c_char, size: usize, format: *const c_char, date: *const HostDate) -> usize;
    }
}
/// The end of the year 3000.
const LAST: i64 = 32_535_244_799;

/// # Safety
/// Null or a place for a date; null or a time.
unsafe fn date_s(to: u64, time: u64, here: bool, name: &CStr) -> u64 {
    if to == 0 {
        return int(refuse(INVAL, name, c"null tm"));
    }
    // SAFETY: the caller's promise.
    unsafe { (to as *mut Date).write_bytes(0xff, 1) }
    if time == 0 {
        return int(refuse(INVAL, name, c"null time"));
    }
    // SAFETY: the caller's promise.
    let time = unsafe { *(time as *const i64) };
    if !(0..=LAST).contains(&time) {
        return int(refuse(INVAL, name, c"time out of range"));
    }
    let Some(date) = host_date::date(time, here) else {
        set_errno(INVAL);
        return int(INVAL);
    };
    // SAFETY: the caller's promise.
    unsafe { *(to as *mut Date) = date }
    0
}
/// In a place of this thread, until the next one.
///
/// # Safety
/// Null or a time.
unsafe fn date(time: u64, here: bool, name: &CStr) -> u64 {
    thread_local!(static DATE: Cell<Date> = Cell::default());
    if time == 0 {
        refuse(INVAL, name, c"null time");
        return 0;
    }
    // SAFETY: the caller's promise.
    let time = unsafe { *(time as *const i64) };
    let Some(date) = Some(time).filter(|t| (0..=LAST).contains(t)).and_then(|t| host_date::date(t, here)) else {
        set_errno(INVAL);
        return 0;
    };
    DATE.set(date);
    DATE.with(Cell::as_ptr) as u64
}
calls! {
    time64(to) {
        let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
        if to != 0 {
            *(to as *mut u64) = now;
        }
        now
    }
    localtime64_s(to, time) { date_s(to, time, true, c"_localtime64_s") }
    gmtime64_s(to, time) { date_s(to, time, false, c"_gmtime64_s") }
    localtime64(time) { date(time, true, c"_localtime64") }
    gmtime64(time) { date(time, false, c"_gmtime64") }
    mktime64(date) {
        if date == 0 {
            refuse(INVAL, c"_mktime64", c"null tm");
            return u64::MAX;
        }
        let place = date as *mut Date;
        let mut date = HostDate::from(*place);
        date.date.summer = date.date.summer.signum();
        let time = host::mktime(&mut date);
        if !(0..=LAST).contains(&time) {
            set_errno(INVAL);
            return u64::MAX;
        }
        *place = Date { summer: (date.date.summer > 0).into(), ..date.date };
        time as u64
    }
    /// Milliseconds since it was first asked for.
    clock() {
        static START: OnceLock<Instant> = OnceLock::new();
        int(START.get_or_init(Instant::now).elapsed().as_millis() as i32)
    }
    strftime(to, size, format, date) {
        if to == 0 || format == 0 || date == 0 {
            refuse(INVAL, c"strftime", c"null argument");
            return 0;
        }
        let to = to as *mut u8;
        let Some(text) = written(CStr::from_ptr(format as *const c_char).to_bytes(), &*(date as *const Date)) else {
            refuse(INVAL, c"strftime", c"invalid format");
            *to = 0;
            return 0;
        };
        if text.len() as u64 >= size {
            if size != 0 {
                *to = 0;
            }
            set_errno(RANGE);
            return 0;
        }
        to.copy_from_nonoverlapping(text.as_ptr(), text.len());
        *to.add(text.len()) = 0;
        text.len() as u64
    }
}
/// `_difftime64`
pub extern "C" fn difftime64(a: u64, b: u64) -> f64 {
    (a as i64).wrapping_sub(b as i64) as f64
}

#[rustfmt::skip]
const MONTHS: [&str; 12] =
    ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];
const DAYS: [&str; 7] = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];
fn name(names: &[&'static str], n: i32) -> &'static str {
    usize::try_from(n).ok().and_then(|n| names.get(n)).unwrap_or(&"?")
}
/// None: there is something in the format that does not exist.
fn written(format: &[u8], date: &Date) -> Option<Vec<u8>> {
    let (day, month) = (name(&DAYS, date.weekday), name(&MONTHS, date.month));
    let short = |s: &'static str| s.get(..3).unwrap_or(s);
    let Date { second, minute, hour, day: d, month: m, .. } = *date;
    let year = date.year.wrapping_add(1900);
    let (mut out, mut rest) = (Vec::new(), format.iter().copied());
    while let Some(c) = rest.next() {
        if c != b'%' {
            out.push(c);
            continue;
        }
        let mut c = rest.next()?;
        let other = c == b'#';
        if other {
            c = rest.next()?;
        }
        /* the other form of a number: without zeros before it */
        let number = |v: i32, width: usize| if other { v.to_string() } else { format!("{v:0width$}") };
        let text = match c {
            b'a' => short(day).into(),
            b'A' => day.into(),
            b'b' | b'h' => short(month).into(),
            b'B' => month.into(),
            b'c' if other => format!("{day}, {month} {d:02}, {year} {hour:02}:{minute:02}:{second:02}"),
            b'c' => format!("{} {} {d:2} {hour:02}:{minute:02}:{second:02} {year}", short(day), short(month)),
            b'x' if other => format!("{day}, {month} {d:02}, {year}"),
            b'x' => format!("{:02}/{d:02}/{:02}", m.wrapping_add(1), year % 100),
            b'X' => format!("{hour:02}:{minute:02}:{second:02}"),
            b'd' => number(d, 2),
            b'H' => number(hour, 2),
            b'I' => number(if hour % 12 == 0 { 12 } else { hour % 12 }, 2),
            b'j' => number(date.yearday.wrapping_add(1), 3),
            b'm' => number(m.wrapping_add(1), 2),
            b'M' => number(minute, 2),
            b'p' => if hour < 12 { "AM" } else { "PM" }.into(),
            b'S' => number(second, 2),
            b'w' => date.weekday.to_string(),
            b'y' => number(year % 100, 2),
            b'Y' => year.to_string(),
            b'%' => "%".into(),
            b'n' => "\n".into(),
            b't' => "\t".into(),
            b'C' | b'D' | b'e' | b'F' | b'g' | b'G' | b'r' | b'R' | b'T' | b'u' | b'U' | b'V' | b'W' | b'z' | b'Z' => {
                let (mut to, date) = ([0u8; 128], HostDate::from(*date));
                // SAFETY: a place and its size, a format of one thing with its 0, and a date.
                let n = unsafe { host::strftime(to.as_mut_ptr().cast(), to.len(), [b'%', c, 0].as_ptr().cast(), &date) };
                out.extend_from_slice(&to[..n]);
                continue;
            }
            _ => return None,
        };
        out.extend_from_slice(text.as_bytes());
    }
    Some(out)
}
