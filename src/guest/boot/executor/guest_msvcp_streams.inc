/* Owned msvcp140 iostream / locale members (included by whole_boot.cpp; Linux, and Windows with FGO_OWNED_RUNTIME=1).
 *
 * The image's own template instances (std::basic_stringbuf, std::basic_istringstream, std::basic_filebuf ...) call the
 * exported members of the library's char instantiations: ios_base, basic_ios, basic_streambuf, basic_istream,
 * basic_ostream, basic_iostream, locale, locale::id, facet, _Lockit and codecvt<char, char, _Mbstatet>. Those members
 * are implemented here on the guest's objects, with the MSVC layouts the image was compiled against and the behaviour of
 * the installed MSVC 14.44 headers (streambuf, istream, __msvc_ostream.hpp, xiosbase, ios, xlocale, xlocnum): numbers are
 * formatted with the owned printf exactly as num_put builds its sprintf_s call; virtual functions of the guest's stream
 * buffers (overflow, underflow, uflow, xsputn, sync, seekoff, _Lock, _Unlock) are called back in guest code.
 * Locales: one "C" locale implementation (classic = global); facets the image asks for (codecvt) are created by _Getcat
 * as the library does. Objects of this module that guest code calls into have vtables of guest-callable host functions.
 * Not provided (an explicit stop when reached): exceptions of ios_base::failure, named locales, wide streams. */

namespace gms {
/* ios_base */
enum { IOS_STDSTR = 0x08, IOS_STATE = 0x10, IOS_EXCEPT = 0x14, IOS_FLAGS = 0x18, IOS_PREC = 0x20, IOS_WIDE = 0x28, IOS_ARR = 0x30,
       IOS_CALLS = 0x38, IOS_PLOC = 0x40, IOS_SB = 0x48, IOS_TIE = 0x50, IOS_FILL = 0x58, IOS_BYTES = 0x60 };
enum { GOODBIT = 0, EOFBIT = 1, FAILBIT = 2, BADBIT = 4, STATMASK = 0x17 };
enum { SKIPWS = 0x1, UNITBUF = 0x2, UPPERCASE = 0x4, SHOWBASE = 0x8, SHOWPOINT = 0x10, SHOWPOS = 0x20, LEFT = 0x40, RIGHT = 0x80,
       INTERNAL = 0x100, DEC = 0x200, OCT = 0x400, HEX = 0x800, SCIENTIFIC = 0x1000, FIXED = 0x2000, ADJUSTFIELD = 0x1c0,
       BASEFIELD = 0xe00, FLOATFIELD = 0x3000 };
/* basic_streambuf<char> */
enum { SB_GFIRST = 0x08, SB_PFIRST = 0x10, SB_IGFIRST = 0x18, SB_IPFIRST = 0x20, SB_GNEXT = 0x28, SB_PNEXT = 0x30, SB_IGNEXT = 0x38,
       SB_IPNEXT = 0x40, SB_GCOUNT = 0x48, SB_PCOUNT = 0x4c, SB_IGCOUNT = 0x50, SB_IPCOUNT = 0x58, SB_PLOCALE = 0x60, SB_BYTES = 0x68 };
enum { V_DTOR, V_LOCK, V_UNLOCK, V_OVERFLOW, V_PBACKFAIL, V_SHOWMANYC, V_UNDERFLOW, V_UFLOW, V_XSGETN, V_XSPUTN, V_SEEKOFF, V_SEEKPOS,
       V_SETBUF, V_SYNC, V_IMBUE };
static const int EOF_ = -1;
template <class T> static inline T &F(u64 base, unsigned off) { return *(T *)(uintptr_t)(base + off); }

static std::atomic<u64> calls_total{0};
/* Calls a virtual function (or any guest-callable address) from a host adapter: translated code through the guest
   exception runtime, a host function of this executor directly. The adapter's own import context (return address,
   import index) is restored afterwards. false: a guest exception is on its way past this adapter (return at once). */
static bool call(GT *t, cpu_t *s, u64 fn, std::initializer_list<u64> args, u64 *result) {
    const u64 saved_ret = t->cur_ret; const int saved_imp = t->cur_imp;
    u64 a[8] = {}; int n = 0; for (u64 v : args) a[n++] = v;
    u64 r = 0; bool ok = true;
    if (fn >= HOSTFN_BASE && fn < HOSTFN_BASE + 16 * (u64)HF_LIMIT) {
        R64(RCX) = a[0]; R64(RDX) = a[1]; R64(R8_) = a[2]; R64(R9_) = a[3];
        hostfn(t, s, (unsigned)((fn - HOSTFN_BASE) / 16), saved_ret);
        r = R64(RAX);
    } else ok = geh_callback_n(s, saved_ret, fn, a, n, &r) == 0;
    t->cur_ret = saved_ret; t->cur_imp = saved_imp;
    if (result) *result = r;
    return ok;
}
static inline u64 vslot(u64 obj, int slot) { return F<u64>(F<u64>(obj, 0), 8u * (unsigned)slot); }

/* ---- the base class's own virtual functions, reached through import thunks of a derived vftable: a slot whose thunk
   leads to one of these imports needs no call at all (they do nothing) */
static int import_of_thunk(u64 fn) {
    if (!in_image(fn)) return -1;
    const unsigned char *b = (const unsigned char *)(uintptr_t)fn;
    if (b[0] != 0xFF || b[1] != 0x25) return -1;
    struct imp *im = find_import((u32)(fn - GUEST_IMAGE_BASE + 6 + *(const int *)(b + 2)));
    return im ? (int)(im - IMPORTS) : -1;
}
static std::mutex noop_lock;
static std::unordered_map<u64, bool> noop_cache;
static bool slot_is_noop(u64 obj, int slot) {
    const u64 fn = vslot(obj, slot);
    std::lock_guard<std::mutex> l(noop_lock);
    auto it = noop_cache.find(fn); if (it != noop_cache.end()) return it->second;
    const int i = import_of_thunk(fn);
    const bool noop = i >= 0 && (!strcmp(IMPORTS[i].name, "?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ") ||
                                 !strcmp(IMPORTS[i].name, "?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ"));
    noop_cache[fn] = noop; return noop;
}

/* ---- locale: one "C" implementation, its facets created on demand (facet: vptr, _Myrefs; _Locimp: + _Facetvec,
   _Facetcount, _Catmask, _Xparent, _Name) */
struct Locimp { u64 vptr; u32 refs, pad; u64 facetvec, facetcount; int32_t catmask; uint8_t xparent, pad2[3]; u64 name_ptr; char name_nul, pad3[7]; };
struct Facet { u64 vptr; u32 refs, pad; };
static Locimp classic_imp;
/* a std::locale object is 16 bytes: its (empty) _Locbase base padded to 8, then _Locimp *_Ptr at +8 (measured with the
   MSVC 14.44 headers: sizeof(locale) 16, offsetof(locale, _Ptr) 8) */
enum : u64 { LOC_PTR = 8, LOC_BYTES = 16 };
static_assert(sizeof(Locimp) == 56, "std::locale::_Locimp");
static u64 classic_locale[LOC_BYTES / 8];
static u64 locimp_vtable[3], codecvt_vtable[10], ios_vtable[1], streambuf_vtable[15], stderr_vtable[15];
static u64 owned_id_counter = 64; /* facet ids of this implementation (the library assigns its own the same way) */
static u64 codecvt_char_id, codecvt_wchar_id; /* std::codecvt<char/wchar_t, char, _Mbstatet>::id objects (data imports) */
static const int64_t badoff = -1; /* std::_BADOFF */
static std::recursive_mutex lockits[8];
static char classic_name[] = "C";
static void incref(u64 p) { __atomic_fetch_add(&F<u32>(p, 8), 1, __ATOMIC_SEQ_CST); }
static bool decref(u64 p) { return __atomic_sub_fetch(&F<u32>(p, 8), 1, __ATOMIC_SEQ_CST) == 0; }
static u64 new_locale_object() { /* `new locale`: the global locale, referenced */
    u64 *l = (u64 *)calloc(1, LOC_BYTES); l[LOC_PTR / 8] = (u64)(uintptr_t)&classic_imp; incref((u64)(uintptr_t)&classic_imp); return (u64)(uintptr_t)l;
}
static void delete_locale_object(u64 l) { /* `delete locale*`: release its implementation (the classic one is never freed) */
    if (!l) return;
    const u64 imp = F<u64>(l, LOC_PTR);
    if (imp && imp != (u64)(uintptr_t)&classic_imp) { if (decref(imp)) blogf("portable.msvcp a locale implementation reached zero references (not freed: none but the classic exists)"); }
    else if (imp) decref(imp);
    free((void *)(uintptr_t)l);
}
static void copy_locale(u64 to, u64 from) { const u64 imp = F<u64>(from, LOC_PTR); incref(imp); F<u64>(to, 0) = 0; F<u64>(to, LOC_PTR) = imp; }
static void assign_locale(u64 to, u64 from) { /* locale::operator= */
    const u64 n = F<u64>(from, LOC_PTR), o = F<u64>(to, LOC_PTR);
    if (n == o) return;
    incref(n); F<u64>(to, LOC_PTR) = n; if (o) decref(o);
}

/* ---- ios_base / basic_ios helpers (on the basic_ios object) */
static void unsupported(GT *t, cpu_t *s, const char *what) {
    snprintf(stop.symbol, sizeof stop.symbol, "MSVCP140.dll!%s", what); stop.ret = t->cur_ret;
    guest_abort(s, "owned C++ library: this behaviour is not provided", 0);
}
static void ios_clear(GT *t, cpu_t *s, u64 ios, int state) {
    state &= STATMASK; F<int32_t>(ios, IOS_STATE) = state;
    if (state & F<int32_t>(ios, IOS_EXCEPT)) unsupported(t, s, "ios_base::failure (stream exceptions enabled)");
}
static void basic_ios_clear(GT *t, cpu_t *s, u64 ios, int state) { ios_clear(t, s, ios, F<u64>(ios, IOS_SB) ? state : state | BADBIT); }
static void setstate(GT *t, cpu_t *s, u64 ios, int state) { if (state) basic_ios_clear(t, s, ios, F<int32_t>(ios, IOS_STATE) | state); }
static bool good(u64 ios) { return F<int32_t>(ios, IOS_STATE) == 0; }
static void ios_init_base(u64 ios) { /* ios_base::_Init */
    F<u64>(ios, IOS_PLOC) = 0; F<u64>(ios, IOS_STDSTR) = 0; F<int32_t>(ios, IOS_EXCEPT) = 0; F<int32_t>(ios, IOS_FLAGS) = SKIPWS | DEC;
    F<int64_t>(ios, IOS_PREC) = 6; F<int64_t>(ios, IOS_WIDE) = 0; F<u64>(ios, IOS_ARR) = 0; F<u64>(ios, IOS_CALLS) = 0;
    F<int32_t>(ios, IOS_STATE) = 0; F<u64>(ios, IOS_PLOC) = new_locale_object();
}
static void basic_ios_init(GT *t, cpu_t *s, u64 ios, u64 sb, bool isstd) {
    ios_init_base(ios);
    F<u64>(ios, IOS_SB) = sb; F<u64>(ios, IOS_TIE) = 0; F<char>(ios, IOS_FILL) = ' '; /* widen(' ') of the "C" ctype */
    if (!sb) setstate(t, s, ios, BADBIT);
    if (isstd) unsupported(t, s, "basic_ios::init for a standard stream");
}
static void basic_ios_construct(u64 ios) { /* basic_ios(): members zero-initialised; the vfptr of this module */
    memset((void *)(uintptr_t)ios, 0, IOS_BYTES); F<u64>(ios, 0) = (u64)(uintptr_t)ios_vtable;
}
/* the virtual base basic_ios of a basic_istream / basic_ostream subobject: through its vbtable */
static u64 vbase(u64 obj) { return obj + (u64)(int64_t)F<int32_t>(F<u64>(obj, 0), 4); }
static bool callfns(GT *t, cpu_t *s, u64 ios, int event) { /* ios_base::_Callfns */
    for (u64 node = F<u64>(ios, IOS_CALLS); node; node = F<u64>(node, 0))
        if (!call(t, s, F<u64>(node, 16), {(u64)(uint32_t)event, ios, (u64)(uint32_t)F<int32_t>(node, 8)}, nullptr)) return false;
    return true;
}
static void ios_base_destroy(GT *t, cpu_t *s, u64 ios) { /* ios_base::_Ios_base_dtor */
    if (F<u64>(ios, IOS_STDSTR)) unsupported(t, s, "ios_base destructor of a standard stream");
    if (F<u64>(ios, IOS_CALLS) || F<u64>(ios, IOS_ARR)) {
        if (!callfns(t, s, ios, 0 /* erase_event */)) return;
        blogf("portable.msvcp ios_base with callbacks or iword/pword storage destroyed: the nodes stay allocated (from %llx)", rva_or(t->cur_ret));
        F<u64>(ios, IOS_CALLS) = 0; F<u64>(ios, IOS_ARR) = 0;
    }
    delete_locale_object(F<u64>(ios, IOS_PLOC)); F<u64>(ios, IOS_PLOC) = 0;
}

/* ---- streambuf helpers */
static inline char *&gnext(u64 sb) { return *F<char **>(sb, SB_IGNEXT); }
static inline char *&pnext(u64 sb) { return *F<char **>(sb, SB_IPNEXT); }
static inline int &gcount(u64 sb) { return *F<int *>(sb, SB_IGCOUNT); }
static inline int &pcount(u64 sb) { return *F<int *>(sb, SB_IPCOUNT); }
static inline int64_t gnavail(u64 sb) { return gnext(sb) ? gcount(sb) : 0; }
static inline int64_t pnavail(u64 sb) { return pnext(sb) ? pcount(sb) : 0; }
static void sb_init(u64 sb) { /* basic_streambuf::_Init() */
    F<u64>(sb, SB_IGFIRST) = sb + SB_GFIRST; F<u64>(sb, SB_IPFIRST) = sb + SB_PFIRST; F<u64>(sb, SB_IGNEXT) = sb + SB_GNEXT;
    F<u64>(sb, SB_IPNEXT) = sb + SB_PNEXT; F<u64>(sb, SB_IGCOUNT) = sb + SB_GCOUNT; F<u64>(sb, SB_IPCOUNT) = sb + SB_PCOUNT;
    F<u64>(sb, SB_PFIRST) = 0; F<u64>(sb, SB_PNEXT) = 0; F<int32_t>(sb, SB_PCOUNT) = 0;
    F<u64>(sb, SB_GFIRST) = 0; F<u64>(sb, SB_GNEXT) = 0; F<int32_t>(sb, SB_GCOUNT) = 0;
}
static bool v_int(GT *t, cpu_t *s, u64 obj, int slot, std::initializer_list<u64> args, int *out) {
    u64 r = 0; if (!call(t, s, vslot(obj, slot), args, &r)) return false; *out = (int)(uint32_t)r; return true;
}
static bool sb_sgetc(GT *t, cpu_t *s, u64 sb, int *out) {
    if (0 < gnavail(sb)) { *out = (unsigned char)*gnext(sb); return true; }
    return v_int(t, s, sb, V_UNDERFLOW, {sb}, out);
}
static bool sb_sbumpc(GT *t, cpu_t *s, u64 sb, int *out) {
    if (0 < gnavail(sb)) { --gcount(sb); *out = (unsigned char)*gnext(sb)++; return true; }
    return v_int(t, s, sb, V_UFLOW, {sb}, out);
}
static bool sb_snextc(GT *t, cpu_t *s, u64 sb, int *out) {
    if (1 < gnavail(sb)) { --gcount(sb); *out = (unsigned char)*++gnext(sb); return true; }
    int c; if (!sb_sbumpc(t, s, sb, &c)) return false;
    if (c == EOF_) { *out = EOF_; return true; }
    return sb_sgetc(t, s, sb, out);
}
static bool sb_sputc(GT *t, cpu_t *s, u64 sb, char ch, int *out) {
    if (0 < pnavail(sb)) { --pcount(sb); *pnext(sb)++ = ch; *out = (unsigned char)ch; return true; }
    return v_int(t, s, sb, V_OVERFLOW, {sb, (u64)(uint32_t)(unsigned char)ch}, out);
}
static bool sb_sputn(GT *t, cpu_t *s, u64 sb, const char *p, int64_t n, int64_t *out) {
    u64 r = 0; if (!call(t, s, vslot(sb, V_XSPUTN), {sb, (u64)(uintptr_t)p, (u64)n}, &r)) return false; *out = (int64_t)r; return true;
}
static bool sb_lock(GT *t, cpu_t *s, u64 sb, int slot) {
    if (!sb || slot_is_noop(sb, slot)) return true;
    return call(t, s, vslot(sb, slot), {sb}, nullptr);
}

/* ---- sentries (the stream buffer's lock, the state test, the tie's flush) */
static bool ostream_flush(GT *t, cpu_t *s, u64 os);
static bool ostream_osfx(GT *t, cpu_t *s, u64 os) { /* basic_ostream::_Osfx */
    const u64 ios = vbase(os);
    if (good(ios) && (F<int32_t>(ios, IOS_FLAGS) & UNITBUF)) {
        int r; if (!v_int(t, s, F<u64>(ios, IOS_SB), V_SYNC, {F<u64>(ios, IOS_SB)}, &r)) return false;
        if (r == -1) setstate(t, s, ios, BADBIT);
    }
    return true;
}
/* opens an ostream sentry: false = a guest exception escaped; *ok = the sentry's verdict */
static bool osentry_open(GT *t, cpu_t *s, u64 os, bool *ok) {
    const u64 ios = vbase(os);
    if (!sb_lock(t, s, F<u64>(ios, IOS_SB), V_LOCK)) return false;
    if (!good(ios)) { *ok = false; return true; }
    const u64 tie = F<u64>(ios, IOS_TIE);
    if (!tie || tie == os) { *ok = true; return true; }
    if (!ostream_flush(t, s, tie)) return false;
    *ok = good(ios); return true;
}
static bool osentry_close(GT *t, cpu_t *s, u64 os) {
    if (!ostream_osfx(t, s, os)) return false;
    return sb_lock(t, s, F<u64>(vbase(os), IOS_SB), V_UNLOCK);
}
static bool ostream_flush(GT *t, cpu_t *s, u64 os) {
    const u64 ios = vbase(os), sb = F<u64>(ios, IOS_SB);
    if (!sb) return true;
    bool ok; if (!osentry_open(t, s, os, &ok)) return false;
    if (ok) { int r; if (!v_int(t, s, sb, V_SYNC, {sb}, &r)) return false; if (r == -1) setstate(t, s, ios, BADBIT); }
    return osentry_close(t, s, os);
}
static bool istream_ipfx(GT *t, cpu_t *s, u64 is, bool noskip, bool *ok) { /* basic_istream::_Ipfx */
    const u64 ios = vbase(is);
    if (!good(ios)) { setstate(t, s, ios, FAILBIT); *ok = false; return true; }
    if (const u64 tie = F<u64>(ios, IOS_TIE)) { if (!ostream_flush(t, s, tie)) return false; }
    bool eof = false;
    if (!noskip && (F<int32_t>(ios, IOS_FLAGS) & SKIPWS)) {
        const u64 sb = F<u64>(ios, IOS_SB); int c;
        if (!sb_sgetc(t, s, sb, &c)) return false;
        for (;;) {
            if (c == EOF_) { eof = true; break; }
            if (!(c >= 0 && c < 128 && (c == ' ' || (c >= 9 && c <= 13)))) break;
            if (!sb_snextc(t, s, sb, &c)) return false;
        }
    }
    if (eof) setstate(t, s, ios, EOFBIT | FAILBIT);
    *ok = good(ios); return true;
}
static bool isentry_open(GT *t, cpu_t *s, u64 is, bool noskip, bool *ok) {
    if (!sb_lock(t, s, F<u64>(vbase(is), IOS_SB), V_LOCK)) return false;
    return istream_ipfx(t, s, is, noskip, ok);
}
static bool isentry_close(GT *t, cpu_t *s, u64 is) { return sb_lock(t, s, F<u64>(vbase(is), IOS_SB), V_UNLOCK); }

/* ---- num_put: the sprintf_s format built from the stream's flags, then fill and width (the "C" numpunct: no grouping) */
static bool put_chars(GT *t, cpu_t *s, u64 sb, const char *p, size_t n, bool *failed) {
    for (size_t i = 0; i < n; ++i) { int r; if (!sb_sputc(t, s, sb, p[i], &r)) return false; if (r == EOF_) *failed = true; }
    return true;
}
static bool put_fill(GT *t, cpu_t *s, u64 sb, char fill, size_t n, bool *failed) {
    for (size_t i = 0; i < n; ++i) { int r; if (!sb_sputc(t, s, sb, fill, &r)) return false; if (r == EOF_) *failed = true; }
    return true;
}
/* _Iput / _Fput_v3 with no grouping: prefix (sign, 0x for hex), fill per adjustfield, width reset */
static bool num_put_text(GT *t, cpu_t *s, u64 ios, const std::string &text, bool hex_prefix_rule, bool *failed) {
    const u64 sb = F<u64>(ios, IOS_SB); const int flags = F<int32_t>(ios, IOS_FLAGS); const char fill = F<char>(ios, IOS_FILL);
    size_t prefix = !text.empty() && (text[0] == '+' || text[0] == '-');
    if (hex_prefix_rule && prefix + 2 <= text.size() && text[prefix] == '0' && (text[prefix + 1] == 'x' || text[prefix + 1] == 'X')) prefix += 2;
    const int64_t width = F<int64_t>(ios, IOS_WIDE);
    size_t fillcount = width <= 0 || (size_t)width <= text.size() ? 0 : (size_t)width - text.size();
    const int adjust = flags & ADJUSTFIELD;
    if (adjust != LEFT && adjust != INTERNAL) { if (!put_fill(t, s, sb, fill, fillcount, failed)) return false; fillcount = 0; if (!put_chars(t, s, sb, text.data(), prefix, failed)) return false; }
    else if (adjust == INTERNAL) { if (!put_chars(t, s, sb, text.data(), prefix, failed) || !put_fill(t, s, sb, fill, fillcount, failed)) return false; fillcount = 0; }
    else if (!put_chars(t, s, sb, text.data(), prefix, failed)) return false;
    if (!put_chars(t, s, sb, text.data() + prefix, text.size() - prefix, failed)) return false;
    F<int64_t>(ios, IOS_WIDE) = 0;
    return put_fill(t, s, sb, fill, fillcount, failed);
}
struct StringSink { std::string *out; };
static void string_put(void *u, const void *chars, size_t n) { ((StringSink *)u)->out->append((const char *)chars, n); }
static std::string sprintf_owned(const char *fmt, std::initializer_list<u64> args) {
    u64 va[4] = {}; int n = 0; for (u64 v : args) va[n++] = v;
    std::string out; StringSink u{&out}; gcrt::Sink sink{string_put, &u, 0, false};
    gcrt::format(0x4 /* the library's own sprintf_s: legacy wide specifiers, no standard rounding */, fmt, (u64)(uintptr_t)va, sink);
    return out;
}
static std::string int_format(int flags, const char *spec) { /* num_put::_Ifmt */
    std::string f = "%";
    if (flags & SHOWPOS) f += '+';
    if (flags & SHOWBASE) f += '#';
    if (spec[0] != 'L') f += spec[0]; else f += "I64";
    const int base = flags & BASEFIELD;
    f += base == OCT ? 'o' : base != HEX ? spec[1] : (flags & UPPERCASE) ? 'X' : 'x';
    return f;
}
static std::string float_format(int flags) { /* num_put::_Ffmt (no long double) */
    std::string f = "%";
    if (flags & SHOWPOS) f += '+';
    if (flags & SHOWPOINT) f += '#';
    f += ".*";
    const int ff = flags & FLOATFIELD; const bool up = flags & UPPERCASE;
    f += ff == FIXED ? (up ? 'F' : 'f') : ff == (SCIENTIFIC | FIXED) ? (up ? 'A' : 'a') : ff == SCIENTIFIC ? (up ? 'E' : 'e') : (up ? 'G' : 'g');
    return f;
}
/* operator<< of an integer: kind 'l' long, 'L' long long, 'U' unsigned long long */
static void insert_integer(GT *t, cpu_t *s, u64 os, int64_t value, char kind) {
    const u64 ios = vbase(os); int state = GOODBIT; bool ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (ok) {
        const int flags = F<int32_t>(ios, IOS_FLAGS);
        std::string text = kind == 'l' ? sprintf_owned(int_format(flags, "ld").c_str(), {(u64)(int64_t)(int32_t)value})
                         : kind == 'L' ? sprintf_owned(int_format(flags, "Ld").c_str(), {(u64)value})
                                       : sprintf_owned(int_format(flags, "Lu").c_str(), {(u64)value});
        bool failed = false; if (!num_put_text(t, s, ios, text, (flags & BASEFIELD) == HEX, &failed)) return;
        if (failed) state |= BADBIT;
    }
    setstate(t, s, ios, state);
    osentry_close(t, s, os);
}
static void insert_double(GT *t, cpu_t *s, u64 os, double v) {
    const u64 ios = vbase(os); int state = GOODBIT; bool ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (ok) {
        const int flags = F<int32_t>(ios, IOS_FLAGS), ff = flags & FLOATFIELD;
        const int64_t precision = ff == (SCIENTIFIC | FIXED) ? -1 : F<int64_t>(ios, IOS_PREC);
        const int adjusted = std::isfinite(v) ? flags : flags & ~SHOWPOINT;
        u64 bits; memcpy(&bits, &v, 8);
        std::string text = sprintf_owned(float_format(adjusted).c_str(), {(u64)(uint32_t)(int32_t)precision, bits});
        bool failed = false; if (!num_put_text(t, s, ios, text, ff == (SCIENTIFIC | FIXED), &failed)) return;
        if (failed) state |= BADBIT;
    }
    setstate(t, s, ios, state);
    osentry_close(t, s, os);
}

/* ================================================================ adapters (GT *, cpu_t *) */
/* ios_base */
static void a_ios_not(GT *, cpu_t *s) { R64(RAX) = (F<int32_t>(R64(RCX), IOS_STATE) & (BADBIT | FAILBIT)) != 0; }
static void a_ios_bool(GT *, cpu_t *s) { R64(RAX) = (F<int32_t>(R64(RCX), IOS_STATE) & (BADBIT | FAILBIT)) == 0; }
static void a_ios_good(GT *, cpu_t *s) { R64(RAX) = F<int32_t>(R64(RCX), IOS_STATE) == 0; }
static void a_ios_flags(GT *, cpu_t *s) { R64(RAX) = (u32)F<int32_t>(R64(RCX), IOS_FLAGS); }
static void a_ios_width_get(GT *, cpu_t *s) { R64(RAX) = (u64)F<int64_t>(R64(RCX), IOS_WIDE); }
static void a_ios_width_set(GT *, cpu_t *s) { const u64 ios = R64(RCX); const int64_t old = F<int64_t>(ios, IOS_WIDE); F<int64_t>(ios, IOS_WIDE) = (int64_t)R64(RDX); R64(RAX) = (u64)old; }
static void a_ios_imbue(GT *t, cpu_t *s) { /* locale ios_base::imbue(const locale &): RCX this, RDX the returned locale, R8 the new one */
    const u64 ios = R64(RCX), ret = R64(RDX), loc = R64(R8_);
    copy_locale(ret, F<u64>(ios, IOS_PLOC));
    assign_locale(F<u64>(ios, IOS_PLOC), loc);
    if (!callfns(t, s, ios, 1 /* imbue_event */)) return;
    R64(RAX) = ret;
}
/* basic_ios<char> */
static void a_ios_ctor(GT *, cpu_t *s) { basic_ios_construct(R64(RCX)); R64(RAX) = R64(RCX); }
static void a_ios_dtor(GT *t, cpu_t *s) { ios_base_destroy(t, s, R64(RCX)); }
static void a_ios_setstate(GT *t, cpu_t *s) { const u64 ios = R64(RCX); const int st = (int)R32(RDX); const bool reraise = R32(R8_) & 0xff;
    (void)reraise; basic_ios_clear(t, s, ios, F<int32_t>(ios, IOS_STATE) | st); }
static void a_ios_widen(GT *, cpu_t *s) { R64(RAX) = (u8)R32(RDX); }
/* basic_streambuf<char> */
static void a_sb_ctor(GT *, cpu_t *s) {
    const u64 sb = R64(RCX); memset((void *)(uintptr_t)sb, 0, SB_BYTES); F<u64>(sb, 0) = (u64)(uintptr_t)streambuf_vtable;
    F<u64>(sb, SB_PLOCALE) = new_locale_object(); sb_init(sb); R64(RAX) = sb;
}
static void a_sb_dtor(GT *, cpu_t *s) { const u64 sb = R64(RCX); delete_locale_object(F<u64>(sb, SB_PLOCALE)); F<u64>(sb, SB_PLOCALE) = 0; }
static void a_sb_init(GT *, cpu_t *s) { sb_init(R64(RCX)); }
static void a_sb_getloc(GT *, cpu_t *s) { const u64 sb = R64(RCX), ret = R64(RDX); copy_locale(ret, F<u64>(sb, SB_PLOCALE)); R64(RAX) = ret; }
static void a_sb_gptr(GT *, cpu_t *s) { R64(RAX) = (u64)(uintptr_t)gnext(R64(RCX)); }
static void a_sb_pptr(GT *, cpu_t *s) { R64(RAX) = (u64)(uintptr_t)pnext(R64(RCX)); }
static void a_sb_pninc(GT *, cpu_t *s) { const u64 sb = R64(RCX); --pcount(sb); R64(RAX) = (u64)(uintptr_t)pnext(sb)++; }
static void a_sb_noop(GT *, cpu_t *) {}
static void a_sb_sputc(GT *t, cpu_t *s) { const u64 sb = R64(RCX); const char ch = (char)R32(RDX); int r; if (!sb_sputc(t, s, sb, ch, &r)) return; R64(RAX) = (u32)r; }
static void a_sb_sputn(GT *t, cpu_t *s) { const u64 sb = R64(RCX); int64_t r; if (!sb_sputn(t, s, sb, (const char *)(uintptr_t)R64(RDX), (int64_t)R64(R8_), &r)) return; R64(RAX) = (u64)r; }
static void a_sb_sgetc(GT *t, cpu_t *s) { int r; if (!sb_sgetc(t, s, R64(RCX), &r)) return; R64(RAX) = (u32)r; }
static void a_sb_sbumpc(GT *t, cpu_t *s) { int r; if (!sb_sbumpc(t, s, R64(RCX), &r)) return; R64(RAX) = (u32)r; }
static void a_sb_snextc(GT *t, cpu_t *s) { int r; if (!sb_snextc(t, s, R64(RCX), &r)) return; R64(RAX) = (u32)r; }
static void a_sb_xsputn(GT *t, cpu_t *s) { /* the base class's virtual xsputn */
    const u64 sb = R64(RCX); const char *p = (const char *)(uintptr_t)R64(RDX); int64_t count = (int64_t)R64(R8_); const int64_t start = count;
    while (0 < count) {
        int64_t size = pnavail(sb);
        if (0 < size) { if (count < size) size = count; memcpy(pnext(sb), p, (size_t)size); p += size; count -= size; pcount(sb) -= (int)size; pnext(sb) += size; }
        else { int r; if (!v_int(t, s, sb, V_OVERFLOW, {sb, (u64)(uint32_t)(unsigned char)*p}, &r)) return; if (r == EOF_) break; ++p; --count; }
    }
    R64(RAX) = (u64)(start - count);
}
static void a_sb_swap(GT *, cpu_t *s) {
    const u64 a = R64(RCX), b = R64(RDX); if (a == b) return;
    char *ap = *F<char **>(a, SB_IPFIRST), *an = pnext(a), *ae = an + pcount(a);
    char *ag = *F<char **>(a, SB_IGFIRST), *agn = gnext(a), *age = agn + gcount(a);
    *F<char **>(a, SB_IPFIRST) = *F<char **>(b, SB_IPFIRST); pnext(a) = pnext(b); pcount(a) = pcount(b);
    *F<char **>(b, SB_IPFIRST) = ap; pnext(b) = an; pcount(b) = (int)(ae - an);
    *F<char **>(a, SB_IGFIRST) = *F<char **>(b, SB_IGFIRST); gnext(a) = gnext(b); gcount(a) = gcount(b);
    *F<char **>(b, SB_IGFIRST) = ag; gnext(b) = agn; gcount(b) = (int)(age - agn);
    std::swap(F<u64>(a, SB_PLOCALE), F<u64>(b, SB_PLOCALE));
}
/* basic_istream<char> (RCX this; a constructor's last argument is the "construct virtual bases" flag) */
alignas(8) static int32_t istream_vbtable[2] = {0, 0x10}, ostream_vbtable[2] = {0, 0x08}, iostream_is_vbtable[2] = {0, 0x18};
static void a_is_ctor(GT *t, cpu_t *s) {
    const u64 is = R64(RCX), sb = R64(RDX); const bool isstd = R32(R8_) & 0xff; const bool vb = R32(R9_) != 0;
    if (vb) { F<u64>(is, 0) = (u64)(uintptr_t)istream_vbtable; basic_ios_construct(is + 0x10); }
    F<int64_t>(is, 8) = 0;
    basic_ios_init(t, s, vbase(is), sb, isstd);
    R64(RAX) = is;
}
static void a_is_ipfx(GT *t, cpu_t *s) { bool ok; if (!istream_ipfx(t, s, R64(RCX), R32(RDX) & 0xff, &ok)) return; R64(RAX) = ok; }
static void a_is_get(GT *t, cpu_t *s) {
    const u64 is = R64(RCX), ios = vbase(is); int meta = 0, state = GOODBIT; bool ok;
    F<int64_t>(is, 8) = 0;
    if (!isentry_open(t, s, is, true, &ok)) return;
    if (!ok) meta = EOF_;
    else {
        if (!sb_sgetc(t, s, F<u64>(ios, IOS_SB), &meta)) return;
        if (meta == EOF_) state |= EOFBIT | FAILBIT;
        else { int ignored; if (!sb_sbumpc(t, s, F<u64>(ios, IOS_SB), &ignored)) return; F<int64_t>(is, 8) = 1; }
    }
    setstate(t, s, ios, state);
    if (!isentry_close(t, s, is)) return;
    R64(RAX) = (u32)meta;
}
static void a_is_peek(GT *t, cpu_t *s) {
    const u64 is = R64(RCX), ios = vbase(is); int meta = 0, state = GOODBIT; bool ok;
    F<int64_t>(is, 8) = 0;
    if (!isentry_open(t, s, is, true, &ok)) return;
    if (!ok) meta = EOF_;
    else { if (!sb_sgetc(t, s, F<u64>(ios, IOS_SB), &meta)) return; if (meta == EOF_) state |= EOFBIT; }
    setstate(t, s, ios, state);
    if (!isentry_close(t, s, is)) return;
    R64(RAX) = (u32)meta;
}
static void a_is_extract_int(GT *t, cpu_t *s) { /* operator>>(int &): num_get::do_get(long) through _Parse_int_with_locale */
    const u64 is = R64(RCX), dst = R64(RDX), ios = vbase(is); int state = GOODBIT; bool ok;
    int32_t result = F<int32_t>(dst, 0);
    if (!isentry_open(t, s, is, false, &ok)) return;
    if (ok) {
        const u64 sb = F<u64>(ios, IOS_SB); char ac[32]; char *p = ac; int c;
        if (!sb_sgetc(t, s, sb, &c)) return;
        auto advance = [&]() { int ignored; if (!sb_sbumpc(t, s, sb, &ignored)) return false; return sb_sgetc(t, s, sb, &c); };
        if (c == '+') { *p++ = '+'; if (!advance()) return; } else if (c == '-') { *p++ = '-'; if (!advance()) return; }
        const int basefield = F<int32_t>(ios, IOS_FLAGS) & BASEFIELD;
        int base = basefield == OCT ? 8 : basefield == HEX ? 16 : basefield == 0 ? 0 : 10;
        bool seen = false, nonzero = false;
        if (c == '0') {
            seen = true; if (!advance()) return;
            if ((c == 'x' || c == 'X') && (base == 0 || base == 16)) { base = 16; seen = false; if (!advance()) return; }
            else if (base == 0) base = 8;
        }
        static const char src[] = "0123456789ABCDEFabcdef";
        const size_t dlen = base == 0 || base == 10 ? 10 : base == 8 ? 8 : 22;
        for (char *pe = &ac[31]; c != EOF_;) {
            const char *hit = c > 0 && c < 128 ? (const char *)memchr(src, c, dlen) : nullptr;
            if (!hit) break;
            *p = *hit; if ((nonzero || *p != '0') && p < pe) { ++p; nonzero = true; }
            seen = true; if (!advance()) return;
        }
        if (!seen) { state = FAILBIT; result = 0; }
        else {
            if (!nonzero) *p++ = '0';
            *p = 0;
            const int saved = *gcrt::guest_errno(); *gcrt::guest_errno() = 0;
            const gcrt::Entry *strtol_e = gcrt::lookup("strtol"); const char *end = ac;
            const u64 v = ((u64 (*)(u64, u64, u64))strtol_e->fn)((u64)(uintptr_t)ac, (u64)(uintptr_t)&end, (u64)(base ? base : 10));
            if (end == ac || *gcrt::guest_errno() != 0) state = FAILBIT;
            result = (int32_t)(uint32_t)v; *gcrt::guest_errno() = saved;
        }
        if (c == EOF_) state |= EOFBIT;
    }
    F<int32_t>(dst, 0) = result;
    setstate(t, s, ios, state);
    if (!isentry_close(t, s, is)) return;
    R64(RAX) = is;
}
static void a_is_swap(GT *, cpu_t *s) {
    const u64 a = R64(RCX), b = R64(RDX); const u64 ia = vbase(a), ib = vbase(b);
    if (ia != ib) {
        for (unsigned off : {IOS_STATE, IOS_EXCEPT, IOS_FLAGS}) std::swap(F<int32_t>(ia, off), F<int32_t>(ib, off));
        for (unsigned off : {IOS_PREC, IOS_WIDE}) std::swap(F<int64_t>(ia, off), F<int64_t>(ib, off));
        for (unsigned off : {IOS_ARR, IOS_CALLS, IOS_PLOC, IOS_TIE}) std::swap(F<u64>(ia, off), F<u64>(ib, off));
        std::swap(F<char>(ia, IOS_FILL), F<char>(ib, IOS_FILL));
    }
    std::swap(F<int64_t>(a, 8), F<int64_t>(b, 8));
}
/* basic_ostream<char> */
static void a_os_ctor(GT *t, cpu_t *s) {
    const u64 os = R64(RCX), sb = R64(RDX); const bool isstd = R32(R8_) & 0xff; const bool vb = R32(R9_) != 0;
    if (vb) { F<u64>(os, 0) = (u64)(uintptr_t)ostream_vbtable; basic_ios_construct(os + 0x08); }
    basic_ios_init(t, s, vbase(os), sb, isstd);
    R64(RAX) = os;
}
static void a_os_osfx(GT *t, cpu_t *s) { ostream_osfx(t, s, R64(RCX)); }
static void a_os_write(GT *t, cpu_t *s) {
    const u64 os = R64(RCX), ios = vbase(os); const char *p = (const char *)(uintptr_t)R64(RDX); const int64_t n = (int64_t)R64(R8_);
    int state = GOODBIT; bool ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (!ok) state |= BADBIT;
    else if (0 < n) { int64_t w; if (!sb_sputn(t, s, F<u64>(ios, IOS_SB), p, n, &w)) return; if (w != n) state |= BADBIT; }
    setstate(t, s, ios, state);
    if (!osentry_close(t, s, os)) return;
    R64(RAX) = os;
}
static void a_os_put(GT *t, cpu_t *s) {
    const u64 os = R64(RCX), ios = vbase(os); const char ch = (char)R32(RDX); int state = GOODBIT; bool ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (!ok) state |= BADBIT;
    else { int r; if (!sb_sputc(t, s, F<u64>(ios, IOS_SB), ch, &r)) return; if (r == EOF_) state |= BADBIT; }
    setstate(t, s, ios, state);
    if (!osentry_close(t, s, os)) return;
    R64(RAX) = os;
}
static void a_os_int(GT *t, cpu_t *s) { /* operator<<(int): through long, unsigned for oct and hex */
    const u64 os = R64(RCX); const int32_t v = (int32_t)R32(RDX); const int base = F<int32_t>(vbase(os), IOS_FLAGS) & BASEFIELD;
    const int64_t tmp = (base == OCT || base == HEX) ? (int64_t)(int32_t)(uint32_t)v : (int64_t)v;
    insert_integer(t, s, os, tmp, 'l'); if (!s->eh.pending) R64(RAX) = os;
}
static void a_os_llong(GT *t, cpu_t *s) { const u64 os = R64(RCX); insert_integer(t, s, os, (int64_t)R64(RDX), 'L'); if (!s->eh.pending) R64(RAX) = os; }
static void a_os_ullong(GT *t, cpu_t *s) { const u64 os = R64(RCX); insert_integer(t, s, os, (int64_t)R64(RDX), 'U'); if (!s->eh.pending) R64(RAX) = os; }
static void a_os_float(GT *t, cpu_t *s) { const u64 os = R64(RCX); insert_double(t, s, os, (double)f32(R32(XMM0_ + 0x40))); if (!s->eh.pending) R64(RAX) = os; }
static void a_os_double(GT *t, cpu_t *s) { const u64 os = R64(RCX); insert_double(t, s, os, f64(R64(XMM0_ + 0x40))); if (!s->eh.pending) R64(RAX) = os; }
static void a_os_streambuf(GT *t, cpu_t *s) {
    const u64 os = R64(RCX), from = R64(RDX), ios = vbase(os); int state = GOODBIT; bool copied = false, ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (ok && from) {
        for (int meta = EOF_;; copied = true) {
            if (meta == EOF_ ? !sb_sgetc(t, s, from, &meta) : !sb_snextc(t, s, from, &meta)) return;
            if (meta == EOF_) break;
            int r; if (!sb_sputc(t, s, F<u64>(ios, IOS_SB), (char)meta, &r)) return;
            if (r == EOF_) { state |= BADBIT; break; }
        }
    }
    F<int64_t>(ios, IOS_WIDE) = 0;
    setstate(t, s, ios, from ? (copied ? state : state | FAILBIT) : BADBIT);
    if (!osentry_close(t, s, os)) return;
    R64(RAX) = os;
}
static void a_os_tellp(GT *t, cpu_t *s) { /* fpos tellp(): RCX this, RDX the returned fpos (offset, C position, state) */
    const u64 os = R64(RCX), ret = R64(RDX), ios = vbase(os); bool ok;
    if (!osentry_open(t, s, os, &ok)) return;
    if (!(F<int32_t>(ios, IOS_STATE) & (BADBIT | FAILBIT))) {
        const u64 sb = F<u64>(ios, IOS_SB);
        if (!call(t, s, vslot(sb, V_SEEKOFF), {sb, ret, 0, 1 /* cur */, 2 /* out */}, nullptr)) return;
    } else { F<int64_t>(ret, 0) = -1; F<int64_t>(ret, 8) = 0; F<u64>(ret, 16) = 0; }
    if (!osentry_close(t, s, os)) return;
    R64(RAX) = ret;
}
/* basic_iostream<char> */
static void a_ios_stream_ctor(GT *t, cpu_t *s) {
    const u64 io = R64(RCX), sb = R64(RDX); const bool vb = R32(R8_) != 0;
    if (vb) { F<u64>(io, 0) = (u64)(uintptr_t)iostream_is_vbtable; F<u64>(io, 0x10) = (u64)(uintptr_t)ostream_vbtable; basic_ios_construct(io + 0x18); }
    F<int64_t>(io, 8) = 0;
    basic_ios_init(t, s, vbase(io), sb, false);
    R64(RAX) = io;
}
static void a_noop_dtor(GT *, cpu_t *) {}
/* locale, locale::id, facet, _Lockit, codecvt<char, char, _Mbstatet> */
static void a_classic(GT *, cpu_t *s) { R64(RAX) = (u64)(uintptr_t)classic_locale; }
static void a_global_imp(GT *, cpu_t *s) { R64(RAX) = (u64)(uintptr_t)&classic_imp; }
static void a_locale_init(GT *, cpu_t *s) { if (R32(RCX) & 0xff) incref((u64)(uintptr_t)&classic_imp); R64(RAX) = (u64)(uintptr_t)&classic_imp; }
static std::mutex id_lock;
static void a_id_index(GT *, cpu_t *s) {
    const u64 id = R64(RCX);
    if (!F<u64>(id, 0)) { std::lock_guard<std::mutex> l(id_lock); if (!F<u64>(id, 0)) F<u64>(id, 0) = ++owned_id_counter; }
    R64(RAX) = F<u64>(id, 0);
}
static void a_lockit_ctor(GT *, cpu_t *s) { const u64 self = R64(RCX); const int kind = (int)R32(RDX); F<int32_t>(self, 0) = kind; lockits[(unsigned)kind & 7].lock(); R64(RAX) = self; }
static void a_lockit_dtor(GT *, cpu_t *s) { lockits[(unsigned)F<int32_t>(R64(RCX), 0) & 7].unlock(); }
static void a_facet_incref(GT *, cpu_t *s) { incref(R64(RCX)); }
static void a_facet_decref(GT *, cpu_t *s) { const u64 f = R64(RCX); R64(RAX) = decref(f) ? f : 0; }
static void a_facet_delete(GT *, cpu_t *s) { const u64 f = R64(RCX); if (R32(RDX) & 1) { if (f != (u64)(uintptr_t)&classic_imp) free((void *)(uintptr_t)f); } R64(RAX) = f; }
static void a_codecvt_getcat(GT *, cpu_t *s) { /* static size_t _Getcat(const facet **, const locale *) */
    const u64 ppf = R64(RCX);
    if (ppf && !F<u64>(ppf, 0)) { Facet *f = (Facet *)calloc(1, sizeof(Facet)); f->vptr = (u64)(uintptr_t)codecvt_vtable; F<u64>(ppf, 0) = (u64)(uintptr_t)f; }
    R64(RAX) = 2; /* _X_CTYPE */
}
static void a_true(GT *, cpu_t *s) { R64(RAX) = 1; }
static void a_codecvt_noconv(GT *, cpu_t *s) { /* do_in / do_out: (this, state, from, from_end, &from_next, to, to_end, &to_next) */
    const u64 sp = R64(RSP); F<u64>(F<u64>(sp, 0x20), 0) = R64(R8_); F<u64>(F<u64>(sp, 0x38), 0) = F<u64>(sp, 0x28); R64(RAX) = 3; /* noconv */
}
static void a_codecvt_unshift(GT *, cpu_t *s) { const u64 sp = R64(RSP); F<u64>(F<u64>(sp, 0x20), 0) = R64(R8_); R64(RAX) = 3; }
static void a_codecvt_length(GT *, cpu_t *s) { /* do_length(state, from, from_end, max) */
    const u64 n = R64(R9_) - R64(R8_), max = F<u64>(R64(RSP), 0x20); R64(RAX) = n < max ? n : max;
}
static void a_codecvt_always_noconv(GT *t, cpu_t *s) { /* codecvt_base::always_noconv(): do_always_noconv() */
    const u64 f = R64(RCX);
    if (F<u64>(f, 0) == (u64)(uintptr_t)codecvt_vtable) { R64(RAX) = 1; return; }
    u64 r; if (!call(t, s, vslot(f, 3), {f}, &r)) return; R64(RAX) = r & 0xff;
}
/* the stderr stream buffer behind std::cerr: every character written to the host's standard error at once */
static void a_stderr_overflow(GT *, cpu_t *s) { const int c = (int)R32(RDX); if (c != EOF_) { const char ch = (char)c; fwrite(&ch, 1, 1, stderr); } R64(RAX) = (u32)(c == EOF_ ? 0 : c); }
static void a_stderr_xsputn(GT *, cpu_t *s) { const int64_t n = (int64_t)R64(R8_); if (n > 0) fwrite((const void *)(uintptr_t)R64(RDX), 1, (size_t)n, stderr); R64(RAX) = (u64)n; }
static void a_eof(GT *, cpu_t *s) { R64(RAX) = (u32)EOF_; }
static void a_zero(GT *, cpu_t *s) { R64(RAX) = 0; }
static void a_this(GT *, cpu_t *s) { R64(RAX) = R64(RCX); }
static void a_badpos(GT *, cpu_t *s) { const u64 ret = R64(RDX); F<int64_t>(ret, 0) = -1; F<int64_t>(ret, 8) = 0; F<u64>(ret, 16) = 0; R64(RAX) = ret; }
static u64 cerr_object[(8 + IOS_BYTES) / 8], cerr_sb[SB_BYTES / 8]; /* std::cerr: vbptr, then its basic_ios */

static const struct { const char *name; adapter fn; } ADAPTERS[] = {
    {"??7ios_base@std@@QEBA_NXZ", a_ios_not}, {"??Bios_base@std@@QEBA_NXZ", a_ios_bool}, {"?good@ios_base@std@@QEBA_NXZ", a_ios_good},
    {"?flags@ios_base@std@@QEBAHXZ", a_ios_flags}, {"?width@ios_base@std@@QEBA_JXZ", a_ios_width_get}, {"?width@ios_base@std@@QEAA_J_J@Z", a_ios_width_set},
    {"?imbue@ios_base@std@@QEAA?AVlocale@2@AEBV32@@Z", a_ios_imbue},
    {"??0?$basic_ios@DU?$char_traits@D@std@@@std@@IEAA@XZ", a_ios_ctor}, {"??1?$basic_ios@DU?$char_traits@D@std@@@std@@UEAA@XZ", a_ios_dtor},
    {"?setstate@?$basic_ios@DU?$char_traits@D@std@@@std@@QEAAXH_N@Z", a_ios_setstate}, {"?widen@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBADD@Z", a_ios_widen},
    {"??0?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAA@XZ", a_sb_ctor}, {"??1?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAA@XZ", a_sb_dtor},
    {"?_Init@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXXZ", a_sb_init},
    {"?getloc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEBA?AVlocale@2@XZ", a_sb_getloc},
    {"?gptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", a_sb_gptr}, {"?pptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", a_sb_pptr},
    {"?_Pninc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAPEADXZ", a_sb_pninc},
    {"?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", a_sb_noop}, {"?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", a_sb_noop},
    {"?imbue@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAXAEBVlocale@2@@Z", a_sb_noop},
    {"?sputc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHD@Z", a_sb_sputc}, {"?sputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAA_JPEBD_J@Z", a_sb_sputn},
    {"?sgetc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", a_sb_sgetc}, {"?sbumpc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", a_sb_sbumpc},
    {"?snextc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", a_sb_snextc},
    {"?xsputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA_JPEBD_J@Z", a_sb_xsputn},
    {"?swap@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXAEAV12@@Z", a_sb_swap},
    {"??0?$basic_istream@DU?$char_traits@D@std@@@std@@QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", a_is_ctor},
    {"??1?$basic_istream@DU?$char_traits@D@std@@@std@@UEAA@XZ", a_noop_dtor},
    {"?_Ipfx@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAA_N_N@Z", a_is_ipfx},
    {"?get@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAHXZ", a_is_get}, {"?peek@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAHXZ", a_is_peek},
    {"??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAH@Z", a_is_extract_int},
    {"?swap@?$basic_istream@DU?$char_traits@D@std@@@std@@IEAAXAEAV12@@Z", a_is_swap},
    {"??0?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", a_os_ctor},
    {"??1?$basic_ostream@DU?$char_traits@D@std@@@std@@UEAA@XZ", a_noop_dtor},
    {"?_Osfx@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAXXZ", a_os_osfx},
    {"?write@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@PEBD_J@Z", a_os_write},
    {"?put@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@D@Z", a_os_put},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@H@Z", a_os_int},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@_J@Z", a_os_llong},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@_K@Z", a_os_ullong},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@M@Z", a_os_float},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@N@Z", a_os_double},
    {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", a_os_streambuf},
    {"?tellp@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAA?AV?$fpos@U_Mbstatet@@@2@XZ", a_os_tellp},
    {"??0?$basic_iostream@DU?$char_traits@D@std@@@std@@QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", a_ios_stream_ctor},
    {"??1?$basic_iostream@DU?$char_traits@D@std@@@std@@UEAA@XZ", a_noop_dtor},
    {"?classic@locale@std@@SAAEBV12@XZ", a_classic}, {"?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ", a_global_imp},
    {"?_Init@locale@std@@CAPEAV_Locimp@12@_N@Z", a_locale_init}, {"??Bid@locale@std@@QEAA_KXZ", a_id_index},
    {"??0_Lockit@std@@QEAA@H@Z", a_lockit_ctor}, {"??1_Lockit@std@@QEAA@XZ", a_lockit_dtor},
    {"?_Incref@facet@locale@std@@UEAAXXZ", a_facet_incref}, {"?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ", a_facet_decref},
    {"?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", a_codecvt_getcat},
    {"?always_noconv@codecvt_base@std@@QEBA_NXZ", a_codecvt_always_noconv},
    {"?in@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEBD1AEAPEBDPEAD3AEAPEAD@Z", a_codecvt_noconv},
    {"?out@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEBD1AEAPEBDPEAD3AEAPEAD@Z", a_codecvt_noconv},
    {"?unshift@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEAD1AEAPEAD@Z", a_codecvt_unshift},
};
static adapter lookup(const char *name) { for (const auto &a : ADAPTERS) if (!strcmp(a.name, name)) return a.fn; return nullptr; }
/* owned data objects of the library (data imports) */
static u64 data_object(const char *name) {
    if (!strcmp(name, "?id@?$codecvt@DDU_Mbstatet@@@std@@2V0locale@2@A")) return (u64)(uintptr_t)&codecvt_char_id;
    if (!strcmp(name, "?id@?$codecvt@_WDU_Mbstatet@@@std@@2V0locale@2@A")) return (u64)(uintptr_t)&codecvt_wchar_id;
    if (!strcmp(name, "?_BADOFF@std@@3_JB")) return (u64)(uintptr_t)&badoff;
    if (!strcmp(name, "?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A")) return (u64)(uintptr_t)cerr_object;
    return 0;
}
static u64 host_function(const char *name, adapter fn);
/* builds the vtables and the static objects once */
static void init() {
    static bool done; if (done) return; done = true;
    locimp_vtable[0] = host_function("_Locimp::`scalar deleting destructor'", a_facet_delete);
    locimp_vtable[1] = host_function("facet::_Incref", a_facet_incref); locimp_vtable[2] = host_function("facet::_Decref", a_facet_decref);
    codecvt_vtable[0] = host_function("codecvt<char>::`scalar deleting destructor'", a_facet_delete);
    codecvt_vtable[1] = locimp_vtable[1]; codecvt_vtable[2] = locimp_vtable[2];
    codecvt_vtable[3] = host_function("codecvt<char>::do_always_noconv", a_true);
    codecvt_vtable[4] = host_function("codecvt<char>::do_max_length", a_true); codecvt_vtable[5] = host_function("codecvt<char>::do_encoding", a_true);
    codecvt_vtable[6] = host_function("codecvt<char>::do_in", a_codecvt_noconv); codecvt_vtable[7] = host_function("codecvt<char>::do_out", a_codecvt_noconv);
    codecvt_vtable[8] = host_function("codecvt<char>::do_unshift", a_codecvt_unshift); codecvt_vtable[9] = host_function("codecvt<char>::do_length", a_codecvt_length);
    ios_vtable[0] = host_function("basic_ios<char>::`scalar deleting destructor'", a_ios_dtor);
    const adapter base[15] = {a_sb_dtor, a_sb_noop, a_sb_noop, a_eof, a_eof, a_zero, a_eof, a_eof, a_zero, a_sb_xsputn, a_badpos, a_badpos, a_this, a_zero, a_sb_noop};
    static const char *const names[15] = {"`scalar deleting destructor'", "_Lock", "_Unlock", "overflow", "pbackfail", "showmanyc", "underflow", "uflow",
                                           "xsgetn", "xsputn", "seekoff", "seekpos", "setbuf", "sync", "imbue"};
    for (int i = 0; i < 15; ++i) { char n[96]; snprintf(n, sizeof n, "basic_streambuf<char>::%s", names[i]); streambuf_vtable[i] = host_function(n, base[i]); }
    memcpy(stderr_vtable, streambuf_vtable, sizeof stderr_vtable);
    stderr_vtable[V_OVERFLOW] = host_function("stderr streambuf::overflow", a_stderr_overflow);
    stderr_vtable[V_XSPUTN] = host_function("stderr streambuf::xsputn", a_stderr_xsputn);
    classic_imp.vptr = (u64)(uintptr_t)locimp_vtable; classic_imp.refs = 1; classic_imp.catmask = 0x3f; classic_imp.name_ptr = (u64)(uintptr_t)classic_name;
    classic_locale[LOC_PTR / 8] = (u64)(uintptr_t)&classic_imp; incref((u64)(uintptr_t)&classic_imp);
    /* std::cerr: an ostream (vbptr, then its basic_ios) over the stderr buffer; unitbuf as the library sets it */
    const u64 sb = (u64)(uintptr_t)cerr_sb; memset(cerr_sb, 0, sizeof cerr_sb); F<u64>(sb, 0) = (u64)(uintptr_t)stderr_vtable;
    F<u64>(sb, SB_PLOCALE) = new_locale_object(); sb_init(sb);
    const u64 os = (u64)(uintptr_t)cerr_object; F<u64>(os, 0) = (u64)(uintptr_t)ostream_vbtable;
    const u64 ios = os + 8; basic_ios_construct(ios); ios_init_base(ios);
    F<u64>(ios, IOS_SB) = sb; F<char>(ios, IOS_FILL) = ' '; F<int32_t>(ios, IOS_FLAGS) |= UNITBUF;
}
}
