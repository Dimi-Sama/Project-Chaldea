//! Shaders translated on other threads while the game asks for the next ones.
//!
//! The game compiles and links more than a thousand before its first image, one after the other, and only asks whether each
//! went well. With `turn_on` it is told so at once; the first use of a program waits for its stages, and links it
//! (`Work::settle`). A shader that fails after all is an error in the log, and its program draws nothing. Off, the answer
//! is the true one, as the comparisons with the C++ version need it.
use crate::shaders::{self, Module, Rules, Stage};
use std::{
    collections::VecDeque,
    mem,
    sync::{
        Arc, Condvar, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, Ordering::Relaxed},
    },
    thread,
    time::Instant,
};

static ON: AtomicBool = AtomicBool::new(false);
pub fn on() -> bool {
    ON.load(Relaxed)
}
/// The game program's: `FGO_SHADERS_AHEAD=0` keeps it off.
#[unsafe(no_mangle)]
extern "C" fn fgo_vk_shaders_ahead() {
    ON.store(std::env::var("FGO_SHADERS_AHEAD").map_or(true, |v| v != "0"), Relaxed);
}

/// Makes a module, on whichever thread gets to it first.
type Work = Box<dyn FnOnce() -> Made + Send>;
pub struct Made {
    pub module: Module,
    pub ms: f64,
}
enum Step {
    Asked(Work),
    Begun,
    Done(Box<Made>),
}
struct Slot {
    step: Mutex<Step>,
    done: Condvar,
}
impl Slot {
    /// Translates it, if nobody has begun.
    fn work(&self) {
        let mut step = locked(&self.step);
        if !matches!(*step, Step::Asked(_)) {
            return;
        }
        let Step::Asked(work) = mem::replace(&mut *step, Step::Begun) else { return };
        drop(step);
        let made = work();
        *locked(&self.step) = Step::Done(made.into());
        self.done.notify_all();
    }
}
fn locked<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

/// A shader asked for. Dropped, it is still translated, which fills the cache.
pub struct Ticket(Arc<Slot>);
impl Ticket {
    /// Its module; made here if no thread has begun.
    pub fn wait(self) -> Made {
        let mut step = locked(&self.0.step);
        loop {
            match mem::replace(&mut *step, Step::Begun) {
                Step::Done(made) => return *made,
                Step::Asked(work) => {
                    drop(step);
                    return work();
                }
                Step::Begun => step = self.0.done.wait(step).unwrap_or_else(PoisonError::into_inner),
            }
        }
    }
}

#[derive(Default)]
struct Queue {
    asked: VecDeque<Arc<Slot>>,
    threads: usize,
}
static QUEUE: Mutex<Queue> = Mutex::new(Queue { asked: VecDeque::new(), threads: 0 });
static QUIET: Condvar = Condvar::new();

pub fn ask(stage: Stage, source: String, rules: Rules) -> Ticket {
    queued(Box::new(move || {
        let begun = Instant::now();
        let module = shaders::compile(stage, &source, &rules);
        Made { module, ms: begun.elapsed().as_secs_f64() * 1000.0 }
    }))
}
fn queued(work: Work) -> Ticket {
    let slot = Arc::new(Slot { step: Mutex::new(Step::Asked(work)), done: Condvar::new() });
    let most = thread::available_parallelism().map_or(1, |n| (n.get() / 2).clamp(1, 8));
    let mut queue = locked(&QUEUE);
    queue.asked.push_back(slot.clone());
    if queue.threads < most && thread::Builder::new().name("fgo-shaders".into()).spawn(run).is_ok() {
        queue.threads += 1;
    }
    Ticket(slot)
}
/// A thread: until nothing is asked for.
fn run() {
    loop {
        let mut queue = locked(&QUEUE);
        let Some(slot) = queue.asked.pop_front() else {
            queue.threads -= 1;
            QUIET.notify_all();
            return;
        };
        drop(queue);
        slot.work();
    }
}
/// Before the end: what was not begun is left, and no thread works any more.
pub fn stop() {
    let mut queue = locked(&QUEUE);
    queue.asked.clear();
    while queue.threads != 0 {
        queue = QUIET.wait(queue).unwrap_or_else(PoisonError::into_inner);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{sync::atomic::AtomicUsize, time::Duration};

    /// Each is made once and goes to whom asked for it, in whatever order they wait; some are not waited for.
    #[test]
    fn each_gets_its_own() {
        static MADE: AtomicUsize = AtomicUsize::new(0);
        let ask = |k: usize| {
            queued(Box::new(move || {
                MADE.fetch_add(1, Relaxed);
                thread::sleep(Duration::from_micros((k * 37 % 11 * 100) as u64));
                Made { module: Module { log: k.to_string(), ..Module::default() }, ms: 0.0 }
            }))
        };
        for turn in 0..20 {
            let mut asked: Vec<_> = (0..200).map(|k| (k, ask(k))).collect();
            match turn % 3 {
                0 => asked.reverse(),
                1 => asked.rotate_left(70),
                _ => {}
            }
            for (k, ticket) in asked {
                if k % 7 != 3 {
                    assert_eq!(ticket.wait().module.log, k.to_string());
                }
            }
        }
        stop();
        let queue = locked(&QUEUE);
        assert!(queue.threads == 0 && queue.asked.is_empty());
        assert!((20 * 171..=20 * 200).contains(&MADE.load(Relaxed)));
    }
}
