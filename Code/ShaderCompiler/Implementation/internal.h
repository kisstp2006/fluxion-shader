/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* What the parts of the C core share: memory, the tree, the context. Not
   installed; include/fluxion_shader.h is the API. */
#ifndef FX_SHADER_INTERNAL_H
#define FX_SHADER_INTERNAL_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../fluxion_shader.h"
#include "fluxion_text.h"

/* ------------------------------------------------------------------ memory */

/* Bump allocation from chunks the caller's realloc hands out. A failed
   request sets `failed` and returns null; whoever asked stops. */
typedef struct Chunk { struct Chunk *next; size_t size; } Chunk;
typedef struct Arena {
    const fx_shader_allocator *alloc;
    Chunk *chunks;
    char *at, *end;
    bool failed;
} Arena;

void *arena_grab(Arena *a, size_t size); /* the slow path: a new chunk */
static inline void *arena_alloc(Arena *a, size_t size) {
    size = (size + 7) & ~(size_t)7;
    if ((size_t)(a->end - a->at) >= size) {
        void *p = a->at;
        a->at += size;
        return p;
    }
    return arena_grab(a, size);
}
void arena_free_all(Arena *a);
void *arena_dup(Arena *a, const void *p, size_t size);

/* A growable array in an arena: `items` of `n`, room for `cap`. */
typedef struct Vec { void *items; uint32_t n, cap; } Vec;
bool vec_grow(Arena *a, Vec *v, size_t elem, uint32_t want);
#define VEC_PUSH(arena, v, T) \
    (((v)->n < (v)->cap || vec_grow((arena), (v), sizeof(T), (v)->n + 1)) ? &((T *)(v)->items)[(v)->n++] : (T *)0)

/* Bytes, for the text targets and the log. */
typedef struct Buf { char *p; size_t n, cap; Arena *arena; } Buf;
bool buf_reserve(Buf *b, size_t more);
static inline void put_bytes(Buf *b, const char *s, size_t n) {
    if (b->cap - b->n < n && !buf_reserve(b, n)) return;
    memcpy(b->p + b->n, s, n);
    b->n += n;
}
static inline void put_c(Buf *b, char c) {
    if (b->n == b->cap && !buf_reserve(b, 1)) return;
    b->p[b->n++] = c;
}
/* No strlen: the static core has no C library to take it from. */
static inline void put(Buf *b, const char *s) {
    while (*s) put_c(b, *s++);
}
void put_u(Buf *b, uint64_t v);

static inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* A piece of the source. */
typedef struct Str { const char *p; uint32_t n; } Str;
static inline bool str_eq(Str a, Str b) { return a.n == b.n && memcmp(a.p, b.p, a.n) == 0; }
static inline bool str_is(Str a, const char *z) {
    for (uint32_t i = 0; i < a.n; i++)
        if (!z[i] || z[i] != a.p[i]) return false;
    return z[a.n] == 0;
}
static inline void put_str(Buf *b, Str s) { put_bytes(b, s.p, s.n); }

/* ------------------------------------------------------------------- types */

enum {
    T_VOID, T_BOOL, T_INT, T_FLOAT, T_VEC2, T_VEC3, T_VEC4, T_MAT2, T_MAT3, T_MAT4, T_UINT,
    T_IVEC2, T_IVEC3, T_IVEC4, T_UVEC2, T_UVEC3, T_UVEC4,
    T_TEXTURE2D, T_TEXTURE2D_SHADOW, T_TEXTURE3D, T_TEXTURE2D_ARRAY, T_TEXTURE_CUBE,
    T_IMAGE2D, T_IMAGE3D, T_IMAGE2D_ARRAY,
    T_SAMPLER, /* the table's samplers, `sampler samplers[];`: picked apart from its textures */
    T_RAYTREE,   /* the triangles rays are followed through, `raytree world : 0;`: only `ray_begin` takes it */
    T_RAY_QUERY, /* a ray being followed, a local: only the ray builtins take it */
    T_COUNT, /* the types the source names; what follows never has a value */
    T_STRUCT = T_COUNT, /* a buffer's element that is a struct: only its fields are read */
    T_BUFFER,           /* a buffer, by name or out of a table: only its elements are read */
    T_ALL
};
extern const char *const type_name[T_ALL];  /* as the source spells it */
extern const char *const type_glsl[T_ALL];
extern const char *const type_hlsl[T_ALL];
int type_from_name(Str s); /* -1 for none */
bool ty_scalar(int t);
bool ty_vector(int t);     /* of floats */
bool ty_ivector(int t);    /* of whole numbers */
bool ty_integer(int t);
bool ty_any_vector(int t);
bool ty_matrix(int t);
bool ty_texture(int t);
static inline bool ty_bound(int t) { return ty_texture(t) || t == T_SAMPLER; } /* bound, never a value */
static inline bool ty_ray(int t) { return t == T_RAYTREE || t == T_RAY_QUERY; } /* named to a ray builtin, never a value */
bool ty_image(int t);
bool ty_numeric(int t);
int ty_base(int t);        /* the scalar it is made of */
int ty_vector_of(int base, uint32_t width); /* -1 for none */
uint32_t ty_components(int t);
uint32_t ty_dimension(int t);
int ty_coordinate(int t);
uint32_t ty_size_in_block(int t);
uint32_t ty_align_in_block(int t);
uint32_t ty_align_in_buffer(int t); /* std430; a matrix's, the bytes from one column to the next */
uint32_t ty_size_in_buffer(int t);  /* std430 */
int ty_image_place(int t);          /* the ivec an image's texel is chosen by */
static inline uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

/* Where Fluxion RHI binds what a shader reads and writes beside its blocks
   and textures: eight storage buffer slots, readonly or not, then four image
   slots after them (HLSL `u8` on, SPIR-V binding 8 on, in the storage set);
   and one table of textures and samplers, picked by separate indices, in
   HLSL space 1 (`t0` and `s0`) and the bindless set (samplers at binding 0,
   textures at 1), since Direct3D 12's sampler heap holds 2048 samplers and a
   sampler a texture does not scale. A raytree is after the images in the
   storage set, and in HLSL a `t` of a space no other resource is in. */
enum {
    STORAGE_BUFFER_SLOTS = 8,
    IMAGE_SLOTS = 4,
    IMAGE_BINDING_BASE = STORAGE_BUFFER_SLOTS,
    TABLE_SPACE = 1,
    TABLE_SAMPLER_BINDING = 0,
    TABLE_TEXTURE_BINDING = 1,
    RAYTREE_SLOTS = 1,
    RAYTREE_BINDING_BASE = IMAGE_BINDING_BASE + IMAGE_SLOTS,
    RAYTREE_SPACE = 2
};

/* What a writable image holds, as the source spells it: the components it
   reads and writes, and how each target names it. */
enum {
    F_RGBA32F, F_RGBA16F, F_RGBA8, F_RGBA8_SNORM, F_RG32F, F_RG16F, F_R32F, F_R16F, F_R11G11B10F, F_RGB10A2,
    F_RGBA32UI, F_RG32UI, F_R32UI, F_RGBA32I, F_R32I,
    F_COUNT
};
typedef struct Format {
    const char *name, *hlsl; /* `rgba16f`; the template argument, `float4` */
    uint8_t value;           /* the type a texel reads as */
    uint8_t spirv;           /* SPIR-V's ImageFormat */
    bool extended;           /* SPIR-V's StorageImageExtendedFormats */
} Format;
extern const Format formats[F_COUNT];
int format_find(Str name); /* -1 for none */

/* ------------------------------------------------------------------ tokens */

enum {
    K_L_PAREN, K_R_PAREN, K_L_BRACE, K_R_BRACE, K_L_BRACKET, K_R_BRACKET, K_COMMA, K_SEMICOLON, K_COLON,
    K_DOT, K_QUESTION, K_PLUS, K_MINUS, K_STAR, K_SLASH, K_PERCENT, K_PLUS_EQUAL, K_MINUS_EQUAL,
    K_STAR_EQUAL, K_SLASH_EQUAL, K_EQUAL, K_EQUAL_EQUAL, K_BANG, K_BANG_EQUAL, K_LESS, K_LESS_EQUAL,
    K_GREATER, K_GREATER_EQUAL, K_AND_AND, K_OR_OR, K_AMP, K_PIPE, K_CARET, K_TILDE, K_LESS_LESS,
    K_GREATER_GREATER, K_AMP_EQUAL, K_PIPE_EQUAL, K_CARET_EQUAL, K_LESS_LESS_EQUAL, K_GREATER_GREATER_EQUAL,
    K_IDENTIFIER, K_NUMBER,
    K_ATTRIBUTE, K_VARYING, K_UNIFORM, K_CONST, K_PRIVATE, K_VERTEX, K_FRAGMENT, K_IF, K_ELSE, K_FOR,
    K_WHILE, K_RETURN, K_DISCARD, K_TRUE, K_FALSE,
    K_EOF,
    K_TEXT, /* `"Base colour"`, in a hint */
    K_BAD,  /* what the lexer has said is wrong: the parser says nothing more of it */
    K_COUNT
};
extern const char *const token_describe[K_COUNT];

/* --------------------------------------------------------------- builtins */

enum {
    B_SAMPLE, B_SAMPLE_LEVEL, B_SAMPLE_BIAS, B_SAMPLE_COMPARE, B_TEXEL_FETCH, B_TEXTURE_SIZE,
    B_ABS, B_FLOOR, B_CEIL, B_FRACT, B_SQRT, B_INVERSESQRT, B_SIN, B_COS, B_TAN, B_ASIN, B_ACOS, B_ATAN,
    B_EXP, B_LOG, B_EXP2, B_LOG2, B_SIGN, B_NORMALIZE, B_SATURATE, B_DDX, B_DDY,
    B_MIN, B_MAX, B_POW, B_MOD, B_STEP, B_ATAN2, B_REFLECT, B_CLAMP, B_MIX, B_SMOOTHSTEP,
    B_LENGTH, B_DISTANCE, B_DOT, B_CROSS, B_TRANSPOSE,
    /* What a compute, task or mesh stage brings, and what a buffer or an
       image says of itself. GLSL has none of them. */
    B_BUFFER_LENGTH, B_IMAGE_SIZE,
    B_ATOMIC_ADD, B_ATOMIC_MIN, B_ATOMIC_MAX, B_ATOMIC_AND, B_ATOMIC_OR, B_ATOMIC_XOR, B_ATOMIC_EXCHANGE,
    B_ATOMIC_COMPARE_EXCHANGE,
    B_GROUP_BARRIER, B_DEVICE_BARRIER, B_ALL_BARRIER,
    B_SET_MESH_OUTPUTS, B_DISPATCH_MESH,
    B_WAVE_LANE_COUNT, B_WAVE_LANE_INDEX, B_WAVE_IS_FIRST_LANE, B_WAVE_ANY, B_WAVE_ALL, B_WAVE_BALLOT,
    B_WAVE_COUNT_BITS, B_WAVE_PREFIX_COUNT_BITS, B_WAVE_READ_FIRST, B_WAVE_READ_LANE, B_WAVE_SUM, B_WAVE_PRODUCT,
    B_WAVE_MIN, B_WAVE_MAX, B_WAVE_AND, B_WAVE_OR, B_WAVE_XOR, B_WAVE_PREFIX_SUM, B_WAVE_PREFIX_PRODUCT,
    /* A ray: begun, taken on to its next candidate, a candidate kept, and
       whether it met anything; then what is read of the hit it kept, and of
       the candidate it is at, in the same order. */
    B_RAY_BEGIN, B_RAY_NEXT, B_RAY_ACCEPT, B_RAY_MET,
    B_RAY_DISTANCE, B_RAY_INSTANCE, B_RAY_GEOMETRY, B_RAY_TRIANGLE, B_RAY_CORNERS, B_RAY_FRONT,
    B_CANDIDATE_DISTANCE, B_CANDIDATE_INSTANCE, B_CANDIDATE_GEOMETRY, B_CANDIDATE_TRIANGLE, B_CANDIDATE_CORNERS, B_CANDIDATE_FRONT,
    B_COUNT
};
/* The first builtin no GLSL has, and the first atomic, barrier, wave and ray
   operation, by which a call is known for one. */
enum { B_FIRST_NEW = B_BUFFER_LENGTH };
static inline bool builtin_atomic(int b) { return b >= B_ATOMIC_ADD && b <= B_ATOMIC_COMPARE_EXCHANGE; }
static inline bool builtin_barrier(int b) { return b >= B_GROUP_BARRIER && b <= B_ALL_BARRIER; }
static inline bool builtin_wave(int b) { return b >= B_WAVE_LANE_COUNT && b <= B_WAVE_PREFIX_PRODUCT; }
static inline bool builtin_ray(int b) { return b >= B_RAY_BEGIN && b <= B_CANDIDATE_FRONT; }
/* How the arguments decide the result. */
enum {
    TY_COMPONENTWISE, TY_UNIFORM_WIDTH, TY_REDUCE, TY_CROSS, TY_SAMPLE, TY_SAMPLE_LEVEL, TY_SAMPLE_COMPARE, TY_TEXEL_FETCH,
    TY_TEXTURE_SIZE, TY_MATRIX,
    TY_BUFFER_LENGTH, TY_IMAGE_SIZE, TY_ATOMIC, TY_NOTHING, TY_COUNTS, TY_WAVE_QUERY, TY_WAVE_VOTE, TY_WAVE_VALUE,
    TY_WAVE_BITS, TY_RAY
};
/* How SPIR-V writes one: a GLSL.std.450 instruction, one by arity, a core
   opcode, or a short program of the emitter's. */
enum { L_EXT, L_EXT_BY_ARITY, L_CORE, L_RECIPE };
typedef struct Builtin {
    const char *name;
    uint8_t length; /* of `name`: builtin_find orders by it first */
    uint8_t min_args, max_args, typing;
    /* A text column: null for the source's own name, a name, or a template
       when it has `{`; `glsl2`/`hlsl2` is the name for two arguments. */
    const char *glsl, *hlsl, *hlsl2;
    uint8_t lower, widen, clamp01;
    uint16_t spirv, spirv2;
} Builtin;
extern const Builtin builtins[B_COUNT];
int builtin_find(Str name); /* -1 for none */

/* The words `ray_begin`'s last argument is made of, `ray_first_hit |
   ray_skip_back`, as bits: the numbers HLSL and SPIR-V both give them. */
enum { RAY_ALL_SOLID = 0x1, RAY_ALL_CANDIDATES = 0x2, RAY_FIRST_HIT = 0x4, RAY_SKIP_BACK = 0x10, RAY_SKIP_FRONT = 0x20 };
enum { RAY_WORD_COUNT = 5 };
typedef struct RayWord { const char *name, *hlsl; uint8_t bit; } RayWord;
extern const RayWord ray_words[RAY_WORD_COUNT];

/* ------------------------------------------------------------------- tree */

enum { E_NUMBER, E_BOOL, E_NAME, E_FIELD, E_CALL, E_INDEX, E_UNARY, E_BINARY, E_TERNARY };
enum { U_NEGATE, U_NOT, U_BIT_NOT };
enum {
    O_ADD, O_SUB, O_MUL, O_DIV, O_REM, O_LT, O_LE, O_GT, O_GE, O_EQ, O_NE, O_AND, O_OR,
    O_BIT_AND, O_BIT_OR, O_BIT_XOR, O_SHL, O_SHR
};
/* `=`, then the compound ones, each the binary operator it stands for + 1. */
enum { A_SET = 0 };
enum {
    BIND_LOCAL, BIND_ATTRIBUTE, BIND_VARYING, BIND_UNIFORM_FIELD, BIND_TEXTURE, BIND_CONSTANT, BIND_PRIVATE,
    BIND_POSITION, BIND_TARGET /* `a` is which colour */, BIND_VERTEX_INDEX, BIND_INSTANCE_INDEX, BIND_FRAG_DEPTH, BIND_FRAG_COORD,
    BIND_FRONT_FACING,
    BIND_BUFFER, BIND_IMAGE, BIND_SHARED, BIND_PAYLOAD,
    BIND_GLOBAL_ID, BIND_GROUP_ID, BIND_LOCAL_ID, BIND_LOCAL_INDEX, /* a group's thread, in that order */
    BIND_INDICES, BIND_CULL_PRIMITIVE,                              /* a mesh stage's primitives */
    BIND_RAYTREE
};
enum { CALL_UNRESOLVED, CALL_BUILTIN, CALL_CONSTRUCT, CALL_USER };

typedef struct Expr Expr;
struct Expr {
    uint8_t kind, ty, op;
    bool is_float, is_unsigned, value; /* a number's; a boolean's */
    uint8_t bind, call;                /* a name's binding; a call's target */
    uint32_t offset;
    uint32_t a, b;                     /* the binding's or the call's index (and a field's; `ray_begin`'s RAY_* bits) */
    Str text;                          /* a number's bytes, a name, a field, a callee */
    Expr *x, *y, *z;                   /* operands, base and index, cond/then/other */
    Expr **args;
    uint32_t nargs;
};

typedef struct Stmt Stmt;
typedef struct Body { Stmt *items; uint32_t n; } Body;
typedef struct Declare { uint8_t ty; Str name; Expr *value; } Declare;
typedef struct Assign { Expr *target; uint8_t op; Expr *value; } Assign;
enum { S_DECLARE, S_ASSIGN, S_EXPRESSION, S_CONDITIONAL, S_LOOP, S_WHILE, S_RETURN, S_DISCARD, S_BLOCK };
enum { UNROLL_AUTO, UNROLL_YES, UNROLL_NO };
struct Stmt {
    uint8_t kind, unroll;
    bool has_init, has_step, has_else;
    uint32_t offset;
    Declare decl;  /* a declaration; a `for`'s counter */
    Assign assign; /* an assignment; a `for`'s step */
    Expr *expr;    /* a bare call; a condition; what is returned */
    Body body;     /* a block, `then`, a loop's body */
    Body other;    /* `else` */
};

/* An attribute (slot: its location), a varying, a texture, a private value,
   a parameter, a buffer, an image, a shared value or one of the payload. */
typedef struct Global {
    Str name;
    uint8_t ty;           /* a buffer's element: a value's type, or T_STRUCT */
    uint8_t format;       /* an image's F_* */
    bool writable;        /* a buffer that is not `readonly` */
    bool bindless;        /* `name[]`: the table's textures or its samplers */
    bool placed;          /* the source says its slot; one it does not say is given */
    uint32_t slot, offset;
    uint32_t count;       /* a shared or payload array's elements; 0 for one value */
    uint32_t structure;   /* a buffer's struct, when `ty` is T_STRUCT */
    uint32_t byte_offset; /* where a payload value starts in the payload */
    fx_shader_about about;
} Global;
typedef struct Field {
    Str name;
    uint8_t ty;
    uint32_t count, byte_offset, offset;
    Expr *def;
    float *values;
    uint32_t nvalues;
    fx_shader_about about;
} Field;
typedef struct Block { Str name; bool placed; uint32_t slot, size, offset; Field *fields; uint32_t nfields; fx_shader_about about; } Block;
/* A buffer's element, laid out under std430: `size` apart in the buffer. */
typedef struct Struct { Str name; uint32_t size, align, offset; Field *fields; uint32_t nfields; } Struct;
typedef struct Constant { Str name; uint8_t ty; Expr *value; uint32_t offset; } Constant;
typedef struct Function {
    Str name;
    uint8_t returns;
    Global *params;
    uint32_t nparams;
    Body body;
    uint32_t offset, end; /* its first byte, and the one after its last */
    fx_shader_about about;
} Function;
/* The stages, in the order a module lists them; and a function, which is
   checked as part of none. */
enum { WHERE_VERTEX, WHERE_FRAGMENT, WHERE_COMPUTE, WHERE_TASK, WHERE_MESH, STAGE_COUNT, WHERE_FUNCTION = STAGE_COUNT };
static inline bool stage_has_group(int stage) { return stage == WHERE_COMPUTE || stage == WHERE_TASK || stage == WHERE_MESH; }
extern const char *const stage_name[STAGE_COUNT];
enum { TOPOLOGY_TRIANGLES, TOPOLOGY_LINES };
typedef struct Stage {
    Body body;
    uint32_t offset;
    bool present;
    uint32_t threads[3];              /* a group's size, for a compute, task or mesh stage */
    uint32_t vertices, primitives;    /* the most a mesh stage writes */
    uint8_t topology;
    fx_shader_about about;
} Stage;

/* What makes a shader one only HLSL 6.6 and SPIR-V 1.5 can say, as bits: the
   first of each is where a target that cannot say it points. */
enum {
    USES_COMPUTE, USES_TASK, USES_MESH, USES_BUFFER, USES_IMAGE, USES_SHARED, USES_ATOMIC, USES_BARRIER, USES_WAVE,
    USES_BINDLESS, USES_RAYS, USES_COUNT
};
#define USES(bit) (1u << (bit))
/* What shader model 5.0 has none of. */
#define USES_MODEL_6 (USES(USES_TASK) | USES(USES_MESH) | USES(USES_WAVE) | USES(USES_BINDLESS) | USES(USES_RAYS))
extern const char *const uses_name[USES_COUNT];

typedef struct Program {
    Global *attributes, *varyings, *textures, *privates, *buffers, *images, *shared, *payload, *raytrees;
    Block *blocks;
    Struct *structs;
    Constant *constants;
    Function *functions;
    uint32_t nattributes, nvaryings, ntextures, nprivates, nbuffers, nimages, nshared, npayload, nraytrees, nblocks, nstructs,
        nconstants, nfunctions;
    Stage stages[STAGE_COUNT];
    bool depth_only;
    uint32_t colours;                  /* a bit for each `target` the fragment stage writes, by its number */
    uint32_t uses;                     /* USES() bits */
    uint32_t uses_at[USES_COUNT];      /* where each was first seen */
    uint32_t payload_size, shared_size;
    uint8_t *reach;                    /* per function, a bit per stage that calls it, once reach_functions ran */
    bool reached;
} Program;

/* ---------------------------------------------------------------- compile */

/* As fx_shader_token is, so the API hands the lexer its caller's array. */
typedef struct Token { uint32_t kind, offset, len; } Token;

/* A piece of the source that could not be read, and is not in the tree. */
typedef struct Unread { uint32_t from, to; } Unread;

typedef struct Ctx {
    const char *src;
    uint32_t len;
    bool describe;    /* the module says where things are, and lists the functions */
    bool library;     /* the source is functions: no stage is asked for */
    fx_shader_place at; /* the last place_of(), which the next goes on from */
    Vec unread;       /* Unread, in the order of the source; empty when all of it was read */
    Arena *scratch;   /* the tree, and every emitter's work */
    Arena *keep;      /* what the module hands back */
    Buf log;          /* in `keep` */
    Vec problems;     /* fx_shader_problem, in `scratch` until copied */
    uint32_t count;   /* messages reported */
    bool oom;
} Ctx;

void report(Ctx *c, uint32_t offset, const char *fmt, ...);
fx_shader_place place_of(Ctx *c, uint32_t offset); /* quick when asked in the order of the source */
fx_shader_string kept(Arena *keep, const char *p, size_t n); /* a copy, null-terminated */
static inline bool oom(Ctx *c) { return c->oom || c->scratch->failed || c->keep->failed; }

/* How many tokens the source is, ending with an eof, of which the first
   `cap` go to `out`; 0 and *where on a mistake, *what one of FX_SHADER_LEX_*.
   With `told`, every mistake is reported to it, is a K_BAD, and is gone past. */
uint32_t tokenize(const char *src, uint32_t len, Token *out, uint32_t cap, uint32_t *where, int *what, Ctx *told);
/* False when there was no memory. What cannot be read is reported, is in
   c->unread and not in the program, and the rest is read. */
bool parse(Ctx *c, const Token *tokens, uint32_t ntokens, Program *out);
/* Reports; c->count says how it went. Where something was not read, only what
   is wrong whatever that says. */
void check(Ctx *c, Program *p);
void reach_functions(Program *p); /* fills p->reach, once; after check */
bool writes_to(const Body *b, int binding);
/* What the fragment stage calls its colours: `target`, then `target1` to `target7`. */
enum { MOST_COLOURS = 8 };
void put_colour(Buf *b, uint32_t which); /* `fluxion_target`, `fluxion_target1` */
/* Every expression of a body, its parts after it, to `visit`. */
typedef void (*Visit)(void *context, const Expr *x);
void walk_body(Body b, Visit visit, void *context);

/* The text targets' shared walk: one writer, GLSL's or HLSL's, and for HLSL
   the shader model, 50 or 66. */
typedef struct E { const Program *p; Buf *w; int stage; bool hlsl; uint32_t depth; uint32_t model; uint32_t temp; } E;
void text_put_n(Buf *w, int n, ...);
#define PUT(w, ...) text_put_n((w), (int)(sizeof((const char *[]){ __VA_ARGS__ }) / sizeof(const char *)), __VA_ARGS__)
const char *text_precision(int t);
void text_body(E *e, Body b);
void text_declarations(E *e, const char *constant, const char *private_); /* constants, then privates */
void text_functions(E *e, bool reached_only);                              /* prototypes, then bodies */
const Expr *base_name(const Expr *e); /* the name under fields and elements */
/* `texture2d(pictures[i], samplers[j])`: a table's texture read with a table's sampler. */
static inline bool combined_texture(const Expr *x) { return x->kind == E_CALL && x->call == CALL_CONSTRUCT && ty_texture((int)x->a) && x->nargs == 2; }
/* The texture a builtin reads: of a combined one, its texture. */
static inline const Expr *texture_part(const Expr *x) { return combined_texture(x) ? x->args[0] : x; }
uint32_t buffer_stride(const Program *p, const Global *b); /* bytes from one element to the next, under std430 */

void emit_glsl(const Program *p, int stage, bool es, Buf *out);
void emit_hlsl(const Program *p, int stage, uint32_t model, Buf *out);
/* One stage's words, or null with *reason when SPIR-V cannot say it. */
typedef struct Spirv Spirv; /* what one compile keeps between stages */
typedef struct SpirvSets { uint32_t uniform, texture, storage, bindless; } SpirvSets;
const uint32_t *emit_spirv(Ctx *c, Spirv **state, const Program *p, int stage, SpirvSets sets, bool names,
                           size_t *count, const char **reason);
/* One stage's HLSL 6.6 as DXIL, by DXC: the bytes in `keep`, or null with
   *reason, which may be DXC's own words in `keep`. */
const uint8_t *emit_dxil(Ctx *c, const char *hlsl, size_t length, int stage, const char *directory, const fx_shader_cache *cache,
                         size_t *count, const char **reason);

/* Numbers as the source writes them. */
bool parse_f32(Str s, float *out);
bool parse_u32(Str s, unsigned base, uint32_t *out);

/* Whether a name is in what could not be read, so that nothing is wrong with
   it not being known. */
bool in_unread(const Ctx *c, Str name);
/* The most mistakes in reading that are said: past them, it is no shader. */
enum { MOST_READING_FAULTS = 64 };

#endif
