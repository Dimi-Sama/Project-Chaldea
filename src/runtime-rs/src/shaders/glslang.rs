//! glslang, the compiler from Vulkan GLSL to SPIR-V: a C++ library, called through `src/render/vulkan/vk_glslang.cpp`.
use super::Stage;
use std::{
    ffi::{CStr, c_char, c_int, c_void},
    ptr, slice,
};

/// Takes a text or a module's words: appends them to what `to` points to.
type Take<T> = unsafe extern "C" fn(to: *mut c_void, data: *const T, count: usize);
#[repr(C)]
struct Program {
    _private: [u8; 0],
}
unsafe extern "C" {
    fn fgo_glslang_version() -> *const c_char;
    fn fgo_glslang_preprocess(stage: c_int, source: *const u8, length: usize, to: *mut c_void, text: Take<u8>) -> c_int;
    fn fgo_glslang_compile(
        stage: c_int,
        source: *const u8,
        length: usize,
        validate: c_int,
        words_to: *mut c_void,
        words: Take<u32>,
        log_to: *mut c_void,
        log: Take<u8>,
    ) -> *mut Program;
    fn fgo_glslang_validate(program: *mut Program, words: *const u32, count: usize, to: *mut c_void, log: Take<u8>);
    fn fgo_glslang_compile_owned(
        stage: c_int,
        source: *const u8,
        length: usize,
        words_to: *mut c_void,
        words: Take<u32>,
        log_to: *mut c_void,
        log: Take<u8>,
    ) -> c_int;
    fn fgo_glslang_free(program: *mut Program);
}
unsafe extern "C" fn append<T: Copy>(to: *mut c_void, data: *const T, count: usize) {
    if count != 0 {
        // SAFETY: `to` is the vector of the same type given with this function, which nothing else uses during the call;
        // the other side gives `count` values.
        unsafe { (*to.cast::<Vec<T>>()).extend_from_slice(slice::from_raw_parts(data, count)) }
    }
}
fn text(bytes: Vec<u8>) -> String {
    String::from_utf8(bytes).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

pub fn version() -> &'static str {
    // SAFETY: a constant C string.
    unsafe { CStr::from_ptr(fgo_glslang_version()) }.to_str().unwrap_or("")
}
/// The source with its macros and conditionals resolved, as OpenGL; or why it cannot be.
pub fn preprocess(stage: Stage, source: &str) -> Result<String, String> {
    let mut out: Vec<u8> = Vec::with_capacity(source.len());
    // SAFETY: the source's bytes, and the vector `append::<u8>` takes.
    let ok = unsafe { fgo_glslang_preprocess(stage as c_int, source.as_ptr(), source.len(), ptr::from_mut(&mut out).cast(), append::<u8>) };
    if ok != 0 { Ok(text(out)) } else { Err(text(out)) }
}

/// The renderer's own shaders, which are Vulkan's GLSL already.
pub fn owned(stage: Stage, source: &str) -> Result<Vec<u32>, String> {
    let (mut words, mut log): (Vec<u32>, Vec<u8>) = Default::default();
    // SAFETY: the source's bytes, and a vector of the type each function takes.
    let ok = unsafe {
        fgo_glslang_compile_owned(
            stage as c_int,
            source.as_ptr(),
            source.len(),
            ptr::from_mut(&mut words).cast(),
            append::<u32>,
            ptr::from_mut(&mut log).cast(),
            append::<u8>,
        )
    };
    if ok != 0 { Ok(words) } else { Err(text(log)) }
}

/// A compiled stage, kept for `validate`.
pub struct Compiled {
    program: ptr::NonNull<Program>,
    pub words: Vec<u32>,
    /// What the compiler, and the validator when it was asked for, say about it.
    pub log: String,
}
impl Compiled {
    pub fn new(stage: Stage, source: &str, validate: bool) -> Result<Self, String> {
        let (mut words, mut log): (Vec<u32>, Vec<u8>) = Default::default();
        // SAFETY: the source's bytes, and a vector of the type each function takes.
        let program = unsafe {
            fgo_glslang_compile(
                stage as c_int,
                source.as_ptr(),
                source.len(),
                validate.into(),
                ptr::from_mut(&mut words).cast(),
                append::<u32>,
                ptr::from_mut(&mut log).cast(),
                append::<u8>,
            )
        };
        match ptr::NonNull::new(program) {
            Some(program) => Ok(Self { program, words, log: text(log) }),
            None => Err(text(log)),
        }
    }
    /// What the validator says about another form of the same stage.
    pub fn validate(&self, words: &[u32]) -> String {
        let mut log: Vec<u8> = Vec::new();
        // SAFETY: a program not freed yet, the module's words and the vector `append::<u8>` takes.
        unsafe { fgo_glslang_validate(self.program.as_ptr(), words.as_ptr(), words.len(), ptr::from_mut(&mut log).cast(), append::<u8>) };
        text(log)
    }
}
impl Drop for Compiled {
    fn drop(&mut self) {
        // SAFETY: made by `fgo_glslang_compile` and freed once.
        unsafe { fgo_glslang_free(self.program.as_ptr()) }
    }
}
