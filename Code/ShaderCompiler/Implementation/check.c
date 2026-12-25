/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* What the tree means, and whether it means anything: every name resolved,
   every expression typed, every call matched. Errors are counted, not
   thrown; an expression that went wrong is `void`, and nothing built on it
   complains again. */
#include "internal.h"

typedef struct Local { Str name; uint8_t ty; uint32_t depth, offset; uint32_t ray; } Local; /* ray: a ray_query's bit in Rays */

/* The ray queries that are begun, and those that are at a candidate, on every
   way to what is being read: a bit each. */
typedef struct Rays { uint32_t begun, candidate; } Rays;
static Rays on_both(Rays a, Rays b) { return (Rays){ a.begun & b.begun, a.candidate & b.candidate }; }

typedef struct S {
    Ctx *c;
    Program *p;
    Vec locals;
    uint32_t depth;
    int where;
    uint8_t returns;
    bool *used_textures, *used_blocks, *written_varyings;
    bool indexing;
    bool *used_buffers, *used_images, *used_raytrees;
    bool writing;              /* what an `=` writes to is being read */
    bool constant;             /* a constant's value is being read */
    const Expr *whole;         /* the call that is a whole statement, or a declaration's or an `=`'s whole value */
    const Expr *statement;     /* the call that is a whole statement */
    const Expr *condition;     /* what is the whole condition of a `while` or an `if` */
    Rays rays;
    uint32_t ray_count;        /* the ray queries this stage or function declared */
    uint32_t rays_used;        /* the bits of those a ray builtin was given */
    uint32_t advanced;         /* the bit of the one the condition being read takes on, or none */
    const Expr *read_texture;  /* the first argument of the builtin being read: where a combined texture may be */
    uint32_t function;         /* the function being read, when `where` says one is */
    uint8_t *needs;            /* per function, a bit per NEED_* */
    uint32_t *needs_at;        /* per function and need, where it was first */
} S;

/* What only some stages have, which a function has if a stage that calls it
   has it: a group of threads; the neighbouring pixels a slope is taken from;
   and rays. */
enum { NEED_GROUP, NEED_DERIVATIVES, NEED_RAYS, NEED_COUNT };
static bool stage_has(int stage, int what) {
    if (what == NEED_RAYS) return stage == WHERE_FRAGMENT || stage == WHERE_COMPUTE;
    return stage_has_group(stage) == (what == NEED_GROUP);
}

/* What every target that writes a compute, task or mesh stage can run. */
enum {
    MAX_COMPUTE_THREADS = 1024,
    MAX_COMPUTE_DEPTH = 64,
    MAX_MESH_THREADS = 128,
    MAX_MESH_VERTICES = 256,
    MAX_MESH_PRIMITIVES = 256,
    MAX_SHARED_BYTES = 32768,
    MAX_MESH_SHARED_BYTES = 28672,
    MAX_PAYLOAD_BYTES = 16384
};
enum { MAX_RAY_QUERIES = 32 }; /* of one stage or function: the bits of Rays */

#define R(offset, ...) report(s->c, (offset), __VA_ARGS__)
#define G(t) type_glsl[t]
#define LOCALS ((Local *)s->locals.items)

static const char *const binary_spelling[] = { "+", "-", "*", "/", "%", "<", "<=", ">", ">=", "==", "!=", "&&", "||", "&", "|", "^", "<<", ">>" };

/* ------------------------------------------------------------------- names */

static const char *const reserved[] = {
#include "reserved_words.inc"
};

static bool is_reserved(Str s) {
    size_t lo = 0, hi = sizeof reserved / sizeof reserved[0];
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const char *w = reserved[mid];
        uint32_t i = 0;
        while (i < s.n && w[i] && (uint8_t)w[i] == (uint8_t)s.p[i]) i++;
        int d = i == s.n ? (w[i] ? -1 : 0) : !w[i] ? 1 : (uint8_t)s.p[i] - (uint8_t)w[i];
        if (d == 0) return true;
        if (d < 0) hi = mid;
        else lo = mid + 1;
    }
    return false;
}

static bool starts(Str s, const char *z, uint32_t *after) {
    uint32_t i = 0;
    for (; z[i]; i++)
        if (i >= s.n || s.p[i] != z[i]) return false;
    *after = i;
    return true;
}
static bool in(char c, char lo, char hi) { return c >= lo && c <= hi; }

/* A type of GLSL's or HLSL's spelled with numbers: `dvec3`, `mat2x3`,
   `float4x4`, `min16float2`, `sampler2DArray`. */
static bool is_target_type(Str s) {
    static const char *const numbered[] = { "bool", "int", "uint", "dword", "half", "float", "double", "min16float", "min10float", "min16int", "min12int", "min16uint" };
    uint32_t k;
    for (unsigned b = 0; b < 12; b++) {
        if (!starts(s, numbered[b], &k)) continue;
        uint32_t r = s.n - k;
        if (r == 1 && in(s.p[k], '1', '4')) return true;
        if (r == 3 && in(s.p[k], '1', '4') && s.p[k + 1] == 'x' && in(s.p[k + 2], '1', '4')) return true;
    }
    static const char *const vecs[] = { "vec", "ivec", "uvec", "bvec", "dvec", "hvec", "fvec" };
    for (unsigned b = 0; b < 7; b++)
        if (starts(s, vecs[b], &k) && s.n == k + 1 && in(s.p[k], '2', '4')) return true;
    static const char *const mats[] = { "mat", "dmat" };
    for (unsigned b = 0; b < 2; b++) {
        if (!starts(s, mats[b], &k)) continue;
        uint32_t r = s.n - k;
        if (r == 1 && in(s.p[k], '2', '4')) return true;
        if (r == 3 && in(s.p[k], '2', '4') && s.p[k + 1] == 'x' && in(s.p[k + 2], '2', '4')) return true;
    }
    Str kind = s;
    if (kind.n > 0 && (kind.p[0] == 'i' || kind.p[0] == 'u')) kind.p++, kind.n--;
    static const char *const shapes[] = { "1D", "2D", "3D", "Cube", "2DRect", "3DRect", "Buffer", "2DMS", "1DArray", "2DArray", "CubeArray", "2DMSArray" };
    static const char *const bases[] = { "sampler", "image" };
    for (unsigned b = 0; b < 2; b++) {
        if (!starts(kind, bases[b], &k)) continue;
        Str shape = { kind.p + k, kind.n - k };
        if (shape.n >= 6 && memcmp(shape.p + shape.n - 6, "Shadow", 6) == 0) shape.n -= 6;
        for (unsigned i = 0; i < 12; i++)
            if (str_is(shape, shapes[i])) return true;
    }
    return false;
}

/* What only a shader with a raytree has: the words `ray_begin` takes, and
   those of the HLSL written for a ray. In any other shader they are names like
   any other. */
static bool is_ray_begin_word(Str t) {
    for (int i = 0; i < RAY_WORD_COUNT; i++)
        if (str_is(t, ray_words[i].name)) return true;
    return false;
}

static bool is_hlsl_ray_word(Str t) {
    static const char *const hlsl[] = { "RayDesc", "RayQuery", "RaytracingAccelerationStructure", "COMMITTED_TRIANGLE_HIT" };
    for (unsigned i = 0; i < sizeof hlsl / sizeof hlsl[0]; i++)
        if (str_is(t, hlsl[i])) return true;
    uint32_t after;
    return starts(t, "RAY_FLAG_", &after);
}

static void check_name(S *s, Str t, uint32_t offset) {
    int ty = type_from_name(t), builtin = builtin_find(t);
    bool rays = s->p->nraytrees > 0;
    if (!rays && (ty_ray(ty) || builtin_ray(builtin))) return;
    if (ty >= 0) { R(offset, "`%S` is a type, so nothing may be called that", t); return; }
    if (builtin >= 0) { R(offset, "`%S` is a function this language brings with it", t); return; }
    if (is_reserved(t) || is_target_type(t) || (rays && is_hlsl_ray_word(t))) { R(offset, "`%S` means something to GLSL or to HLSL, so it cannot be a name here", t); return; }
    if (rays && is_ray_begin_word(t)) { R(offset, "`%S` is what `ray_begin` is told of how a ray is followed, so nothing may be called that", t); return; }
    for (uint32_t i = 0; i + 1 < t.n; i++)
        if (t.p[i] == '_' && t.p[i + 1] == '_') { R(offset, "`%S` has two underscores in a row, which GLSL keeps for itself", t); return; }
    bool gl = t.n >= 3 && memcmp(t.p, "gl_", 3) == 0, fluxion = t.n >= 7;
    for (uint32_t i = 0; fluxion && i < 7; i++) fluxion = (t.p[i] | 0x20) == "fluxion"[i];
    if (fluxion || gl) R(offset, "names starting `%s` are the emitter's, not yours", gl ? "gl_" : "fluxion");
}

/* Every global name, so that one declared twice is said to be. */
typedef struct Seen { Str *slots; uint32_t mask; } Seen;

static void declare_global(S *s, Seen *seen, Str t, uint32_t offset) {
    check_name(s, t, offset);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < t.n; i++) h = (h ^ (uint8_t)t.p[i]) * 16777619u;
    for (uint32_t i = h & seen->mask;; i = (i + 1) & seen->mask) {
        Str *slot = &seen->slots[i];
        if (!slot->p) { *slot = t; return; }
        if (str_eq(*slot, t)) { R(offset, "`%S` is declared twice", t); return; }
    }
}

/* ---------------------------------------------------------------- defaults */

/* The floats a value written in numbers comes to: a number, a negated one,
   or a vector's constructor of them. Its type, or -1. */
static int literal(const Expr *e, float *out, uint32_t *len) {
    switch (e->kind) {
    case E_NUMBER:
        if (!parse_f32(e->text, out)) return -1;
        *len = 1;
        return e->is_float ? T_FLOAT : T_INT;
    case E_UNARY: {
        if (e->op != U_NEGATE) return -1;
        int ty = literal(e->x, out, len);
        if (ty < 0) return -1;
        for (uint32_t i = 0; i < *len; i++) out[i] = -out[i];
        return ty;
    }
    case E_CALL: {
        int ty = type_from_name(e->text);
        if (ty != T_INT && ty != T_FLOAT && !ty_vector(ty)) return -1;
        float given[16], one[16];
        uint32_t count = 0, got;
        for (uint32_t a = 0; a < e->nargs; a++) {
            if (literal(e->args[a], one, &got) < 0 || count + got > 16) return -1;
            memcpy(given + count, one, got * sizeof(float));
            count += got;
        }
        uint32_t width = ty_components(ty);
        if (count == 1) for (uint32_t i = 0; i < width; i++) out[i] = given[0];
        else if (count == width) memcpy(out, given, width * sizeof(float));
        else return -1;
        *len = width;
        return ty;
    }
    default: return -1;
    }
}

static void default_of(S *s, Field *f) {
    const Expr *w = f->def;
    if (ty_matrix(f->ty)) { R(w->offset, "a matrix field has no first value: there is no matrix literal to write it with"); return; }
    float values[16];
    uint32_t len;
    int got = literal(w, values, &len);
    if (got < 0) { R(w->offset, "a field's first value is written in numbers - a %s of them - and nothing else", G(f->ty)); return; }
    bool fits = f->ty == T_FLOAT ? got == T_FLOAT || got == T_INT : f->ty == T_INT || f->ty == T_UINT ? got == T_INT : got == f->ty;
    if (!fits) { R(w->offset, "this is %s, and the field is %s", G(got), G(f->ty)); return; }
    f->values = arena_dup(s->c->scratch, values, len * sizeof(float));
    f->nvalues = len;
}

/* std140: a value aligned to its size up to sixteen, a matrix a register per
   column, an array's elements a register apart, the block rounded to 16. */
static void lay_out_block(S *s, Block *b, Seen *seen) {
    uint32_t offset = 0;
    for (uint32_t i = 0; i < b->nfields; i++) {
        Field *f = &b->fields[i];
        declare_global(s, seen, f->name, f->offset);
        if (!ty_numeric(f->ty)) { R(f->offset, "a uniform block holds numbers, not %s", G(f->ty)); continue; }
        offset = align_up(offset, f->count ? 16 : ty_align_in_block(f->ty));
        f->byte_offset = offset;
        offset += f->count ? align_up(ty_size_in_block(f->ty), 16) * f->count : ty_size_in_block(f->ty);
        if (f->count) offset = align_up(offset, 16);
        if (f->def) {
            if (f->count) { R(f->def->offset, "an array has no first value; the program fills it"); continue; }
            default_of(s, f);
        }
    }
    b->size = align_up(offset, 16);
}

static void use(S *s, int bit, uint32_t offset) {
    Program *p = s->p;
    if (p->uses & USES(bit)) return;
    p->uses |= USES(bit);
    p->uses_at[bit] = offset;
}

/* A value in shared memory or the payload: its bytes, an array's elements
   each at a multiple of its alignment. */
static uint32_t value_size(int ty, uint32_t count) {
    uint32_t size = ty_size_in_block(ty);
    return count ? align_up(size, ty_align_in_buffer(ty)) * count : size;
}

/* What a buffer holds: numbers under std430, and bools, a word each that is
   0 or not. */
static bool buffer_value(S *s, int ty, uint32_t offset, const char *what) {
    if (ty != T_BOOL && !ty_numeric(ty)) return R(offset, "%s holds numbers, not %s", what, G(ty)), false;
    return true;
}

/* std430: each field at a multiple of its alignment, the struct a multiple
   of the largest - the offsets SPIR-V is told, and those HLSL reads its raw
   buffers at. */
static void lay_out_struct(S *s, Struct *st) {
    uint32_t offset = 0, align = 4;
    if (!st->nfields && !s->c->unread.n) R(st->offset, "`%S` has no fields", st->name);
    for (uint32_t i = 0; i < st->nfields; i++) {
        Field *f = &st->fields[i];
        check_name(s, f->name, f->offset);
        for (uint32_t k = 0; k < i; k++)
            if (str_eq(st->fields[k].name, f->name)) {
                R(f->offset, "`%S` is already a field of `%S`", f->name, st->name);
                break;
            }
        if (!buffer_value(s, f->ty, f->offset, "a struct in a buffer")) continue;
        uint32_t field_align = ty_align_in_buffer(f->ty);
        offset = align_up(offset, field_align);
        f->byte_offset = offset;
        offset += ty_size_in_buffer(f->ty);
        if (field_align > align) align = field_align;
    }
    st->align = align;
    st->size = align_up(offset, align);
}

/* Slots: a buffer, readonly or not, is bound as storage, to one of eight
   slots; an image to one of four, bound after them; a raytree to one, after
   those. */
static void resource_slots(S *s) {
    const Program *p = s->p;
    for (uint32_t i = 0; i < p->nbuffers; i++) {
        const Global *b = &p->buffers[i];
        if (b->slot >= STORAGE_BUFFER_SLOTS) {
            R(b->offset, "a buffer's slot is 0 to %u: there are %u storage slots, and the images' come after them", STORAGE_BUFFER_SLOTS - 1, STORAGE_BUFFER_SLOTS);
            continue;
        }
        for (uint32_t j = 0; j < i; j++)
            if (p->buffers[j].slot == b->slot) {
                R(b->offset, "two buffers share slot %u: a readonly and a writable one are both bound as storage", b->slot);
                break;
            }
    }
    for (uint32_t i = 0; i < p->nimages; i++) {
        const Global *image = &p->images[i];
        if (image->slot >= IMAGE_SLOTS) {
            R(image->offset, "an image's slot is 0 to %u", IMAGE_SLOTS - 1);
            continue;
        }
        for (uint32_t j = 0; j < i; j++)
            if (p->images[j].slot == image->slot) {
                R(image->offset, "two images share slot %u", image->slot);
                break;
            }
    }
    for (uint32_t i = 0; i < p->nraytrees; i++) {
        const Global *raytree = &p->raytrees[i];
        if (raytree->slot >= RAYTREE_SLOTS) R(raytree->offset, "a raytree's slot is 0: a shader follows its rays through one");
        else if (i > 0) R(raytree->offset, "a second raytree; a shader follows its rays through one");
    }
}

/* The table, which a shader declares a part of at most once each: its
   textures, of one type, and its samplers. */
static void table_parts(S *s, const Global *t, uint32_t i) {
    const Program *p = s->p;
    bool sampler = t->ty == T_SAMPLER;
    use(s, USES_BINDLESS, t->offset);
    if (t->ty == T_TEXTURE2D_SHADOW)
        R(t->offset, "the table's textures are read with `sample`, `sample_level`, `sample_bias` and `texel_fetch`; a texture2d_shadow is bound to a slot of its own");
    for (uint32_t j = 0; j < i; j++)
        if (p->textures[j].bindless && (p->textures[j].ty == T_SAMPLER) == sampler) {
            R(t->offset, "`%S` is a second array of the table's %s; a shader declares one, as the table is one range of them", t->name, sampler ? "samplers" : "textures");
            return;
        }
}

static void clash(S *s, const uint32_t *slot, size_t stride, uint32_t i, uint32_t offset, const char *what) {
    uint32_t mine = *(const uint32_t *)((const char *)slot + stride * i);
    for (uint32_t j = 0; j < i; j++)
        if (*(const uint32_t *)((const char *)slot + stride * j) == mine) { R(offset, "two %s share slot %u", what, mine); return; }
}

/* ------------------------------------------------------------------- slots */

/* What has a slot, whichever kind it is of; a matrix attribute takes one for
   each of its columns. */
enum { MOST_COLUMNS = 4 };
typedef struct Placed { uint32_t *slot; bool *placed; uint32_t takes; } Placed;

/* The slots the source does not say: for each such thing, in the order they
   are declared, the least that nothing else of its kind has. */
static void give_slots(Placed *all, uint32_t n) {
    uint32_t from[MOST_COLUMNS + 1] = { 0 }; /* by how many it takes: every slot below is known to be in the way */
    for (uint32_t i = 0; i < n; i++) {
        if (*all[i].placed) continue;
        uint32_t slot = from[all[i].takes];
        for (uint32_t j = 0; j < n; j++) {
            const Placed *other = &all[j];
            if (!*other->placed || *other->slot >= slot + all[i].takes || *other->slot + other->takes <= slot) continue;
            /* Past what is in the way, and then everything is looked at again. */
            slot = *other->slot + other->takes;
            j = UINT32_MAX;
        }
        *all[i].slot = from[all[i].takes] = slot;
        *all[i].placed = true;
    }
}

static void give_every_slot(S *s) {
    Program *p = s->p;
    uint32_t most = p->nblocks;
    struct { Global *items; uint32_t n; } kinds[] = {
        { p->attributes, p->nattributes }, { p->textures, p->ntextures }, { p->buffers, p->nbuffers }, { p->images, p->nimages }, { p->raytrees, p->nraytrees },
    };
    const unsigned count = sizeof kinds / sizeof kinds[0];
    for (unsigned k = 0; k < count; k++)
        if (kinds[k].n > most) most = kinds[k].n;
    Placed *all = arena_alloc(s->c->scratch, most * sizeof *all + 1);
    if (!all) return;
    for (unsigned k = 0; k < count; k++) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < kinds[k].n; i++) {
            Global *g = &kinds[k].items[i];
            if (!g->bindless) all[n++] = (Placed){ &g->slot, &g->placed, ty_matrix(g->ty) ? ty_dimension(g->ty) : 1 };
        }
        give_slots(all, n);
    }
    for (uint32_t i = 0; i < p->nblocks; i++) all[i] = (Placed){ &p->blocks[i].slot, &p->blocks[i].placed, 1 };
    give_slots(all, p->nblocks);
}

static void check_declarations(S *s) {
    Program *p = s->p;
    give_every_slot(s);
    uint32_t total = p->nattributes + p->nvaryings + p->ntextures + p->nconstants + p->nprivates + p->nfunctions + p->nblocks, size = 16;
    total += p->nbuffers + p->nimages + p->nshared + p->npayload + p->nstructs + p->nraytrees;
    for (uint32_t i = 0; i < p->nblocks; i++) total += p->blocks[i].nfields;
    while (size < total * 2) size *= 2;
    Seen seen = { arena_alloc(s->c->scratch, size * sizeof(Str)), size - 1 };
    if (!seen.slots) return;
    memset(seen.slots, 0, size * sizeof(Str));

    for (uint32_t i = 0; i < p->nattributes; i++) {
        Global *a = &p->attributes[i];
        declare_global(s, &seen, a->name, a->offset);
        clash(s, &p->attributes[0].slot, sizeof(Global), i, a->offset, "attributes");
        if (ty_bound(a->ty) || ty_ray(a->ty) || a->ty == T_BOOL || a->ty == T_VOID) R(a->offset, "an attribute cannot be %s", G(a->ty));
    }
    for (uint32_t i = 0; i < p->nvaryings; i++) {
        Global *v = &p->varyings[i];
        declare_global(s, &seen, v->name, v->offset);
        if (!ty_numeric(v->ty) || ty_matrix(v->ty)) R(v->offset, "a varying is a float or a vector, not %s", G(v->ty));
        else if (ty_integer(v->ty) && v->ty != T_INT) R(v->offset, "a varying of whole numbers is an `int`: a %s would be spelled another way on every target", G(v->ty));
    }
    for (uint32_t i = 0; i < p->ntextures; i++) {
        Global *t = &p->textures[i];
        declare_global(s, &seen, t->name, t->offset);
        if (t->bindless) {
            table_parts(s, t, i);
            continue;
        }
        for (uint32_t j = 0; j < i; j++)
            if (!p->textures[j].bindless && p->textures[j].slot == t->slot) {
                R(t->offset, "two textures share slot %u", t->slot);
                break;
            }
    }
    for (uint32_t i = 0; i < p->nconstants; i++) {
        Constant *k = &p->constants[i];
        declare_global(s, &seen, k->name, k->offset);
        if (ty_bound(k->ty)) R(k->offset, ty_texture(k->ty) ? "a texture is not a constant" : "a sampler is not a constant");
        if (ty_ray(k->ty)) R(k->offset, "a %s is not a constant", G(k->ty));
    }
    for (uint32_t i = 0; i < p->nprivates; i++) {
        Global *v = &p->privates[i];
        declare_global(s, &seen, v->name, v->offset);
        if (!ty_numeric(v->ty)) R(v->offset, "a private value is a number, a vector or a matrix, and this is %s", G(v->ty));
    }
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        Function *f = &p->functions[i];
        declare_global(s, &seen, f->name, f->offset);
        if (f->returns == T_SAMPLER) R(f->offset, "a sampler is read as part of a texture, `texture2d(pictures[i], samplers[j])`, and a function does not return one");
        if (ty_ray(f->returns)) R(f->offset, "a function does not return a %s", G(f->returns));
        for (uint32_t j = 0; j < f->nparams; j++) {
            check_name(s, f->params[j].name, f->params[j].offset);
            if (f->params[j].ty == T_SAMPLER) R(f->params[j].offset, "a sampler is read as part of a texture, `texture2d(pictures[i], samplers[j])`, and is not passed in");
            if (f->params[j].ty == T_RAYTREE) R(f->params[j].offset, "a raytree is not passed in: a function names the one the shader declared");
            if (f->params[j].ty == T_RAY_QUERY) R(f->params[j].offset, "a ray_query is not passed in: the function that follows the ray declares it");
            for (uint32_t k = 0; k < j; k++)
                if (str_eq(f->params[k].name, f->params[j].name)) {
                    R(f->params[j].offset, "`%S` is already a parameter of `%S`", f->params[j].name, f->name);
                    break;
                }
        }
    }
    for (uint32_t i = 0; i < p->nblocks; i++) {
        Block *b = &p->blocks[i];
        declare_global(s, &seen, b->name, b->offset);
        clash(s, &p->blocks[0].slot, sizeof(Block), i, b->offset, "uniform blocks");
        lay_out_block(s, b, &seen);
    }
    for (uint32_t i = 0; i < p->nstructs; i++) {
        declare_global(s, &seen, p->structs[i].name, p->structs[i].offset);
        lay_out_struct(s, &p->structs[i]);
    }
    for (uint32_t i = 0; i < p->nbuffers; i++) {
        Global *b = &p->buffers[i];
        declare_global(s, &seen, b->name, b->offset);
        use(s, USES_BUFFER, b->offset);
        if (b->ty == T_STRUCT || !buffer_value(s, b->ty, b->offset, "a buffer")) continue;
        if (ty_components(b->ty) == 3)
            R(b->offset, "each %s of a buffer is sixteen bytes from the next under std430, not the twelve of an array of them on the CPU; use a %s, or a struct", G(b->ty), G(ty_vector_of(ty_base(b->ty), 4)));
    }
    for (uint32_t i = 0; i < p->nimages; i++) {
        declare_global(s, &seen, p->images[i].name, p->images[i].offset);
        use(s, USES_IMAGE, p->images[i].offset);
    }
    for (uint32_t i = 0; i < p->nraytrees; i++) {
        declare_global(s, &seen, p->raytrees[i].name, p->raytrees[i].offset);
        use(s, USES_RAYS, p->raytrees[i].offset);
    }
    resource_slots(s);
    for (uint32_t i = 0; i < p->nshared; i++) {
        Global *v = &p->shared[i];
        declare_global(s, &seen, v->name, v->offset);
        use(s, USES_SHARED, v->offset);
        if (!ty_numeric(v->ty)) R(v->offset, "shared memory holds numbers, not %s", G(v->ty));
        else p->shared_size += value_size(v->ty, v->count);
    }
    for (uint32_t i = 0; i < p->npayload; i++) {
        Global *v = &p->payload[i];
        declare_global(s, &seen, v->name, v->offset);
        if (v->ty == T_BOOL) { R(v->offset, "the payload holds numbers, and a bool has no size in SPIR-V to hand over; use a uint"); continue; }
        if (!ty_numeric(v->ty)) { R(v->offset, "the payload holds numbers, not %s", G(v->ty)); continue; }
        uint32_t align = v->count ? 16 : ty_align_in_buffer(v->ty);
        v->byte_offset = align_up(p->payload_size, align);
        p->payload_size = v->byte_offset + value_size(v->ty, v->count);
    }
}

/* ------------------------------------------------------------- conversions */

/* A whole number written where a float or a `uint` belongs becomes one, in
   the literal itself. */
static bool coerce_quietly(Expr *e, int wanted, int actual) {
    if (actual == wanted) return true;
    if (actual != T_INT || e->kind != E_NUMBER) return false;
    bool hex = e->text.n >= 2 && e->text.p[0] == '0' && (e->text.p[1] == 'x' || e->text.p[1] == 'X');
    if (wanted == T_FLOAT && !hex) {
        e->is_float = true;
        e->ty = T_FLOAT;
        return true;
    }
    if (wanted == T_UINT) {
        e->is_unsigned = true;
        e->ty = T_UINT;
        return true;
    }
    return false;
}

static bool coerce(S *s, Expr *e, int wanted, int actual, const char *what) {
    if (actual == T_VOID) return false;
    if (coerce_quietly(e, wanted, actual)) return true;
    R(e->offset, "%s is %s, and a %s was wanted", what, G(actual), G(wanted));
    return false;
}

static int whole_result(S *s, int op, int l, int r, uint32_t offset) {
    if (ty_base(l) != ty_base(r)) {
        R(offset, "`%s` on %s and %s: an int and a uint do not mix; convert one", binary_spelling[op], G(l), G(r));
        return -1;
    }
    if (l == r || ty_scalar(r)) return l;
    if (ty_scalar(l) && op != O_SHL && op != O_SHR) return r;
    R(offset, "`%s` is not defined between %s and %s", binary_spelling[op], G(l), G(r));
    return -1;
}

static int binary_result(S *s, int op, int l, int r, uint32_t offset) {
    const char *sp = binary_spelling[op];
    if (l == T_VOID || r == T_VOID) return -1;
    if (op == O_AND || op == O_OR) {
        if (l != T_BOOL || r != T_BOOL) return R(offset, "`%s` joins two bools, and these are %s and %s", sp, G(l), G(r)), -1;
        return T_BOOL;
    }
    if (op >= O_LT && op <= O_NE) {
        if (!ty_scalar(l) || !ty_scalar(r)) return R(offset, "`%s` compares two scalars; compare the components you mean", sp), -1;
        if (l != r) return R(offset, "`%s` compares two of the same, and these are %s and %s", sp, G(l), G(r)), -1;
        if (l == T_BOOL && op != O_EQ && op != O_NE) return R(offset, "`%s` orders numbers, and these are bools; `==` and `!=` are the ones for bools", sp), -1;
        return T_BOOL;
    }
    if (op == O_REM || op >= O_BIT_AND) {
        if (!ty_integer(l) || !ty_integer(r)) {
            if (op == O_REM) R(offset, "`%%` is for whole numbers; `mod` is the one for floats");
            else R(offset, "`%s` works on the bits of whole numbers, and these are %s and %s", sp, G(l), G(r));
            return -1;
        }
        return whole_result(s, op, l, r, offset);
    }
    if (!ty_numeric(l) || !ty_numeric(r)) return R(offset, "`%s` needs numbers, and these are %s and %s", sp, G(l), G(r)), -1;
    if (ty_integer(l) && ty_integer(r)) return whole_result(s, op, l, r, offset);
    if ((ty_integer(l) && l != T_INT) || (ty_integer(r) && r != T_INT))
        return R(offset, "`%s` between %s and %s: convert the whole numbers to floats first", sp, G(l), G(r)), -1;
    if (l == r) return l;
    if (op == O_MUL) {
        if (ty_matrix(l) && ty_vector(r)) {
            if (ty_dimension(l) != ty_components(r)) return R(offset, "a %s multiplies a %s, not a %s", G(l), G(ty_vector_of(T_FLOAT, ty_dimension(l))), G(r)), -1;
            return r;
        }
        if (ty_vector(l) && ty_matrix(r)) {
            if (ty_dimension(r) != ty_components(l)) return R(offset, "a %s multiplies a %s, not a %s", G(r), G(ty_vector_of(T_FLOAT, ty_dimension(r))), G(l)), -1;
            return l;
        }
    }
    if (l == T_INT && r == T_FLOAT) return T_FLOAT;
    if (r == T_FLOAT || r == T_INT) return l;
    if (l == T_FLOAT || l == T_INT) return r;
    R(offset, "`%s` is not defined between %s and %s", sp, G(l), G(r));
    return -1;
}

/* ------------------------------------------------------------- expressions */

static int expression(S *s, Expr *e);

/* Whether the stage being read has what `need_what` says: a group of
   threads, the neighbouring pixels a slope is taken from, or rays. A function
   has it if every stage that calls it has, which is asked once they are known. */
static bool in_group(S *s, int need_what, uint32_t offset) {
    if (s->where != WHERE_FUNCTION) return stage_has(s->where, need_what);
    if (s->constant) return true;
    uint32_t bit = 1u << need_what, f = s->function;
    if (!(s->needs[f] & bit)) {
        s->needs[f] |= (uint8_t)bit;
        s->needs_at[f * NEED_COUNT + (uint32_t)need_what] = offset;
    }
    return true;
}

/* A mesh stage's vertices and primitives: written one at a time, never read. */
static int mesh_output(S *s, Expr *e, int ty) {
    if (!s->indexing) return R(e->offset, "the mesh stage writes `%S` one vertex or primitive at a time: `%S[i]`", e->text, e->text), T_VOID;
    if (!s->writing) return R(e->offset, "`%S` is what the mesh stage gives; it is written with `=`, not read", e->text), T_VOID;
    return ty;
}

/* A buffer, an image, a raytree, shared memory and the payload, by name; -1
   if `e` names none of them. */
static int new_name(S *s, Expr *e) {
    Program *p = s->p;
    Str t = e->text;
    for (uint32_t i = 0; i < p->nbuffers; i++)
        if (str_eq(p->buffers[i].name, t)) {
            e->bind = BIND_BUFFER, e->a = i;
            s->used_buffers[i] = true;
            if (s->constant) return R(e->offset, "a constant is worked out before the shader runs, and `%S` is not known then", t), T_VOID;
            return T_BUFFER;
        }
    for (uint32_t i = 0; i < p->nimages; i++)
        if (str_eq(p->images[i].name, t)) {
            e->bind = BIND_IMAGE, e->a = i;
            s->used_images[i] = true;
            if (s->constant) return R(e->offset, "a constant is worked out before the shader runs, and `%S` is not known then", t), T_VOID;
            return p->images[i].ty;
        }
    for (uint32_t i = 0; i < p->nraytrees; i++)
        if (str_eq(p->raytrees[i].name, t)) {
            s->used_raytrees[i] = true;
            return R(e->offset, "`%S` is a raytree, and only `ray_begin` takes one, as its second argument", t), T_VOID;
        }
    for (uint32_t i = 0; i < p->nshared; i++)
        if (str_eq(p->shared[i].name, t)) {
            const Global *v = &p->shared[i];
            e->bind = BIND_SHARED, e->a = i;
            if (s->constant) return R(e->offset, "a constant is worked out before the shader runs, and `%S` is not known then", t), T_VOID;
            if (!in_group(s, NEED_GROUP, e->offset)) return R(e->offset, "`%S` is shared by the threads of a group, and the %s stage has no group", t, stage_name[s->where]), T_VOID;
            if (v->count && !s->indexing) return R(e->offset, "`%S` is an array of %u; it is read an element at a time: `%S[i]`", t, v->count, t), T_VOID;
            return v->ty;
        }
    for (uint32_t i = 0; i < p->npayload; i++)
        if (str_eq(p->payload[i].name, t)) {
            const Global *v = &p->payload[i];
            e->bind = BIND_PAYLOAD, e->a = i;
            if (s->where != WHERE_TASK && s->where != WHERE_MESH)
                return R(e->offset, "`%S` is the payload, which the task stage writes and the mesh stage reads%s", t, s->where == WHERE_FUNCTION ? "; pass it in" : ""), T_VOID;
            if (v->count && !s->indexing) return R(e->offset, "`%S` is an array of %u; it is read an element at a time: `%S[i]`", t, v->count, t), T_VOID;
            return v->ty;
        }
    return -1;
}

/* What a compute, task or mesh stage knows of itself; -1 for none. */
static int stage_name_expr(S *s, Expr *e) {
    static const struct { const char *name; uint8_t bind, ty; } group_names[] = {
        { "global_id", BIND_GLOBAL_ID, T_UVEC3 }, { "group_id", BIND_GROUP_ID, T_UVEC3 },
        { "local_id", BIND_LOCAL_ID, T_UVEC3 }, { "local_index", BIND_LOCAL_INDEX, T_UINT },
    };
    Str t = e->text;
    for (unsigned i = 0; i < sizeof group_names / sizeof group_names[0]; i++) {
        if (!str_is(t, group_names[i].name)) continue;
        e->bind = group_names[i].bind;
        if (!stage_has_group(s->where))
            return R(e->offset, "`%S` is a thread's place in its group, which only a compute, task or mesh stage has%s", t, s->where == WHERE_FUNCTION ? "; pass it in" : ""), T_VOID;
        return group_names[i].ty;
    }
    bool indices = str_is(t, "indices");
    if (!indices && !str_is(t, "cull_primitive")) return -1;
    e->bind = indices ? BIND_INDICES : BIND_CULL_PRIMITIVE;
    if (s->where != WHERE_MESH) return R(e->offset, "`%S` belongs to the mesh stage", t), T_VOID;
    return mesh_output(s, e, !indices ? T_BOOL : s->p->stages[WHERE_MESH].topology == TOPOLOGY_LINES ? T_UVEC2 : T_UVEC3);
}

/* Which colour a name is, `target` or `target1` to `target7`; -1 for none. From
   `target2` on they are the language's only where nothing declared has the name. */
static int colour_named(Str t) {
    const uint32_t word = sizeof "target" - 1;
    if (t.n < word || memcmp(t.p, "target", word) != 0) return -1;
    if (t.n == word) return 0;
    return t.n == word + 1 && t.p[word] > '0' && t.p[word] < '0' + MOST_COLOURS ? t.p[word] - '0' : -1;
}

static int name_expr(S *s, Expr *e) {
    Str t = e->text;
    Program *p = s->p;
    for (uint32_t i = s->locals.n; i-- > 0;)
        if (str_eq(LOCALS[i].name, t)) {
            e->bind = BIND_LOCAL;
            if (LOCALS[i].ty == T_RAY_QUERY)
                return R(e->offset, "`%S` is a ray_query, which the `ray_` and `candidate_` functions take as their first argument, and which is not copied, passed or returned", t), T_VOID;
            return LOCALS[i].ty;
        }
    for (uint32_t i = 0; i < p->nconstants; i++)
        if (str_eq(p->constants[i].name, t)) return e->bind = BIND_CONSTANT, e->a = i, p->constants[i].ty;
    for (uint32_t i = 0; i < p->nprivates; i++)
        if (str_eq(p->privates[i].name, t)) return e->bind = BIND_PRIVATE, e->a = i, p->privates[i].ty;
    for (uint32_t bi = 0; bi < p->nblocks; bi++)
        for (uint32_t fi = 0; fi < p->blocks[bi].nfields; fi++) {
            Field *f = &p->blocks[bi].fields[fi];
            if (!str_eq(f->name, t)) continue;
            e->bind = BIND_UNIFORM_FIELD, e->a = bi, e->b = fi;
            s->used_blocks[bi] = true;
            if (f->count && !s->indexing) return R(e->offset, "`%S` is an array of %u; it is read an element at a time: `%S[i]`", t, f->count, t), T_VOID;
            return f->ty;
        }
    for (uint32_t i = 0; i < p->ntextures; i++)
        if (str_eq(p->textures[i].name, t)) {
            s->used_textures[i] = true;
            e->bind = BIND_TEXTURE, e->a = i;
            if (p->textures[i].bindless && !s->indexing)
                return R(e->offset, "`%S` is the table's %s; one is chosen by its index: `%S[i]`", t, p->textures[i].ty == T_SAMPLER ? "samplers" : "textures", t), T_VOID;
            return p->textures[i].ty;
        }
    int found = new_name(s, e);
    if (found >= 0) return found;
    for (uint32_t i = 0; i < p->nattributes; i++)
        if (str_eq(p->attributes[i].name, t)) {
            if (s->where != WHERE_VERTEX) return R(e->offset, "`%S` is an attribute, which only the vertex stage has", t), T_VOID;
            return e->bind = BIND_ATTRIBUTE, e->a = i, p->attributes[i].ty;
        }
    for (uint32_t i = 0; i < p->nvaryings; i++)
        if (str_eq(p->varyings[i].name, t)) {
            if (s->where == WHERE_FUNCTION) return R(e->offset, "`%S` is a varying, and a function is shared by both stages; pass it in", t), T_VOID;
            e->bind = BIND_VARYING, e->a = i;
            if (s->where == WHERE_MESH) return mesh_output(s, e, p->varyings[i].ty);
            if (s->where == WHERE_COMPUTE || s->where == WHERE_TASK)
                return R(e->offset, "`%S` is a varying, which passes from the vertex or mesh stage to the fragment stage", t), T_VOID;
            return p->varyings[i].ty;
        }
    if (str_is(t, "position")) {
        if (s->where == WHERE_MESH) return e->bind = BIND_POSITION, mesh_output(s, e, T_VEC4);
        if (s->where != WHERE_VERTEX) return R(e->offset, "`position` belongs to the vertex stage"), T_VOID;
        return e->bind = BIND_POSITION, T_VEC4;
    }
    int colour = colour_named(t);
    if (colour >= 0) {
        if (s->where != WHERE_FRAGMENT) return R(e->offset, "`%S` belongs to the fragment stage", t), T_VOID;
        if (p->depth_only) return R(e->offset, "this shader gives no colour - it was compiled depth only - so there is no `%S`", t), T_VOID;
        return e->bind = BIND_TARGET, e->a = (uint32_t)colour, T_VEC4;
    }
    if (str_is(t, "vertex_index") || str_is(t, "instance_index")) {
        if (s->where != WHERE_VERTEX) return R(e->offset, "`%S` belongs to the vertex stage", t), T_VOID;
        return e->bind = t.p[0] == 'v' ? BIND_VERTEX_INDEX : BIND_INSTANCE_INDEX, T_INT;
    }
    static const struct { const char *name; uint8_t bind, ty; } fragment_names[] = {
        { "frag_depth", BIND_FRAG_DEPTH, T_FLOAT }, { "frag_coord", BIND_FRAG_COORD, T_VEC2 }, { "front_facing", BIND_FRONT_FACING, T_BOOL },
    };
    for (unsigned i = 0; i < 3; i++) {
        if (!str_is(t, fragment_names[i].name)) continue;
        if (s->where != WHERE_FRAGMENT) return R(e->offset, "`%S` belongs to the fragment stage", t), T_VOID;
        return e->bind = fragment_names[i].bind, fragment_names[i].ty;
    }
    found = stage_name_expr(s, e);
    if (found >= 0) return found;
    if (!in_unread(s->c, t)) R(e->offset, "`%S` is not anything this shader declared", t);
    return T_VOID;
}

/* The array field `base` names, if it names one and no local hides it. */
static const Field *array_field(S *s, const Expr *base) {
    if (base->kind != E_NAME) return 0;
    for (uint32_t i = 0; i < s->locals.n; i++)
        if (str_eq(LOCALS[i].name, base->text)) return 0;
    for (uint32_t bi = 0; bi < s->p->nblocks; bi++)
        for (uint32_t fi = 0; fi < s->p->blocks[bi].nfields; fi++) {
            const Field *f = &s->p->blocks[bi].fields[fi];
            if (str_eq(f->name, base->text)) return f->count ? f : 0;
        }
    return 0;
}

const Expr *base_name(const Expr *e) {
    while (e->kind == E_FIELD || e->kind == E_INDEX) e = e->x;
    return e;
}

/* An element of what is not a uniform array: a buffer's, a table's, an
   image's texel, a shared or payload array's, a mesh stage's vertex or
   primitive. */
static int element_expr(S *s, Expr *e) {
    const Program *p = s->p;
    const Expr *x = e->x;
    bool writing = s->writing;
    s->indexing = x->kind == E_NAME;
    int base = expression(s, e->x);
    s->indexing = s->writing = false;
    int which = expression(s, e->y);
    s->writing = writing;

    int element = -1;
    uint32_t count = 0; /* how many there are, when it is known */
    if (x->kind == E_NAME) {
        switch (x->bind) {
        case BIND_BUFFER: element = p->buffers[x->a].ty; break;
        case BIND_TEXTURE: if (p->textures[x->a].bindless) element = p->textures[x->a].ty; break;
        case BIND_SHARED: if ((count = p->shared[x->a].count) != 0) element = p->shared[x->a].ty; break;
        case BIND_PAYLOAD: if ((count = p->payload[x->a].count) != 0) element = p->payload[x->a].ty; break;
        case BIND_IMAGE: {
            const Global *image = &p->images[x->a];
            if (base == T_VOID || which == T_VOID) return T_VOID;
            if (!coerce(s, e->y, ty_image_place(image->ty), which, "the texel's place")) return T_VOID;
            return formats[image->format].value;
        }
        case BIND_POSITION: case BIND_VARYING: case BIND_INDICES: case BIND_CULL_PRIMITIVE:
            if (s->where != WHERE_MESH) break;
            element = base;
            count = x->bind == BIND_POSITION || x->bind == BIND_VARYING ? p->stages[WHERE_MESH].vertices : p->stages[WHERE_MESH].primitives;
            break;
        }
    }
    if (element < 0) {
        R(e->offset, "only an array has elements, and an array is a field of a uniform block");
        return T_VOID;
    }
    if (base == T_VOID || which == T_VOID) return T_VOID;
    if (which != T_INT && which != T_UINT) return R(e->y->offset, "an element is chosen by an int, not %s", G(which)), T_VOID;
    if (count && e->y->kind == E_NUMBER) {
        uint32_t at;
        if (!parse_u32(e->y->text, 10, &at)) at = 0xFFFFFFFFu;
        if (at >= count) return R(e->y->offset, "`%S` has %u elements, from nought to %u", x->text, count, count - 1), T_VOID;
    }
    return element;
}

static int index_expr(S *s, Expr *e) {
    const Field *array = array_field(s, e->x);
    if (!array) return element_expr(s, e);
    s->indexing = true;
    int element = expression(s, e->x);
    s->indexing = false;
    int which = expression(s, e->y);
    if (which != T_VOID && which != T_INT && which != T_UINT) return R(e->y->offset, "an element is chosen by an int, not %s", G(which)), T_VOID;
    if (e->y->kind == E_NUMBER) {
        uint32_t at;
        if (!parse_u32(e->y->text, 10, &at)) at = 0xFFFFFFFFu;
        if (at >= array->count) return R(e->y->offset, "`%S` has %u elements, from nought to %u", array->name, array->count, array->count - 1), T_VOID;
    }
    return element;
}

/* A field is a swizzle: the only things with parts are vectors. */
static int field_expr(S *s, Expr *e) {
    int base = expression(s, e->x);
    if (base == T_VOID) return T_VOID;
    Str letters = e->text;
    if (base == T_STRUCT) {
        const Struct *st = &s->p->structs[s->p->buffers[base_name(e->x)->a].structure];
        for (uint32_t i = 0; i < st->nfields; i++)
            if (str_eq(st->fields[i].name, letters)) return e->a = i, st->fields[i].ty;
        return (in_unread(s->c, letters) ? (void)0 : R(e->offset, "a %S has no field `%S`", st->name, letters)), T_VOID;
    }
    if (!ty_any_vector(base)) return R(e->offset, "a %s has no `%S`; only a vector has parts", G(base), letters), T_VOID;
    if (letters.n > 4) return R(e->offset, "`%S` is more than four components", letters), T_VOID;
    uint32_t width = ty_components(base);
    const char *set = 0;
    for (uint32_t i = 0; i < letters.n; i++) {
        char letter = letters.p[i];
        const char *from = 0;
        int at = -1;
        for (int k = 0; k < 4; k++) {
            if ("xyzw"[k] == letter) from = "xyzw", at = k;
            else if ("rgba"[k] == letter && !from) from = "rgba", at = k;
        }
        if (!from) return R(e->offset, "`%c` is not a component; they are `xyzw` or `rgba`", letter), T_VOID;
        if (set && set[0] != from[0]) return R(e->offset, "`%S` mixes `xyzw` with `rgba`", letters), T_VOID;
        set = from;
        if ((uint32_t)at >= width) return R(e->offset, "a %s has no `%c`", G(base), letter), T_VOID;
    }
    return ty_vector_of(ty_base(base), letters.n);
}

/* An atomic's first argument: a whole number that other threads see too - in
   a writable buffer, in shared memory, or a texel of an image of them. */
static bool atomic_place(S *s, const Expr *dest, int ty) {
    const Program *p = s->p;
    const Expr *base = base_name(dest);
    if (ty != T_INT && ty != T_UINT) return R(dest->offset, "an atomic works on an int or a uint, and this is %s", G(ty)), false;
    if (base->kind == E_NAME) {
        switch (base->bind) {
        case BIND_SHARED: return true;
        case BIND_BUFFER:
            if (p->buffers[base->a].writable) return true;
            return R(dest->offset, "`%S` is a readonly buffer, and an atomic writes", base->text), false;
        case BIND_IMAGE: {
            int format = p->images[base->a].format;
            if (dest->kind == E_INDEX && dest->x == base && (format == F_R32UI || format == F_R32I)) return true;
            return R(dest->offset, "an atomic works on an image of `r32ui` or `r32i`, a texel at a time"), false;
        }
        }
    }
    return R(dest->offset, "an atomic works on what other threads see - a writable buffer, shared memory or an image - and this is none of them"), false;
}

/* The ray query a ray builtin's first argument names, or null. */
static const Local *ray_local(S *s, Expr *e) {
    for (uint32_t i = s->locals.n; e->kind == E_NAME && i-- > 0;) {
        if (!str_eq(LOCALS[i].name, e->text)) continue;
        if (LOCALS[i].ty != T_RAY_QUERY) break;
        e->bind = BIND_LOCAL, e->ty = T_RAY_QUERY;
        s->rays_used |= LOCALS[i].ray;
        return &LOCALS[i];
    }
    R(e->offset, "a ray is followed in a local declared for it, `ray_query ray;`, and this is not one");
    return 0;
}

/* The raytree `ray_begin`'s second argument names. */
static bool raytree_named(S *s, Expr *e) {
    bool hidden = e->kind != E_NAME;
    for (uint32_t i = 0; i < s->locals.n && !hidden; i++) hidden = str_eq(LOCALS[i].name, e->text);
    for (uint32_t i = 0; i < s->p->nraytrees && !hidden; i++) {
        if (!str_eq(s->p->raytrees[i].name, e->text)) continue;
        e->bind = BIND_RAYTREE, e->a = i, e->ty = T_RAYTREE;
        return s->used_raytrees[i] = true;
    }
    return R(e->offset, "`ray_begin` follows a ray through a raytree the shader declares, `raytree world : 0;`, and this is not one"), false;
}

/* `ray_first_hit | ray_skip_back`: RAY_* bits, by name and known here. */
static bool ray_words_of(S *s, const Expr *e, uint32_t *bits) {
    if (e->kind == E_BINARY && e->op == O_BIT_OR) return ray_words_of(s, e->x, bits) && ray_words_of(s, e->y, bits);
    for (int i = 0; e->kind == E_NAME && i < RAY_WORD_COUNT; i++)
        if (str_is(e->text, ray_words[i].name)) return *bits |= ray_words[i].bit, true;
    return R(e->offset, "how a ray is followed is said with `ray_first_hit`, `ray_all_solid`, `ray_all_candidates`, `ray_skip_back` and `ray_skip_front`, joined by `|`"), false;
}

/* `ray_begin(ray, world, mask, origin, least, direction, most, words)`. */
static void ray_begin(S *s, Expr *e, const Local *ray) {
    enum { MASK = 2, WORDS = 7 }; /* the first argument with a value, and the words after the last */
    static const uint8_t wanted[WORDS] = { T_RAY_QUERY, T_RAYTREE, T_UINT, T_VEC3, T_FLOAT, T_VEC3, T_FLOAT };
    static const char *const what[WORDS] = { 0, 0, "the mask", "where the ray starts", "the least distance", "the ray's direction", "the most distance" };
    Expr **args = e->args;
    if (s->statement != e) R(e->offset, "`ray_begin` is a statement of its own");
    raytree_named(s, args[1]);
    for (uint32_t i = MASK; i < WORDS; i++) coerce(s, args[i], wanted[i], args[i]->ty, what[i]);
    uint32_t bits = 0;
    if (e->nargs > WORDS && ray_words_of(s, args[WORDS], &bits)) {
        if ((bits & RAY_ALL_SOLID) && (bits & RAY_ALL_CANDIDATES)) R(args[WORDS]->offset, "every triangle is solid or every one is a candidate, not both");
        if ((bits & RAY_SKIP_BACK) && (bits & RAY_SKIP_FRONT)) R(args[WORDS]->offset, "a ray that skips the back and the front of every triangle meets none");
    }
    /* The words are kept as bits, and are no value the emitters would write. */
    e->b = bits;
    e->nargs = WORDS;
    s->rays.begun |= ray->ray;
    s->rays.candidate &= ~ray->ray;
}

/* A ray builtin: its query by name, then what only some places have - a ray
   begun, and a candidate, which is inside `while (ray_next(ray))`. */
static int ray_builtin(S *s, Expr *e, int which) {
    const Builtin *f = &builtins[which];
    const char *name = f->name;
    enum { VALUES_FROM = 2, VALUES_TO = 7 }; /* the arguments that are values: not the query, the raytree and the words */
    for (uint32_t i = which == B_RAY_BEGIN ? VALUES_FROM : 1; i < e->nargs && i < VALUES_TO; i++) expression(s, e->args[i]);
    const Local *ray = e->nargs ? ray_local(s, e->args[0]) : 0;
    if (e->nargs < f->min_args || e->nargs > f->max_args) {
        if (which == B_RAY_BEGIN) return R(e->offset, "`ray_begin(ray, world, mask, origin, least, direction, most)` takes 7 arguments, or 8 with how the ray is followed, and this passes %u", e->nargs), T_VOID;
        return R(e->offset, "`%s` takes 1 argument, and this passes %u", name, e->nargs), T_VOID;
    }
    if (!in_group(s, NEED_RAYS, e->offset)) return R(e->offset, "`%s` follows a ray, which the compute and the fragment stage can, and the %s stage cannot", name, stage_name[s->where]), T_VOID;
    if (!ray) return T_VOID;
    if (which == B_RAY_BEGIN) return ray_begin(s, e, ray), T_VOID;
    if (!(s->rays.begun & ray->ray)) return R(e->offset, "`%S` is not begun on every way here: `ray_begin(%S, ...)` comes first", ray->name, ray->name), T_VOID;
    if (which == B_RAY_NEXT) {
        s->rays.candidate &= ~ray->ray;
        if (s->condition == e) s->advanced = ray->ray;
        else if (s->statement != e) return R(e->offset, "`ray_next` is the whole condition of a `while` or an `if`, or a statement of its own"), T_VOID;
        return T_BOOL;
    }
    if ((which == B_RAY_ACCEPT || which >= B_CANDIDATE_DISTANCE) && !(s->rays.candidate & ray->ray))
        return R(e->offset, "`%s` is about the candidate a ray is at, which it is inside `while (ray_next(%S)) { ... }`", name, ray->name), T_VOID;
    switch (which) {
    case B_RAY_ACCEPT:
        if (s->statement != e) R(e->offset, "`ray_accept` is a statement of its own");
        return T_VOID;
    case B_RAY_MET: case B_RAY_FRONT: case B_CANDIDATE_FRONT: return T_BOOL;
    case B_RAY_DISTANCE: case B_CANDIDATE_DISTANCE: return T_FLOAT;
    case B_RAY_CORNERS: case B_CANDIDATE_CORNERS: return T_VEC2;
    default: return T_UINT; /* the instance, the geometry and the triangle */
    }
}

/* What a compute, task or mesh stage, a buffer, an image or a wave brings. */
static int new_builtin(S *s, Expr *e, int which, const int *ty) {
    const Builtin *f = &builtins[which];
    const char *name = f->name;
    Expr **args = e->args;
    switch (f->typing) {
    case TY_BUFFER_LENGTH:
        if (ty[0] != T_BUFFER) return R(args[0]->offset, "`buffer_length` counts a buffer's elements, and this is %s", G(ty[0])), T_VOID;
        return T_UINT;
    case TY_IMAGE_SIZE:
        if (!ty_image(ty[0])) return R(args[0]->offset, "`image_size` measures an image, and this is %s", G(ty[0])), T_VOID;
        return ty_image_place(ty[0]);
    case TY_ATOMIC:
        use(s, USES_ATOMIC, e->offset);
        if (s->whole != e)
            return R(e->offset, "`%s` is a statement of its own, or the whole value of a declaration or of an `=`: HLSL hands back what was there through an argument", name), T_VOID;
        if (!atomic_place(s, args[0], ty[0])) return T_VOID;
        for (uint32_t i = 1; i < e->nargs; i++)
            if (!coerce(s, args[i], ty[0], ty[i], "this value")) return T_VOID;
        return ty[0];
    case TY_NOTHING:
        use(s, USES_BARRIER, e->offset);
        if (s->statement != e) return R(e->offset, "`%s` is a statement of its own", name), T_VOID;
        if (!in_group(s, NEED_GROUP, e->offset)) return R(e->offset, "`%s` waits for the threads of a group, and the %s stage has no group", name, stage_name[s->where]), T_VOID;
        return T_VOID;
    case TY_COUNTS: {
        int stage = which == B_SET_MESH_OUTPUTS ? WHERE_MESH : WHERE_TASK;
        if (s->where != stage) return R(e->offset, "`%s` belongs to the %s stage", name, stage_name[stage]), T_VOID;
        if (s->statement != e || s->depth != 1)
            return R(e->offset, "`%s` is a statement of the %s stage's own, outside any `if` or loop", name, stage_name[stage]), T_VOID;
        for (uint32_t i = 0; i < e->nargs; i++)
            if (!coerce(s, args[i], T_UINT, ty[i], "a count")) return T_VOID;
        return T_VOID;
    }
    case TY_WAVE_QUERY:
        use(s, USES_WAVE, e->offset);
        return which == B_WAVE_IS_FIRST_LANE ? T_BOOL : T_UINT;
    case TY_WAVE_VOTE:
        use(s, USES_WAVE, e->offset);
        if (ty[0] != T_BOOL) return R(args[0]->offset, "`%s` asks every lane a bool, and this is %s", name, G(ty[0])), T_VOID;
        return which == B_WAVE_ANY || which == B_WAVE_ALL ? T_BOOL : which == B_WAVE_BALLOT ? T_UVEC4 : T_UINT;
    case TY_WAVE_VALUE: {
        use(s, USES_WAVE, e->offset);
        bool reads = which == B_WAVE_READ_FIRST || which == B_WAVE_READ_LANE;
        bool fits = ty_scalar(ty[0]) || ty_any_vector(ty[0]);
        if (!fits || (!reads && ty[0] == T_BOOL))
            return R(args[0]->offset, "`%s` works on %s, and this is %s", name, reads ? "a scalar or a vector" : "numbers and vectors of them", G(ty[0])), T_VOID;
        if (which == B_WAVE_READ_LANE && !coerce(s, args[1], T_UINT, ty[1], "the lane")) return T_VOID;
        return ty[0];
    }
    default: /* TY_WAVE_BITS */
        use(s, USES_WAVE, e->offset);
        if (!ty_integer(ty[0])) return R(args[0]->offset, "`%s` works on the bits of whole numbers, and this is %s", name, G(ty[0])), T_VOID;
        return ty[0];
    }
}

/* An element of the table's textures, or of its samplers. */
static bool table_element(const Program *p, const Expr *x, bool sampler) {
    if (x->kind != E_INDEX || x->x->kind != E_NAME || x->x->bind != BIND_TEXTURE) return false;
    const Global *t = &p->textures[x->x->a];
    return t->bindless && (t->ty == T_SAMPLER) == sampler;
}

static int builtin_call(S *s, Expr *e, int which) {
    if (builtin_ray(which)) return ray_builtin(s, e, which);
    const Builtin *f = &builtins[which];
    const char *name = f->name;
    Expr **args = e->args;
    uint32_t n = e->nargs;
    const Expr *outer = s->read_texture;
    s->read_texture = n ? args[0] : 0;
    for (uint32_t i = 0; i < n; i++) expression(s, args[i]);
    s->read_texture = outer;
    if (n < f->min_args || n > f->max_args) {
        if (f->min_args == f->max_args) R(e->offset, "`%s` takes %u argument%s, and this passes %u", name, f->min_args, f->min_args == 1 ? "" : "s", n);
        else R(e->offset, "`%s` takes %u or %u arguments, and this passes %u", name, f->min_args, f->max_args, n);
        return T_VOID;
    }
    if ((which == B_SAMPLE || which == B_SAMPLE_BIAS || which == B_DDX || which == B_DDY) && !in_group(s, NEED_DERIVATIVES, e->offset))
        return R(e->offset, "`%s` takes a slope from the neighbouring pixels, and the %s stage has none; `sample_level` and `texel_fetch` name the level", name, stage_name[s->where]), T_VOID;
    /* Each argument's type as it came back; a conversion changes only its own. */
    int ty[3];
    for (uint32_t i = 0; i < n; i++)
        if ((ty[i] = args[i]->ty) == T_VOID) return T_VOID;
    if (which >= B_FIRST_NEW) return new_builtin(s, e, which, ty);

    switch (f->typing) {
    case TY_SAMPLE:
    case TY_SAMPLE_LEVEL:
        if (table_element(s->p, args[0], false))
            return R(args[0]->offset, "a texture of the table has no sampler of its own; `%s(%s(%S[i], samplers[j]), ...)` reads it with one of the table's", name,
                     type_name[ty[0]], args[0]->x->text), T_VOID;
        if (ty[0] == T_TEXTURE2D_SHADOW) return R(args[0]->offset, "`%s` reads a texture2d, and a texture2d_shadow is read with `sample_compare`", name), T_VOID;
        if (ty[0] != T_TEXTURE2D && ty[0] != T_TEXTURE3D && ty[0] != T_TEXTURE2D_ARRAY && ty[0] != T_TEXTURE_CUBE)
            return R(args[0]->offset, "`%s` reads a texture, and this is %s", name, G(ty[0])), T_VOID;
        if (!coerce(s, args[1], ty_coordinate(ty[0]), ty[1], "the coordinate")) return T_VOID;
        if (f->typing == TY_SAMPLE_LEVEL && !coerce(s, args[2], T_FLOAT, ty[2], which == B_SAMPLE_BIAS ? "the bias" : "the level")) return T_VOID;
        return T_VEC4;
    case TY_SAMPLE_COMPARE:
        if (ty[0] != T_TEXTURE2D_SHADOW) return R(args[0]->offset, "`sample_compare` compares with a texture2d_shadow, and this is %s", ty[0] == T_TEXTURE2D ? "a texture2d" : G(ty[0])), T_VOID;
        if (!coerce(s, args[1], T_VEC2, ty[1], "the coordinate")) return T_VOID;
        if (!coerce(s, args[2], T_FLOAT, ty[2], "the depth")) return T_VOID;
        return T_FLOAT;
    case TY_TEXEL_FETCH:
    case TY_TEXTURE_SIZE: {
        int t = ty[0];
        if (t == T_TEXTURE2D_SHADOW) return R(args[0]->offset, "`%s` reads a texture2d, and a texture2d_shadow is read with `sample_compare`", name), T_VOID;
        if (!ty_texture(t)) return R(args[0]->offset, "`%s` reads a texture, and this is %s", name, G(t)), T_VOID;
        if (t == T_TEXTURE_CUBE && f->typing == TY_TEXEL_FETCH) return R(args[0]->offset, "a texture_cube is read by a direction, with `sample`; it has no texel at a place"), T_VOID;
        int place = t == T_TEXTURE_CUBE ? T_IVEC2 : ty_coordinate(t) == T_VEC3 ? T_IVEC3 : T_IVEC2;
        if (f->typing == TY_TEXEL_FETCH) {
            if (!coerce(s, args[1], place, ty[1], "the texel's place")) return T_VOID;
            if (!coerce(s, args[2], T_INT, ty[2], "the level")) return T_VOID;
            return T_VEC4;
        }
        if (!coerce(s, args[1], T_INT, ty[1], "the level")) return T_VOID;
        return place;
    }
    case TY_MATRIX:
        if (!ty_matrix(ty[0])) return R(args[0]->offset, "`%s` takes a matrix, and this is %s", name, G(ty[0])), T_VOID;
        return ty[0];
    case TY_CROSS:
        for (uint32_t i = 0; i < n; i++)
            if (!coerce(s, args[i], T_VEC3, ty[i], "an argument to `cross`")) return T_VOID;
        return T_VEC3;
    default: {
        /* The widest argument decides, and the rest have to reach it. */
        int widest = T_FLOAT;
        for (uint32_t i = 0; i < n; i++) {
            if (ty[i] == T_FLOAT || ty[i] == T_INT) continue;
            if (!ty_vector(ty[i])) return R(args[i]->offset, "`%s` works on floats and vectors, and this is %s", name, G(ty[i])), T_VOID;
            if (widest != T_FLOAT && ty[i] != widest) return R(args[i]->offset, "`%s` was given both %s and %s", name, G(widest), G(ty[i])), T_VOID;
            widest = ty[i];
        }
        int wanted = f->typing == TY_COMPONENTWISE ? T_FLOAT : widest;
        for (uint32_t i = 0; i < n; i++)
            if (ty[i] != widest && !coerce(s, args[i], wanted, ty[i], "an argument")) return T_VOID;
        return f->typing == TY_REDUCE ? T_FLOAT : widest;
    }
    }
}

/* `texture2d(pictures[i], samplers[j])`: a texture of the table read with one
   of its samplers, as the texture a builtin reads and nowhere else. */
static int combine(S *s, Expr *e, int ty) {
    Expr **args = e->args;
    const char *spelled = type_name[ty];
    if (e->nargs != 2 || !table_element(s->p, args[0], false) || !table_element(s->p, args[1], true))
        return R(e->offset, "a %s is made of a texture of the table and one of its samplers: `%s(pictures[i], samplers[j])`", spelled, spelled), T_VOID;
    if (args[0]->ty == T_VOID || args[1]->ty == T_VOID) return T_VOID;
    if (args[0]->ty != ty) return R(args[0]->offset, "the table's textures are %s, not %s", type_name[args[0]->ty], spelled), T_VOID;
    if (s->read_texture != e) return R(e->offset, "a %s made of the table's is read where it is made: `sample(%s(pictures[i], samplers[j]), uv)`", spelled, spelled), T_VOID;
    return ty;
}

/* `vec3(x, y, z)`, `float(i)`, and the rest. */
static int construct(S *s, Expr *e, int ty) {
    Expr **args = e->args;
    uint32_t n = e->nargs;
    e->call = CALL_CONSTRUCT;
    e->a = (uint32_t)ty;
    for (uint32_t i = 0; i < n; i++) expression(s, args[i]);
    if (ty_matrix(ty)) return R(e->offset, "there is no matrix literal: GLSL builds one from columns and HLSL from rows, and this library will not pick one for you. Pass it in a uniform block."), T_VOID;
    if (ty_texture(ty) && n == 2) return combine(s, e, ty);
    if (ty_bound(ty) || ty == T_VOID) return R(e->offset, "a %s cannot be made out of anything", G(ty)), T_VOID;
    for (uint32_t i = 0; i < n; i++)
        if (args[i]->ty == T_VOID) return T_VOID;
    if (ty_scalar(ty)) {
        if (n != 1) return R(e->offset, "`%s` converts one value, and this passes %u", G(ty), n), T_VOID;
        if (!ty_scalar(args[0]->ty)) return R(args[0]->offset, "`%s` converts a scalar, and this is %s", G(ty), G(args[0]->ty)), T_VOID;
        return ty;
    }
    uint32_t width = ty_components(ty);
    int base = ty_base(ty);
    if (n == 1 && ty_scalar(args[0]->ty)) {
        int at = args[0]->ty;
        if (base == T_FLOAT) coerce(s, args[0], T_FLOAT, at, "this value");
        else if (at == T_BOOL) return R(args[0]->offset, "a bool is not a whole number; `%s(b ? 1 : 0)` says which", G(ty)), T_VOID;
        else coerce_quietly(args[0], base, at);
        return ty;
    }
    if (n == 1 && ty_any_vector(args[0]->ty) && ty_components(args[0]->ty) == width) return ty;
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; i++) {
        Expr *arg = args[i];
        int at = arg->ty;
        if (base == T_FLOAT && at == T_INT) {
            coerce(s, arg, T_FLOAT, at, "this part");
            total++;
            continue;
        }
        if (ty_scalar(at)) {
            if (at == base || coerce_quietly(arg, base, at)) {
                total++;
                continue;
            }
            return R(arg->offset, "a %s is not part of a %s; convert it: `%s(x)`", G(at), G(ty), G(base)), T_VOID;
        }
        if (!ty_any_vector(at)) return R(arg->offset, "a %s is not part of a vector", G(at)), T_VOID;
        if (ty_base(at) != base) return R(arg->offset, "a %s is not part of a %s; convert it first", G(at), G(ty)), T_VOID;
        total += ty_components(at);
    }
    if (total != width) return R(e->offset, "`%s` wants %u components, and this gives %u", G(ty), width, total), T_VOID;
    return ty;
}

static int call_expr(S *s, Expr *e) {
    int ty = type_from_name(e->text);
    if (ty >= 0 && !ty_ray(ty)) return construct(s, e, ty);
    Program *p = s->p;
    for (uint32_t fi = 0; fi < p->nfunctions; fi++) {
        Function *f = &p->functions[fi];
        if (!str_eq(f->name, e->text)) continue;
        e->call = CALL_USER;
        e->a = fi;
        if (e->nargs != f->nparams) R(e->offset, "`%S` takes %u argument%s, and this passes %u", f->name, f->nparams, f->nparams == 1 ? "" : "s", e->nargs);
        for (uint32_t i = 0; i < e->nargs; i++) {
            int at = expression(s, e->args[i]);
            if (i < f->nparams) coerce(s, e->args[i], f->params[i].ty, at, "this argument");
        }
        return f->returns;
    }
    int b = builtin_find(e->text);
    if (b < 0) {
        if (!in_unread(s->c, e->text)) R(e->offset, "nothing here is called `%S`", e->text);
        for (uint32_t i = 0; i < e->nargs; i++) expression(s, e->args[i]);
        return T_VOID;
    }
    e->call = CALL_BUILTIN;
    e->a = (uint32_t)b;
    return builtin_call(s, e, b);
}

static int expression(S *s, Expr *e) {
    int ty;
    switch (e->kind) {
    case E_NUMBER: ty = e->is_unsigned ? T_UINT : e->is_float ? T_FLOAT : T_INT; break;
    case E_BOOL: ty = T_BOOL; break;
    case E_NAME: ty = name_expr(s, e); break;
    case E_FIELD: ty = field_expr(s, e); break;
    case E_CALL: ty = call_expr(s, e); break;
    case E_INDEX: ty = index_expr(s, e); break;
    case E_UNARY:
        ty = expression(s, e->x);
        if (ty == T_VOID) break;
        if (e->op == U_NEGATE && !ty_numeric(ty)) R(e->offset, "there is no negative of a %s", G(ty)), ty = T_VOID;
        else if (e->op == U_NOT && ty != T_BOOL) R(e->offset, "`!` takes a bool, not %s", G(ty)), ty = T_VOID;
        else if (e->op == U_BIT_NOT && !ty_integer(ty)) R(e->offset, "`~` turns over the bits of whole numbers, not of %s", G(ty)), ty = T_VOID;
        break;
    case E_BINARY: {
        int l = expression(s, e->x), r = expression(s, e->y);
        /* A whole number written beside a `uint` is one. */
        if (ty_base(r) == T_UINT && coerce_quietly(e->x, T_UINT, l)) l = T_UINT;
        if (ty_base(l) == T_UINT && coerce_quietly(e->y, T_UINT, r)) r = T_UINT;
        ty = binary_result(s, e->op, l, r, e->offset);
        if (ty < 0) ty = T_VOID;
        break;
    }
    default: { /* E_TERNARY */
        int cond = expression(s, e->x), then = expression(s, e->y), other = expression(s, e->z);
        if (cond != T_VOID && cond != T_BOOL) R(e->x->offset, "the question in `?:` is a bool, not %s", G(cond));
        if (then == T_VOID || other == T_VOID) ty = T_VOID;
        else if (then == T_STRUCT || then == T_BUFFER) R(e->offset, "`?:` chooses between values, and %s is read a part at a time", G(then)), ty = T_VOID;
        else if (then == other) ty = then;
        else if (coerce_quietly(e->y, other, then)) ty = other;
        else if (coerce_quietly(e->z, then, other)) ty = then;
        else R(e->offset, "the two answers of `?:` are %s and %s", G(then), G(other)), ty = T_VOID;
        break;
    }
    }
    e->ty = (uint8_t)ty;
    return ty;
}

/* -------------------------------------------------------------- statements */

static void body(S *s, Body b);

static void declare_local(S *s, Str t, int ty, uint32_t offset) {
    check_name(s, t, offset);
    for (uint32_t i = 0; i < s->locals.n; i++)
        if (LOCALS[i].depth == s->depth && str_eq(LOCALS[i].name, t)) R(offset, "`%S` is already declared here", t);
    uint32_t ray = 0;
    if (ty == T_RAY_QUERY) {
        if (s->ray_count == MAX_RAY_QUERIES) R(offset, "a stage or a function has at most %u ray queries", (unsigned)MAX_RAY_QUERIES);
        else ray = 1u << s->ray_count++;
    }
    Local *l = VEC_PUSH(s->c->scratch, &s->locals, Local);
    if (l) *l = (Local){ t, (uint8_t)ty, s->depth, offset, ray };
}

/* A ray_query that is never begun is refused: DXC writes no DXIL for a stage
   that has one and no other. */
static void pop_scope(S *s) {
    while (s->locals.n > 0 && LOCALS[s->locals.n - 1].depth >= s->depth) {
        const Local *l = &LOCALS[--s->locals.n];
        if (l->ray & ~s->rays_used) R(l->offset, "`%S` is declared and never begun", l->name);
    }
    s->depth--;
}

static void declare_statement(S *s, Declare *d, uint32_t offset) {
    if (ty_bound(d->ty) || d->ty == T_VOID || d->ty == T_RAYTREE) R(offset, "a local cannot be %s", G(d->ty));
    if (d->ty == T_RAY_QUERY) use(s, USES_RAYS, offset);
    if (d->ty == T_RAY_QUERY && d->value) R(offset, "a ray_query has no first value: it is declared, `ray_query %S;`, and begun with `ray_begin`", d->name);
    else if (d->value) coerce(s, d->value, d->ty, expression(s, d->value), "this value");
    declare_local(s, d->name, d->ty, offset);
}

static const Expr *base_of(const Expr *e, bool through_index) {
    while (e->kind == E_FIELD || (through_index && e->kind == E_INDEX)) e = e->x;
    return e;
}

static bool is_assignable(S *s, Expr *target) {
    const Expr *base = base_of(target, true);
    if (base->kind != E_NAME) return R(target->offset, "this is a value, and a value cannot be assigned to"), false;
    switch (base->bind) {
    case BIND_LOCAL: case BIND_PRIVATE: case BIND_POSITION: case BIND_TARGET: case BIND_VARYING: case BIND_FRAG_DEPTH: return true;
    case BIND_IMAGE: case BIND_SHARED: case BIND_INDICES: case BIND_CULL_PRIMITIVE: return true;
    case BIND_BUFFER:
        if (s->p->buffers[base->a].writable) return true;
        return R(target->offset, "`%S` is a readonly buffer; it cannot be written", base->text), false;
    case BIND_PAYLOAD:
        if (s->where == WHERE_TASK) return true;
        return R(target->offset, "the task stage writes the payload, and the mesh stage reads it"), false;
    case BIND_ATTRIBUTE: return R(target->offset, "an attribute is what the vertex buffer said; it cannot be written"), false;
    case BIND_UNIFORM_FIELD: return R(target->offset, "a uniform is what the program uploaded; it cannot be written"), false;
    case BIND_CONSTANT: return R(target->offset, "a constant cannot be written"), false;
    default: return R(target->offset, "this cannot be written"), false;
    }
}

static void assignment(S *s, Assign *a, uint32_t offset) {
    s->writing = a->op == A_SET;
    int target = expression(s, a->target);
    s->writing = false;
    int value = expression(s, a->value);
    if (!is_assignable(s, a->target) || target == T_VOID) return;
    if (target == T_STRUCT || target == T_BUFFER || ty_bound(target) || ty_image(target)) {
        R(a->target->offset, "%s is not a value to assign; %s", G(target), target == T_STRUCT ? "a struct is written a field at a time" : "its elements are");
        return;
    }
    /* Direct3D 11 stores a texel of a typed image whole. */
    const Expr *texel = a->target->kind == E_FIELD ? a->target->x : 0;
    if (texel && texel->kind == E_INDEX && texel->x->kind == E_NAME && texel->x->bind == BIND_IMAGE) {
        R(a->target->offset, "a texel of an image is written whole: read it, change it, and write it back");
        return;
    }
    if (s->where == WHERE_VERTEX || s->where == WHERE_MESH) {
        const Expr *base = base_of(a->target, s->where == WHERE_MESH);
        if (base->kind == E_NAME && base->bind == BIND_VARYING) s->written_varyings[base->a] = true;
    }
    if (a->op != A_SET) {
        /* `a += b` is `a = a + b`, and is checked as one. */
        int given = value;
        if (ty_base(target) == T_UINT && coerce_quietly(a->value, T_UINT, value)) given = T_UINT;
        int result = binary_result(s, a->op - 1, target, given, a->value->offset);
        if (result >= 0 && result != target)
            R(offset, "`%s=` on %s and %s gives %s, which is not what it is being assigned to", binary_spelling[a->op - 1], G(target), G(given), G(result));
        return;
    }
    coerce(s, a->value, target, value, "this value");
}

static bool returns_everywhere(Body b) {
    for (uint32_t i = 0; i < b.n; i++) {
        const Stmt *st = &b.items[i];
        if (st->kind == S_RETURN) return true;
        if (st->kind == S_BLOCK && returns_everywhere(st->body)) return true;
        if (st->kind == S_CONDITIONAL && st->has_else && returns_everywhere(st->body) && returns_everywhere(st->other)) return true;
    }
    return false;
}

/* Which of what `binding` names a body writes, a bit each: of the colours, by
   their numbers; of anything else, whether it does. */
static uint32_t writes(const Body *b, int binding) {
    uint32_t found = 0;
    for (uint32_t i = 0; i < b->n; i++) {
        const Stmt *st = &b->items[i];
        switch (st->kind) {
        case S_ASSIGN: {
            /* Through elements too: only a mesh stage's outputs are written an
               element at a time. */
            const Expr *base = base_of(st->assign.target, true);
            if (base->kind == E_NAME && base->bind == binding) found |= binding == BIND_TARGET ? 1u << base->a : 1u;
            break;
        }
        case S_CONDITIONAL:
            if (st->has_else) found |= writes(&st->other, binding);
            /* fall through */
        case S_BLOCK: case S_LOOP: case S_WHILE:
            found |= writes(&st->body, binding);
            break;
        }
    }
    return found;
}

bool writes_to(const Body *b, int binding) { return writes(b, binding) != 0; }

/* A colour that is read and never written is in no output. */
typedef struct Colours { S *s; uint32_t written; } Colours;

static void colour_read(void *context, const Expr *x) {
    Colours *colours = context;
    if (x->kind != E_NAME || x->bind != BIND_TARGET || (colours->written & (1u << x->a))) return;
    report(colours->s->c, x->offset, "`%S` is read here, and this stage never writes it", x->text);
    colours->written |= 1u << x->a; /* said once */
}

/* A condition, and the ray queries as they are inside what it is of: the one
   it takes on is at a candidate there. */
static int condition(S *s, Expr *e) {
    s->condition = e;
    s->advanced = 0;
    return expression(s, e);
}

static void conditional(S *s, Stmt *st) {
    int ty = condition(s, st->expr);
    if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "an `if` takes a bool, not %s", G(ty));
    Rays before = s->rays, after;
    s->rays.candidate |= s->advanced;
    body(s, st->body);
    /* A way that returns goes nowhere from here. */
    after = s->ray_count && returns_everywhere(st->body) ? before : s->rays;
    s->rays = before;
    if (st->has_else) {
        body(s, st->other);
        if (s->ray_count && returns_everywhere(st->body)) after = s->rays;
        else if (s->ray_count && returns_everywhere(st->other)) s->rays = after;
    }
    s->rays = on_both(s->rays, after);
}

/* A loop's body, which may not run, or run again: a candidate it starts at and
   leaves behind is not there the second time. */
static void loop_body(S *s, Body b, uint32_t advanced, uint32_t offset) {
    Rays before = s->rays;
    s->rays.candidate |= advanced;
    body(s, b);
    if ((before.candidate & ~s->rays.candidate) && !returns_everywhere(b))
        R(offset, "this loop starts at a ray's candidate and takes the ray on, so a second time around it is at another");
    s->rays = on_both(before, s->rays);
}

static void statement(S *s, Stmt *st) {
    switch (st->kind) {
    case S_DECLARE:
        s->whole = st->decl.value;
        declare_statement(s, &st->decl, st->offset);
        break;
    case S_ASSIGN:
        s->whole = st->assign.op == A_SET ? st->assign.value : 0;
        assignment(s, &st->assign, st->offset);
        break;
    case S_EXPRESSION:
        s->whole = s->statement = st->expr;
        expression(s, st->expr);
        if (st->expr->kind != E_CALL) R(st->offset, "this does nothing");
        break;
    case S_CONDITIONAL: conditional(s, st); break;
    case S_LOOP:
        s->depth++;
        if (st->has_init) declare_statement(s, &st->decl, st->offset);
        if (st->expr) {
            int ty = expression(s, st->expr);
            if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "a `for` runs while a bool is true, not %s", G(ty));
        }
        if (st->has_step) assignment(s, &st->assign, st->offset);
        loop_body(s, st->body, 0, st->offset);
        pop_scope(s);
        break;
    case S_WHILE: {
        int ty = condition(s, st->expr);
        if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "a `while` runs while a bool is true, not %s", G(ty));
        loop_body(s, st->body, s->advanced, st->offset);
        break;
    }
    case S_RETURN:
        if (s->where != WHERE_FUNCTION) { R(st->offset, "a stage ends when it ends; there is nothing to return to"); break; }
        if (st->expr) coerce(s, st->expr, s->returns, expression(s, st->expr), "this return");
        else if (s->returns != T_VOID) R(st->offset, "this returns %s, so it needs a value", G(s->returns));
        break;
    case S_DISCARD:
        if (s->where != WHERE_FRAGMENT) R(st->offset, "only the fragment stage can `discard`");
        break;
    default: body(s, st->body); break;
    }
}

static void body(S *s, Body b) {
    s->depth++;
    for (uint32_t i = 0; i < b.n; i++) statement(s, &b.items[i]);
    pop_scope(s);
}

static void enter(S *s, int where, int returns) {
    s->where = where;
    s->returns = (uint8_t)returns;
    s->depth = 0;
    s->locals.n = 0;
    s->rays = (Rays){ 0 };
    s->ray_count = 0;
    s->rays_used = 0;
}

/* --------------------------------------------------------------- the stages */

static void walk_expr(const Expr *x, Visit visit, void *context) {
    if (!x) return;
    visit(context, x);
    walk_expr(x->x, visit, context);
    walk_expr(x->y, visit, context);
    walk_expr(x->z, visit, context);
    for (uint32_t i = 0; i < x->nargs; i++) walk_expr(x->args[i], visit, context);
}

void walk_body(Body b, Visit visit, void *context) {
    for (uint32_t i = 0; i < b.n; i++) {
        const Stmt *st = &b.items[i];
        if (st->kind == S_DECLARE || (st->kind == S_LOOP && st->has_init)) walk_expr(st->decl.value, visit, context);
        if (st->kind == S_ASSIGN || (st->kind == S_LOOP && st->has_step)) {
            walk_expr(st->assign.target, visit, context);
            walk_expr(st->assign.value, visit, context);
        }
        walk_expr(st->expr, visit, context);
        walk_body(st->body, visit, context);
        walk_body(st->other, visit, context);
    }
}

/* Which stages call each function, through however many others. */
typedef struct Reach { Program *p; uint8_t bit; } Reach;

static void reach_call(void *context, const Expr *x) {
    Reach *r = context;
    if (x->kind != E_CALL || x->call != CALL_USER || (r->p->reach[x->a] & r->bit)) return;
    r->p->reach[x->a] |= r->bit;
    walk_body(r->p->functions[x->a].body, reach_call, r);
}

/* How many times a body's own statements call `which`, and where the first is. */
static uint32_t own_calls(Body b, int which, uint32_t *first) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < b.n; i++) {
        const Stmt *st = &b.items[i];
        if (st->kind == S_EXPRESSION && st->expr->kind == E_CALL && st->expr->call == CALL_BUILTIN && st->expr->a == (uint32_t)which)
            if (count++ == 0) *first = i;
    }
    return count;
}

static void mesh_rules(S *s, Stage *st) {
    if (st->vertices > MAX_MESH_VERTICES) R(st->offset, "a mesh stage writes at most %u vertices", (unsigned)MAX_MESH_VERTICES);
    if (st->primitives > MAX_MESH_PRIMITIVES) R(st->offset, "a mesh stage writes at most %u primitives", (unsigned)MAX_MESH_PRIMITIVES);
    uint32_t first = 0;
    uint32_t calls = own_calls(st->body, B_SET_MESH_OUTPUTS, &first);
    if (calls != 1) {
        R(st->offset, calls ? "the mesh stage says how many vertices and primitives it writes once" : "the mesh stage never says how many vertices and primitives it writes: `set_mesh_outputs(vertices, primitives);`");
        return;
    }
    static const int outputs[] = { BIND_POSITION, BIND_VARYING, BIND_INDICES, BIND_CULL_PRIMITIVE };
    Body before = { st->body.items, first };
    for (unsigned i = 0; i < sizeof outputs / sizeof outputs[0]; i++)
        if (writes_to(&before, outputs[i])) {
            R(st->body.items[first].offset, "`set_mesh_outputs` comes before the mesh stage writes any vertex or primitive");
            break;
        }
    if (!writes_to(&st->body, BIND_POSITION)) R(st->offset, "the mesh stage never writes `position`, so nothing would be drawn");
    if (!writes_to(&st->body, BIND_INDICES)) R(st->offset, "the mesh stage never writes `indices`, so it makes no primitives");
}

/* A compute, task or mesh stage: its group's size, and what it has to do. */
static void group_stage(S *s, int which, bool whole) {
    Program *p = s->p;
    Stage *st = &p->stages[which];
    use(s, which == WHERE_COMPUTE ? USES_COMPUTE : which == WHERE_TASK ? USES_TASK : USES_MESH, st->offset);
    uint64_t threads = (uint64_t)st->threads[0] * st->threads[1] * st->threads[2];
    uint32_t most = which == WHERE_COMPUTE ? MAX_COMPUTE_THREADS : MAX_MESH_THREADS;
    if (threads > most) R(st->offset, "a %s stage's group is at most %u threads", stage_name[which], most);
    if (which == WHERE_COMPUTE && st->threads[2] > MAX_COMPUTE_DEPTH) R(st->offset, "a compute stage's group is at most %u threads deep", (unsigned)MAX_COMPUTE_DEPTH);
    enter(s, which, T_VOID);
    body(s, st->body);
    if (!whole) return;
    if (which == WHERE_MESH) mesh_rules(s, st);
    if (which == WHERE_TASK) {
        uint32_t first = 0;
        uint32_t calls = own_calls(st->body, B_DISPATCH_MESH, &first);
        if (calls != 1 || first + 1 != st->body.n) R(st->offset, "the task stage ends by handing its work to the mesh stage, once: `dispatch_mesh(x, y, z);`");
    }
}

/* Which stages go together: a compute stage alone; or a vertex or a mesh
   stage, a task stage only before a mesh stage, and a fragment stage. */
static void stage_rules(S *s) {
    const Program *p = s->p;
    const Stage *st = p->stages;
    if (st[WHERE_COMPUTE].present) {
        for (int other = 0; other < STAGE_COUNT; other++)
            if (other != WHERE_COMPUTE && st[other].present) R(st[other].offset, "a compute stage stands alone, and this shader has a %s stage beside it", stage_name[other]);
        if (p->nvaryings) R(p->varyings[0].offset, "a varying passes to a fragment stage, and a compute stage has none");
    }
    if (st[WHERE_VERTEX].present && st[WHERE_MESH].present) R(st[WHERE_MESH].offset, "a shader draws with a vertex stage or with a mesh stage, not with both");
    if (st[WHERE_TASK].present && !st[WHERE_MESH].present) R(st[WHERE_TASK].offset, "a task stage hands its work to a mesh stage, and this shader has none");
    if (p->nattributes && !st[WHERE_VERTEX].present && (st[WHERE_COMPUTE].present || st[WHERE_MESH].present))
        R(p->attributes[0].offset, "an attribute is read by the vertex stage, and this shader has none");
    if (p->npayload && !(st[WHERE_TASK].present && st[WHERE_MESH].present))
        R(p->payload[0].offset, "the payload passes from a task stage to a mesh stage, and this shader has not both");
    bool group = st[WHERE_COMPUTE].present || st[WHERE_TASK].present || st[WHERE_MESH].present;
    if (p->nshared && !group) R(p->shared[0].offset, "shared memory is a group's, and only a compute, task or mesh stage has a group");
    uint32_t shared_most = st[WHERE_MESH].present ? MAX_MESH_SHARED_BYTES : MAX_SHARED_BYTES;
    if (p->shared_size > shared_most) R(p->shared[0].offset, "shared memory is at most %u bytes, and this is %u", shared_most, p->shared_size);
    if (p->payload_size > MAX_PAYLOAD_BYTES) R(p->payload[0].offset, "the payload is at most %u bytes, and this is %u", (unsigned)MAX_PAYLOAD_BYTES, p->payload_size);
}

/* A walk of every stage, so it is taken only when asked: by a function that
   needs what some stages lack, and by HLSL 6.6, which writes into a stage
   only the functions it calls. */
void reach_functions(Program *p) {
    if (p->reached || !p->reach) return;
    p->reached = true;
    for (int stage = 0; stage < STAGE_COUNT; stage++) {
        if (!p->stages[stage].present) continue;
        Reach r = { p, (uint8_t)(1u << stage) };
        walk_body(p->stages[stage].body, reach_call, &r);
    }
}

/* What a function uses that only some stages have, against the stages that
   call it. */
static void function_needs(S *s) {
    Program *p = s->p;
    uint8_t needed = 0;
    for (uint32_t f = 0; f < p->nfunctions; f++) needed |= s->needs[f];
    if (!needed) return;
    reach_functions(p);
    for (uint32_t f = 0; f < p->nfunctions; f++)
        for (int stage = 0; stage < STAGE_COUNT; stage++) {
            if (!(p->reach[f] & (1u << stage))) continue;
            if ((s->needs[f] & (1u << NEED_RAYS)) && !stage_has(stage, NEED_RAYS)) {
                R(s->needs_at[f * NEED_COUNT + NEED_RAYS], "`%S` follows a ray, which the compute and the fragment stage can, and the %s stage, which cannot, calls it", p->functions[f].name, stage_name[stage]);
                break;
            }
            bool group = stage_has_group(stage);
            if ((s->needs[f] & (1u << NEED_GROUP)) && !group) {
                R(s->needs_at[f * NEED_COUNT + NEED_GROUP], "`%S` uses what a group of threads shares, and the %s stage, which has no group, calls it", p->functions[f].name, stage_name[stage]);
                break;
            }
            if ((s->needs[f] & (1u << NEED_DERIVATIVES)) && group) {
                R(s->needs_at[f * NEED_COUNT + NEED_DERIVATIVES], "`%S` takes a slope from the neighbouring pixels, and the %s stage, which has none, calls it", p->functions[f].name, stage_name[stage]);
                break;
            }
        }
}

void check(Ctx *c, Program *p) {
    S state = { .c = c, .p = p }, *s = &state;
    /* What was not read may be the stage, the write or the use that seems to
       be missing. */
    const bool whole = c->count == 0;
    check_declarations(s);
    uint32_t flags = p->ntextures + p->nblocks + p->nvaryings + p->nbuffers + p->nimages + p->nraytrees + 1;
    bool *used = arena_alloc(c->scratch, flags);
    s->needs = arena_alloc(c->scratch, p->nfunctions + 1);
    s->needs_at = arena_alloc(c->scratch, (p->nfunctions * NEED_COUNT + 1) * sizeof(uint32_t));
    p->reach = arena_alloc(c->scratch, p->nfunctions + 1);
    if (!used || !s->needs || !s->needs_at || !p->reach) return;
    memset(used, 0, flags);
    memset(s->needs, 0, p->nfunctions + 1);
    memset(p->reach, 0, p->nfunctions + 1);
    s->used_textures = used;
    s->used_blocks = used + p->ntextures;
    s->written_varyings = used + p->ntextures + p->nblocks;
    s->used_buffers = s->written_varyings + p->nvaryings;
    s->used_images = s->used_buffers + p->nbuffers;
    s->used_raytrees = s->used_images + p->nimages;

    s->constant = true;
    for (uint32_t i = 0; i < p->nconstants; i++) {
        enter(s, WHERE_FUNCTION, T_VOID);
        Constant *k = &p->constants[i];
        coerce(s, k->value, k->ty, expression(s, k->value), "this constant");
    }
    s->constant = false;
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        Function *f = &p->functions[i];
        enter(s, WHERE_FUNCTION, f->returns);
        s->function = i;
        for (uint32_t j = 0; j < f->nparams; j++) declare_local(s, f->params[j].name, f->params[j].ty, f->params[j].offset);
        body(s, f->body);
        if (whole && f->returns != T_VOID && !returns_everywhere(f->body))
            R(f->offset, "`%S` returns %s, and this path reaches the end without returning one", f->name, G(f->returns));
    }
    Stage *vertex = &p->stages[WHERE_VERTEX], *fragment = &p->stages[WHERE_FRAGMENT];
    bool computes = p->stages[WHERE_COMPUTE].present, meshes = p->stages[WHERE_MESH].present;
    if (vertex->present) {
        enter(s, WHERE_VERTEX, T_VOID);
        body(s, vertex->body);
        if (whole && !writes_to(&vertex->body, BIND_POSITION)) R(vertex->offset, "the vertex stage never writes `position`, so nothing would be drawn");
    } else if (whole && !c->library && !computes && !meshes) R(0, "there is no vertex stage; a shader needs one");
    if (fragment->present) {
        enter(s, WHERE_FRAGMENT, T_VOID);
        body(s, fragment->body);
        p->colours = writes(&fragment->body, BIND_TARGET);
        if (whole && !p->depth_only && !(p->colours & 1u)) R(fragment->offset, "the fragment stage never writes `target`, so it has no colour to give");
        Colours colours = { s, p->colours | 1u };
        if (whole) walk_body(fragment->body, colour_read, &colours);
    } else if (whole && !c->library && !computes) R(0, "there is no fragment stage; a shader needs one");
    for (int stage = WHERE_COMPUTE; stage < STAGE_COUNT; stage++)
        if (p->stages[stage].present) group_stage(s, stage, whole);
    if (whole && !c->library) stage_rules(s);
    function_needs(s);
    if (!whole || c->library) return;

    for (uint32_t i = 0; i < p->ntextures; i++)
        if (!s->used_textures[i]) R(p->textures[i].offset, "`%S` is declared and never sampled; a driver would remove it and binding it would then fail", p->textures[i].name);
    for (uint32_t i = 0; i < p->nblocks; i++)
        if (!s->used_blocks[i]) R(p->blocks[i].offset, "nothing reads any field of `%S`; a driver would remove the block and binding it would then fail", p->blocks[i].name);
    if (!computes)
        for (uint32_t i = 0; i < p->nvaryings; i++)
            if (!s->written_varyings[i]) R(p->varyings[i].offset, "`%S` is never written by the %s stage, so the fragment stage would read whatever was there", p->varyings[i].name, meshes ? "mesh" : "vertex");
    for (uint32_t i = 0; i < p->nbuffers; i++)
        if (!s->used_buffers[i]) R(p->buffers[i].offset, "`%S` is declared and never used; a driver would remove it and binding it would then fail", p->buffers[i].name);
    for (uint32_t i = 0; i < p->nimages; i++)
        if (!s->used_images[i]) R(p->images[i].offset, "`%S` is declared and never used; a driver would remove it and binding it would then fail", p->images[i].name);
    for (uint32_t i = 0; i < p->nraytrees; i++)
        if (!s->used_raytrees[i]) R(p->raytrees[i].offset, "`%S` is declared and no ray is begun in it; a driver would remove it and binding it would then fail", p->raytrees[i].name);
}
