//! The rules for a name the game gives, before any access to the host.
use super::{LIMIT, Outcome, errno::*};

/// What a path is relative to.
#[derive(Clone, Copy, PartialEq)]
pub enum Place {
    /// The game's folder, or any root but the state one.
    Game,
    /// The game's own Y: drive.
    DriveY,
    /// The state root, which holds that drive as "drive_y".
    State,
    /// Not a name of the game: where the player keeps a root.
    Root,
}

const DENIED: [&str; 22] = [
    "/am/", "/amfs/", "/device/", ".pem/", ".key/", ".pfx/", ".ini/", "/config.json/", "/system_config.json/", "/fgo-launcher.json/", "/deck.json/", READER,
    "keychip", "/icf", "amdaemon", "/credentials/", "/identity/", "/authentication/", "/licensing/", "/payment/", "/.git/", "/.aws/",
];
/// Keeps card-reader and identity material out of reach.
const READER: &str = "aime";
/// The start-parameter file the game writes for its cabinet service: role and enable flags, read back only by the owned
/// service. The one service file it may reach.
const SERVICE_START: &str = "/sdej/amdaemon_aux.json/";

/// Sprite and aet containers are ordinary screen art named after the panel they draw, and one original set is
/// `sel_aimeinfo` (a project decision). For exactly these shapes, directly inside the two asset folders, READER does not
/// deny; every other token still does.
fn screen_art(low: &str) -> bool {
    let (name, prefix, table) = match (low.strip_prefix("/rom/aet/"), low.strip_prefix("/rom/sprite/")) {
        (Some(name), _) => (name, "aet_", false),
        (_, Some(name)) => (name, "spr_", true),
        _ => return false,
    };
    let Some(name) = name.strip_suffix('/').filter(|n| n.len() >= 10).and_then(|n| n.strip_prefix(prefix)) else { return false };
    let stem = name.strip_suffix(".farc").or_else(|| if table { name.strip_suffix("_table.bin") } else { None });
    stem.is_some_and(|s| !s.is_empty() && s.bytes().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'_')))
}
fn denied(low: &str, place: Place) -> bool {
    let start = match place {
        Place::DriveY => low == SERVICE_START,
        Place::State => low.strip_prefix("/drive_y").is_some_and(|rest| rest == SERVICE_START),
        _ => false,
    };
    !start
        && DENIED.iter().any(|&token| match (token, place) {
            /* a player called Jaime has a folder of that name: there the word must stand by itself */
            (READER, Place::Root) => low.match_indices(READER).any(|(at, _)| !low[..at].ends_with(char::is_alphabetic)),
            (READER, Place::Game | Place::State) => low.contains(READER) && !screen_art(low),
            _ => low.contains(token),
        })
}
/// Windows opens a device for these, whatever the folder and the extension.
fn device(name: &[u8]) -> bool {
    let stem = name.split(|&c| c == b'.').next().unwrap_or_default().to_ascii_lowercase();
    matches!(&stem[..], b"con" | b"prn" | b"aux" | b"nul" | [b'c', b'o', b'm', b'0'..=b'9'] | [b'l', b'p', b't', b'0'..=b'9'])
}
/// The names of a relative path with one '/' between them, or EACCES.
pub fn normal(input: &[u8], place: Place) -> Outcome<Vec<u8>> {
    if input.len() >= LIMIT || (cfg!(windows) && str::from_utf8(input).is_err()) {
        return Err(EINVAL);
    }
    let names: Vec<&[u8]> = input.split(|c| matches!(c, b'/' | b'\\')).filter(|n| !matches!(*n, b"" | b".")).collect();
    if names.iter().any(|n| n.ends_with(b".") || n.ends_with(b" ") || n.iter().any(|c| *c < 32 || b":*?<>\"|".contains(c)) || device(n)) {
        return Err(EACCES);
    }
    let out = names.join(&b'/');
    let low = String::from_utf8_lossy(&[b"/", &out[..], b"/"].concat()).to_ascii_lowercase();
    if denied(&low, place) { Err(EACCES) } else { Ok(out) }
}
/// What follows `root` in an absolute path of Windows form, whichever way its separators and letters are written.
pub fn below<'a>(path: &'a [u8], root: &[u8]) -> Option<&'a [u8]> {
    let same = |a: &u8, b: &u8| a.eq_ignore_ascii_case(b) || (matches!(a, b'/' | b'\\') && matches!(b, b'/' | b'\\'));
    let (start, rest) = path.split_at_checked(root.len())?;
    if !start.iter().zip(root).all(|(a, b)| same(a, b)) {
        return None;
    }
    match rest {
        [] => Some(rest),
        [b'/' | b'\\', rest @ ..] => Some(rest),
        _ => None,
    }
}

/// `_findfirst` masks for a host without them: '*' and '?', any case; "*.*" is every name.
#[cfg_attr(windows, allow(dead_code))]
pub fn matches_mask(mask: &[u8], name: &[u8]) -> bool {
    if mask == b"*.*" {
        return true;
    }
    let (mut m, mut n, mut again) = (0, 0, None);
    while n < name.len() {
        match mask.get(m) {
            Some(b'*') => {
                m += 1;
                again = Some((m, n));
            }
            Some(&c) if c == b'?' || c.eq_ignore_ascii_case(&name[n]) => (m, n) = (m + 1, n + 1),
            /* the last '*' takes one more letter */
            _ => match &mut again {
                Some((after, from)) => {
                    *from += 1;
                    (m, n) = (*after, *from);
                }
                None => return false,
            },
        }
    }
    mask[m..].iter().all(|&c| c == b'*')
}
/// Names in the order that finds them in any case.
#[cfg_attr(windows, allow(dead_code))]
pub fn sort_names(names: &mut [Vec<u8>]) {
    names.sort_by_cached_key(|n| n.to_ascii_lowercase());
}
/// The one name that differs by case only. Two of them: EACCES rather than a guess.
#[cfg_attr(windows, allow(dead_code))]
pub fn any_case<'a>(sorted: &'a [Vec<u8>], name: &[u8]) -> Outcome<&'a [u8]> {
    let folded = |n: &[u8]| n.to_ascii_lowercase();
    let wanted = folded(name);
    let from = sorted.partition_point(|n| folded(n) < wanted);
    match &sorted[from..] {
        [a, b, ..] if a.eq_ignore_ascii_case(name) && b.eq_ignore_ascii_case(name) => Err(EACCES),
        [a, ..] if a.eq_ignore_ascii_case(name) => Ok(a),
        _ => Err(ENOENT),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_players_name_does_not_hide_their_game() {
        for path in ["/Users/Jaime/Games", "/home/jaime/fgo", "/Users/J\u{e9}aime/x"] {
            assert!(normal(path.as_bytes(), Place::Root).is_ok(), "{path}");
        }
        for path in ["/games/aime", "/games/hw_aime/x", "/games/jaime/aime", "/games/am/x", "/keychip"] {
            assert_eq!(normal(path.as_bytes(), Place::Root), Err(EACCES), "{path}");
        }
        assert_eq!(normal(b"rom/jaime.bin", Place::Game), Err(EACCES));
    }
    #[test]
    fn masks() {
        for (mask, name, yes) in [
            ("*", "a.b", true), ("*.*", "none", true), ("*.bin", "A.BIN", true), ("*.bin", "a.bin.txt", false), ("a?c*", "abc", true), ("a?c", "ac", false),
            ("*a*b", "xxaxxbxb", true), ("*a*b", "xxaxxbx", false), ("", "", true), ("", "a", false), ("[a]", "a", false), ("[a]", "[A]", true),
        ] {
            assert_eq!(matches_mask(mask.as_bytes(), name.as_bytes()), yes, "{mask} {name}");
        }
    }
    #[test]
    fn names_in_any_case() {
        let mut names: Vec<Vec<u8>> = ["b.farc", "A.bin", "Twice", "tWICE", "_x", "Zed"].map(|n| n.as_bytes().to_vec()).into();
        sort_names(&mut names);
        for (name, found) in [("a.BIN", Ok("A.bin")), ("ZED", Ok("Zed")), ("_X", Ok("_x")), ("twice", Err(EACCES)), ("c", Err(ENOENT)), ("zz", Err(ENOENT))] {
            assert_eq!(any_case(&names, name.as_bytes()), found.map(str::as_bytes), "{name}");
        }
    }
}
