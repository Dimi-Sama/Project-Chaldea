//! fgo-profiles: the Master slots from the command line (the launcher uses the same store directly).
//!
//! `<root>` is the profiles directory, absolute or relative. Lines are tab separated and start with the slot id, so scripts
//! can read them. Exit codes: 0 done, 1 refused (the message says why), 2 usage, 3 the slot is in use by a running game.
//! Nothing here edits a Master: records are only copied whole and verified.
use fgo_launcher::core::masters::{State, busy, now, profiles, refusal};
use fgo_runtime_rs::{Status, profile_store::Info};
use ring::rand::{SecureRandom, SystemRandom};
use std::process::ExitCode;

const USAGE: &str = "usage: fgo-profiles <command> <root> ...
  list        <root>                         every slot, oldest first
  inspect     <root> <id>
  path        <root> <id>                    the slot directory (what FGO_PORTABLE_PROFILE_DIR takes)
  create      <root> [label]                 a new, empty slot; prints its id
  label       <root> <id> <label>            launcher-side label only
  backup      <root> <id> [tag]              prints the backup's name
  autobackup  <root> <id>                    a backup tagged \"auto\", only if the save changed since the newest one
  backups     <root> <id>
  restore     <root> <id> <backup>           the current save is backed up first
  restore-new <root> <id> <backup> [label]   a backup into a NEW slot (the way back from a damaged slot)
  import      <root> <session-dir> [label]   the Master of a developer session into a NEW slot";

struct Failure(u8, String);
type Outcome = Result<(), Failure>;

fn line(i: &Info) -> String {
    let state = match i.state() {
        State::Empty => "empty",
        State::Provisional => "unfinished",
        State::Registered => "registered",
        State::Damaged => "DAMAGED",
    };
    let mut line = format!("{}\t{state}\tname={}\tcards={}\tissued={}\tlabel={}\tcreated={}", i.id(), i.name(), i.cards(), i.issued(), i.label(), i.created());
    if i.in_use() {
        line += "\tin-use";
    }
    if i.recovered() != 0 {
        line += "\trecovered-from-older-generation";
    }
    if !i.problem().is_empty() {
        line += &format!("\tproblem={}", i.problem());
    }
    line
}

/// A slot id from fresh random numbers. Unavailable also means that there is nothing to copy: only an id that exists
/// already is worth another number.
fn with_new_id(exists: impl Fn(&str) -> bool, make: impl Fn(u64) -> Result<String, Status>) -> Result<String, Status> {
    for _ in 0..8 {
        let mut bytes = [0; 8];
        SystemRandom::new().fill(&mut bytes).map_err(|_| Status::Unavailable)?;
        let entropy = u64::from_le_bytes(bytes);
        match make(entropy) {
            Err(Status::Unavailable) if exists(&format!("m-{:012x}", entropy & 0xffff_ffff_ffff)) => {}
            other => return other,
        }
    }
    Err(Status::Unavailable)
}

fn run(args: &[&str]) -> Outcome {
    let [command, root, rest @ ..] = args else { return Err(Failure(2, USAGE.into())) };
    let slots = profiles(root).map_err(|e| Failure(2, e))?;
    let refused = |status| Failure(1, refusal(command, status));
    let free = |id: &str| busy(&slots, command, id).map_or(Ok(()), |text| Err(Failure(3, text)));
    let exists = |id: &str| slots.inspect(id).is_ok();
    let label = |at: usize| rest.get(at).copied().unwrap_or_default();
    match (*command, rest) {
        ("list", []) => slots.list().map_err(refused)?.iter().for_each(|i| println!("{}", line(i))),
        ("inspect", [id]) => {
            let info = slots.inspect(id).map_err(refused)?;
            println!("{}", line(&info));
            if info.state() == State::Damaged {
                return Err(Failure(1, String::new()));
            }
        }
        ("path", [id]) => println!("{}", slots.path(id).map_err(refused)?.display()),
        ("create", [] | [_]) => println!("{}", with_new_id(exists, |entropy| slots.create(label(0), entropy, now())).map_err(refused)?),
        ("label", [id, text]) => slots.set_label(id, text).map_err(refused)?,
        ("backup", [id] | [id, _]) => {
            free(id)?;
            println!("{}", slots.backup(id, label(1), now(), false).map_err(refused)?.unwrap_or_default());
        }
        ("autobackup", [id]) => match slots.backup(id, "auto", now(), true) {
            Ok(name) => println!("{}", name.as_deref().unwrap_or("unchanged")),
            Err(status) => {
                free(id)?;
                if status != Status::Unavailable || !slots.inspect(id).is_ok_and(|i| i.state() == State::Empty) {
                    return Err(refused(status));
                }
                println!("empty");
            }
        },
        ("backups", [id]) => slots.backups(id).map_err(refused)?.iter().for_each(|name| println!("{name}")),
        ("restore", [id, backup]) => {
            free(id)?;
            let mut safety = String::new();
            let done = slots.restore(id, backup, now(), &mut safety);
            if !safety.is_empty() {
                println!("previous save kept as backup {safety}");
            }
            done.map_err(refused)?;
            println!("restored {id} from {backup}");
        }
        ("restore-new", [id, backup] | [id, backup, _]) => {
            println!("{}", with_new_id(exists, |entropy| slots.restore_new(id, backup, label(2), entropy, now())).map_err(refused)?);
        }
        ("import", [session] | [session, _]) => {
            let state = std::path::absolute(session).ok().and_then(|p| p.join("state").into_os_string().into_string().ok()).ok_or_else(|| Failure(2, "bad session directory".into()))?;
            let made = with_new_id(exists, |entropy| slots.import(&state, label(1), entropy, now()));
            println!("{}", made.map_err(|e| if e == Status::Unavailable { Failure(1, format!("import: \"{session}\" holds no registered Master (nothing was created)")) } else { refused(e) })?);
        }
        _ => return Err(Failure(2, USAGE.into())),
    }
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned()).collect();
    match run(&args.iter().map(String::as_str).collect::<Vec<_>>()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(Failure(code, text)) => {
            if !text.is_empty() {
                eprintln!("{text}");
            }
            ExitCode::from(code)
        }
    }
}
