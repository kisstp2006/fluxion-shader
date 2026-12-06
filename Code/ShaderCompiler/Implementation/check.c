/* SPDX-License-Identifier: BSL-1.0 */
/* What the tree means, and whether it means anything: every name resolved,
   every expression typed, every call matched. Errors are counted, not
   thrown; an expression that went wrong is `void`, and nothing built on it
   complains again. */
#include "internal.h"

typedef struct Local { Str name; uint8_t ty; uint32_t depth; } Local;

typedef struct S {
    Ctx *c;
    Program *p;
    Vec locals;
    uint32_t depth;
    int where;
    uint8_t returns;
    bool *used_textures, *used_blocks, *written_varyings;
    bool indexing;
} S;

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

static void check_name(S *s, Str t, uint32_t offset) {
    if (type_from_name(t) >= 0) { R(offset, "`%S` is a type, so nothing may be called that", t); return; }
    if (builtin_find(t) >= 0) { R(offset, "`%S` is a function this language brings with it", t); return; }
    if (is_reserved(t) || is_target_type(t)) { R(offset, "`%S` means something to GLSL or to HLSL, so it cannot be a name here", t); return; }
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

static void clash(S *s, const uint32_t *slot, size_t stride, uint32_t i, uint32_t offset, const char *what) {
    uint32_t mine = *(const uint32_t *)((const char *)slot + stride * i);
    for (uint32_t j = 0; j < i; j++)
        if (*(const uint32_t *)((const char *)slot + stride * j) == mine) { R(offset, "two %s share slot %u", what, mine); return; }
}

static void check_declarations(S *s) {
    Program *p = s->p;
    uint32_t total = p->nattributes + p->nvaryings + p->ntextures + p->nconstants + p->nprivates + p->nfunctions + p->nblocks, size = 16;
    for (uint32_t i = 0; i < p->nblocks; i++) total += p->blocks[i].nfields;
    while (size < total * 2) size *= 2;
    Seen seen = { arena_alloc(s->c->scratch, size * sizeof(Str)), size - 1 };
    if (!seen.slots) return;
    memset(seen.slots, 0, size * sizeof(Str));

    for (uint32_t i = 0; i < p->nattributes; i++) {
        Global *a = &p->attributes[i];
        declare_global(s, &seen, a->name, a->offset);
        clash(s, &p->attributes[0].slot, sizeof(Global), i, a->offset, "attributes");
        if (ty_texture(a->ty) || a->ty == T_BOOL || a->ty == T_VOID) R(a->offset, "an attribute cannot be %s", G(a->ty));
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
        clash(s, &p->textures[0].slot, sizeof(Global), i, t->offset, "textures");
    }
    for (uint32_t i = 0; i < p->nconstants; i++) {
        Constant *k = &p->constants[i];
        declare_global(s, &seen, k->name, k->offset);
        if (ty_texture(k->ty)) R(k->offset, "a texture is not a constant");
    }
    for (uint32_t i = 0; i < p->nprivates; i++) {
        Global *v = &p->privates[i];
        declare_global(s, &seen, v->name, v->offset);
        if (!ty_numeric(v->ty)) R(v->offset, "a private value is a number, a vector or a matrix, and this is %s", G(v->ty));
    }
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        Function *f = &p->functions[i];
        declare_global(s, &seen, f->name, f->offset);
        for (uint32_t j = 0; j < f->nparams; j++) {
            check_name(s, f->params[j].name, f->params[j].offset);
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

static int name_expr(S *s, Expr *e) {
    Str t = e->text;
    Program *p = s->p;
    for (uint32_t i = s->locals.n; i-- > 0;)
        if (str_eq(LOCALS[i].name, t)) {
            e->bind = BIND_LOCAL;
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
            return e->bind = BIND_TEXTURE, e->a = i, p->textures[i].ty;
        }
    for (uint32_t i = 0; i < p->nattributes; i++)
        if (str_eq(p->attributes[i].name, t)) {
            if (s->where != WHERE_VERTEX) return R(e->offset, "`%S` is an attribute, which only the vertex stage has", t), T_VOID;
            return e->bind = BIND_ATTRIBUTE, e->a = i, p->attributes[i].ty;
        }
    for (uint32_t i = 0; i < p->nvaryings; i++)
        if (str_eq(p->varyings[i].name, t)) {
            if (s->where == WHERE_FUNCTION) return R(e->offset, "`%S` is a varying, and a function is shared by both stages; pass it in", t), T_VOID;
            return e->bind = BIND_VARYING, e->a = i, p->varyings[i].ty;
        }
    if (str_is(t, "position")) {
        if (s->where != WHERE_VERTEX) return R(e->offset, "`position` belongs to the vertex stage"), T_VOID;
        return e->bind = BIND_POSITION, T_VEC4;
    }
    if (str_is(t, "target")) {
        if (s->where != WHERE_FRAGMENT) return R(e->offset, "`target` belongs to the fragment stage"), T_VOID;
        if (p->depth_only) return R(e->offset, "this shader gives no colour - it was compiled depth only - so there is no `target`"), T_VOID;
        return e->bind = BIND_TARGET, T_VEC4;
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
    R(e->offset, "`%S` is not anything this shader declared", t);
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

static int index_expr(S *s, Expr *e) {
    const Field *array = array_field(s, e->x);
    if (!array) {
        expression(s, e->x);
        R(e->offset, "only an array has elements, and an array is a field of a uniform block");
        return T_VOID;
    }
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

static int builtin_call(S *s, Expr *e, int which) {
    const Builtin *f = &builtins[which];
    const char *name = f->name;
    Expr **args = e->args;
    uint32_t n = e->nargs;
    for (uint32_t i = 0; i < n; i++) expression(s, args[i]);
    if (n < f->min_args || n > f->max_args) {
        if (f->min_args == f->max_args) R(e->offset, "`%s` takes %u argument%s, and this passes %u", name, f->min_args, f->min_args == 1 ? "" : "s", n);
        else R(e->offset, "`%s` takes %u or %u arguments, and this passes %u", name, f->min_args, f->max_args, n);
        return T_VOID;
    }
    /* Each argument's type as it came back; a conversion changes only its own. */
    int ty[3];
    for (uint32_t i = 0; i < n; i++)
        if ((ty[i] = args[i]->ty) == T_VOID) return T_VOID;

    switch (f->typing) {
    case TY_SAMPLE:
    case TY_SAMPLE_LEVEL:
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

/* `vec3(x, y, z)`, `float(i)`, and the rest. */
static int construct(S *s, Expr *e, int ty) {
    Expr **args = e->args;
    uint32_t n = e->nargs;
    e->call = CALL_CONSTRUCT;
    e->a = (uint32_t)ty;
    for (uint32_t i = 0; i < n; i++) expression(s, args[i]);
    if (ty_matrix(ty)) return R(e->offset, "there is no matrix literal: GLSL builds one from columns and HLSL from rows, and this library will not pick one for you. Pass it in a uniform block."), T_VOID;
    if (ty_texture(ty) || ty == T_VOID) return R(e->offset, "a %s cannot be made out of anything", G(ty)), T_VOID;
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
    if (ty >= 0) return construct(s, e, ty);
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
        R(e->offset, "nothing here is called `%S`", e->text);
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
    Local *l = VEC_PUSH(s->c->scratch, &s->locals, Local);
    if (l) *l = (Local){ t, (uint8_t)ty, s->depth };
}

static void pop_scope(S *s) {
    while (s->locals.n > 0 && LOCALS[s->locals.n - 1].depth >= s->depth) s->locals.n--;
    s->depth--;
}

static void declare_statement(S *s, Declare *d, uint32_t offset) {
    if (ty_texture(d->ty) || d->ty == T_VOID) R(offset, "a local cannot be %s", G(d->ty));
    if (d->value) coerce(s, d->value, d->ty, expression(s, d->value), "this value");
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
    case BIND_ATTRIBUTE: return R(target->offset, "an attribute is what the vertex buffer said; it cannot be written"), false;
    case BIND_UNIFORM_FIELD: return R(target->offset, "a uniform is what the program uploaded; it cannot be written"), false;
    case BIND_CONSTANT: return R(target->offset, "a constant cannot be written"), false;
    default: return R(target->offset, "this cannot be written"), false;
    }
}

static void assignment(S *s, Assign *a, uint32_t offset) {
    int target = expression(s, a->target), value = expression(s, a->value);
    if (!is_assignable(s, a->target) || target == T_VOID) return;
    if (s->where == WHERE_VERTEX) {
        const Expr *base = base_of(a->target, false);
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

bool writes_to(const Body *b, int binding) {
    for (uint32_t i = 0; i < b->n; i++) {
        const Stmt *st = &b->items[i];
        switch (st->kind) {
        case S_ASSIGN: {
            const Expr *base = base_of(st->assign.target, false);
            if (base->kind == E_NAME && base->bind == binding) return true;
            break;
        }
        case S_CONDITIONAL:
            if (st->has_else && writes_to(&st->other, binding)) return true;
            /* fall through */
        case S_BLOCK: case S_LOOP: case S_WHILE:
            if (writes_to(&st->body, binding)) return true;
            break;
        }
    }
    return false;
}

static void statement(S *s, Stmt *st) {
    switch (st->kind) {
    case S_DECLARE: declare_statement(s, &st->decl, st->offset); break;
    case S_ASSIGN: assignment(s, &st->assign, st->offset); break;
    case S_EXPRESSION:
        expression(s, st->expr);
        if (st->expr->kind != E_CALL) R(st->offset, "this does nothing");
        break;
    case S_CONDITIONAL: {
        int ty = expression(s, st->expr);
        if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "an `if` takes a bool, not %s", G(ty));
        body(s, st->body);
        if (st->has_else) body(s, st->other);
        break;
    }
    case S_LOOP:
        s->depth++;
        if (st->has_init) declare_statement(s, &st->decl, st->offset);
        if (st->expr) {
            int ty = expression(s, st->expr);
            if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "a `for` runs while a bool is true, not %s", G(ty));
        }
        if (st->has_step) assignment(s, &st->assign, st->offset);
        body(s, st->body);
        pop_scope(s);
        break;
    case S_WHILE: {
        int ty = expression(s, st->expr);
        if (ty != T_VOID && ty != T_BOOL) R(st->expr->offset, "a `while` runs while a bool is true, not %s", G(ty));
        body(s, st->body);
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
}

void check(Ctx *c, Program *p) {
    S state = { .c = c, .p = p }, *s = &state;
    check_declarations(s);
    bool *used = arena_alloc(c->scratch, p->ntextures + p->nblocks + p->nvaryings + 1);
    if (!used) return;
    memset(used, 0, p->ntextures + p->nblocks + p->nvaryings + 1);
    s->used_textures = used;
    s->used_blocks = used + p->ntextures;
    s->written_varyings = used + p->ntextures + p->nblocks;

    for (uint32_t i = 0; i < p->nconstants; i++) {
        enter(s, WHERE_FUNCTION, T_VOID);
        Constant *k = &p->constants[i];
        coerce(s, k->value, k->ty, expression(s, k->value), "this constant");
    }
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        Function *f = &p->functions[i];
        enter(s, WHERE_FUNCTION, f->returns);
        for (uint32_t j = 0; j < f->nparams; j++) declare_local(s, f->params[j].name, f->params[j].ty, f->params[j].offset);
        body(s, f->body);
        if (f->returns != T_VOID && !returns_everywhere(f->body))
            R(f->offset, "`%S` returns %s, and this path reaches the end without returning one", f->name, G(f->returns));
    }
    if (p->vertex.present) {
        enter(s, WHERE_VERTEX, T_VOID);
        body(s, p->vertex.body);
        if (!writes_to(&p->vertex.body, BIND_POSITION)) R(p->vertex.offset, "the vertex stage never writes `position`, so nothing would be drawn");
    } else R(0, "there is no vertex stage; a shader needs one");
    if (p->fragment.present) {
        enter(s, WHERE_FRAGMENT, T_VOID);
        body(s, p->fragment.body);
        if (!p->depth_only && !writes_to(&p->fragment.body, BIND_TARGET)) R(p->fragment.offset, "the fragment stage never writes `target`, so it has no colour to give");
    } else R(0, "there is no fragment stage; a shader needs one");

    for (uint32_t i = 0; i < p->ntextures; i++)
        if (!s->used_textures[i]) R(p->textures[i].offset, "`%S` is declared and never sampled; a driver would remove it and binding it would then fail", p->textures[i].name);
    for (uint32_t i = 0; i < p->nblocks; i++)
        if (!s->used_blocks[i]) R(p->blocks[i].offset, "nothing reads any field of `%S`; a driver would remove the block and binding it would then fail", p->blocks[i].name);
    for (uint32_t i = 0; i < p->nvaryings; i++)
        if (!s->written_varyings[i]) R(p->varyings[i].offset, "`%S` is never written by the vertex stage, so the fragment stage would read whatever was there", p->varyings[i].name);
}
