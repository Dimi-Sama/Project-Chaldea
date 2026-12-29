//! Downloads: one HTTP client, files that continue where they stopped, and their checks.
use ring::digest;
use std::{
    fs::{File, OpenOptions},
    io::{self, Read, Seek, SeekFrom, Write},
    path::Path,
    time::Duration,
};

pub(super) fn agent() -> ureq::Agent {
    /* an error only means it was set before */
    #[allow(deprecated)] /* ring builds with the plain C compilers this project already uses */
    let _ = rustls::crypto::ring::default_provider().install_default();
    ureq::Agent::config_builder()
        .user_agent("fgo-launcher")
        .timeout_connect(Some(Duration::from_secs(20)))
        .timeout_recv_response(Some(Duration::from_secs(30)))
        .build()
        .into()
}
pub(super) fn bad(text: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, text.into())
}
pub(super) fn net(e: ureq::Error) -> io::Error {
    match e {
        ureq::Error::Io(e) => e,
        e => io::Error::other(e.to_string()),
    }
}
pub(super) fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}
/// SHA-256.
pub(super) fn hash(mut from: impl Read) -> io::Result<String> {
    let (mut sum, mut buffer) = (digest::Context::new(&digest::SHA256), vec![0u8; 1 << 20]);
    loop {
        match from.read(&mut buffer)? {
            0 => return Ok(hex(sum.finish().as_ref())),
            n => sum.update(&buffer[..n]),
        }
    }
}

/// `size` bytes of `url` in `part`, continuing an interrupted download. `tell` gets the bytes that are here.
pub(super) fn fetch(agent: &ureq::Agent, url: &str, size: u64, part: &Path, tell: &dyn Fn(u64)) -> io::Result<File> {
    let mut file = OpenOptions::new().read(true).write(true).create(true).truncate(false).open(part)?;
    let mut have = file.metadata()?.len();
    if have > size {
        file.set_len(0)?;
        have = 0;
    }
    if have < size {
        let answer = agent.get(url).header("Range", format!("bytes={have}-")).call().map_err(net)?;
        if answer.status() != 206 {
            file.set_len(0)?;
            have = 0;
        }
        file.seek(SeekFrom::Start(have))?;
        /* never more than was announced */
        let (mut body, mut buffer, mut told) = (answer.into_body().into_reader().take(size - have + 1), vec![0u8; 1 << 18], u64::MAX);
        loop {
            if told == u64::MAX || have - told >= 4 << 20 {
                tell(have);
                told = have;
            }
            let n = body.read(&mut buffer)?;
            if n == 0 {
                break;
            }
            file.write_all(&buffer[..n])?;
            have += n as u64;
        }
        file.sync_all()?;
    }
    if have == size { Ok(file) } else { Err(io::Error::new(io::ErrorKind::UnexpectedEof, "the download stopped early; it continues at the next check")) }
}
