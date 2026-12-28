//! `dynamic_cast` and `typeid`: vcruntime's rules (`rtti.cpp`) on the tables that Microsoft's compiler put in the game.
//! In them, a place is a distance from the start of the program.
use super::*;
use std::sync::Mutex;

/// `_PMD`: where a base is in its object.
#[repr(C)]
#[derive(Clone, Copy)]
struct Place {
    member: i32,
    table: i32,
    entry: i32,
}
/// `_RTTIBaseClassDescriptor`
#[repr(C)]
#[derive(Clone, Copy)]
struct Base {
    kind: i32,
    /// How many of the next ones are its own bases.
    contained: u32,
    place: Place,
    attributes: u32,
    hierarchy: i32,
}
/// `_RTTIClassHierarchyDescriptor`
#[repr(C)]
#[derive(Clone, Copy)]
struct Hierarchy {
    signature: u32,
    attributes: u32,
    count: u32,
    bases: i32,
}
/// `_RTTICompleteObjectLocator`
#[repr(C)]
#[derive(Clone, Copy)]
struct Locator {
    signature: u32,
    offset: u32,
    constructor: u32,
    kind: i32,
    hierarchy: i32,
    own: i32,
}
/* of a base */
const HIDDEN: u32 = 1;
const AMBIGUOUS: u32 = 2;
const NOT_PUBLIC: u32 = 4;
const HAS_HIERARCHY: u32 = 0x40;
/* of a hierarchy */
const MULTIPLE: u32 = 1;
const VIRTUAL: u32 = 2;
/// Where the game's program is; its older tables do not say it.
const PROGRAM: u64 = 0x1_4000_0000;

/// # Safety
/// A `T` is there.
unsafe fn read<T: Copy>(at: u64) -> T {
    // SAFETY: the caller's promise.
    unsafe { (at as *const T).read_unaligned() }
}
fn after(at: u64, distance: i32) -> u64 {
    at.wrapping_add_signed(distance.into())
}
/// An object's class, and the start of the program that it is from.
///
/// # Safety
/// An object of the game with virtual functions.
unsafe fn locate(object: u64) -> (Locator, u64) {
    // SAFETY: the caller's promise: the compiler puts it before the object's table.
    unsafe {
        let at = read::<u64>(read::<u64>(object) - 8);
        let locator: Locator = read(at);
        (locator, if locator.signature == 0 { PROGRAM } else { after(at, locator.own.wrapping_neg()) })
    }
}
/// Everything about one cast. The functions are all for what `dynamic_cast` below was given.
struct Cast {
    program: u64,
    complete: u64,
    hierarchy: Hierarchy,
    from: u64,
    to: u64,
}
impl Cast {
    unsafe fn hierarchy(&self, at: i32) -> Hierarchy {
        // SAFETY: the caller's promise.
        unsafe { read(after(self.program, at)) }
    }
    unsafe fn base(&self, hierarchy: &Hierarchy, i: u32) -> Base {
        // SAFETY: the caller's promise, and `i` is one of them.
        unsafe { read(after(self.program, read(after(self.program, hierarchy.bases) + 4 * u64::from(i)))) }
    }
    unsafe fn is(&self, base: &Base, kind: u64) -> bool {
        let own = after(self.program, base.kind);
        // SAFETY: the caller's promise: a type has its name at 16.
        own == kind || unsafe { CStr::from_ptr((own + 16) as *const c_char) == CStr::from_ptr((kind + 16) as *const c_char) }
    }
    /// How far a base is from the start of the whole object.
    unsafe fn offset(&self, place: Place) -> i64 {
        let mut at = 0;
        if place.table >= 0 {
            // SAFETY: the caller's promise: the table of its virtual bases.
            at = unsafe {
                let table: u64 = read(after(self.complete, place.table));
                i64::from(place.table) + i64::from(read::<i32>(after(table, place.entry)))
            };
        }
        at + i64::from(place.member)
    }
    /// One line of bases. By the types' own places first; by their names only if the target is not there.
    unsafe fn single(&self) -> Option<Base> {
        let all = &self.hierarchy;
        // SAFETY: the caller's promise.
        unsafe {
            let same = |i: u32, kind: u64| after(self.program, self.base(all, i).kind) == kind;
            let named = |i: u32, kind: u64| self.is(&self.base(all, i), kind);
            let look = |is: &dyn Fn(u32, u64) -> bool| {
                let target = (0..all.count).find(|i| is(*i, self.to))?;
                let public = |i: &u32| self.base(all, *i).attributes & NOT_PUBLIC == 0;
                let found = (target + 1..all.count).take_while(public).any(|i| is(i, self.from));
                Some(found.then(|| self.base(all, target)))
            };
            look(&same).or_else(|| look(&named)).flatten()
        }
    }
    /// How the base at `i` is seen from the target at `at`, by the target's own list; None: it has none.
    unsafe fn seen(&self, target: &Base, at: u32, i: u32) -> Option<u32> {
        // SAFETY: the caller's promise; `i` is among the target's.
        (target.attributes & HAS_HIERARCHY != 0).then(|| unsafe { self.base(&self.hierarchy(target.hierarchy), i - at).attributes })
    }
    /// Several bases, none of them virtual.
    unsafe fn multiple(&self, offset: i64) -> Option<Base> {
        let (mut target, mut source): (Option<(Base, u32)>, Option<Base>) = (None, None);
        for i in 0..self.hierarchy.count {
            // SAFETY: the caller's promise.
            unsafe {
                let base = self.base(&self.hierarchy, i);
                let within = target.is_some_and(|(t, at)| i - at <= t.contained);
                if !within && self.is(&base, self.to) {
                    if let Some(source) = source {
                        return (base.attributes & (HIDDEN | AMBIGUOUS) == 0 && source.attributes & HIDDEN == 0).then_some(base);
                    }
                    target = Some((base, i));
                }
                if self.is(&base, self.from) && self.offset(base.place) == offset {
                    let Some((target, at)) = target else {
                        source = Some(base);
                        continue;
                    };
                    let hidden = if i - at > target.contained {
                        target.attributes & (HIDDEN | AMBIGUOUS) != 0 || base.attributes & HIDDEN != 0
                    } else {
                        match self.seen(&target, at, i) {
                            Some(attributes) => attributes & HIDDEN != 0,
                            None => at == 0 && base.attributes & HIDDEN != 0,
                        }
                    };
                    return (!hidden).then_some(target);
                }
            }
        }
        None
    }
    /// Virtual bases among them: the same base may come several times.
    unsafe fn virtual_bases(&self, offset: i64) -> Option<Base> {
        let mut target: Option<(Base, u32)> = None;
        let mut down: Option<(Base, i64)> = None;
        let (mut across, mut source_seen, mut allowed) = (None, false, true);
        for i in 0..self.hierarchy.count {
            // SAFETY: the caller's promise.
            unsafe {
                let base = self.base(&self.hierarchy, i);
                if !target.is_some_and(|(t, at)| i - at <= t.contained) && self.is(&base, self.to) {
                    if base.attributes & (HIDDEN | AMBIGUOUS) == 0 {
                        across = Some(base);
                    }
                    target = Some((base, i));
                }
                if !self.is(&base, self.from) || self.offset(base.place) != offset {
                    continue;
                }
                let Some((target, at)) = target.filter(|(t, at)| i - at <= t.contained) else {
                    source_seen |= base.attributes & (HIDDEN | NOT_PUBLIC) == 0;
                    continue;
                };
                if !allowed {
                    continue;
                }
                let (hidden, public) = match self.seen(&target, at, i) {
                    Some(attributes) => (attributes & HIDDEN != 0, attributes & NOT_PUBLIC == 0),
                    None => (at == 0 && base.attributes & HIDDEN != 0, true),
                };
                allowed = !hidden;
                if allowed && public {
                    let place = self.offset(target.place);
                    if down.is_some_and(|(_, other)| other != place) {
                        return None;
                    }
                    down = Some((target, place));
                }
            }
        }
        down.filter(|_| allowed).map(|(base, _)| base).or(across.filter(|_| source_seen))
    }
}

/// The names that were made; they stay until the program ends.
static NAMES: Mutex<()> = Mutex::new(());
/// ".?AVname@inner@outer@@" is "class outer::inner::name". None: a name of another kind.
fn plain(name: &[u8]) -> Option<Vec<u8>> {
    let name = name.strip_prefix(b".?A")?;
    let (kind, name) = match name {
        [b'V', name @ ..] => ("class ", name),
        [b'U', name @ ..] => ("struct ", name),
        [b'T', name @ ..] => ("union ", name),
        [b'W', b'4', name @ ..] => ("enum ", name),
        _ => return None,
    };
    let mut parts: Vec<&[u8]> = name.split(|c| *c == b'@').take_while(|part| !part.is_empty()).collect();
    if parts.is_empty() || parts.iter().any(|part| part.contains(&b'?') || part.contains(&b'$')) {
        return None;
    }
    parts.reverse();
    Some([kind.as_bytes(), &parts.join(&b"::"[..])].concat())
}
calls! {
    /// `__RTDynamicCast`
    dynamic_cast(object, to_table, from, to, reference) {
        if object == 0 {
            return 0;
        }
        let (locator, program) = locate(object);
        let mut complete = object - u64::from(locator.offset);
        if locator.constructor != 0 {
            complete = after(complete, read::<i32>(object - u64::from(locator.constructor)).wrapping_neg());
        }
        let hierarchy = read(after(program, locator.hierarchy));
        let cast = Cast { program, complete, hierarchy, from, to };
        let offset = after(object, (to_table as i32).wrapping_neg()).wrapping_sub(complete) as i64;
        let found = match hierarchy.attributes {
            a if a & MULTIPLE == 0 => cast.single(),
            a if a & VIRTUAL == 0 => cast.multiple(offset),
            _ => cast.virtual_bases(offset),
        };
        match found {
            Some(base) => complete.wrapping_add_signed(cast.offset(base.place)),
            None => {
                if reference as i32 != 0 {
                    raise(c"std::bad_cast", c"Bad dynamic_cast!");
                }
                0
            }
        }
    }
    /// `__RTtypeid`
    type_of(object) {
        if object == 0 {
            raise(c"std::bad_typeid", c"Attempted a typeid of nullptr pointer!");
            return 0;
        }
        let (locator, program) = locate(object);
        after(program, locator.kind)
    }
    /// `__std_type_info_compare`: the plain name, not made yet perhaps, then at 8 the compiler's.
    type_compare(a, b) {
        if a == b { 0 } else { text::strcoll(a + 9, b + 9) }
    }
    type_name(data, _list) {
        let guard = NAMES.lock().unwrap_or_else(PoisonError::into_inner);
        let known = data as *mut u64;
        if *known == 0 {
            let name = CStr::from_ptr((data + 8) as *const c_char);
            let Some(plain) = plain(name.to_bytes()) else {
                drop(guard);
                invalid(c"__std_type_info_name", name);
                return 0;
            };
            *known = plain.into_iter().chain([0]).collect::<Vec<_>>().leak().as_ptr() as u64;
        }
        *known
    }
    type_names_end(_list) { 0 }
}
