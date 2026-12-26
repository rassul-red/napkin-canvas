// The numbers threads of a process share. Blood has no variables that belong to the process.
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <mach/vm_statistics.h>
#include <malloc/malloc.h>
#include <sys/mman.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

static _Atomic uint64_t numbers[8];
static _Atomic int taken[4];

// glibc and Blood's runtime keep blocks of up to 32 MB in the heap of the thread that freed them, so every thread that ever
// drew held on to a canvas. From here on blocks of 4 MB and more go back at once: with twenty slides, eight at a time, 139 MB
// at most and 101 at rest became 117 and 65. With 1 MB instead of 4 they take a quarter longer.
void nk_large_blocks_go_back(void) {
#if defined(__GLIBC__)
    const char* asked = getenv("GLIBC_TUNABLES");
    if (getenv("MALLOC_MMAP_THRESHOLD_") || getenv("MALLOC_TRIM_THRESHOLD_") || (asked && strstr(asked, "_threshold"))) return;
    mallopt(M_MMAP_THRESHOLD, 4 << 20);
    mallopt(M_TRIM_THRESHOLD, 4 << 20);
#endif
}

// macOS's malloc keeps what was freed: a server that had taken 1,200 screenshots of heavy pages held 450 MB, of which it used 60.
// Told to spare memory it holds 72 at most, and shots take as long. It reads that once, before `main`, so the program starts
// itself again in the same process. Whoever sets the variable decides, 0 turns it off. Call it before threads and files.
void nk_start_sparing(void) {
#if defined(__APPLE__)
    const char* name = "MallocSpaceEfficient";
    char path[4096];
    uint32_t room = sizeof path;
    if (getenv(name)) {
        // Not for the programs this one starts
        unsetenv(name);
        return;
    }
    if (_NSGetExecutablePath(path, &room) != 0 || setenv(name, "1", 1) != 0) return;
    execv(path, *_NSGetArgv());
    unsetenv(name);
#endif
}

// macOS keeps every size of large block that was ever freed, with its pages, and malloc_zone_pressure_relief leaves them there:
// twenty slides in eight sizes, eight at a time, held 538 MB. A block about to be freed gets fresh pages, which take no memory
// until they are written. The block stays malloc's. Small ones are not worth the call.
void nk_empty_pages(void* block, size_t bytes) {
#if defined(__APPLE__)
    if (bytes < 1 << 20) return;
    uintptr_t page = (uintptr_t)getpagesize(), from = ((uintptr_t)block + page - 1) / page * page, to = ((uintptr_t)block + bytes) / page * page;
    if (to > from) mmap((void*)from, to - from, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, VM_MAKE_TAG(VM_MEMORY_MALLOC_LARGE), 0);
#else
    (void)block, (void)bytes;
#endif
}

void nk_empty_words(uint32_t* block, size_t words) { nk_empty_pages(block, words * 4); }

// Sets a number that is still 0; returns what it is then.
uint64_t nk_shared(int32_t slot, uint64_t value) {
    uint64_t none = 0;
    if (value && atomic_compare_exchange_strong(&numbers[slot & 7], &none, value)) return value;
    return atomic_load(&numbers[slot & 7]);
}
// 1 for the first who asks, 0 for all others.
int32_t nk_claim(int32_t slot) { return !atomic_exchange(&taken[slot & 3], 1); }
// 1, 2, 3 and so on, never 0.
uint32_t nk_count_on(void) {
    static _Atomic uint32_t last;
    uint32_t n = atomic_fetch_add(&last, 1) + 1;
    return n ? n : atomic_fetch_add(&last, 1) + 1;
}

#ifdef __GLIBC__
// glibc has a heap for every thread, up to eight per core, and what one has free no other can use: with a thread per
// connection that was most of the server's memory. With 16 shots take as long as without a limit; with 8 pages of
// photos were slower.
__attribute__((constructor)) static void few_heaps(void) {
    const char* asked = getenv("GLIBC_TUNABLES");
    if (!getenv("MALLOC_ARENA_MAX") && !(asked && strstr(asked, "arena_max"))) mallopt(M_ARENA_MAX, 16);
}
#endif
// Large blocks that were freed stay with the process until it is asked for them.
void nk_give_back(void) {
#if defined(__APPLE__)
    malloc_zone_pressure_relief(0, 0);
#elif defined(__GLIBC__)
    malloc_trim(0);
#endif
}

// Bytes of physical memory. 0 when the system will not say. The old sysconf numbers were glibc's, so musl, the BSDs and
// Windows all answered 0 or the wrong thing.
uint64_t nk_total_memory_bytes(void) {
#if defined(_WIN32)
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (!GlobalMemoryStatusEx(&st)) return 0;
    return (uint64_t)st.ullTotalPhys;
#else
    long pages = sysconf(_SC_PHYS_PAGES);
    long size = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || size <= 0) return 0;
    uint64_t p = (uint64_t)pages, s = (uint64_t)size;
    if (s != 0 && p > UINT64_MAX / s) return 0;
    return p * s;
#endif
}

#if !defined(_WIN32)
// Copies `text`, including its NUL, into `out` when it fits. 0 when it does not, and `out` is left alone.
static int copy_capped(const char* text, char* out, int cap) {
    if (!text || !out || cap <= 1) return 0;
    size_t n = strlen(text);
    if (n + 1 > (size_t)cap) return 0;
    memcpy(out, text, n + 1);
    return 1;
}
#endif

#if defined(_WIN32)
// Blood passes the slice length as a size_t. On x64 that shares a register with this int, and every buffer we hand it is 4096.
static int wide_to_utf8(const wchar_t* text, char* out, int cap) {
    if (!text || !out || cap <= 1) return 0;
    int flags = WC_ERR_INVALID_CHARS;
    int n = WideCharToMultiByte(CP_UTF8, flags, text, -1, NULL, 0, NULL, NULL);
    if (n <= 0) n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (n <= 0 || n > cap) return 0;
    int wrote = WideCharToMultiByte(CP_UTF8, flags, text, -1, out, cap, NULL, NULL);
    if (wrote != n) wrote = WideCharToMultiByte(CP_UTF8, 0, text, -1, out, cap, NULL, NULL);
    return wrote == n && out[n - 1] == 0;
}

static wchar_t* utf8_to_wide(const char* path) {
    if (!path) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t* w = (wchar_t*)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n) != n) {
        free(w);
        return NULL;
    }
    return w;
}

static int drive_letter(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

// `\\?\C:\...` becomes `C:\...`. `\\?\UNC\server\share` becomes `\\server\share`. A volume GUID keeps its prefix: stripping
// it makes a path the system will not open.
static void strip_extended(wchar_t* w) {
    if (!(w[0] == L'\\' && w[1] == L'\\' && w[2] == L'?' && w[3] == L'\\')) return;
    if ((w[4] == L'U' || w[4] == L'u') && (w[5] == L'N' || w[5] == L'n') && (w[6] == L'C' || w[6] == L'c') && w[7] == L'\\') {
        w[0] = L'\\';
        memmove(w + 1, w + 7, (wcslen(w + 7) + 1) * sizeof(wchar_t));
        return;
    }
    if (drive_letter(w[4]) && w[5] == L':') memmove(w, w + 4, (wcslen(w + 4) + 1) * sizeof(wchar_t));
}

// `\\?\` refuses `/`. Relative names stay relative: CreateFile already resolves them.
static wchar_t* extended_path(const wchar_t* w) {
    if (w[0] == L'\\' && w[1] == L'\\' && w[2] == L'?') return NULL;
    int unc = (w[0] == L'\\' || w[0] == L'/') && (w[1] == L'\\' || w[1] == L'/');
    int drive = drive_letter(w[0]) && w[1] == L':';
    if (!unc && !drive) return NULL;
    size_t n = wcslen(w);
    size_t extra = unc ? 6 : 4;
    wchar_t* o = (wchar_t*)malloc((n + extra + 1) * sizeof(wchar_t));
    if (!o) return NULL;
    size_t j = 0;
    o[j++] = L'\\';
    o[j++] = L'\\';
    o[j++] = L'?';
    o[j++] = L'\\';
    size_t i = 0;
    if (unc) {
        o[j++] = L'U';
        o[j++] = L'N';
        o[j++] = L'C';
        o[j++] = L'\\';
        i = 2;
    }
    for (; i < n; i++) o[j++] = (w[i] == L'/') ? L'\\' : w[i];
    o[j] = 0;
    return o;
}

static HANDLE open_existing(const wchar_t* w) {
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = CreateFileW(w, 0, share, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h != INVALID_HANDLE_VALUE) return h;
    wchar_t* long_path = extended_path(w);
    if (!long_path) return INVALID_HANDLE_VALUE;
    h = CreateFileW(long_path, 0, share, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(long_path);
    return h;
}

static int path_exists(const wchar_t* w) {
    if (GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES) return 1;
    wchar_t* long_path = extended_path(w);
    if (!long_path) return 0;
    DWORD attr = GetFileAttributesW(long_path);
    free(long_path);
    return attr != INVALID_FILE_ATTRIBUTES;
}

// Used when the file is there but a sharing or access check refused the handle. This does not follow a junction.
static int full_existing(const wchar_t* w, char* out, int cap) {
    if (!path_exists(w)) return 0;
    size_t room = wcslen(w) + 4096;
    if (room < 32768) room = 32768;
    wchar_t* buf = (wchar_t*)malloc(room * sizeof(wchar_t));
    if (!buf) return 0;
    wchar_t* got = _wfullpath(buf, w, room);
    int ok = 0;
    if (got) {
        strip_extended(got);
        ok = wide_to_utf8(got, out, cap);
    }
    free(buf);
    return ok;
}
#endif

// The directory a large temporary file may use. Windows asks `GetTempPathW` (TMP, TEMP, then the user profile), in UTF-8,
// so a name such as `C:\Users\alice\AppData\Local\Temp` survives. Other systems keep `/tmp`, which is what callers already used.
// 1 and a NUL-terminated path in `out`. 0 when it will not fit. Blood passes the slice length as a size_t in `cap`'s register.
int nk_temp_dir(char* out, int cap) {
    if (!out || cap <= 1) return 0;
#if defined(_WIN32)
    DWORD guess = GetTempPathW(0, NULL);
    if (guess == 0 || guess > 32768) return 0;
    wchar_t* w = (wchar_t*)malloc((size_t)guess * sizeof(wchar_t));
    if (!w) return 0;
    DWORD n = GetTempPathW(guess, w);
    if (n == 0 || n >= guess) {
        free(w);
        return 0;
    }
    while (n > 1 && (w[n - 1] == L'\\' || w[n - 1] == L'/')) {
        if (n == 3 && drive_letter(w[0]) && w[1] == L':') break;
        w[--n] = 0;
    }
    int ok = wide_to_utf8(w, out, cap);
    free(w);
    return ok;
#else
    return copy_capped("/tmp", out, cap);
#endif
}

// 1 and a NUL-terminated path in `out` when `path` exists. 0 when it does not, or when `out` is too small: nothing is written
// past `cap`. Symlinks and junctions are resolved when the system will open the target.
int nk_realpath(const char* path, char* out, int cap) {
    if (!path || !path[0] || !out || cap <= 1) return 0;
#if defined(_WIN32)
    wchar_t* w = utf8_to_wide(path);
    if (!w) return 0;
    HANDLE h = open_existing(w);
    if (h == INVALID_HANDLE_VALUE) {
        int ok = full_existing(w, out, cap);
        free(w);
        return ok;
    }
    DWORD need = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    if (need == 0) {
        CloseHandle(h);
        int ok = full_existing(w, out, cap);
        free(w);
        return ok;
    }
    wchar_t* buf = (wchar_t*)malloc((size_t)need * sizeof(wchar_t));
    if (!buf) {
        CloseHandle(h);
        free(w);
        return 0;
    }
    DWORD got = GetFinalPathNameByHandleW(h, buf, need, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    free(w);
    if (got == 0 || got >= need) {
        free(buf);
        return 0;
    }
    strip_extended(buf);
    int ok = wide_to_utf8(buf, out, cap);
    free(buf);
    return ok;
#else
    char* resolved = realpath(path, NULL);
    if (!resolved) return 0;
    int ok = copy_capped(resolved, out, cap);
    free(resolved);
    return ok;
#endif
}
