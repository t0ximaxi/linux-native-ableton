// Watching Max being loaded, for the fixes that must act before Max code runs.
//
// Live loads Max for Live's libMaxForLive.so with dlopen (RTLD_DEEPBIND) when Max is first needed
// (Live 12: the first Max device or browser preview; Live 11: at start), then looks up its entry
// points with dlsym; libMaxForLive.so loads the runtime libMaxPlugLib.so, which loads every
// external (.mxl_x86_64) and extension with dlopen. Here:
//   - Live's dlsym GOT slot goes through a jump stub; the first lookup in libMaxForLive.so wraps
//     that library's dlopen slot. Live's dlopen itself is not wrapped: glibc searches the caller's
//     RPATH ($ORIGIN/lib), so a call made from here would search the wrong one.
//   - libMaxForLive.so's dlopen: when it loads libMaxPlugLib.so, maxRuntimeLoaded() runs
//     (maxaudioformats.cpp) before anything in the runtime is called, and the runtime's own dlopen
//     slot is wrapped.
//   - libMaxPlugLib.so's dlopen: after each file loaded by absolute path, maxObjectsLoaded() runs
//     (maxerror.cpp) before Max calls into the new file.
// The stubs only take the calls they handle; the others go on as a jump, so their caller (and
// its search path) stays the same and a hook put there earlier (jittergl.cpp) sees the same call.
// A timer finds what the stubs missed (a Max loaded before the shim started: then late).
#include <QCoreApplication>
#include <QTimer>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>

void maxRuntimeLoaded(void *handle); // maxaudioformats.cpp
void maxObjectsLoaded();             // maxerror.cpp
void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);

// The GOT slot through which `lm` calls `symbol` (a JUMP_SLOT relocation), or nullptr.
uintptr_t *maxPltSlot(const link_map *lm, const char *symbol)
{
    const ElfW(Sym) *symtab = nullptr;
    const char *strtab = nullptr;
    const ElfW(Rela) *jmprel = nullptr;
    size_t pltSize = 0;
    auto ptr = [&](ElfW(Addr) v) { return v < lm->l_addr ? v + lm->l_addr : v; };
    for (const ElfW(Dyn) *d = lm->l_ld; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
        case DT_SYMTAB: symtab = reinterpret_cast<const ElfW(Sym) *>(ptr(d->d_un.d_ptr)); break;
        case DT_STRTAB: strtab = reinterpret_cast<const char *>(ptr(d->d_un.d_ptr)); break;
        case DT_JMPREL: jmprel = reinterpret_cast<const ElfW(Rela) *>(ptr(d->d_un.d_ptr)); break;
        case DT_PLTRELSZ: pltSize = d->d_un.d_val; break;
        default: break;
        }
    }
    if (!symtab || !strtab || !jmprel)
        return nullptr;
    for (size_t i = 0; i < pltSize / sizeof(ElfW(Rela)); ++i) {
        const ElfW(Rela) &r = jmprel[i];
        if (ELF64_R_TYPE(r.r_info) == R_X86_64_JUMP_SLOT && !strcmp(strtab + symtab[ELF64_R_SYM(r.r_info)].st_name, symbol))
            return reinterpret_cast<uintptr_t *>(lm->l_addr + r.r_offset);
    }
    return nullptr;
}

// Writes a pointer into a GOT slot, read-only (RELRO) or not.
bool maxWriteSlot(uintptr_t *slot, uintptr_t value)
{
    const long page = sysconf(_SC_PAGESIZE);
    void *start = reinterpret_cast<void *>(uintptr_t(slot) & ~uintptr_t(page - 1));
    bool writable = false;
    if (FILE *maps = fopen("/proc/self/maps", "r")) {
        char line[512];
        while (fgets(line, sizeof line, maps)) {
            unsigned long lo, hi;
            char perms[5];
            if (sscanf(line, "%lx-%lx %4s", &lo, &hi, perms) == 3 && uintptr_t(slot) >= lo && uintptr_t(slot) < hi) {
                writable = perms[1] == 'w';
                break;
            }
        }
        fclose(maps);
    }
    if (writable) {
        __atomic_store_n(slot, value, __ATOMIC_RELEASE);
        return true;
    }
    if (mprotect(start, size_t(page), PROT_READ | PROT_WRITE) != 0)
        return false;
    __atomic_store_n(slot, value, __ATOMIC_RELEASE);
    mprotect(start, size_t(page), PROT_READ);
    return true;
}

namespace {

std::mutex lock;
bool m4lDone = false, runtimeDone = false;

const char *baseName(const char *path)
{
    const char *slash = path ? strrchr(path, '/') : nullptr;
    return slash ? slash + 1 : (path ? path : "");
}

// True when `value` (a GOT slot's content) points into another file than the slot itself: a function
// already bound or a hook, not the file's own PLT entry (lazy binding not done yet).
bool boundElsewhere(const uintptr_t *slot, uintptr_t value)
{
    Dl_info own, to;
    return value && dladdr(slot, &own) && dladdr(reinterpret_cast<void *>(value), &to) && own.dli_fbase != to.dli_fbase;
}

using Dlopen = void *(*)(const char *, int);

// Puts `stub` in `lm`'s dlopen slot; `next` gets what the calls go on to: a hook already there, else libc's.
bool wrapDlopen(const link_map *lm, void *stub, Dlopen &next, const char *what)
{
    uintptr_t *slot = maxPltSlot(lm, "dlopen");
    if (!slot)
        return false;
    // libc's (RTLD_NEXT finds nothing when the shim is embedded; the shim defines no dlopen).
    next = reinterpret_cast<Dlopen>(dlsym(RTLD_DEFAULT, "dlopen"));
    const uintptr_t previous = *slot;
    if (previous == reinterpret_cast<uintptr_t>(stub))
        return true;
    if (boundElsewhere(slot, previous))
        next = reinterpret_cast<Dlopen>(previous);
    if (!next || !maxWriteSlot(slot, reinterpret_cast<uintptr_t>(stub)))
        return false;
    menufixTrace(what);
    return true;
}

} // namespace

extern "C" {
__attribute__((visibility("hidden"))) Dlopen maxLoadsM4lNext = nullptr, maxLoadsRuntimeNext = nullptr;
__attribute__((visibility("hidden"))) void *maxLoadsRealDlsym = nullptr;
__attribute__((visibility("hidden"))) void *maxLoadsFromMaxForLive(const char *, int);
__attribute__((visibility("hidden"))) void *maxLoadsFromRuntime(const char *, int);
__attribute__((visibility("hidden"))) void *maxLoadsDlsym(void *, const char *);
}

namespace {

// libMaxPlugLib.so just loaded or found: once.
void runtimeLoaded(void *handle)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        if (runtimeDone)
            return;
        runtimeDone = true;
    }
    maxRuntimeLoaded(handle);
    if (!wrapDlopen(static_cast<link_map *>(handle), reinterpret_cast<void *>(maxLoadsFromRuntime), maxLoadsRuntimeNext,
                    "maxloads: libMaxPlugLib.so's dlopen wrapped\n"))
        menufixTrace("maxloads: libMaxPlugLib.so's dlopen not wrapped\n");
    maxObjectsLoaded();
}

// libMaxForLive.so found: once.
void maxForLiveLoaded(const link_map *lm)
{
    std::lock_guard<std::mutex> guard(lock);
    if (m4lDone)
        return;
    m4lDone = true;
    wrapDlopen(lm, reinterpret_cast<void *>(maxLoadsFromMaxForLive), maxLoadsM4lNext,
               "maxloads: libMaxForLive.so's dlopen wrapped\n");
}

} // namespace

// ---- the stubs' C parts -------------------------------------------------------------------------
extern "C" __attribute__((visibility("hidden"), used)) int maxLoadsWantsRuntime(const char *file)
{
    return !strcmp(baseName(file), "libMaxPlugLib.so");
}
extern "C" __attribute__((visibility("hidden"), used)) void *maxLoadsLoadRuntime(const char *file, int flags)
{
    void *h = maxLoadsM4lNext(file, flags);
    if (h)
        runtimeLoaded(h);
    return h;
}
extern "C" __attribute__((visibility("hidden"), used)) int maxLoadsWantsFile(const char *file)
{
    return file && file[0] == '/';
}
extern "C" __attribute__((visibility("hidden"), used)) void *maxLoadsLoadFile(const char *file, int flags)
{
    void *h = maxLoadsRuntimeNext(file, flags);
    if (h)
        maxObjectsLoaded();
    return h;
}
extern "C" __attribute__((visibility("hidden"), used)) void maxLoadsSeeDlsym(void *handle)
{
    if (!handle || handle == RTLD_NEXT || __atomic_load_n(&m4lDone, __ATOMIC_ACQUIRE))
        return;
    auto *lm = static_cast<link_map *>(handle);
    if (!strncmp(baseName(lm->l_name), "libMaxForLive.so", 16))
        maxForLiveLoaded(lm);
}

// dlopen stubs: rdi/rsi kept across the check; a jump to the full call or on to the next dlopen.
#define MAXLOADS_DLOPEN_STUB(name, wants, full, next)                                                                  \
    asm(".text\n.p2align 4\n.type " name ", @function\n" name ":\n"                                                     \
        "    push %rdi\n    push %rsi\n    sub $8, %rsp\n" /* 16-byte aligned for the call */                        \
        "    call " wants "\n    add $8, %rsp\n    pop %rsi\n    pop %rdi\n"                                             \
        "    test %eax, %eax\n    jnz " full "\n    jmp *" next "(%rip)\n.size " name ", .-" name "\n")
MAXLOADS_DLOPEN_STUB("maxLoadsFromMaxForLive", "maxLoadsWantsRuntime", "maxLoadsLoadRuntime", "maxLoadsM4lNext");
MAXLOADS_DLOPEN_STUB("maxLoadsFromRuntime", "maxLoadsWantsFile", "maxLoadsLoadFile", "maxLoadsRuntimeNext");
// Live's dlsym: looks, then always jumps on (the caller stays Live: RTLD_NEXT depends on it).
asm(".text\n.p2align 4\n.type maxLoadsDlsym, @function\nmaxLoadsDlsym:\n"
    "    push %rdi\n    push %rsi\n    sub $8, %rsp\n    call maxLoadsSeeDlsym\n    add $8, %rsp\n    pop %rsi\n    pop %rdi\n"
    "    jmp *maxLoadsRealDlsym(%rip)\n.size maxLoadsDlsym, .-maxLoadsDlsym\n");

namespace {

void hookLiveDlsym()
{
    auto *live = static_cast<link_map *>(dlopen(nullptr, RTLD_NOW)); // the program: Live
    uintptr_t *slot = live ? maxPltSlot(live, "dlsym") : nullptr;
    void *real = dlsym(RTLD_DEFAULT, "dlsym");
    if (!slot || !real)
        return;
    const uintptr_t previous = *slot;
    if (previous == reinterpret_cast<uintptr_t>(maxLoadsDlsym))
        return;
    // Bound already (libc's, or a hook of someone else's): go on through it.
    maxLoadsRealDlsym = boundElsewhere(slot, previous) ? reinterpret_cast<void *>(previous) : real;
    if (maxWriteSlot(slot, reinterpret_cast<uintptr_t>(maxLoadsDlsym)))
        menufixTrace("maxloads: Live's dlsym wrapped\n");
}

// From the timer: what the stubs have not seen yet.
void poll()
{
    link_map *maxForLive = nullptr, *runtime = nullptr;
    for (link_map *lm = static_cast<link_map *>(dlopen(nullptr, RTLD_NOW)); lm; lm = lm->l_next) {
        const char *n = baseName(lm->l_name);
        if (!strncmp(n, "libMaxForLive.so", 16))
            maxForLive = lm;
        else if (!strcmp(n, "libMaxPlugLib.so"))
            runtime = lm;
    }
    if (maxForLive && !__atomic_load_n(&m4lDone, __ATOMIC_ACQUIRE))
        maxForLiveLoaded(maxForLive);
    if (runtime) {
        if (!__atomic_load_n(&runtimeDone, __ATOMIC_ACQUIRE)) {
            if (void *h = dlopen(runtime->l_name, RTLD_LAZY | RTLD_NOLOAD)) {
                runtimeLoaded(h);
                dlclose(h); // the reference RTLD_NOLOAD took
            }
        }
        maxObjectsLoaded(); // files loaded around the stubs (another hook in the runtime's slot)
    }
}

} // namespace

// From maxaudioformats.cpp and maxerror.cpp when they are on; starts once.
void startMaxLoads()
{
    static bool started = false;
    if (started)
        return;
    started = true;
    hookLiveDlsym();
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer] {
        poll();
        if (__atomic_load_n(&runtimeDone, __ATOMIC_ACQUIRE))
            timer->setInterval(1000);
    });
    timer->start(100);
}
