/* SPDX-License-Identifier: BSL-1.0 */
/* HLSL 6.6 made DXIL by Microsoft's DXC: dxcompiler.dll compiles, and
   dxil.dll validates and signs what it writes, without which Direct3D 12
   refuses it. Both are loaded at the first use, so nothing else of the
   library needs them; DXIL is written on Windows only. It is shader model
   6.5's: nothing the text says needs more, and 6.5 is what Fluxion RHI's
   Direct3D 12 backend asks a card for and what Windows 10's own Direct3D
   12 runs. */
#include "internal.h"

#ifndef _WIN32

const uint8_t *emit_dxil(Ctx *c, const char *hlsl, size_t length, int stage, const char *directory, size_t *count,
                         const char **reason) {
    (void)c, (void)hlsl, (void)length, (void)stage, (void)directory, (void)count;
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

enum { LOAD_WITH_ALTERED_SEARCH_PATH = 0x8, MODULE_FROM_ADDRESS = 0x4, MODULE_UNCHANGED_REFCOUNT = 0x2, CODE_PAGE_UTF8 = 65001 };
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

const uint8_t *emit_dxil(Ctx *c, const char *hlsl, size_t length, int stage, const char *directory, size_t *count,
                         const char **reason) {
    /* Shader model 6.5, for every stage alike. */
    static const wchar_t *const profiles[STAGE_COUNT] = { L"vs_6_5", L"ps_6_5", L"cs_6_5", L"as_6_5", L"ms_6_5" };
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
    const wchar_t *arguments[] = { L"-E", L"main", L"-T", profiles[stage], L"-O3", L"-HV", L"2021", L"-Qstrip_debug", L"-Qstrip_reflect" };
    Source source = { hlsl, length, CODE_PAGE_UTF8 };
    Result *result = 0;
    HResult called = compiler->v->compile(compiler, &source, arguments, sizeof arguments / sizeof *arguments, 0, &result_interface,
                                          (void **)&result);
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
    } else {
        *reason = result->v->errors(result, &blob) >= 0 && blob ? kept_text(c, blob) : "DXC failed and said nothing";
    }
    if (blob) blob->v->release(blob);
    result->v->release(result);
    return out;
}

#endif
