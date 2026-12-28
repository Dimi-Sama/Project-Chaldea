//! The boundary to a real cabinet service (contract: `src/runtime/cabinet_service.h`): what the caller declared, and that
//! nothing behind it is available. No process, socket or protected function is opened, answered or imitated.
use crate::Status;

const VERSION: u32 = 1;
const EXTERNAL: u32 = 1;
const UNSUPPORTED: u32 = 3;
const LABEL_BYTES: usize = 96;

/// `fgo_cabinet_boundary_report`.
#[repr(C)]
pub struct Report {
    interface_version: u32,
    provider_mode: u32,
    transport_implemented: u32,
    real_dependency_satisfied: u32,
    protected_boundary_status: Status,
    external_provider_label: [u8; LABEL_BYTES],
}
/// `fgo_cabinet_diagnostic_decision`.
#[repr(C)]
pub struct Decision {
    interface_version: u32,
    diagnostic_mode: u32,
    provider_mode: u32,
    boundary_bypassed_for_diagnostics: u32,
    allow_ordinary_dependency_discovery: u32,
    real_boundary_status: Status,
}

/// `fgo_cabinet_service`.
pub struct Cabinet {
    mode: u32,
    label: [u8; LABEL_BYTES],
}
impl Cabinet {
    /// Only the external mode has a label, and must have one.
    fn new(version: u32, mode: u32, label: &[u8]) -> Result<Self, Status> {
        let fits = label.len() < LABEL_BYTES && !label.iter().any(|&c| c < 0x20 || c == 0x7f);
        if version != VERSION || !(EXTERNAL..=UNSUPPORTED).contains(&mode) || label.is_empty() == (mode == EXTERNAL) || !fits {
            return Err(Status::Invalid);
        }
        let mut cabinet = Self { mode, label: [0; LABEL_BYTES] };
        cabinet.label[..label.len()].copy_from_slice(label);
        Ok(cabinet)
    }
    /// A label or a mode does not make a service run: nothing is satisfied in any of them.
    fn report(&self) -> Report {
        Report {
            interface_version: VERSION,
            provider_mode: self.mode,
            transport_implemented: 0,
            real_dependency_satisfied: 0,
            protected_boundary_status: Status::Unavailable,
            external_provider_label: self.label,
        }
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::ffi::{CStr, c_char};

    /// `fgo_cabinet_service_desc`.
    #[repr(C)]
    pub struct Desc {
        pub(crate) interface_version: u32,
        pub(crate) provider_mode: u32,
        pub(crate) external_provider_label: *const c_char,
    }
    /// `fgo_cabinet_diagnostic_request`.
    #[repr(C)]
    pub struct Request {
        interface_version: u32,
        scope: u32,
    }

    /// # Safety
    /// Every function here: pointers are null or valid, texts end with a NUL.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_service_create(desc: *const Desc, out: *mut *mut Cabinet) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), false) = (desc.as_ref(), out.is_null()) else { return Status::Invalid };
            let label = if d.external_provider_label.is_null() { &[] } else { CStr::from_ptr(d.external_provider_label).to_bytes() };
            Cabinet::new(d.interface_version, d.provider_mode, label).map(|c| out.write(Box::into_raw(Box::new(c)))).into()
        }
    }
    /// # Safety
    /// `c` is null or from `fgo_cabinet_service_create`, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_service_destroy(c: *mut Cabinet) -> Status {
        if c.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        drop(unsafe { Box::from_raw(c) });
        Status::Ok
    }
    /// # Safety
    /// See `fgo_cabinet_service_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_service_query_boundary(c: *const Cabinet, out: *mut Report) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(c), false) = (c.as_ref(), out.is_null()) else { return Status::Invalid };
            out.write(c.report());
        }
        Status::Unavailable
    }
    /// Only lets the caller look at later ordinary code; the real boundary stays unavailable.
    ///
    /// # Safety
    /// See `fgo_cabinet_service_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_service_request_diagnostic_startup_dependency_skip(c: *const Cabinet, request: *const Request, out: *mut Decision) -> Status {
        const ORDINARY_DEPENDENCIES_ONLY: u32 = 1;
        const STARTUP_DEPENDENCY_SKIPPED: u32 = 1;
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(c), Some(r), false) = (c.as_ref(), request.as_ref(), out.is_null()) else { return Status::Invalid };
            if r.interface_version != VERSION || r.scope != ORDINARY_DEPENDENCIES_ONLY {
                return Status::Invalid;
            }
            out.write(Decision {
                interface_version: VERSION,
                diagnostic_mode: STARTUP_DEPENDENCY_SKIPPED,
                provider_mode: c.mode,
                boundary_bypassed_for_diagnostics: 1,
                allow_ordinary_dependency_discovery: 1,
                real_boundary_status: Status::Unavailable,
            });
        }
        Status::Ok
    }
}
