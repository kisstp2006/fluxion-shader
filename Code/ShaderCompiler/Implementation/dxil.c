/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* HLSL 6.6 made DXIL by Microsoft's DXC: dxcompiler.dll compiles, and
   dxil.dll validates and signs what it writes, without which Direct3D 12
   refuses it. Both are loaded at the first use, so nothing else of the
   library needs them; DXIL is written on Windows only. It is shader model
   6.5's: nothing the text says needs more, and 6.5 is what Fluxion RHI's
   Direct3D 12 backend asks a card for and what Windows 10's own Direct3D
   12 runs. What DXC wrote is kept in the options' dxil_cache, where there
   is one, under a SHA-256 of what it was given: Windows' own, from
   bcrypt.dll. */
#include "internal.h"

#ifndef _WIN32

const uint8_t *emit_dxil(Ctx *c, const char *hlsl, size_t length, int stage, const char *directory, const fx_shader_cache *cache,
                         size_t *count, const char **reason) {
    (void)c, (void)hlsl, (void)length, (void)stage, (void)directory, (void)cache, (void)count;
    *reason = "DXIL is written on Windows, where DXC runs";
    return 0;
}

#else

#include <stddef.h>

/* What of Windows this needs, declared here: the core includes no system
   header. */
#define WINAPI __stdcall
__declspec(dllimport) void *WINAPI LoadLibraryExW(const wchar_t *name, void *file, uint32_t flags);
__declspec(dllimport) void *WINAPI GetProcAddress(void *module, const char *name);
__declspec(dllimport) int WINAPI GetModuleHandleExW(uint32_t flags, const wchar_t *name, void **module);
__declspec(dllimport) uint32_t WINAPI GetModuleFileNameW(void *module, wchar_t *path, uint32_t capacity);
__declspec(dllimport) int WINAPI MultiByteToWideChar(uint32_t page, uint32_t flags, const char *text, int length, wchar_t *wide,
                                                     int capacity);

enum { LOAD_WITH_ALTERED_SEARCH_PATH = 0x8, LOAD_FROM_SYSTEM32 = 0x800, MODULE_FROM_ADDRESS = 0x4, MODULE_UNCHANGED_REFCOUNT = 0x2,
       CODE_PAGE_UTF8 = 65001 };
enum { PATH_CAPACITY = 1024, NAME_ROOM = 16 };

typedef int32_t HResult;
typedef struct Guid { uint32_t data1; uint16_t data2, data3; uint8_t data4[8]; } Guid;

static const Guid compiler_class = { 0x73e22d93, 0xe6ce, 0x47f3, { 0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0 } };
static const Guid compiler3_interface = { 0x228b4687, 0x5a6a, 0x4730, { 0x90, 0x0c, 0x97, 0x02, 0xb2, 0x20, 0x3f, 0x54 } };
static const Guid result_interface = { 0x58346cda, 0xdde7, 0x4497, { 0x94, 0x61, 0x6f, 0x87, 0xaf, 0x5e, 0x06, 0x59 } };

/* The COM interfaces as far as they are used: IDxcBlob, IDxcResult (its
   IDxcOperationResult part) and IDxcCompiler3. */
typedef struct Blob Blob;
struct Blob {
    const struct {
        HResult(WINAPI *query_interface)(Blob *, const Guid *, void **);
        uint32_t(WINAPI *add_ref)(Blob *);
        uint32_t(WINAPI *release)(Blob *);
        void *(WINAPI *pointer)(Blob *);
        size_t(WINAPI *size)(Blob *);
    } *v;
};

typedef struct Result Result;
struct Result {
    const struct {
        HResult(WINAPI *query_interface)(Result *, const Guid *, void **);
        uint32_t(WINAPI *add_ref)(Result *);
        uint32_t(WINAPI *release)(Result *);
        HResult(WINAPI *status)(Result *, HResult *);
        HResult(WINAPI *result)(Result *, Blob **);
        HResult(WINAPI *errors)(Result *, Blob **);
    } *v;
};

typedef struct Source { const void *pointer; size_t size; uint32_t encoding; } Source;

typedef struct Compiler Compiler;
struct Compiler {
    const struct {
        HResult(WINAPI *query_interface)(Compiler *, const Guid *, void **);
        uint32_t(WINAPI *add_ref)(Compiler *);
        uint32_t(WINAPI *release)(Compiler *);
        HResult(WINAPI *compile)(Compiler *, const Source *, const wchar_t **arguments, uint32_t count, void *includes,
                                 const Guid *interface, void **out);
    } *v;
};

typedef HResult(WINAPI *CreateInstance)(const Guid *class_id, const Guid *interface, void **out);

/* DxcCreateInstance, once DXC is loaded: for as long as the process runs. */
static CreateInstance create_instance;

/* The folder this library is in, with its last separator: its length. */
static uint32_t own_folder(wchar_t *path) {
    void *self;
    if (!GetModuleHandleExW(MODULE_FROM_ADDRESS | MODULE_UNCHANGED_REFCOUNT, (const wchar_t *)(uintptr_t)&emit_dxil, &self)) return 0;
    uint32_t n = GetModuleFileNameW(self, path, PATH_CAPACITY);
    if (!n || n >= PATH_CAPACITY) return 0;
    while (n && path[n - 1] != '\\' && path[n - 1] != '/') n--;
    return n;
}

static uint32_t given_folder(const char *directory, wchar_t *path) {
    int n = MultiByteToWideChar(CODE_PAGE_UTF8, 0, directory, -1, path, PATH_CAPACITY - NAME_ROOM);
    if (n <= 1) return 0;
    uint32_t length = (uint32_t)n - 1;
    if (path[length - 1] != '\\' && path[length - 1] != '/') path[length++] = '\\';
    return length;
}

/* A DLL from the folder in `path`'s first `folder` characters, or by name
   from wherever Windows looks when that is 0. */
static void *load_from(wchar_t *path, uint32_t folder, const wchar_t *name) {
    uint32_t n = folder;
    while (*name) path[n++] = *name++;
    path[n] = 0;
    return LoadLibraryExW(path, 0, folder ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
}

static CreateInstance load_dxc(const char *directory) {
    if (create_instance) return create_instance;
    wchar_t path[PATH_CAPACITY];
    uint32_t folder = directory ? given_folder(directory, path) : own_folder(path);
    void *compiler = 0;
    for (int attempt = 0; attempt < 2 && !compiler; attempt++) {
        uint32_t at = attempt == 0 ? folder : 0;
        if (attempt == 0 && !folder) continue;
        /* The validator first: DXC signs with the dxil.dll already loaded. */
        if (load_from(path, at, L"dxil.dll")) compiler = load_from(path, at, L"dxcompiler.dll");
    }
    if (!compiler) return 0;
    void *procedure = GetProcAddress(compiler, "DxcCreateInstance");
    CreateInstance create = 0;
    memcpy(&create, &procedure, sizeof create);
    return create_instance = create;
}

/* bcrypt.dll's hashing, as far as it is used: SHA-256 through its
   pseudo-handle, which needs no provider opened. The library is loaded once
   and kept; its functions are looked up for each key, so that threads that
   compile at once share nothing of this file's. */
typedef int32_t(WINAPI *CreateHash)(void *algorithm, void **hash, uint8_t *object, uint32_t object_size, const uint8_t *secret,
                                    uint32_t secret_size, uint32_t flags);
typedef int32_t(WINAPI *HashData)(void *hash, const uint8_t *input, uint32_t size, uint32_t flags);
typedef int32_t(WINAPI *FinishHash)(void *hash, uint8_t *output, uint32_t size, uint32_t flags);
typedef int32_t(WINAPI *DestroyHash)(void *hash);
#define SHA256_ALGORITHM ((void *)(uintptr_t)0x41)

typedef struct Hashing { CreateHash create; HashData data; FinishHash finish; DestroyHash destroy; void *hash; } Hashing;

static bool start_hashing(Hashing *h) {
    void *library = 0;
    if (!GetModuleHandleExW(MODULE_UNCHANGED_REFCOUNT, L"bcrypt.dll", &library)) library = LoadLibraryExW(L"bcrypt.dll", 0, LOAD_FROM_SYSTEM32);
    if (!library) return false;
    void *create = GetProcAddress(library, "BCryptCreateHash"), *data = GetProcAddress(library, "BCryptHashData");
    void *finish = GetProcAddress(library, "BCryptFinishHash"), *destroy = GetProcAddress(library, "BCryptDestroyHash");
    if (!create || !data || !finish || !destroy) return false;
    memcpy(&h->create, &create, sizeof create), memcpy(&h->data, &data, sizeof data);
    memcpy(&h->finish, &finish, sizeof finish), memcpy(&h->destroy, &destroy, sizeof destroy);
    h->hash = 0;
    return h->create(SHA256_ALGORITHM, &h->hash, 0, 0, 0, 0, 0) >= 0;
}

static bool hash_part(Hashing *h, const void *bytes, size_t size) {
    for (const uint8_t *at = bytes; size;) {
        uint32_t part = size > 0x40000000u ? 0x40000000u : (uint32_t)size;
        if (h->data(h->hash, at, part, 0) < 0) return false;
        at += part, size -= part;
    }
    return true;
}

/* Shader model 6.5, for every stage alike; and what DXC is told beside the
   entry point and the profile. Arrays of their own size, so that the key
   takes them in whole. */
static const wchar_t profiles[STAGE_COUNT][7] = { L"vs_6_5", L"ps_6_5", L"cs_6_5", L"as_6_5", L"ms_6_5" };
static const wchar_t settings[][16] = { L"-O3", L"-HV", L"2021", L"-Qstrip_debug", L"-Qstrip_reflect" };
enum { SETTING_COUNT = sizeof settings / sizeof *settings, ARGUMENT_COUNT = 4 + SETTING_COUNT };

/* The key DXIL is kept under: a tag, the profile, DXC's settings and the
   HLSL, so that what would compile differently is never found under it. */
static bool dxil_key(int stage, const char *hlsl, size_t length, uint8_t key[32]) {
    static const char tag[] = "fluxion-shader dxil 1";
    Hashing h;
    if (!start_hashing(&h)) return false;
    bool hashed = hash_part(&h, tag, sizeof tag) && hash_part(&h, profiles[stage], sizeof profiles[stage]) &&
                  hash_part(&h, settings, sizeof settings) && hash_part(&h, hlsl, length) && h.finish(h.hash, key, 32, 0) >= 0;
    h.destroy(h.hash);
    return hashed;
}

/* DXIL kept under key, copied into the module's memory; null for none. A
   cache's bytes that are not a container are passed over and written anew. */
static const uint8_t *kept_dxil(Ctx *c, const fx_shader_cache *cache, const uint8_t key[32], size_t *count) {
    const void *bytes = 0;
    size_t size = 0;
    if (!cache->load(cache->context, key, &bytes, &size) || !bytes) return 0;
    const uint8_t *out = size > 4 && memcmp(bytes, "DXBC", 4) == 0 ? arena_dup(c->keep, bytes, size) : 0;
    if (cache->release) cache->release(cache->context, bytes);
    if (out) *count = size;
    return out;
}

/* DXC's messages, kept for the log. */
static const char *kept_text(Ctx *c, Blob *blob) {
    const char *text = blob->v->pointer(blob);
    size_t n = blob->v->size(blob);
    while (n && (text[n - 1] == 0 || text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
    char *copy = arena_alloc(c->keep, n + 1);
    if (!copy) return "";
    if (n) memcpy(copy, text, n);
    copy[n] = 0;
    return copy;
}

const uint8_t *emit_dxil(Ctx *c, const char *hlsl, size_t length, int stage, const char *directory, const fx_shader_cache *cache,
                         size_t *count, const char **reason) {
    uint8_t key[32];
    bool keyed = cache && cache->load && cache->store && dxil_key(stage, hlsl, length, key);
    const uint8_t *kept = keyed ? kept_dxil(c, cache, key, count) : 0;
    if (kept) return kept;
    CreateInstance create = load_dxc(directory);
    if (!create) {
        *reason = "dxcompiler.dll and dxil.dll are neither in dxc_directory, beside this library nor where Windows looks";
        return 0;
    }
    Compiler *compiler = 0;
    if (create(&compiler_class, &compiler3_interface, (void **)&compiler) < 0 || !compiler) {
        *reason = "DXC would not start";
        return 0;
    }
    const wchar_t *arguments[ARGUMENT_COUNT] = { L"-E", L"main", L"-T", profiles[stage] };
    for (int i = 0; i < SETTING_COUNT; i++) arguments[4 + i] = settings[i];
    Source source = { hlsl, length, CODE_PAGE_UTF8 };
    Result *result = 0;
    HResult called = compiler->v->compile(compiler, &source, arguments, ARGUMENT_COUNT, 0, &result_interface, (void **)&result);
    compiler->v->release(compiler);
    if (called < 0 || !result) {
        *reason = "DXC would not compile";
        return 0;
    }
    HResult status = -1;
    Blob *blob = 0;
    const uint8_t *out = 0;
    if (result->v->status(result, &status) >= 0 && status >= 0 && result->v->result(result, &blob) >= 0 && blob) {
        size_t n = blob->v->size(blob);
        out = arena_dup(c->keep, blob->v->pointer(blob), n);
        *count = n;
        if (out && keyed) cache->store(cache->context, key, out, n);
    } else {
        *reason = result->v->errors(result, &blob) >= 0 && blob ? kept_text(c, blob) : "DXC failed and said nothing";
    }
    if (blob) blob->v->release(blob);
    result->v->release(result);
    return out;
}

#endif
