//! The cabinet's ordinary network set-up (contract: `src/runtime/network_state.h`): offline, or one address on the
//! in-process segment. Never a statement about the Internet, ALL.Net or an account.
use crate::Status;
use std::ffi::c_char;

const VERSION: u32 = 2;
const OFFLINE: u32 = 0;
const VIRTUAL_CONFIGURED: u32 = 1;
const ROUTE_BYTES: usize = 64;

/// `fgo_network_state_desc`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Desc {
    pub version: u32,
    pub mode: u32,
    pub local_title_route: *const c_char,
    pub lan_address: [u8; 4],
    pub lan_prefix_bits: u32,
}
impl Desc {
    pub const OFFLINE: Self = Self { version: VERSION, mode: OFFLINE, local_title_route: std::ptr::null(), lan_address: [0; 4], lan_prefix_bits: 0 };
}

/// `fgo_network_state`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Network {
    pub(crate) version: u32,
    pub(crate) mode: u32,
    pub(crate) configuration_ready: u32,
    pub(crate) lan_available: u32,
    pub(crate) wan_available: u32,
    pub(crate) local_title_route: [u8; ROUTE_BYTES],
    pub(crate) lan_address: [u8; 4],
    pub(crate) lan_mask: [u8; 4],
    pub(crate) lan_gateway: [u8; 4],
    pub(crate) lan_primary_dns: [u8; 4],
    pub(crate) lan_secondary_dns: [u8; 4],
    pub(crate) lan_prefix_bits: u32,
    pub(crate) lan_dhcp: u32,
}
impl Network {
    /// `route` without its NUL.
    pub fn configure(d: &Desc, route: &[u8]) -> Result<Self, Status> {
        if d.version != VERSION || d.mode > VIRTUAL_CONFIGURED || route.len() >= ROUTE_BYTES {
            return Err(Status::Invalid);
        }
        if !route.iter().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'.' | b'_' | b'-')) {
            return Err(Status::Invalid);
        }
        let mut n = Self {
            version: VERSION,
            mode: d.mode,
            configuration_ready: 1, /* a valid local set-up, not the result of a network test */
            lan_available: 0,
            wan_available: 0,
            local_title_route: [0; ROUTE_BYTES],
            lan_address: [0; 4],
            lan_mask: [0; 4],
            lan_gateway: [0; 4],
            lan_primary_dns: [0; 4],
            lan_secondary_dns: [0; 4],
            lan_prefix_bits: 0,
            lan_dhcp: 0,
        };
        n.local_title_route[..route.len()].copy_from_slice(route);
        if d.lan_prefix_bits != 0 || d.lan_address != [0; 4] {
            if d.mode != VIRTUAL_CONFIGURED || !lan_valid(d.lan_address, d.lan_prefix_bits) {
                return Err(Status::Invalid);
            }
            n.lan_address = d.lan_address;
            n.lan_prefix_bits = d.lan_prefix_bits;
            n.lan_mask = (u32::MAX << (32 - d.lan_prefix_bits)).to_be_bytes();
            n.lan_available = 1; /* the in-process segment */
        }
        Ok(n)
    }
    fn usable(&self) -> bool {
        self.version == VERSION && self.configuration_ready != 0
    }
    /// Whether the creation of this socket is answered here: IPv4 on an offline cabinet, with "the network is down".
    fn offline(&self, family: i32, kind: i32, protocol: i32, expected: i32, protocols: &[i32]) -> Result<(u64, i32), Status> {
        const NETWORK_DOWN: i32 = 10050;
        if !self.usable() {
            return Err(Status::Invalid);
        }
        if self.mode != OFFLINE || family != 2 || kind != expected || !protocols.contains(&protocol) {
            return Err(Status::Unavailable);
        }
        Ok((u64::MAX, NETWORK_DOWN))
    }
}
/// A host address of a private range (10/8, 172.16/12, 192.168/16) with a prefix that leaves a host part.
fn lan_valid(a: [u8; 4], prefix: u32) -> bool {
    if !(8..=30).contains(&prefix) || !matches!(a, [10, ..] | [172, 16..=31, ..] | [192, 168, ..]) {
        return false;
    }
    let host = !(u32::MAX << (32 - prefix));
    let own = u32::from_be_bytes(a) & host;
    own != 0 && own != host
}
/// "a.b.c.d/n" in plain decimal, one spelling per value.
fn parse_lan(text: &[u8]) -> Option<([u8; 4], u32)> {
    let (address, prefix) = str::from_utf8(text).ok()?.split_once('/')?;
    let number = |t: &str| {
        let plain = matches!(t.len(), 1..=3) && t.bytes().all(|c| c.is_ascii_digit()) && (t.len() == 1 || !t.starts_with('0'));
        plain.then(|| t.parse::<u32>().ok()).flatten()
    };
    let parts = address.split('.').map(|t| number(t).and_then(|n| u8::try_from(n).ok())).collect::<Option<Vec<u8>>>()?;
    Some((parts.try_into().ok()?, number(prefix).filter(|&n| n <= 32)?))
}

pub(crate) mod ffi {
    use super::*;
    use std::ffi::CStr;

    /// # Safety
    /// Every function here: pointers are null or valid, texts end with a NUL.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_network_state_configure(desc: *const Desc, out: *mut Network) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(desc), false) = (desc.as_ref(), out.is_null()) else { return Status::Invalid };
            configure(desc).map(|n| out.write(n)).into()
        }
    }
    /// # Safety
    /// The route of `desc` is null or a C string.
    pub unsafe fn configure(desc: &Desc) -> Result<Network, Status> {
        // SAFETY: the caller's promise.
        let route = unsafe { (!desc.local_title_route.is_null()).then(|| CStr::from_ptr(desc.local_title_route).to_bytes()) };
        Network::configure(desc, route.unwrap_or_default())
    }
    /// # Safety
    /// See `fgo_network_state_configure`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_network_state_parse_lan(text: *const c_char, address: *mut [u8; 4], prefix: *mut u32) -> Status {
        if text.is_null() || address.is_null() || prefix.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let Some((a, bits)) = parse_lan(CStr::from_ptr(text).to_bytes()) else { return Status::Invalid };
            address.write(a);
            prefix.write(bits);
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_network_state_configure`; the route lives as long as `n`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_network_state_route(n: *const Network, out: *mut *const c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match n.as_ref().filter(|n| !out.is_null() && n.usable()) {
                None => Status::Invalid,
                Some(n) if n.local_title_route[0] == 0 => Status::Unavailable,
                Some(n) => {
                    out.write(n.local_title_route.as_ptr().cast());
                    Status::Ok
                }
            }
        }
    }
    unsafe fn give(found: Option<Result<(u64, i32), Status>>, value: *mut u64, error: *mut i32) -> Status {
        match found {
            Some(answer) if !value.is_null() && !error.is_null() => answer
                .map(|(v, e)| {
                    // SAFETY: the promise of the two functions below.
                    unsafe {
                        value.write(v);
                        error.write(e);
                    }
                })
                .into(),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_network_state_configure`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_network_state_offline_datagram(
        n: *const Network,
        family: i32,
        kind: i32,
        protocol: i32,
        value: *mut u64,
        error: *mut i32,
    ) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(n.as_ref().map(|n| n.offline(family, kind, protocol, 2, &[0])), value, error) }
    }
    /// # Safety
    /// See `fgo_network_state_configure`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_network_state_offline_stream(
        n: *const Network,
        family: i32,
        kind: i32,
        protocol: i32,
        value: *mut u64,
        error: *mut i32,
    ) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(n.as_ref().map(|n| n.offline(family, kind, protocol, 1, &[0, 6])), value, error) }
    }
}
pub use ffi::configure;
