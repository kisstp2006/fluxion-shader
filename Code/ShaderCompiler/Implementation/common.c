/* SPDX-License-Identifier: BSL-1.0 */
/* Memory, the language's tables, and messages: what every stage uses. */
#include "internal.h"

/* ------------------------------------------------------------------ memory */

void *arena_grab(Arena *a, size_t size) {
    if (a->failed) return 0;
    /* Small chunks, doubling to 32 KiB: what a general-purpose allocator
       keeps in its size classes and hands back without a system call. */
    size_t want = !a->chunks ? 8 * 1024 : a->chunks->size < 16 * 1024 ? a->chunks->size * 2 : 32 * 1024;
    if (want < size + sizeof(Chunk) + 16) want = size + sizeof(Chunk) + 16;
    Chunk *c = a->alloc->realloc_fn(a->alloc->context, 0, 0, want);
    if (!c) {
        a->failed = true;
        return 0;
    }
    c->next = a->chunks;
    c->size = want;
    a->chunks = c;
    a->at = (char *)c + ((sizeof(Chunk) + 15) & ~(size_t)15);
    a->end = (char *)c + want;
    void *p = a->at;
    a->at += size;
    return p;
}

void arena_free_all(Arena *a) {
    for (Chunk *c = a->chunks, *next; c; c = next) {
        next = c->next;
        a->alloc->realloc_fn(a->alloc->context, c, c->size, 0);
    }
    a->chunks = 0;
    a->at = a->end = 0;
}

void *arena_dup(Arena *a, const void *p, size_t size) {
    void *q = arena_alloc(a, size ? size : 1);
    if (q && size) memcpy(q, p, size);
    return q;
}

bool vec_grow(Arena *a, Vec *v, size_t elem, uint32_t want) {
    uint32_t cap = v->cap ? v->cap * 2 : 8;
    if (cap < want) cap = want;
    char *old = v->items, *end = old + (size_t)v->cap * elem;
    /* The last thing the arena gave grows where it is. */
    if (old && end == a->at && (size_t)(a->end - old) >= (size_t)cap * elem) {
        a->at = old + (((size_t)cap * elem + 7) & ~(size_t)7);
        v->cap = cap;
        return true;
    }
    void *p = arena_alloc(a, (size_t)cap * elem);
    if (!p) return false;
    if (v->n) memcpy(p, old, (size_t)v->n * elem);
    v->items = p;
    v->cap = cap;
    return true;
}

bool buf_reserve(Buf *b, size_t more) {
    Vec v = { b->p, (uint32_t)b->n, (uint32_t)b->cap };
    if (b->n + more > 0xFFFFFFF0u || !vec_grow(b->arena, &v, 1, (uint32_t)(b->n + more))) {
        b->arena->failed = true;
        return false;
    }
    b->p = v.items;
    b->cap = v.cap;
    return true;
}

void put_u(Buf *b, uint64_t v) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10); while ((v /= 10) != 0);
    while (n) put_c(b, digits[--n]);
}

/* ------------------------------------------------------------------- types */

const char *const type_name[T_COUNT] = {
    "void", "bool", "int", "float", "vec2", "vec3", "vec4", "mat2", "mat3", "mat4", "uint",
    "ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4",
    "texture2d", "texture2d_shadow", "texture3d", "texture2d_array", "texture_cube",
};
const char *const type_glsl[T_COUNT] = {
    "void", "bool", "int", "float", "vec2", "vec3", "vec4", "mat2", "mat3", "mat4", "uint",
    "ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4",
    "sampler2D", "sampler2DShadow", "sampler3D", "sampler2DArray", "samplerCube",
};
const char *const type_hlsl[T_COUNT] = {
    "void", "bool", "int", "float", "float2", "float3", "float4", "float2x2", "float3x3", "float4x4", "uint",
    "int2", "int3", "int4", "uint2", "uint3", "uint4",
    "Texture2D", "Texture2D", "Texture3D", "Texture2DArray", "TextureCube",
};

int type_from_name(Str s) {
    if (s.n < 3 || s.n > 16) return -1;
    for (int t = 0; t < T_COUNT; t++)
        if (str_is(s, type_name[t])) return t;
    return -1;
}

bool ty_scalar(int t) { return t == T_BOOL || t == T_INT || t == T_UINT || t == T_FLOAT; }
bool ty_vector(int t) { return t >= T_VEC2 && t <= T_VEC4; }
bool ty_ivector(int t) { return t >= T_IVEC2 && t <= T_UVEC4; }
bool ty_integer(int t) { return t == T_INT || t == T_UINT || ty_ivector(t); }
bool ty_any_vector(int t) { return ty_vector(t) || ty_ivector(t); }
bool ty_matrix(int t) { return t >= T_MAT2 && t <= T_MAT4; }
bool ty_texture(int t) { return t >= T_TEXTURE2D; }
bool ty_numeric(int t) { return (t >= T_INT && t <= T_MAT4) || ty_integer(t); }

int ty_base(int t) {
    if (ty_vector(t) || ty_matrix(t)) return T_FLOAT;
    if (t >= T_IVEC2 && t <= T_IVEC4) return T_INT;
    if (t >= T_UVEC2 && t <= T_UVEC4) return T_UINT;
    return t;
}

int ty_vector_of(int base, uint32_t width) {
    if (width < 1 || width > 4) return -1;
    if (base == T_FLOAT) return width == 1 ? T_FLOAT : T_VEC2 + (int)width - 2;
    if (base == T_INT) return width == 1 ? T_INT : T_IVEC2 + (int)width - 2;
    if (base == T_UINT) return width == 1 ? T_UINT : T_UVEC2 + (int)width - 2;
    return -1;
}

uint32_t ty_components(int t) {
    if (ty_scalar(t)) return 1;
    if (ty_vector(t)) return (uint32_t)(t - T_VEC2 + 2);
    if (t >= T_IVEC2 && t <= T_IVEC4) return (uint32_t)(t - T_IVEC2 + 2);
    if (t >= T_UVEC2 && t <= T_UVEC4) return (uint32_t)(t - T_UVEC2 + 2);
    return 0;
}

uint32_t ty_dimension(int t) { return ty_matrix(t) ? (uint32_t)(t - T_MAT2 + 2) : 0; }
int ty_coordinate(int t) { return t == T_TEXTURE3D || t == T_TEXTURE2D_ARRAY || t == T_TEXTURE_CUBE ? T_VEC3 : T_VEC2; }

uint32_t ty_size_in_block(int t) {
    if (ty_matrix(t)) return 16 * ty_dimension(t);
    return 4 * ty_components(t);
}

uint32_t ty_align_in_block(int t) {
    uint32_t c = ty_components(t);
    if (ty_matrix(t) || c >= 3) return 16;
    return c == 2 ? 8 : c == 1 ? 4 : 1;
}

/* ------------------------------------------------------------------ tokens */

const char *const token_describe[K_EOF + 1] = {
    "`(`", "`)`", "`{`", "`}`", "`[`", "`]`", "`,`", "`;`", "`:`", "`.`", "`?`", "`+`", "`-`", "`*`", "`/`",
    "`%`", "`+=`", "`-=`", "`*=`", "`/=`", "`=`", "`==`", "`!`", "`!=`", "`<`", "`<=`", "`>`", "`>=`", "`&&`",
    "`||`", "`&`", "`|`", "`^`", "`~`", "`<<`", "`>>`", "`&=`", "`|=`", "`^=`", "`<<=`", "`>>=`",
    "a name", "a number",
    "`attribute`", "`varying`", "`uniform`", "`const`", "`private`", "`vertex`", "`fragment`", "`if`", "`else`",
    "`for`", "`while`", "`return`", "`discard`", "`true`", "`false`",
    "the end of the source",
};

/* --------------------------------------------------------------- builtins */

#define ROW(n, lo, hi, ty, g, h, h2, l, w, s, s2) { n, lo, hi, ty, g, h, h2, l, w, 0, s, s2 }
#define EXT(n, lo, hi, ty, s) ROW(n, lo, hi, ty, 0, 0, 0, L_EXT, 0, s, 0)
#define WIDE(n, lo, hi, ty, s) ROW(n, lo, hi, ty, 0, 0, 0, L_EXT, 1, s, 0)
const Builtin builtins[B_COUNT] = {
    ROW("sample", 2, 2, TY_SAMPLE, "texture", "{0}.Sample({0}_sampler, {1})", 0, L_RECIPE, 0, B_SAMPLE, 0),
    ROW("sample_level", 3, 3, TY_SAMPLE_LEVEL, "textureLod", "{0}.SampleLevel({0}_sampler, {1}, {2})", 0, L_RECIPE, 0, B_SAMPLE_LEVEL, 0),
    ROW("sample_bias", 3, 3, TY_SAMPLE_LEVEL, "texture", "{0}.SampleBias({0}_sampler, {1}, {2})", 0, L_RECIPE, 0, B_SAMPLE_BIAS, 0),
    ROW("sample_compare", 3, 3, TY_SAMPLE_COMPARE, "textureLod({0}, vec3({1}, {2}), 0.0)", "{0}.SampleCmpLevelZero({0}_sampler, {1}, {2})", 0, L_RECIPE, 0, B_SAMPLE_COMPARE, 0),
    ROW("texel_fetch", 3, 3, TY_TEXEL_FETCH, "texelFetch", "{0}.Load(fluxion_texel({1}, {2}))", 0, L_RECIPE, 0, B_TEXEL_FETCH, 0),
    ROW("texture_size", 2, 2, TY_TEXTURE_SIZE, "textureSize", "fluxion_size_{0}({1})", 0, L_RECIPE, 0, B_TEXTURE_SIZE, 0),
    EXT("abs", 1, 1, TY_COMPONENTWISE, 4),
    EXT("floor", 1, 1, TY_COMPONENTWISE, 8),
    EXT("ceil", 1, 1, TY_COMPONENTWISE, 9),
    ROW("fract", 1, 1, TY_COMPONENTWISE, 0, "frac", 0, L_EXT, 0, 10, 0),
    EXT("sqrt", 1, 1, TY_COMPONENTWISE, 31),
    ROW("inversesqrt", 1, 1, TY_COMPONENTWISE, 0, "rsqrt", 0, L_EXT, 0, 32, 0),
    EXT("sin", 1, 1, TY_COMPONENTWISE, 13),
    EXT("cos", 1, 1, TY_COMPONENTWISE, 14),
    EXT("tan", 1, 1, TY_COMPONENTWISE, 15),
    EXT("asin", 1, 1, TY_COMPONENTWISE, 16),
    EXT("acos", 1, 1, TY_COMPONENTWISE, 17),
    ROW("atan", 1, 2, TY_UNIFORM_WIDTH, 0, "atan", "atan2", L_EXT_BY_ARITY, 0, 18, 25),
    EXT("exp", 1, 1, TY_COMPONENTWISE, 27),
    EXT("log", 1, 1, TY_COMPONENTWISE, 28),
    EXT("exp2", 1, 1, TY_COMPONENTWISE, 29),
    EXT("log2", 1, 1, TY_COMPONENTWISE, 30),
    EXT("sign", 1, 1, TY_COMPONENTWISE, 6),
    EXT("normalize", 1, 1, TY_UNIFORM_WIDTH, 69),
    { "saturate", 1, 1, TY_COMPONENTWISE, "clamp({0}, 0.0, 1.0)", 0, 0, L_EXT, 0, 1, 43, 0 },
    ROW("ddx", 1, 1, TY_COMPONENTWISE, "dFdx", 0, 0, L_CORE, 0, 207, 0),
    ROW("ddy", 1, 1, TY_COMPONENTWISE, "dFdy", 0, 0, L_CORE, 0, 208, 0),
    WIDE("min", 2, 2, TY_COMPONENTWISE, 37),
    WIDE("max", 2, 2, TY_COMPONENTWISE, 40),
    EXT("pow", 2, 2, TY_UNIFORM_WIDTH, 26),
    ROW("mod", 2, 2, TY_COMPONENTWISE, 0, "(({0}) - ({1}) * floor(({0}) / ({1})))", 0, L_RECIPE, 1, B_MOD, 0),
    WIDE("step", 2, 2, TY_COMPONENTWISE, 48),
    ROW("atan2", 2, 2, TY_UNIFORM_WIDTH, "atan", 0, 0, L_EXT, 0, 25, 0),
    EXT("reflect", 2, 2, TY_UNIFORM_WIDTH, 71),
    WIDE("clamp", 3, 3, TY_COMPONENTWISE, 43),
    ROW("mix", 3, 3, TY_COMPONENTWISE, 0, "lerp", 0, L_EXT, 1, 46, 0),
    WIDE("smoothstep", 3, 3, TY_COMPONENTWISE, 49),
    EXT("length", 1, 1, TY_REDUCE, 66),
    EXT("distance", 2, 2, TY_REDUCE, 67),
    ROW("dot", 2, 2, TY_REDUCE, 0, 0, 0, L_RECIPE, 0, B_DOT, 0),
    EXT("cross", 2, 2, TY_CROSS, 68),
    ROW("transpose", 1, 1, TY_MATRIX, 0, 0, 0, L_CORE, 0, 84, 0),
};

int builtin_find(Str name) {
    if (name.n < 3 || name.n > 14) return -1;
    for (int b = 0; b < B_COUNT; b++)
        if (str_is(name, builtins[b].name)) return b;
    return -1;
}

/* ---------------------------------------------------------------- messages */

/* A message: `%s` a C string, `%S` a Str, `%u` an unsigned, `%c` a byte. */
static void vformat(Buf *b, const char *fmt, va_list ap) {
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') {
            put_c(b, *f);
            continue;
        }
        switch (*++f) {
        case 's': put(b, va_arg(ap, const char *)); break;
        case 'S': put_str(b, va_arg(ap, Str)); break;
        case 'u': put_u(b, va_arg(ap, unsigned)); break;
        case 'c': put_c(b, (char)va_arg(ap, int)); break;
        default: put_c(b, *f); break;
        }
    }
}

void report(Ctx *c, uint32_t offset, const char *fmt, ...) {
    Buf *b = &c->log;
    c->count++;
    size_t line, column;
    fx_text_location((const uint8_t *)c->src, c->len, offset, &line, &column);
    if (c->count > 1) put_c(b, '\n');
    put_u(b, line);
    put_c(b, ':');
    put_u(b, column);
    put_bytes(b, ": ", 2);
    size_t from = b->n;
    va_list ap;
    va_start(ap, fmt);
    vformat(b, fmt, ap);
    va_end(ap);
    size_t to = b->n;
    put_c(b, '\n');

    /* The line itself, and a caret under the column; tabs as spaces. */
    uint32_t at = offset < c->len ? offset : c->len, start = at, end = at;
    while (start > 0 && c->src[start - 1] != '\n') start--;
    while (end < c->len && c->src[end] != '\n') end++;
    while (end > start && c->src[end - 1] == '\r') end--;
    put_bytes(b, "    ", 4);
    for (uint32_t i = start; i < end; i++) put_c(b, c->src[i] == '\t' ? ' ' : c->src[i]);
    put_bytes(b, "\n    ", 5);
    for (size_t i = 1; i < column; i++) put_c(b, ' ');
    put_bytes(b, "^\n", 2);

    /* Where the message is in the log, made a pointer once the log is done. */
    fx_shader_problem *p = VEC_PUSH(c->scratch, &c->problems, fx_shader_problem);
    if (!p) return;
    p->offset = offset;
    p->line = (uint32_t)line;
    p->column = (uint32_t)column;
    p->message.ptr = (const char *)(uintptr_t)from; /* an offset until the log is done */
    p->message.len = to - from;
}

