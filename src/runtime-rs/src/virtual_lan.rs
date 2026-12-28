//! An IPv4 segment inside this process (contract: `src/runtime/virtual_lan.h`). No host socket, name lookup or file is
//! used and nothing leaves the process: bytes only move between endpoints of the same `Lan`.
use crate::Status;
use std::{
    collections::VecDeque,
    ffi::c_void,
    sync::{Condvar, Mutex, MutexGuard, PoisonError},
    time::{Duration, Instant},
};

const NODES: usize = 8;
const SOCKETS: usize = 128;
const BACKLOG: i32 = 256;
const DATAGRAM_BYTES: usize = 65507;
const DATAGRAM_QUEUE: usize = 64;
const BUFFER_DEFAULT: u32 = 65536;
const BUFFER_LIMIT: u32 = 1 << 20;
const EPHEMERAL_FIRST: u16 = 49152;
const TRACE_BYTES: usize = 32;
pub(crate) const INVALID_SOCKET: u64 = u64::MAX;
/// `FGO_VLAN_WAIT_FOREVER`.
pub(crate) const WAIT_FOREVER: u64 = u64::MAX;

const STREAM: u32 = 1;
const DATAGRAM: u32 = 2;
const LEVEL_SOCKET: i32 = 0xffff;
const KEEPALIVE: i32 = 0x8;
const BROADCAST: i32 = 0x20;
const SEND_BUFFER: i32 = 0x1001;
const RECEIVE_BUFFER: i32 = 0x1002;

/// Winsock's error numbers.
mod e {
    pub const INTR: i32 = 10004;
    pub const ACCES: i32 = 10013;
    pub const INVAL: i32 = 10022;
    pub const MFILE: i32 = 10024;
    pub const WOULDBLOCK: i32 = 10035;
    pub const NOTSOCK: i32 = 10038;
    pub const MSGSIZE: i32 = 10040;
    pub const NOPROTOOPT: i32 = 10042;
    pub const PROTONOSUPPORT: i32 = 10043;
    pub const SOCKTNOSUPPORT: i32 = 10044;
    pub const OPNOTSUPP: i32 = 10045;
    pub const AFNOSUPPORT: i32 = 10047;
    pub const ADDRINUSE: i32 = 10048;
    pub const ADDRNOTAVAIL: i32 = 10049;
    pub const NETUNREACH: i32 = 10051;
    pub const CONNRESET: i32 = 10054;
    pub const ISCONN: i32 = 10056;
    pub const NOTCONN: i32 = 10057;
    pub const SHUTDOWN: i32 = 10058;
    pub const CONNREFUSED: i32 = 10061;
    pub const HOSTUNREACH: i32 = 10065;
}
pub(crate) type Answer<T> = Result<T, i32>;

type Address = [u8; 4];
/// `fgo_vlan_endpoint`: address bytes in address order, port in host order.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Endpoint {
    pub address: Address,
    pub port: u16,
}

/// `fgo_vlan_event`: what moved, with the first bytes of a payload.
#[repr(C)]
#[derive(Clone, Default)]
pub struct Event {
    kind: u32,
    node: u32,
    socket_type: u32,
    zero: u32,
    socket: u64,
    other: u64,
    local: Endpoint,
    remote: Endpoint,
    result: i32,
    error: i32,
    bytes: u32,
    data_bytes: u32,
    data: [u8; TRACE_BYTES],
    zero_end: u32,
}
#[derive(Clone, Copy)]
enum Kind {
    Socket = 1,
    Bind,
    Listen,
    Connect,
    Accept,
    Send,
    Receive,
    DatagramSent,
    DatagramDelivered,
    DatagramDropped,
    DatagramReceived,
    Shutdown,
    Close,
    Option,
}

/// `fgo_virtual_lan_desc`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Desc {
    version: u32,
    network: Address,
    prefix_bits: u32,
    trace: Option<unsafe extern "C" fn(*mut c_void, *const Event)>,
    trace_user: *mut c_void,
}

/// `fgo_virtual_lan_stats`.
#[repr(C)]
#[derive(Clone, Default)]
pub struct Stats {
    nodes: u32,
    sockets_live: u32,
    sockets_peak: u32,
    zero: u32,
    sockets_created: u64,
    sockets_closed: u64,
    sockets_failed: u64,
    datagrams_sent: u64,
    datagrams_delivered: u64,
    datagrams_broadcast: u64,
    datagrams_unclaimed: u64,
    datagrams_overflowed: u64,
    datagrams_received: u64,
    datagram_bytes_delivered: u64,
    streams_listening: u64,
    streams_connected: u64,
    streams_refused: u64,
    streams_accepted: u64,
    stream_bytes_sent: u64,
    stream_bytes_received: u64,
    waits: u64,
    waits_timed_out: u64,
    waits_interrupted: u64,
    polls: u64,
}

struct Datagram {
    data: Vec<u8>,
    from: Endpoint,
}
#[derive(Default)]
struct Socket {
    handle: u64,
    node: usize,
    kind: u32,
    bound: bool,
    any_address: bool,
    listening: bool,
    connected: bool,
    accepted: bool,
    nonblocking: bool,
    broadcast: bool,
    keepalive: bool,
    send_buffer: u32,
    receive_buffer: u32,
    peer_finished: bool,
    reset: bool,
    send_shut: bool,
    receive_shut: bool,
    local: Endpoint,
    remote: Endpoint,
    /// The place of the connected peer, while it exists.
    peer: Option<usize>,
    /// The listener whose queue still holds this connection.
    listener: Option<usize>,
    stream: VecDeque<u8>,
    queue: VecDeque<Datagram>,
    queue_bytes: usize,
    pending: VecDeque<usize>,
    backlog: usize,
}
impl Socket {
    fn readable(&self) -> bool {
        if self.kind == DATAGRAM {
            !self.queue.is_empty()
        } else if self.listening {
            !self.pending.is_empty()
        } else {
            self.connected && (!self.stream.is_empty() || self.peer_finished || self.reset)
        }
    }
    /// A socket bound to one address reaches only what that interface reaches.
    fn source_fits(&self, route: Route) -> bool {
        !self.bound || self.any_address || (self.local.address[0] == 127) == (route == Route::Loopback)
    }
    /// Bytes a sender can still give it.
    fn room(&self) -> usize {
        (self.receive_buffer as usize).saturating_sub(self.stream.len())
    }
}

/// Where an address leads from a node.
#[derive(Clone, Copy, PartialEq)]
enum Route {
    Unreachable,
    NoAddress,
    Loopback,
    Node,
    Broadcast,
    NoHost,
}
const ANY: Address = [0; 4];

struct State {
    desc: Desc,
    network: u32,
    mask: u32,
    nodes: Vec<(Address, u16)>,
    sockets: Vec<Option<Socket>>,
    next_handle: u64,
    interrupted: bool,
    stats: Stats,
}
// SAFETY: the trace callback and its argument are used under the lock only (virtual_lan.h).
unsafe impl Send for State {}

/// Beside the socket itself, what an event names.
#[derive(Default)]
struct Note<'a> {
    other: u64,
    remote: Option<Endpoint>,
    result: i32,
    error: i32,
    data: &'a [u8],
    /// When it is not the length of `data`.
    bytes: Option<u32>,
}
impl Note<'_> {
    fn code(code: Answer<()>) -> Self {
        Self { result: if code.is_err() { -1 } else { 0 }, error: code.err().unwrap_or(0), ..Self::default() }
    }
}

impl State {
    fn find(&self, handle: u64) -> Answer<usize> {
        self.sockets.iter().position(|s| s.as_ref().is_some_and(|s| s.handle == handle)).ok_or(e::NOTSOCK)
    }
    fn at(&mut self, i: usize) -> &mut Socket {
        self.sockets[i].as_mut().expect("a place found under the same lock")
    }
    fn live(&self) -> impl Iterator<Item = (usize, &Socket)> {
        self.sockets.iter().enumerate().filter_map(|(i, s)| Some((i, s.as_ref()?)))
    }
    fn trace(&mut self, kind: Kind, i: usize, note: Note) {
        let Some(callback) = self.desc.trace else { return };
        let user = self.desc.trace_user;
        let s = self.at(i);
        let mut event = Event {
            kind: kind as u32,
            node: s.node as u32,
            socket_type: s.kind,
            socket: s.handle,
            other: note.other,
            local: s.local,
            remote: note.remote.unwrap_or(s.remote),
            result: note.result,
            error: note.error,
            bytes: note.bytes.unwrap_or(note.data.len() as u32),
            ..Event::default()
        };
        let n = note.data.len().min(TRACE_BYTES);
        event.data[..n].copy_from_slice(&note.data[..n]);
        event.data_bytes = n as u32;
        // SAFETY: the callback and argument the owner gave; the event lives for the call.
        unsafe { callback(user, &event) }
    }

    /// The node and the source address on the way to `to`.
    fn route(&self, from: usize, to: Address) -> (Route, usize, Address) {
        let own = self.nodes[from].0;
        let value = u32::from_be_bytes(to);
        if to == ANY {
            (Route::NoAddress, from, own)
        } else if to[0] == 127 {
            (Route::Loopback, from, [127, 0, 0, 1])
        } else if value == u32::MAX || value == self.network | !self.mask {
            (Route::Broadcast, from, own)
        } else if let Some(node) = self.nodes.iter().position(|n| n.0 == to) {
            (Route::Node, node, own)
        } else {
            (if value & self.mask == self.network { Route::NoHost } else { Route::Unreachable }, from, own)
        }
    }
    fn port_taken(&self, node: usize, kind: u32, address: Address, port: u16) -> bool {
        self.live().any(|(_, o)| {
            o.node == node
                && o.kind == kind
                && o.bound
                && !o.accepted
                && o.local.port == port
                && (address == ANY || o.any_address || o.local.address == address)
        })
    }
    fn free_port(&mut self, node: usize, kind: u32) -> Answer<u16> {
        for _ in EPHEMERAL_FIRST..=u16::MAX {
            let port = self.nodes[node].1;
            self.nodes[node].1 = port.checked_add(1).unwrap_or(EPHEMERAL_FIRST);
            if !self.port_taken(node, kind, ANY, port) {
                return Ok(port);
            }
        }
        Err(e::ADDRINUSE)
    }
    /// A port of its own for a socket that sends or connects before it was bound.
    fn bind_any(&mut self, i: usize) -> Answer<()> {
        let (node, kind, bound) = (self.at(i).node, self.at(i).kind, self.at(i).bound);
        if !bound {
            let port = self.free_port(node, kind)?;
            let s = self.at(i);
            (s.local, s.any_address, s.bound) = (Endpoint { address: ANY, port }, true, true);
        }
        Ok(())
    }
    fn take(&mut self, node: usize, kind: u32) -> Option<usize> {
        let Some(i) = self.sockets.iter().position(Option::is_none) else {
            self.stats.sockets_failed += 1;
            return None;
        };
        let handle = self.next_handle;
        self.next_handle += 4;
        self.sockets[i] = Some(Socket { handle, node, kind, send_buffer: BUFFER_DEFAULT, receive_buffer: BUFFER_DEFAULT, ..Socket::default() });
        self.stats.sockets_created += 1;
        self.stats.sockets_live += 1;
        self.stats.sockets_peak = self.stats.sockets_peak.max(self.stats.sockets_live);
        Some(i)
    }
    fn free(&mut self, i: usize) {
        self.sockets[i] = None;
        self.stats.sockets_closed += 1;
        self.stats.sockets_live -= 1;
    }
    /// The other end learns that this one is gone; `abort`: bytes it sent were never read.
    fn drop_peer(&mut self, i: usize, abort: bool) {
        if let Some(peer) = self.at(i).peer.take() {
            let p = self.at(peer);
            (p.peer, p.peer_finished) = (None, true);
            p.reset |= abort;
        }
    }
    fn release(&mut self, i: usize) {
        for waiting in std::mem::take(&mut self.at(i).pending) {
            self.drop_peer(waiting, true); /* nobody accepted them: their clients see a reset */
            self.free(waiting);
        }
        if let Some(listener) = self.at(i).listener {
            self.at(listener).pending.retain(|&p| p != i);
        }
        let unread = !self.at(i).stream.is_empty();
        self.drop_peer(i, unread);
        self.free(i);
    }

    fn bind(&mut self, i: usize, local: Endpoint) -> Answer<()> {
        let (node, kind, bound) = (self.at(i).node, self.at(i).kind, self.at(i).bound);
        if bound {
            return Err(e::INVAL);
        }
        if local.address != ANY && local.address[0] != 127 && local.address != self.nodes[node].0 {
            return Err(e::ADDRNOTAVAIL);
        }
        let port = if local.port == 0 { self.free_port(node, kind)? } else { local.port };
        if local.port != 0 && self.port_taken(node, kind, local.address, port) {
            return Err(e::ADDRINUSE);
        }
        let s = self.at(i);
        (s.local, s.any_address, s.bound) = (Endpoint { port, ..local }, local.address == ANY, true);
        Ok(())
    }
    fn listen(&mut self, i: usize, backlog: i32) -> Answer<()> {
        let s = self.at(i);
        if s.kind != STREAM {
            return Err(e::OPNOTSUPP);
        }
        if !s.bound {
            return Err(e::INVAL);
        }
        if s.connected {
            return Err(e::ISCONN);
        }
        let first = !s.listening;
        (s.listening, s.backlog) = (true, backlog.clamp(1, BACKLOG) as usize);
        self.stats.streams_listening += u64::from(first);
        Ok(())
    }
    /// The new socket at the listener's end.
    fn connect(&mut self, i: usize, remote: Endpoint) -> Answer<usize> {
        let s = self.at(i);
        if s.kind != STREAM {
            return Err(e::OPNOTSUPP);
        }
        if s.listening {
            return Err(e::INVAL);
        }
        if s.connected {
            return Err(e::ISCONN);
        }
        let node = s.node;
        let (route, to, source) = self.route(node, remote.address);
        if matches!(route, Route::NoAddress | Route::Broadcast) || remote.port == 0 {
            return Err(e::ADDRNOTAVAIL);
        }
        if route == Route::Unreachable || !self.at(i).source_fits(route) {
            return Err(e::NETUNREACH);
        }
        if route == Route::NoHost {
            return Err(e::HOSTUNREACH);
        }
        let hears =
            |o: &Socket| o.node == to && o.kind == STREAM && o.listening && o.local.port == remote.port && (o.any_address || o.local.address == remote.address);
        let listener = self.live().find(|(_, o)| hears(o)).filter(|(_, o)| o.pending.len() < o.backlog).map(|(place, _)| place).ok_or(e::CONNREFUSED)?;
        self.bind_any(i)?;
        let new = self.take(to, STREAM).ok_or(e::CONNREFUSED)?;
        let s = self.at(i);
        if s.any_address {
            s.local.address = source; /* the interface the route uses */
        }
        (s.connected, s.remote, s.peer) = (true, remote, Some(new));
        let client = s.local;
        let l = self.at(listener);
        l.pending.push_back(new);
        let (send_buffer, receive_buffer, keepalive) = (l.send_buffer, l.receive_buffer, l.keepalive);
        let a = self.at(new);
        (a.bound, a.accepted, a.connected, a.local, a.remote) = (true, true, true, remote, client);
        (a.send_buffer, a.receive_buffer, a.keepalive) = (send_buffer, receive_buffer, keepalive);
        (a.peer, a.listener) = (Some(i), Some(listener));
        self.stats.streams_connected += 1;
        Ok(new)
    }
    /// Gives a datagram to every endpoint it reaches; whether one took it.
    fn send_to(&mut self, i: usize, data: &[u8], remote: Endpoint) -> Answer<bool> {
        let s = self.at(i);
        if s.kind != DATAGRAM {
            return Err(e::OPNOTSUPP);
        }
        if data.len() > DATAGRAM_BYTES {
            return Err(e::MSGSIZE);
        }
        if s.send_shut {
            return Err(e::SHUTDOWN);
        }
        let node = s.node;
        let (route, to, source) = self.route(node, remote.address);
        if route == Route::NoAddress || remote.port == 0 {
            return Err(e::ADDRNOTAVAIL);
        }
        if route == Route::Unreachable || !self.at(i).source_fits(route) {
            return Err(e::NETUNREACH);
        }
        if route == Route::Broadcast && !self.at(i).broadcast {
            return Err(e::ACCES);
        }
        self.bind_any(i)?;
        let s = self.at(i);
        let from = Endpoint { address: if s.any_address { source } else { s.local.address }, port: s.local.port };
        self.stats.datagrams_sent += 1;
        self.stats.datagrams_broadcast += u64::from(route == Route::Broadcast);
        let about = |other| Note { other, remote: Some(remote), result: data.len() as i32, ..Note::default() };
        self.trace(Kind::DatagramSent, i, Note { data, ..about(0) });
        let mut delivered = false;
        for k in 0..SOCKETS {
            let Some(r) = &self.sockets[k] else { continue };
            if route == Route::NoHost
                || r.kind != DATAGRAM
                || !r.bound
                || r.receive_shut
                || r.local.port != remote.port
                || (route != Route::Broadcast && r.node != to)
            {
                continue;
            }
            /* bound to one address: what was sent to it, or, on a broadcast, to its node's interface on the segment */
            let reached = if route == Route::Broadcast { self.nodes[r.node].0 } else { remote.address };
            if !r.any_address && r.local.address != reached {
                continue;
            }
            let (handle, full) = (r.handle, r.queue.len() == DATAGRAM_QUEUE || r.queue_bytes + data.len() > r.receive_buffer as usize);
            if full {
                self.stats.datagrams_overflowed += 1;
                self.trace(Kind::DatagramDropped, i, about(handle));
                continue;
            }
            let r = self.at(k);
            r.queue.push_back(Datagram { data: data.to_vec(), from });
            r.queue_bytes += data.len();
            delivered = true;
            self.stats.datagrams_delivered += 1;
            self.stats.datagram_bytes_delivered += data.len() as u64;
            self.trace(Kind::DatagramDelivered, i, about(handle));
        }
        if !delivered {
            self.stats.datagrams_unclaimed += 1;
            self.trace(Kind::DatagramDropped, i, about(0));
        }
        Ok(delivered)
    }
    /// The next datagram, if one waits. The rest of one longer than `out` is lost.
    fn take_datagram(&mut self, i: usize, out: &mut [u8]) -> Option<(Answer<usize>, Endpoint)> {
        let s = self.at(i);
        let d = s.queue.pop_front()?;
        s.queue_bytes -= d.data.len();
        let n = d.data.len().min(out.len());
        out[..n].copy_from_slice(&d.data[..n]);
        let result = if d.data.len() > out.len() { Err(e::MSGSIZE) } else { Ok(n) };
        self.trace(
            Kind::DatagramReceived,
            i,
            Note { remote: Some(d.from), result: result.map_or(-1, |n| n as i32), error: result.err().unwrap_or(0), data: &d.data, ..Note::default() },
        );
        self.stats.datagrams_received += 1;
        Some((result, d.from))
    }
    fn writable(&self, s: &Socket) -> bool {
        match s.peer {
            _ if s.kind == DATAGRAM => true,
            _ if !s.connected || s.send_shut => false,
            None => true, /* a send fails at once: it does not wait */
            Some(p) => self.sockets[p].as_ref().is_none_or(|p| p.receive_shut || p.room() != 0),
        }
    }
    fn option_set(&mut self, i: usize, level: i32, option: i32, value: u32) -> Answer<()> {
        let s = self.at(i);
        match (level, option, s.kind) {
            (LEVEL_SOCKET, KEEPALIVE, STREAM) => s.keepalive = value != 0,
            (LEVEL_SOCKET, BROADCAST, DATAGRAM) => s.broadcast = value != 0,
            (LEVEL_SOCKET, SEND_BUFFER, _) if value <= BUFFER_LIMIT => s.send_buffer = value,
            (LEVEL_SOCKET, RECEIVE_BUFFER, _) if (1..=BUFFER_LIMIT).contains(&value) => s.receive_buffer = value,
            (LEVEL_SOCKET, SEND_BUFFER | RECEIVE_BUFFER, _) => return Err(e::INVAL),
            _ => return Err(e::NOPROTOOPT),
        }
        Ok(())
    }
    fn shutdown(&mut self, i: usize, how: i32) -> Answer<()> {
        const RECEIVE: i32 = 0;
        const SEND: i32 = 1;
        const BOTH: i32 = 2;
        let s = self.at(i);
        if !(RECEIVE..=BOTH).contains(&how) {
            return Err(e::INVAL);
        }
        if s.kind == STREAM && !s.connected {
            return Err(e::NOTCONN);
        }
        if how != SEND {
            s.receive_shut = true;
            s.stream.clear();
            s.queue.clear();
            s.queue_bytes = 0;
        }
        if how != RECEIVE {
            s.send_shut = true;
            if let Some(peer) = s.peer {
                self.at(peer).peer_finished = true;
            }
        }
        Ok(())
    }
}

/// How long a call may wait.
#[derive(Clone, Copy)]
enum Until {
    Forever,
    Time(Instant),
}
/// How a wait ended: something changed, or not in time. An interrupt is an error.
#[derive(PartialEq)]
enum Woken {
    Look,
    Late,
}

/// `fgo_virtual_lan`.
pub struct Lan {
    state: Mutex<State>,
    changed: Condvar,
}
impl Lan {
    fn new(desc: Desc) -> Result<Self, Status> {
        if desc.version != 1 || !(8..=30).contains(&desc.prefix_bits) {
            return Err(Status::Invalid);
        }
        let (mask, network) = (u32::MAX << (32 - desc.prefix_bits), u32::from_be_bytes(desc.network));
        if network & !mask != 0 || matches!(desc.network[0], 0 | 127 | 224..) {
            return Err(Status::Invalid);
        }
        let sockets = (0..SOCKETS).map(|_| None).collect();
        let state = State { desc, network, mask, nodes: Vec::new(), sockets, next_handle: 0x100, interrupted: false, stats: Stats::default() };
        Ok(Self { state: Mutex::new(state), changed: Condvar::new() })
    }
    fn lock(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }
    fn node_add(&self, address: Address) -> Result<u32, Status> {
        let mut l = self.lock();
        let (value, host) = (u32::from_be_bytes(address), u32::from_be_bytes(address) & !l.mask);
        if value & l.mask != l.network || host == 0 || host == !l.mask || l.nodes.iter().any(|n| n.0 == address) {
            return Err(Status::Invalid);
        }
        if l.nodes.len() == NODES {
            return Err(Status::Unavailable);
        }
        l.nodes.push((address, EPHEMERAL_FIRST));
        l.stats.nodes = l.nodes.len() as u32;
        Ok(l.stats.nodes - 1)
    }
    fn interrupt(&self) {
        self.lock().interrupted = true;
        self.changed.notify_all();
    }

    /// Lets others work until something changes. `waited` counts a call's first wait only.
    fn wait<'a>(&'a self, mut l: MutexGuard<'a, State>, until: Until, waited: &mut bool) -> Answer<(MutexGuard<'a, State>, Woken)> {
        if !l.interrupted {
            if !std::mem::replace(waited, true) {
                l.stats.waits += 1;
            }
            l = match until {
                Until::Forever => self.changed.wait(l).unwrap_or_else(PoisonError::into_inner),
                Until::Time(end) => {
                    let left = end.saturating_duration_since(Instant::now());
                    if left.is_zero() {
                        l.stats.waits_timed_out += 1;
                        return Ok((l, Woken::Late));
                    }
                    self.changed.wait_timeout(l, left).unwrap_or_else(PoisonError::into_inner).0
                }
            };
        }
        if l.interrupted {
            l.stats.waits_interrupted += 1;
            return Err(e::INTR);
        }
        Ok((l, Woken::Look))
    }
    /// Calls `step` until it has an answer; None: it would have to wait.
    fn until_ready<T>(&self, socket: u64, mut step: impl FnMut(&mut State, usize) -> Answer<Option<T>>) -> Answer<T> {
        let (mut l, mut waited) = (self.lock(), false);
        loop {
            /* closed while this call waited */
            let i = l.find(socket).map_err(|error| if waited { e::INTR } else { error })?;
            if let Some(answer) = step(&mut l, i)? {
                return Ok(answer);
            }
            if l.at(i).nonblocking {
                return Err(e::WOULDBLOCK);
            }
            l = self.wait(l, Until::Forever, &mut waited)?.0;
        }
    }
    /// One change of a socket, seen by every waiting call when it succeeded.
    fn change<T>(&self, socket: u64, change: impl FnOnce(&mut State, usize) -> Answer<T>) -> Answer<T> {
        let mut l = self.lock();
        let i = l.find(socket)?;
        let answer = change(&mut l, i);
        if answer.is_ok() {
            self.changed.notify_all();
        }
        answer
    }

    fn socket(&self, node: u32, family: i32, kind: i32, protocol: i32) -> Answer<u64> {
        let mut l = self.lock();
        let node = node as usize;
        if node >= l.nodes.len() {
            return Err(e::INVAL);
        }
        if family != 2 {
            return Err(e::AFNOSUPPORT);
        }
        let own = match kind as u32 {
            STREAM => 6,
            DATAGRAM => 17,
            _ => return Err(e::SOCKTNOSUPPORT),
        };
        if protocol != 0 && protocol != own {
            return Err(e::PROTONOSUPPORT);
        }
        let i = l.take(node, kind as u32).ok_or(e::MFILE)?;
        l.trace(Kind::Socket, i, Note::default());
        Ok(l.at(i).handle)
    }
    pub(crate) fn close(&self, socket: u64) -> Answer<()> {
        self.change(socket, |l, i| {
            let unread = l.at(i).stream.len() as u32;
            l.trace(Kind::Close, i, Note { bytes: Some(unread), ..Note::default() });
            l.release(i);
            Ok(())
        })
    }
    pub(crate) fn bind(&self, socket: u64, local: Endpoint) -> Answer<()> {
        self.change(socket, |l, i| {
            let done = l.bind(i, local);
            l.trace(Kind::Bind, i, Note::code(done));
            done
        })
    }
    pub(crate) fn listen(&self, socket: u64, backlog: i32) -> Answer<()> {
        self.change(socket, |l, i| {
            let done = l.listen(i, backlog);
            let depth = l.at(i).backlog as u32;
            l.trace(Kind::Listen, i, Note { bytes: Some(depth), ..Note::code(done) });
            done
        })
    }
    pub(crate) fn connect(&self, socket: u64, remote: Endpoint) -> Answer<()> {
        self.change(socket, |l, i| {
            let done = l.connect(i, remote);
            l.stats.streams_refused += u64::from(done == Err(e::CONNREFUSED));
            let other = done.map_or(0, |new| l.at(new).handle);
            let done = done.map(drop);
            l.trace(Kind::Connect, i, Note { other, remote: Some(remote), ..Note::code(done) });
            done
        })
    }
    pub(crate) fn accept(&self, socket: u64) -> Answer<(u64, Endpoint)> {
        self.until_ready(socket, |l, i| {
            if !l.at(i).listening {
                return Err(e::INVAL);
            }
            let Some(new) = l.at(i).pending.pop_front() else { return Ok(None) };
            let a = l.at(new);
            a.listener = None;
            let (handle, remote) = (a.handle, a.remote);
            l.stats.streams_accepted += 1;
            l.trace(Kind::Accept, i, Note { other: handle, remote: Some(remote), ..Note::default() });
            Ok(Some((handle, remote)))
        })
    }
    /// Blocks until every byte is at the peer; a call that cannot go on says how many are.
    pub(crate) fn send(&self, socket: u64, data: &[u8]) -> Answer<usize> {
        let mut sent = 0;
        let done = self.until_ready(socket, |l, i| {
            let s = l.at(i);
            if s.kind != STREAM || !s.connected {
                return Err(e::NOTCONN);
            }
            if s.send_shut {
                return Err(e::SHUTDOWN);
            }
            let Some(peer) = s.peer.filter(|_| !s.reset) else { return Err(e::CONNRESET) };
            let (rest, p) = (&data[sent..], l.at(peer));
            let part = &rest[..if p.receive_shut { rest.len() } else { rest.len().min(p.room()) }];
            if !p.receive_shut {
                p.stream.extend(part);
            }
            if !part.is_empty() {
                let other = p.handle;
                l.trace(Kind::Send, i, Note { other, result: part.len() as i32, data: part, ..Note::default() });
                l.stats.stream_bytes_sent += part.len() as u64;
                sent += part.len();
                self.changed.notify_all();
            }
            Ok((sent == data.len()).then_some(()))
        });
        match done {
            Err(e::WOULDBLOCK) if sent != 0 => Ok(sent),
            /* the segment was stopped; a socket closed meanwhile is a failure */
            Err(e::INTR) if sent != 0 && self.lock().interrupted => Ok(sent),
            other => other.map(|()| sent),
        }
    }
    /// A step of a receive from a datagram socket.
    fn datagram(l: &mut State, i: usize, out: &mut [u8], from: &mut Option<Endpoint>) -> Answer<Option<usize>> {
        let s = l.at(i);
        if !s.bound {
            return Err(e::INVAL);
        }
        if s.receive_shut {
            return Err(e::SHUTDOWN);
        }
        let Some((result, sender)) = l.take_datagram(i, out) else { return Ok(None) };
        *from = Some(sender); /* also when the datagram was too long */
        result.map(Some)
    }
    pub(crate) fn receive(&self, socket: u64, out: &mut [u8]) -> Answer<usize> {
        self.until_ready(socket, |l, i| {
            let s = l.at(i);
            if s.kind == DATAGRAM {
                return Self::datagram(l, i, out, &mut None);
            }
            if !s.connected {
                return Err(e::NOTCONN);
            }
            if s.receive_shut {
                return Err(e::SHUTDOWN);
            }
            if !s.stream.is_empty() {
                let n = s.stream.len().min(out.len());
                for (to, from) in out.iter_mut().zip(s.stream.drain(..n)) {
                    *to = from;
                }
                if n != 0 {
                    l.trace(Kind::Receive, i, Note { result: n as i32, data: &out[..n], ..Note::default() });
                    l.stats.stream_bytes_received += n as u64;
                    self.changed.notify_all();
                }
                return Ok(Some(n));
            }
            if s.reset {
                return Err(e::CONNRESET);
            }
            if !s.peer_finished {
                return Ok(None);
            }
            l.trace(Kind::Receive, i, Note::default()); /* the orderly end: 0 */
            Ok(Some(0))
        })
    }
    pub(crate) fn receive_from(&self, socket: u64, out: &mut [u8], from: &mut Option<Endpoint>) -> Answer<usize> {
        self.until_ready(socket, |l, i| if l.at(i).kind == DATAGRAM { Self::datagram(l, i, out, from) } else { Err(e::OPNOTSUPP) })
    }
    pub(crate) fn send_to(&self, socket: u64, data: &[u8], remote: Endpoint) -> Answer<usize> {
        let mut l = self.lock();
        let i = l.find(socket)?;
        let done = l.send_to(i, data, remote);
        match done {
            Ok(true) => self.changed.notify_all(),
            Ok(false) => {}
            Err(_) => l.trace(Kind::DatagramSent, i, Note { remote: Some(remote), ..Note::code(done.map(drop)) }),
        }
        done.map(|_| data.len())
    }
    /// Which sockets are ready, waiting at most `timeout_ns` for the first (0: not at all).
    pub(crate) fn select(&self, read: &[u64], write: &[u64], timeout_ns: u64) -> Answer<(Vec<u64>, Vec<u64>)> {
        let until = match Instant::now().checked_add(Duration::from_nanos(timeout_ns)) {
            Some(end) if timeout_ns != WAIT_FOREVER => Until::Time(end),
            _ => Until::Forever,
        };
        let (mut l, mut waited) = (self.lock(), false);
        l.stats.polls += 1;
        loop {
            let ready = |set: &[u64], test: &dyn Fn(&Socket) -> bool| -> Answer<Vec<u64>> {
                let state = set.iter().map(|&handle| l.find(handle).map(|i| (handle, l.sockets[i].as_ref().is_some_and(test)))).collect::<Answer<Vec<_>>>()?;
                Ok(state.into_iter().filter(|s| s.1).map(|s| s.0).collect())
            };
            let found = (ready(read, &Socket::readable)?, ready(write, &|s| l.writable(s))?);
            if !found.0.is_empty() || !found.1.is_empty() || timeout_ns == 0 {
                return Ok(found);
            }
            let woken;
            (l, woken) = self.wait(l, until, &mut waited)?;
            if woken == Woken::Late {
                return Ok(found);
            }
        }
    }
    pub(crate) fn option_set(&self, socket: u64, level: i32, option: i32, value: u32) -> Answer<()> {
        self.change(socket, |l, i| {
            let done = l.option_set(i, level, option, value);
            l.trace(Kind::Option, i, Note { other: u64::from(option as u32), bytes: Some(value), ..Note::code(done) });
            done
        })
    }
    pub(crate) fn option_get(&self, socket: u64, level: i32, option: i32) -> Answer<u32> {
        let mut l = self.lock();
        let i = l.find(socket)?;
        let s = l.at(i);
        match (level, option, s.kind) {
            (LEVEL_SOCKET, KEEPALIVE, STREAM) => Ok(s.keepalive.into()),
            (LEVEL_SOCKET, BROADCAST, DATAGRAM) => Ok(s.broadcast.into()),
            (LEVEL_SOCKET, SEND_BUFFER, _) => Ok(s.send_buffer),
            (LEVEL_SOCKET, RECEIVE_BUFFER, _) => Ok(s.receive_buffer),
            _ => Err(e::NOPROTOOPT),
        }
    }
    /// The probe timing itself is not kept: a peer of this process cannot vanish without closing, so none is ever sent.
    pub(crate) fn keepalive_set(&self, socket: u64, enabled: bool, idle_ms: u32) -> Answer<()> {
        const KEEPALIVE_VALUES: u64 = 0x9800_0004;
        let mut l = self.lock();
        let i = l.find(socket)?;
        let s = l.at(i);
        let done = if s.kind == STREAM { Ok(()) } else { Err(e::NOPROTOOPT) };
        if done.is_ok() {
            s.keepalive = enabled;
        }
        l.trace(Kind::Option, i, Note { other: KEEPALIVE_VALUES, bytes: Some(idle_ms), ..Note::code(done) });
        done
    }
    fn nonblocking_set(&self, socket: u64, enabled: bool) -> Answer<()> {
        self.change(socket, |l, i| {
            l.at(i).nonblocking = enabled;
            Ok(())
        })
    }
    pub(crate) fn local_name(&self, socket: u64) -> Answer<Endpoint> {
        let mut l = self.lock();
        let i = l.find(socket)?;
        let s = l.at(i);
        if s.bound { Ok(s.local) } else { Err(e::INVAL) }
    }
    pub(crate) fn peer_name(&self, socket: u64) -> Answer<Endpoint> {
        let mut l = self.lock();
        let i = l.find(socket)?;
        let s = l.at(i);
        if s.kind == STREAM && s.connected { Ok(s.remote) } else { Err(e::NOTCONN) }
    }
    pub(crate) fn shutdown(&self, socket: u64, how: i32) -> Answer<()> {
        self.change(socket, |l, i| {
            let done = l.shutdown(i, how);
            l.trace(Kind::Shutdown, i, Note { bytes: Some(how as u32), ..Note::code(done) });
            done
        })
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::slice;

    /// Writes the error of a failed call (only then) and gives its failure value.
    unsafe fn answer<T>(result: Answer<T>, failed: T, error: *mut i32) -> T {
        result.unwrap_or_else(|code| {
            if !error.is_null() {
                // SAFETY: the error cell of an exported function.
                unsafe { error.write(code) };
            }
            failed
        })
    }
    unsafe fn lan<'a>(l: *const Lan) -> Answer<&'a Lan> {
        // SAFETY: null or an open segment, from the exported functions.
        unsafe { l.as_ref() }.ok_or(e::INVAL)
    }
    unsafe fn given<T: Copy>(p: *const T) -> Answer<T> {
        // SAFETY: null or readable, from the exported functions.
        unsafe { p.as_ref() }.copied().ok_or(e::INVAL)
    }
    pub(crate) unsafe fn data<'a>(p: *const u8, bytes: i32) -> Answer<&'a [u8]> {
        match usize::try_from(bytes) {
            Ok(0) => Ok(&[]),
            Ok(n) if !p.is_null() => Ok(unsafe { slice::from_raw_parts(p, n) }), // SAFETY: the caller's promise.
            _ => Err(e::INVAL),
        }
    }
    pub(crate) unsafe fn buffer<'a>(p: *mut u8, capacity: i32) -> Answer<&'a mut [u8]> {
        match usize::try_from(capacity) {
            Ok(0) => Ok(&mut []),
            Ok(n) if !p.is_null() => Ok(unsafe { slice::from_raw_parts_mut(p, n) }), // SAFETY: the caller's promise.
            _ => Err(e::INVAL),
        }
    }
    unsafe fn done(result: Answer<()>, error: *mut i32) -> i32 {
        // SAFETY: the promise of `answer`.
        unsafe { answer(result.map(|()| 0), -1, error) }
    }

    /// # Safety
    /// Every function here: `l` is null or an open segment, `error` null or writable, other pointers null or valid for the
    /// size the header names.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_virtual_lan_create(desc: *const Desc, out: *mut *mut Lan) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(desc), false) = (desc.as_ref(), out.is_null()) else { return Status::Invalid };
            Lan::new(*desc).map(|l| out.write(Box::into_raw(Box::new(l)))).into()
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`; no other call is running or follows.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_virtual_lan_destroy(l: *mut Lan, leaked: *mut u32) -> Status {
        if l.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let l = Box::from_raw(l);
            if !leaked.is_null() {
                leaked.write(l.lock().stats.sockets_live);
            }
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_virtual_lan_node_add(l: *mut Lan, address: *const Address, node: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(l), Ok(address), false) = (lan(l), given(address), node.is_null()) else { return Status::Invalid };
            l.node_add(address).map(|n| node.write(n)).into()
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_virtual_lan_stats_get(l: *mut Lan, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(l), false) = (lan(l), out.is_null()) else { return Status::Invalid };
            out.write(l.lock().stats.clone());
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_virtual_lan_interrupt(l: *mut Lan) {
        // SAFETY: the caller's promise.
        if let Ok(l) = unsafe { lan(l) } {
            l.interrupt();
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_socket(l: *mut Lan, node: u32, family: i32, kind: i32, protocol: i32, error: *mut i32) -> u64 {
        // SAFETY: the caller's promise.
        unsafe { answer(lan(l).and_then(|l| l.socket(node, family, kind, protocol)), INVALID_SOCKET, error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_close(l: *mut Lan, socket: u64, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.close(socket)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_bind(l: *mut Lan, socket: u64, local: *const Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.bind(socket, given(local)?)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_listen(l: *mut Lan, socket: u64, backlog: i32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.listen(socket, backlog)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_connect(l: *mut Lan, socket: u64, remote: *const Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.connect(socket, given(remote)?)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_accept(l: *mut Lan, socket: u64, remote: *mut Endpoint, error: *mut i32) -> u64 {
        // SAFETY: the caller's promise.
        unsafe {
            let accepted = lan(l).and_then(|l| l.accept(socket)).map(|(handle, from)| {
                if !remote.is_null() {
                    remote.write(from);
                }
                handle
            });
            answer(accepted, INVALID_SOCKET, error)
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_send(l: *mut Lan, socket: u64, bytes: *const u8, count: i32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { answer(lan(l).and_then(|l| l.send(socket, data(bytes, count)?)).map(|n| n as i32), -1, error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_receive(l: *mut Lan, socket: u64, out: *mut u8, capacity: i32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { answer(lan(l).and_then(|l| l.receive(socket, buffer(out, capacity)?)).map(|n| n as i32), -1, error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_send_to(l: *mut Lan, socket: u64, bytes: *const u8, count: i32, remote: *const Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { answer(lan(l).and_then(|l| l.send_to(socket, data(bytes, count)?, given(remote)?)).map(|n| n as i32), -1, error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_receive_from(l: *mut Lan, socket: u64, out: *mut u8, capacity: i32, remote: *mut Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe {
            let mut from = None;
            let result = lan(l).and_then(|l| l.receive_from(socket, buffer(out, capacity)?, &mut from));
            if let (Some(from), false) = (from, remote.is_null()) {
                remote.write(from);
            }
            answer(result.map(|n| n as i32), -1, error)
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`; each set holds its count, which is replaced by the number of ready sockets.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_select(
        l: *mut Lan,
        read: *mut u64,
        read_count: *mut u32,
        write: *mut u64,
        write_count: *mut u32,
        timeout_ns: u64,
        error: *mut i32,
    ) -> i32 {
        const SET: usize = 64;
        // SAFETY: the caller's promise.
        unsafe {
            let set = |sockets: *mut u64, count: *mut u32| {
                if sockets.is_null() || count.is_null() { &[][..] } else { slice::from_raw_parts(sockets, (*count).min(SET as u32 + 1) as usize) }
            };
            let (reads, writes) = (set(read, read_count), set(write, write_count));
            let result = lan(l).and_then(|l| {
                if (reads.is_empty() && writes.is_empty()) || reads.len() > SET || writes.len() > SET {
                    return Err(e::INVAL);
                }
                l.select(reads, writes, timeout_ns)
            });
            let result = result.map(|(readable, writable)| {
                for (ready, sockets, count) in [(&readable, read, read_count), (&writable, write, write_count)] {
                    if !count.is_null() {
                        std::ptr::copy_nonoverlapping(ready.as_ptr(), sockets, ready.len());
                        count.write(ready.len() as u32);
                    }
                }
                (readable.len() + writable.len()) as i32
            });
            answer(result, -1, error)
        }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_option_set(l: *mut Lan, socket: u64, level: i32, option: i32, value: u32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.option_set(socket, level, option, value)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_option_get(l: *mut Lan, socket: u64, level: i32, option: i32, value: *mut u32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| if value.is_null() { Err(e::INVAL) } else { l.option_get(socket, level, option) }).map(|v| value.write(v)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_keepalive_set(l: *mut Lan, socket: u64, enabled: u32, idle_ms: u32, _interval_ms: u32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.keepalive_set(socket, enabled != 0, idle_ms)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_nonblocking_set(l: *mut Lan, socket: u64, enabled: u32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.nonblocking_set(socket, enabled != 0)), error) }
    }
    unsafe fn name(l: *mut Lan, out: *mut Endpoint, error: *mut i32, get: impl FnOnce(&Lan) -> Answer<Endpoint>) -> i32 {
        // SAFETY: the promise of the two functions below.
        unsafe { done(lan(l).and_then(|l| if out.is_null() { Err(e::INVAL) } else { get(l) }).map(|name| out.write(name)), error) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_local_name(l: *mut Lan, socket: u64, out: *mut Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { name(l, out, error, |l| l.local_name(socket)) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_peer_name(l: *mut Lan, socket: u64, out: *mut Endpoint, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { name(l, out, error, |l| l.peer_name(socket)) }
    }
    /// # Safety
    /// See `fgo_virtual_lan_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_vlan_shutdown(l: *mut Lan, socket: u64, how: i32, error: *mut i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { done(lan(l).and_then(|l| l.shutdown(socket, how)), error) }
    }
}
