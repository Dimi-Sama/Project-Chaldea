//! The processor of this computer, read at run time (contract: `src/runtime/cpu_topology.h`): cores, their siblings and the
//! system's own ranking of them. Nothing about a particular machine is written here.
const MAX: usize = 64;

/// `fgo_cpu_logical`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Logical {
    logical: u8,
    core: u8,
    /// 0 = the least able class of cores.
    efficiency: u8,
    /// 0 = the first of its core.
    smt: u8,
}
/// `fgo_cpu_topology`.
#[repr(C)]
#[derive(Clone)]
pub struct Topology {
    count: u32,
    cores: u32,
    ignored: u32,
    classes: u8,
    top_class: u8,
    cpu: [Logical; MAX],
    zero: u16,
}
impl Topology {
    const EMPTY: Self = Self { count: 0, cores: 0, ignored: 0, classes: 0, top_class: 0, cpu: [Logical { logical: 0, core: 0, efficiency: 0, smt: 0 }; MAX], zero: 0 };
    /// `each` calls back per core with its class, its processors in the first group and how many are in others.
    fn read(each: impl FnOnce(&mut dyn FnMut(u8, u64, u32))) -> Self {
        let mut t = Self::EMPTY;
        each(&mut |efficiency, mask, elsewhere| {
            t.ignored += elsewhere;
            let mut smt = 0;
            for logical in (0..64).filter(|n| mask >> n & 1 != 0) {
                let Some(place) = t.cpu.get_mut(t.count as usize) else {
                    t.ignored += 1;
                    continue;
                };
                *place = Logical { logical, core: t.cores as u8, efficiency, smt };
                smt += 1;
                t.count += 1;
            }
            t.cores += 1;
        });
        let mut classes: Vec<u8> = t.list().iter().map(|c| c.efficiency).collect();
        classes.sort_unstable();
        classes.dedup();
        t.classes = classes.len() as u8;
        t.top_class = classes.last().copied().unwrap_or(0);
        t
    }
    fn list(&self) -> &[Logical] {
        &self.cpu[..(self.count as usize).min(MAX)]
    }
    fn top_mask(&self, first_only: bool) -> u64 {
        self.list().iter().filter(|c| c.efficiency == self.top_class && (!first_only || c.smt == 0)).fold(0, |m, c| m | 1u64.wrapping_shl(c.logical.into()))
    }
    /// Performance cores, efficient cores, logical processors of the performance cores.
    fn counts(&self) -> [u32; 3] {
        self.list().iter().fold([0; 3], |[p, e, l], c| {
            let (top, first) = (self.classes < 2 || c.efficiency == self.top_class, c.smt == 0);
            [p + u32::from(top && first), e + u32::from(!top && first), l + u32::from(top)]
        })
    }
    fn describe(&self) -> String {
        let [p, e, l] = self.counts();
        format!(
            "{} logical processors on {} cores; {} efficiency class(es); {}{p} performance core(s) ({l} logical), {e} efficient core(s){}",
            self.count,
            self.cores,
            self.classes,
            if self.classes > 1 { "hybrid: " } else { "" },
            if self.ignored != 0 { " (some processors outside group 0 not counted)" } else { "" }
        )
    }
}

#[cfg(windows)]
fn read() -> Topology {
    use crate::blob::{get16, get32, get64};
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetLogicalProcessorInformationEx(relation: u32, out: *mut u64, bytes: *mut u32) -> i32;
    }
    const CORES: u32 = 0;
    let mut bytes = 0;
    // SAFETY: asks for the size only.
    unsafe { GetLogicalProcessorInformationEx(CORES, std::ptr::null_mut(), &mut bytes) };
    let mut buffer = vec![0u64; bytes.div_ceil(8) as usize];
    // SAFETY: the buffer holds `bytes`.
    if bytes == 0 || unsafe { GetLogicalProcessorInformationEx(CORES, buffer.as_mut_ptr(), &mut bytes) } == 0 {
        return Topology::EMPTY;
    }
    let data: Vec<u8> = buffer.iter().flat_map(|w| w.to_le_bytes()).take(bytes as usize).collect();
    Topology::read(|core| {
        /* SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX: relationship, size, flags, class, 20 reserved bytes, group count at 30,
           then per group a 64-bit mask, the group number and 6 reserved bytes */
        let mut rest = &data[..];
        while rest.len() >= 32 {
            let size = get32(rest, 4) as usize;
            let Some((entry, next)) = rest.split_at_checked(size).filter(|(e, _)| e.len() >= 32) else { break };
            if get32(entry, 0) == CORES {
                let groups = entry[32..].as_chunks::<16>().0.iter().take(get16(entry, 30).into());
                let (mut mask, mut elsewhere) = (0, 0);
                for g in groups {
                    if get16(g, 8) == 0 { mask |= get64(g, 0) } else { elsewhere += get64(g, 0).count_ones() }
                }
                core(entry[9], mask, elsewhere);
            }
            rest = next;
        }
    })
}
#[cfg(not(windows))]
fn read() -> Topology {
    unsafe extern "C" {
        fn sysconf(name: std::ffi::c_int) -> std::ffi::c_long;
    }
    const PROCESSORS_CONFIGURED: std::ffi::c_int = if cfg!(fgo_ps5) { 57 } else { 83 };
    // SAFETY: a plain question to the system.
    let Ok(all) = u32::try_from(unsafe { sysconf(PROCESSORS_CONFIGURED) }) else { return Topology::EMPTY };
    let n = all.min(MAX as u32);
    let file = |path: String| std::fs::read_to_string(path).ok().filter(|t| !t.is_empty());
    let of = |i: u32, name: &str| file(format!("/sys/devices/system/cpu/cpu{i}/{name}"));
    let big = file("/sys/devices/cpu_core/cpus".into()).map(|t| list(&t));
    let capacity: Vec<Option<u32>> = (0..n).map(|i| of(i, "cpu_capacity").map(|t| t.trim().parse().unwrap_or(0))).collect();
    let known = capacity.iter().any(Option::is_some);
    let class = |i: u32| if known { (capacity[i as usize].unwrap_or(0) >> 4).min(255) as u8 } else { big.is_some_and(|b| b >> i & 1 != 0).into() };
    let inside = if n == 64 { u64::MAX } else { (1 << n) - 1 };
    let mut done = 0u64;
    let mut t = Topology::read(|core| {
        for i in 0..n {
            if done >> i & 1 != 0 {
                continue;
            }
            let siblings = of(i, "topology/core_cpus_list").or_else(|| of(i, "topology/thread_siblings_list")).map_or(0, |t| list(&t));
            let mask = (siblings | 1 << i) & inside & !done;
            done |= mask;
            core(class(i), mask, 0);
        }
    });
    t.ignored += all - n;
    t
}
/// "0-3,8,10-11" as a set of the first 64.
#[cfg_attr(windows, allow(dead_code))]
fn list(text: &str) -> u64 {
    let mut set = 0;
    for part in text.trim().split(',') {
        let (from, to) = part.split_once('-').unwrap_or((part, part));
        let (Ok(from), Ok(to)) = (from.parse::<u32>(), to.parse::<u32>()) else { break };
        set |= (from..=to).take_while(|&n| n < 64).fold(0, |s, n| s | 1u64 << n);
    }
    set
}

mod ffi {
    use super::*;
    use std::{ffi::c_char, slice};

    /// # Safety
    /// Every function here: `t` is a `fgo_cpu_topology`, results are null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cpu_topology_read(t: *mut Topology) -> i32 {
        let found = read();
        let usable = found.count != 0;
        // SAFETY: the caller's promise.
        unsafe { t.write(found) };
        if usable { 0 } else { -1 }
    }
    /// # Safety
    /// See `fgo_cpu_topology_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cpu_topology_top_mask(t: *const Topology, first_only: i32) -> u64 {
        // SAFETY: the caller's promise.
        unsafe { &*t }.top_mask(first_only != 0)
    }
    /// # Safety
    /// See `fgo_cpu_topology_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cpu_topology_counts(t: *const Topology, performance: *mut u32, efficient: *mut u32, logical: *mut u32) {
        // SAFETY: the caller's promise.
        unsafe {
            for (to, value) in [performance, efficient, logical].into_iter().zip((*t).counts()) {
                if !to.is_null() {
                    to.write(value);
                }
            }
        }
    }
    /// # Safety
    /// See `fgo_cpu_topology_read`; `out` holds `capacity` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cpu_topology_describe(t: *const Topology, out: *mut c_char, capacity: u32) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            unsafe { crate::blob::put_text(slice::from_raw_parts_mut(out.cast(), capacity as usize), (*t).describe().as_bytes()) };
        }
    }
}
#[cfg(test)]
mod tests {
    #[test]
    fn lists() {
        assert_eq!(super::list("0-3,8,10-11\n"), 0b1101_0000_1111);
        assert_eq!(super::list("5"), 32);
        assert_eq!(super::list("62-90"), 3 << 62);
        assert_eq!(super::list(""), 0);
    }
}
