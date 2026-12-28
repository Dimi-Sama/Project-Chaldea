//! Dates by the host's own C library.

/// Microsoft's `struct tm`; every system's begins like it.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Date {
    pub second: i32,
    pub minute: i32,
    pub hour: i32,
    pub day: i32,
    /// From 0.
    pub month: i32,
    /// After 1900.
    pub year: i32,
    pub weekday: i32,
    pub yearday: i32,
    pub summer: i32,
}
/// The host's: on Linux two more fields.
#[repr(C)]
#[derive(Default)]
pub struct HostDate {
    pub date: Date,
    more: [u64; 3],
}
impl From<Date> for HostDate {
    fn from(date: Date) -> Self {
        Self { date, more: [0; 3] }
    }
}
#[cfg(windows)]
unsafe extern "C" {
    #[link_name = "_localtime64_s"]
    fn localtime(to: *mut HostDate, time: *const i64) -> i32;
    #[link_name = "_gmtime64_s"]
    fn gmtime(to: *mut HostDate, time: *const i64) -> i32;
}
#[cfg(not(windows))]
unsafe extern "C" {
    fn localtime_r(time: *const i64, to: *mut HostDate) -> *mut HostDate;
    fn gmtime_r(time: *const i64, to: *mut HostDate) -> *mut HostDate;
}
/// The date in this place, or in Greenwich.
pub fn date(time: i64, here: bool) -> Option<Date> {
    let mut to = HostDate::default();
    // SAFETY: both places are there.
    #[cfg(windows)]
    let good = unsafe { if here { localtime(&mut to, &time) } else { gmtime(&mut to, &time) } } == 0;
    // SAFETY: both places are there.
    #[cfg(not(windows))]
    let good = !unsafe { if here { localtime_r(&time, &mut to) } else { gmtime_r(&time, &mut to) } }.is_null();
    good.then(|| Date { summer: (to.date.summer > 0).into(), ..to.date })
}
