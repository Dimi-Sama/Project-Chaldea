//! The whole program: chunks of C, one thread per processor.
use std::collections::HashSet;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

use crate::Result;
use crate::image::Image;
use crate::lift::Lifter;
use crate::map::{Func, Map};

pub const HEAD: &str = "#include \"lift_rt.h\"\n#include \"lift_funcs.h\"\n\n";

/// Runs `job` on every item on `threads` threads; stops at the first error.
pub fn parallel<T: Sync, S>(items: &[T], threads: usize, start: impl Fn() -> Result<S> + Sync, job: impl Fn(&mut S, &T) -> Result<()> + Sync) -> Result<()> {
    let (next, stop, error) = (AtomicUsize::new(0), AtomicBool::new(false), Mutex::new(None));
    std::thread::scope(|scope| {
        for _ in 0..threads.clamp(1, items.len().max(1)) {
            scope.spawn(|| {
                let run = || -> Result<()> {
                    let mut state = start()?;
                    while !stop.load(Ordering::Relaxed) {
                        let Some(item) = items.get(next.fetch_add(1, Ordering::Relaxed)) else { break };
                        job(&mut state, item)?;
                    }
                    Ok(())
                };
                if let Err(e) = run() {
                    stop.store(true, Ordering::Relaxed);
                    error.lock().unwrap().get_or_insert(e);
                }
            });
        }
    });
    error.into_inner().unwrap().map_or(Ok(()), Err)
}

pub fn chunk(lifter: &Lifter, functions: &[Func], called: &mut HashSet<u32>) -> Result<String> {
    let mut text = HEAD.to_string();
    for f in functions {
        text.push_str(&lifter.function(f, called)?);
    }
    Ok(text)
}

/// Translates every chunk; `sink(set, chunk number, text)` stores it. Returns the functions named by a call.
pub fn chunks(image: &Image, map: &Map, threads: usize, sink: impl Fn(&str, usize, String) -> Result<()> + Sync) -> Result<HashSet<u32>> {
    let items: Vec<_> = map.sets.iter().flat_map(|s| s.chunks.iter().enumerate().map(move |(i, c)| (s.name.as_str(), i, c))).collect();
    let called = Mutex::new(HashSet::new());
    parallel(&items, threads, || Lifter::new(image, map), |lifter, (set, number, chunk)| {
        let mut named = HashSet::new();
        let text = self::chunk(lifter, chunk, &mut named)?;
        called.lock().unwrap().extend(named);
        sink(set, *number, text)
    })?;
    Ok(called.into_inner().unwrap())
}

/// `lift_funcs.h` (declarations) and `lift_table.h` (functions of the map, then those only named by a call).
pub fn tables(map: &Map, called: &HashSet<u32>) -> (String, String) {
    let own: std::collections::BTreeSet<u32> = map.sets.iter().flat_map(|s| s.chunks.iter().flatten()).map(|f| f.rva).collect();
    let outside: std::collections::BTreeSet<u32> = called.iter().copied().filter(|r| !own.contains(r)).collect();
    let functions = own.union(&outside).map(|r| format!("void f_{r:x}(cpu_t *s);\n")).collect();
    let mut table: String = own.iter().map(|r| format!("LIFT_FN(0x{r:x}, f_{r:x})\n")).collect();
    table.extend(outside.iter().map(|r| format!("LIFT_EXTERN(0x{r:x}, f_{r:x})\n")));
    (functions, table)
}
