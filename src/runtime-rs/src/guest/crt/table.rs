//! The names that the game imports, and the function for each.
use super::*;

/* `gcrt::Shape`: which registers a function takes */
const INTEGER: i32 = 0;
const FLOAT: i32 = 1;
const TWO_FLOATS: i32 = 2;
const DOUBLE: i32 = 3;
const TWO_DOUBLES: i32 = 4;
/// It takes integers and gives a `double`.
const TO_DOUBLE: i32 = 5;

macro_rules! table {
    ($($shape:ident { $($name:literal $function:path),* $(,)? })*) => {
        &[$($(Entry { name: $name.as_ptr(), shape: $shape, function: $function as *const c_void },)*)*]
    };
}
#[rustfmt::skip]
pub const CRT: &[Entry] = table! {
    INTEGER {
        c"isalnum" text::isalnum, c"isalpha" text::isalpha, c"iscntrl" text::iscntrl, c"isdigit" text::isdigit, c"islower" text::islower,
        c"isprint" text::isprint, c"ispunct" text::ispunct, c"isspace" text::isspace, c"isupper" text::isupper, c"isxdigit" text::isxdigit,
        c"tolower" text::tolower, c"toupper" text::toupper,
        c"strcmp" text::strcmp, c"strncmp" text::strncmp, c"strcoll" text::strcoll, c"strcpy" text::strcpy, c"strncpy" text::strncpy,
        c"strncat" text::strncat, c"strcspn" text::strcspn, c"strpbrk" text::strpbrk, c"strchr" text::strchr, c"strrchr" text::strrchr,
        c"strstr" text::strstr, c"strcpy_s" text::strcpy_s, c"strncpy_s" text::strncpy_s, c"strlen" text::strlen,
        c"wcslen" text::wcslen, c"wcsnlen" text::wcsnlen, c"wcsncmp" text::wcsncmp, c"wcsrchr" text::wcsrchr, c"wcsstr" text::wcsstr,
        c"wcsncpy_s" text::wcsncpy_s, c"lstrlenA" text::lstrlen_a, c"lstrlenW" text::lstrlen_w,
        c"atoi" text::atoi, c"strtol" text::strtol, c"strtoul" text::strtoul, c"wcstoull" text::wcstoull,
        c"abs" state::abs, c"labs" state::abs, c"llabs" state::llabs, c"MulDiv" state::mul_div,
        c"_byteswap_uint64" state::byteswap_uint64, c"_byteswap_ulong" state::byteswap_ulong, c"_byteswap_ushort" state::byteswap_ushort,
        c"srand" state::srand, c"rand" state::rand,
        c"calloc" state::calloc, c"realloc" state::realloc, c"_aligned_malloc" state::aligned_malloc, c"_aligned_free" state::aligned_free,
        c"_set_new_mode" state::set_new_mode, c"_get_heap_handle" state::get_heap_handle, c"LocalFree" state::local_free,
        c"_errno" state::errno, c"strerror" state::strerror, c"strerror_s" state::strerror_s, c"_controlfp_s" state::controlfp_s,
        c"_configthreadlocale" state::configthreadlocale, c"setlocale" state::setlocale, c"localeconv" state::localeconv,
        c"_set_fmode" state::set_fmode, c"__p__commode" state::p_commode,
        c"_time64" time::time64, c"_localtime64" time::localtime64, c"_localtime64_s" time::localtime64_s, c"_gmtime64" time::gmtime64,
        c"_gmtime64_s" time::gmtime64_s, c"_mktime64" time::mktime64, c"clock" time::clock, c"strftime" time::strftime,
        c"__stdio_common_vsprintf" format::vsprintf, c"__stdio_common_vsprintf_s" format::vsprintf_s,
        c"__stdio_common_vswprintf" format::vswprintf, c"__stdio_common_vswprintf_s" format::vswprintf_s, c"__stdio_common_vsscanf" scan::vsscanf,
        c"__RTDynamicCast" rtti::dynamic_cast, c"__RTtypeid" rtti::type_of, c"__std_type_info_compare" rtti::type_compare,
        c"__std_type_info_name" rtti::type_name, c"__std_type_info_destroy_list" rtti::type_names_end,
    }
    TO_DOUBLE { c"strtod" text::strtod, c"_difftime64" time::difftime64 }
};
#[rustfmt::skip]
pub const STREAMS: &[Entry] = table! {
    INTEGER {
        c"fflush" stream::fflush, c"feof" stream::feof, c"ferror" stream::ferror, c"clearerr" stream::clearerr, c"fgetc" stream::fgetc, c"getc" stream::fgetc,
        c"fputc" stream::fputc, c"ungetc" stream::ungetc, c"fgets" stream::fgets, c"fputs" stream::fputs, c"ftell" stream::ftell, c"rewind" stream::rewind,
        c"fgetpos" stream::fgetpos, c"fsetpos" stream::fsetpos, c"setvbuf" stream::setvbuf, c"_lock_file" stream::lock_file, c"_unlock_file" stream::unlock_file,
        c"_get_stream_buffer_pointers" stream::buffer_pointers, c"fread_s" stream::fread_s, c"__acrt_iob_func" stream::iob,
        c"__stdio_common_vfprintf" stream::vfprintf,
    }
};
/// The host's own (the last digit of some may not be the UCRT's; the game does not need it).
mod math {
    macro_rules! host {
        ($kind:ty: $($one:ident)*; $($two:ident)*) => {
            unsafe extern "C" { $(pub fn $one(v: $kind) -> $kind;)* $(pub fn $two(a: $kind, b: $kind) -> $kind;)* }
        };
    }
    host!(f32: acosf asinf atanf ceilf cosf expf exp2f floorf log10f log2f logf roundf sinf sqrtf tanf truncf; atan2f copysignf fmaxf fmodf powf nextafterf);
    host!(f64: acos asin atan ceil cos cosh exp fabs floor log log10 sin sinh sqrt tan tanh; atan2 fmod pow nextafter);
}
use math::*;
#[rustfmt::skip]
pub const MATH: &[Entry] = table! {
    FLOAT {
        c"acosf" acosf, c"asinf" asinf, c"atanf" atanf, c"ceilf" ceilf, c"cosf" cosf, c"expf" expf, c"exp2f" exp2f, c"floorf" floorf,
        c"log10f" log10f, c"log2f" log2f, c"logf" logf, c"roundf" roundf, c"sinf" sinf, c"sqrtf" sqrtf, c"tanf" tanf, c"truncf" truncf,
    }
    TWO_FLOATS { c"atan2f" atan2f, c"copysignf" copysignf, c"fmaxf" fmaxf, c"fmodf" fmodf, c"powf" powf, c"nextafterf" nextafterf }
    DOUBLE {
        c"acos" acos, c"asin" asin, c"atan" atan, c"ceil" ceil, c"cos" cos, c"cosh" cosh, c"exp" exp, c"fabs" fabs, c"floor" floor, c"log" log,
        c"log10" log10, c"sin" sin, c"sinh" sinh, c"sqrt" sqrt, c"tan" tan, c"tanh" tanh,
    }
    TWO_DOUBLES { c"atan2" atan2, c"fmod" fmod, c"pow" pow, c"nextafter" nextafter }
};
/// Null: there is none with that name.
pub fn find(tables: &[&'static [Entry]], name: &CStr) -> *const Entry {
    // SAFETY: the names above.
    tables.iter().copied().flatten().find(|e| unsafe { CStr::from_ptr(e.name) } == name).map_or(std::ptr::null(), |e| e)
}
