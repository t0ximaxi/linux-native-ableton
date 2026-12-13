// Max's error() for the Max files that call glibc's.
//
// error(const char *fmt, ...) is Max's function for a red line in the Max window. 29 files of
// Live 12's Max 9 (26 of Live 11's Max 8) were linked on Linux against glibc's error(int status,
// int errnum, const char *format, ...) instead: their reference is error@GLIBC_2.2.5, and Max loads
// them with RTLD_DEEPBIND, so it binds to glibc whatever is loaded. Among them sfplay~, sfrecord~,
// coll, pattr, pattrstorage, autopattr, live.param~, gen~, jsliveapi, waveform~, fftin~, mtr,
// MaxLua.so and libpatcher.so. When one reports an error ("sfplay~: can't open file"), glibc reads
// the message as the exit status and the next arguments as errno and format: Live crashed in
// vfprintf, or exit()ed. Windows and macOS Max call Max's error().
//
// Each Max file (under Live's Resources/Max/) gets its GOT entries for error@GLIBC pointed at
// Max's error() (libMaxPlugLib.so) as soon as it is loaded (maxloads.cpp), before Max calls into it.
// LIVE_MAX_ERRORS=0 turns it off.
#include "livebuild.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

void startMaxLoads();                                          // maxloads.cpp
bool maxWriteSlot(uintptr_t *slot, uintptr_t value);           // maxloads.cpp
void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);

namespace {

bool on = false;
std::mutex lock;
std::unordered_set<uintptr_t> done; // files handled: base + program headers
uintptr_t maxError = 0;

struct File {
    uintptr_t key, base;
    const ElfW(Phdr) *phdr;
    int phnum;
    std::string name;
};

bool isMaxFile(const char *name)
{
    return name && strstr(name, "/Resources/Max/");
}

// Points `f`'s error@GLIBC_* references at Max's error(); returns how many.
int fix(const File &f)
{
    const ElfW(Dyn) *dyn = nullptr;
    for (int i = 0; i < f.phnum; ++i)
        if (f.phdr[i].p_type == PT_DYNAMIC)
            dyn = reinterpret_cast<const ElfW(Dyn) *>(f.base + f.phdr[i].p_vaddr);
    if (!dyn)
        return 0;
    const ElfW(Sym) *symtab = nullptr;
    const char *strtab = nullptr;
    const ElfW(Rela) *rela = nullptr, *jmprel = nullptr;
    size_t relaSize = 0, pltSize = 0;
    const ElfW(Half) *versym = nullptr;
    const ElfW(Verneed) *verneed = nullptr;
    auto ptr = [&](ElfW(Addr) v) { return v < f.base ? v + f.base : v; };
    for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
        case DT_SYMTAB: symtab = reinterpret_cast<const ElfW(Sym) *>(ptr(d->d_un.d_ptr)); break;
        case DT_STRTAB: strtab = reinterpret_cast<const char *>(ptr(d->d_un.d_ptr)); break;
        case DT_RELA: rela = reinterpret_cast<const ElfW(Rela) *>(ptr(d->d_un.d_ptr)); break;
        case DT_RELASZ: relaSize = d->d_un.d_val; break;
        case DT_JMPREL: jmprel = reinterpret_cast<const ElfW(Rela) *>(ptr(d->d_un.d_ptr)); break;
        case DT_PLTRELSZ: pltSize = d->d_un.d_val; break;
        case DT_VERSYM: versym = reinterpret_cast<const ElfW(Half) *>(ptr(d->d_un.d_ptr)); break;
        case DT_VERNEED: verneed = reinterpret_cast<const ElfW(Verneed) *>(ptr(d->d_un.d_ptr)); break;
        default: break;
        }
    }
    if (!symtab || !strtab || !versym || !verneed)
        return 0;
    // The version a symbol is wanted at, by its versym index.
    auto versionName = [&](ElfW(Half) index) -> const char * {
        for (const ElfW(Verneed) *n = verneed;; n = reinterpret_cast<const ElfW(Verneed) *>(
                                                    reinterpret_cast<const char *>(n) + n->vn_next)) {
            const auto *a = reinterpret_cast<const ElfW(Vernaux) *>(reinterpret_cast<const char *>(n) + n->vn_aux);
            for (int k = 0; k < n->vn_cnt; ++k) {
                if ((a->vna_other & 0x7fff) == (index & 0x7fff))
                    return strtab + a->vna_name;
                a = reinterpret_cast<const ElfW(Vernaux) *>(reinterpret_cast<const char *>(a) + a->vna_next);
            }
            if (!n->vn_next)
                return nullptr;
        }
    };
    int count = 0;
    auto table = [&](const ElfW(Rela) *r, size_t bytes) {
        for (size_t i = 0; r && i < bytes / sizeof(ElfW(Rela)); ++i) {
            const unsigned type = ELF64_R_TYPE(r[i].r_info);
            const size_t index = ELF64_R_SYM(r[i].r_info);
            if ((type != R_X86_64_JUMP_SLOT && type != R_X86_64_GLOB_DAT) || !index)
                continue;
            const ElfW(Sym) &s = symtab[index];
            if (s.st_shndx != SHN_UNDEF || strcmp(strtab + s.st_name, "error"))
                continue;
            const char *version = versionName(versym[index]);
            if (!version || strncmp(version, "GLIBC_", 6))
                continue;
            if (maxWriteSlot(reinterpret_cast<uintptr_t *>(f.base + r[i].r_offset), maxError))
                ++count;
        }
    };
    table(rela, relaSize);
    table(jmprel, pltSize);
    return count;
}

} // namespace

// From maxloads.cpp: after Max has loaded files (and from its timer).
void maxObjectsLoaded()
{
    if (!on)
        return;
    // Not waiting: a thread holding this can be waiting for the loader's lock below while the thread
    // that holds that lock (a dlopen whose constructors call the runtime) comes here. A call skipped
    // is made up by the next one (each load, and maxloads.cpp's timer).
    std::unique_lock<std::mutex> guard(lock, std::try_to_lock);
    if (!guard.owns_lock())
        return;
    if (!maxError) {
        void *runtime = nullptr;
        for (link_map *lm = static_cast<link_map *>(dlopen(nullptr, RTLD_NOW)); lm && !runtime; lm = lm->l_next) {
            const char *slash = lm->l_name ? strrchr(lm->l_name, '/') : nullptr;
            if (slash && !strcmp(slash + 1, "libMaxPlugLib.so"))
                runtime = dlopen(lm->l_name, RTLD_LAZY | RTLD_NOLOAD);
        }
        if (!runtime)
            return;
        maxError = reinterpret_cast<uintptr_t>(dlsym(runtime, "error"));
        dlclose(runtime);
        if (!maxError) {
            on = false;
            menufixTrace("maxerror: Max's error() not found, off\n");
            return;
        }
    }
    std::vector<File> fresh;
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) {
            const uintptr_t key = info->dlpi_addr + uintptr_t(info->dlpi_phdr);
            if (isMaxFile(info->dlpi_name) && done.insert(key).second)
                static_cast<std::vector<File> *>(data)->push_back(
                    {key, info->dlpi_addr, info->dlpi_phdr, info->dlpi_phnum, info->dlpi_name});
            return 0;
        },
        &fresh);
    int files = 0, slots = 0;
    for (const File &f : fresh) {
        // A file another thread is still loading is listed before it is relocated, and relocating
        // would undo the change: dlopen waits for that load to finish (the loader's lock); RTLD_LAZY
        // so that it binds nothing itself. Not loaded (yet): tried again next time.
        void *h = dlopen(f.name.c_str(), RTLD_LAZY | RTLD_NOLOAD);
        if (!h) {
            done.erase(f.key);
            continue;
        }
        if (const int n = fix(f)) {
            ++files;
            slots += n;
        }
        dlclose(h);
    }
    if (files)
        menufixTrace("maxerror: %d file(s), %d error() reference(s) to Max's\n", files, slots);
}

// From the shim's start-up (menufix.cpp).
void installMaxErrorFix()
{
    const char *off = getenv("LIVE_MAX_ERRORS");
    if ((off && !strcmp(off, "0")) || liveBuild() == LiveBuild::Unknown)
        return;
    on = true;
    startMaxLoads();
}
