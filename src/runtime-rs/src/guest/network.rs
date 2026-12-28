//! The game's socket calls on the LAN of this process (contract: `src/guest/boot/executor/guest_lan.h`): from its registers and
//! its memory to `virtual_lan`, and back.
//!
//! Only what the game was seen to use is understood. Another argument is refused with the system's error, or stops the run:
//! it is never accepted in silence.
use super::eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX};
use crate::virtual_lan::{Answer, Endpoint, INVALID_SOCKET, Lan, WAIT_FOREVER, ffi as lan_data};
use std::ffi::{CStr, c_char};

/* the system's errors for an argument that cannot be read, or that makes no sense */
const BAD_ADDRESS: i32 = 10014;
const BAD_ARGUMENT: i32 = 10022;
/// `sockaddr_in`: the family 2, the port with its high byte first, the address, 8 zeros.
const ADDRESS_BYTES: i32 = 16;
/// The most sockets in an `fd_set`.
const SET: u32 = 64;
/// `SIO_KEEPALIVE_VALS`: the only request that the game makes (0x821bd0).
const KEEP_ALIVE: u32 = 0x9800_0004;
/// What the game gets for a failure, in the low half of the register.
const FAILED: u64 = u32::MAX as u64;

enum Trouble {
    /// The call's own error.
    Error(i32),
    /// An argument that is not understood: the call's name, and the error that the game gets.
    Refused(&'static CStr, i32),
    Stop,
}
impl From<i32> for Trouble {
    fn from(error: i32) -> Self {
        Self::Error(error)
    }
}
type Done = Result<u64, Trouble>;

struct Call<'a> {
    m: Machine,
    lan: &'a Lan,
}
impl Call<'_> {
    fn socket(&self) -> u64 {
        self.m.general(RCX)
    }
    fn int(&self, register: usize) -> i32 {
        self.m.general(register) as i32
    }
    /// The arguments from the fifth.
    fn stacked(&self, i: u64) -> u64 {
        self.m.memory.get(self.m.stack() + 0x20 + 8 * i)
    }
    fn no_flags(&self) -> Result<(), Trouble> {
        if self.int(R9) == 0 { Ok(()) } else { Err(Trouble::Stop) }
    }
    fn address(&self, at: u64, bytes: i32, call: &'static CStr) -> Result<Endpoint, Trouble> {
        let memory = self.m.memory;
        if at == 0 || bytes < ADDRESS_BYTES || memory.get::<u16>(at) != 2 {
            return Err(Trouble::Refused(call, BAD_ADDRESS));
        }
        let port = memory.get::<u16>(at + 2).swap_bytes();
        Ok(Endpoint { address: memory.get::<u32>(at + 4).to_ne_bytes(), port })
    }
    /// Whether there is room for an address; `length` is where its size is, and where the size written goes.
    fn room(&self, length: u64) -> bool {
        length != 0 && self.m.memory.get::<i32>(length) >= ADDRESS_BYTES
    }
    fn set_address(&self, at: u64, length: u64, e: Endpoint) {
        let memory = self.m.memory;
        memory.set(at, 2u16);
        memory.set(at + 2, e.port.swap_bytes());
        memory.set(at + 4, u32::from_ne_bytes(e.address));
        memory.set(at + 8, 0u64);
        memory.set(length, ADDRESS_BYTES);
    }
    /// The bytes of a `send`.
    fn data(&self) -> Answer<&[u8]> {
        // SAFETY: the game's own block, that nobody changes during the call.
        unsafe { lan_data::data(self.m.general(RDX) as *const u8, self.int(R8)) }
    }
    /// The room of a `recv`.
    #[expect(clippy::mut_from_ref, reason = "the game's memory, not ours")]
    fn buffer(&self) -> Answer<&mut [u8]> {
        // SAFETY: the same.
        unsafe { lan_data::buffer(self.m.general(RDX) as *mut u8, self.int(R8)) }
    }

    fn accept(&self) -> Done {
        let (at, length) = (self.m.general(RDX), self.m.general(R8));
        if at != 0 && !self.room(length) {
            return Err(Trouble::Refused(c"accept", BAD_ADDRESS));
        }
        let (socket, from) = self.lan.accept(self.socket())?;
        if at != 0 {
            self.set_address(at, length, from);
        }
        Ok(socket)
    }
    fn receive_from(&self) -> Done {
        self.no_flags()?;
        let (at, length) = (self.stacked(0), self.stacked(1));
        if at != 0 && !self.room(length) {
            return Err(Trouble::Refused(c"recvfrom", BAD_ADDRESS));
        }
        let mut from = None;
        let bytes = self.lan.receive_from(self.socket(), self.buffer()?, &mut from)?;
        if at != 0 {
            self.set_address(at, length, from.unwrap_or(Endpoint { address: [0; 4], port: 0 }));
        }
        Ok(bytes as u64)
    }
    /// `select(ignored, what can be read, what can be written, exceptions, how long)`
    fn select(&self) -> Done {
        let memory = self.m.memory;
        let place = |set: u64, i: usize| set + 8 + 8 * i as u64;
        let refused = Trouble::Refused(c"select", BAD_ARGUMENT);
        let sets = [self.m.general(RDX), self.m.general(R8)];
        let mut sockets = [const { Vec::new() }; 2];
        for (set, sockets) in sets.into_iter().zip(&mut sockets) {
            let count = if set == 0 { 0 } else { memory.get::<u32>(set) };
            if count > SET {
                return Err(refused);
            }
            *sockets = (0..count as usize).map(|i| memory.get::<u64>(place(set, i))).collect();
        }
        let wait = match self.stacked(0) {
            0 => WAIT_FOREVER,
            at => {
                let [seconds, micros] = [memory.get::<i32>(at), memory.get::<i32>(at + 4)].map(u64::try_from);
                let (Ok(seconds), Ok(micros)) = (seconds, micros) else { return Err(refused) };
                seconds * 1_000_000_000 + micros * 1000
            }
        };
        if sockets.iter().all(Vec::is_empty) {
            return Err(BAD_ARGUMENT.into());
        }
        let ready = self.lan.select(&sockets[0], &sockets[1], wait)?;
        let count = ready.0.len() + ready.1.len();
        for (set, ready) in sets.into_iter().zip([ready.0, ready.1]).filter(|(set, _)| *set != 0) {
            memory.set(set, ready.len() as u32);
            ready.iter().enumerate().for_each(|(i, socket)| memory.set(place(set, i), *socket));
        }
        let exceptions = self.m.general(R9);
        if exceptions != 0 {
            memory.set(exceptions, 0u32); // there are none on this LAN
        }
        Ok(count as u64)
    }
    fn option_set(&self) -> Done {
        let (value, bytes) = (self.m.general(R9), self.stacked(0) as i32);
        if value == 0 || bytes < 4 {
            return Err(Trouble::Refused(c"setsockopt", BAD_ADDRESS));
        }
        self.lan.option_set(self.socket(), self.int(RDX), self.int(R8), self.m.memory.get(value))?;
        Ok(0)
    }
    fn option_get(&self) -> Done {
        let (memory, value, length) = (self.m.memory, self.m.general(R9), self.stacked(0));
        if value == 0 || length == 0 || memory.get::<i32>(length) < 4 {
            return Err(Trouble::Refused(c"getsockopt", BAD_ADDRESS));
        }
        memory.set(value, self.lan.option_get(self.socket(), self.int(RDX), self.int(R8))?);
        memory.set(length, 4u32);
        Ok(0)
    }
    fn name(&self, call: &'static CStr, get: impl Fn(&Lan, u64) -> Answer<Endpoint>) -> Done {
        let (at, length) = (self.m.general(RDX), self.m.general(R8));
        if at == 0 || !self.room(length) {
            return Err(Trouble::Refused(call, BAD_ADDRESS));
        }
        self.set_address(at, length, get(self.lan, self.socket())?);
        Ok(0)
    }
    /// `WSAIoctl`: how often to ask whether the other side is still there; without a completion of any kind.
    fn keep_alive(&self) -> Done {
        let (memory, request, returned) = (self.m.memory, self.m.general(R8), self.stacked(2));
        let known = self.int(RDX) as u32 == KEEP_ALIVE && request != 0 && self.int(R9) as u32 >= 12;
        if !known || self.stacked(3) != 0 || self.stacked(4) != 0 {
            return Err(Trouble::Stop);
        }
        self.lan.keepalive_set(self.socket(), memory.get::<u32>(request) != 0, memory.get(request + 4))?;
        if returned != 0 {
            memory.set(returned, 0u32);
        }
        Ok(0)
    }
    /// By the call's number in `ws2_32.dll`; 0 is `WSAIoctl`.
    fn serve(&self, call: u32) -> Done {
        let (lan, socket) = (self.lan, self.socket());
        match call {
            0 => return self.keep_alive(),
            1 => return self.accept(),
            2 => lan.bind(socket, self.address(self.m.general(RDX), self.int(R8), c"bind")?)?,
            3 => lan.close(socket)?,
            4 => lan.connect(socket, self.address(self.m.general(RDX), self.int(R8), c"connect")?)?,
            5 => return self.name(c"getpeername", Lan::peer_name),
            6 => return self.name(c"getsockname", Lan::local_name),
            7 => return self.option_get(),
            13 => lan.listen(socket, self.int(RDX))?,
            16 => {
                self.no_flags()?;
                return Ok(lan.receive(socket, self.buffer()?)? as u64);
            }
            17 => return self.receive_from(),
            18 => return self.select(),
            19 => {
                self.no_flags()?;
                return Ok(lan.send(socket, self.data()?)? as u64);
            }
            20 => {
                self.no_flags()?;
                let to = self.address(self.stacked(0), self.stacked(1) as i32, c"sendto")?;
                return Ok(lan.send_to(socket, self.data()?, to)? as u64);
            }
            21 => return self.option_set(),
            22 => lan.shutdown(socket, self.int(RDX))?,
            _ => return Err(Trouble::Stop),
        }
        Ok(0)
    }
}

/// `accept`: a socket that is none fills the whole register.
const ACCEPT: u32 = 1;
const DONE: u32 = 0;
const REFUSED: u32 = 1;
const STOP: u32 = 2;
/// # Safety
/// The calling thread's state, with a stack and addresses of the game; an open LAN; room for the two answers.
#[unsafe(no_mangle)]
unsafe extern "C" fn fgo_guest_lan_call(call: u32, cpu: *mut Cpu, lan: *const Lan, error: *mut i32, refused: *mut *const c_char) -> u32 {
    // SAFETY: the caller's.
    let served = unsafe { Call { m: Machine::new(cpu), lan: &*lan } };
    let (outcome, code) = match served.serve(call) {
        Ok(value) => {
            served.m.set_general(RAX, value);
            return DONE;
        }
        Err(Trouble::Stop) => return STOP,
        Err(Trouble::Error(code)) => (DONE, code),
        Err(Trouble::Refused(name, code)) => {
            // SAFETY: the caller's.
            unsafe { refused.write(name.as_ptr()) };
            (REFUSED, code)
        }
    };
    // SAFETY: the same.
    unsafe { error.write(code) };
    served.m.set_general(RAX, if call == ACCEPT { INVALID_SOCKET } else { FAILED });
    outcome
}
