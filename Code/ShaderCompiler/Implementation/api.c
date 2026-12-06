/* SPDX-License-Identifier: BSL-1.0 */
/* The API: one source in, a module out; the tokens; numbers as the source
   writes them. */
#include "internal.h"

/* ----------------------------------------------------------------- compile */

/* The module and what it was made with, in one allocation of its arena. */
typedef struct Owned {
    fx_shader_module m;
    fx_shader_allocator alloc;
    Arena keep;
} Owned;

uint32_t fx_shader_abi_version(void) { return FX_SHADER_ABI_VERSION; }

fx_shader_options fx_shader_default_options(void) {
    fx_shader_options o = { FX_SHADER_ALL_TARGETS, 0, 1, 0, 0 };
    return o;
}

static fx_shader_string kept(Arena *keep, const char *p, size_t n) {
    char *q = arena_alloc(keep, n + 1);
    if (q) {
        if (n) memcpy(q, p, n);
        q[n] = 0;
    }
    return (fx_shader_string){ q, n };
}

static const char *const target_names[] = { "glsl_330", "glsl_es_300", "hlsl_50", "spirv_vulkan" };

/* Everything the program declared, for whoever lays out the pipeline. */
static void metadata(Arena *keep, const Program *p, fx_shader_module *m) {
    fx_shader_attribute *attributes = arena_alloc(keep, p->nattributes * sizeof *attributes + 1);
    fx_shader_block *blocks = arena_alloc(keep, p->nblocks * sizeof *blocks + 1);
    fx_shader_texture *textures = arena_alloc(keep, p->ntextures * sizeof *textures + 1);
    if (!attributes || !blocks || !textures) return;
    for (uint32_t i = 0; i < p->nattributes; i++)
        attributes[i] = (fx_shader_attribute){ kept(keep, p->attributes[i].name.p, p->attributes[i].name.n), p->attributes[i].ty, p->attributes[i].slot };
    for (uint32_t i = 0; i < p->nblocks; i++) {
        const Block *b = &p->blocks[i];
        fx_shader_field *fields = arena_alloc(keep, b->nfields * sizeof *fields + 1);
        if (!fields) return;
        for (uint32_t j = 0; j < b->nfields; j++) {
            const Field *f = &b->fields[j];
            fields[j] = (fx_shader_field){ kept(keep, f->name.p, f->name.n), f->ty, f->count, f->byte_offset, f->def ? f->nvalues : 0,
                                           f->def ? arena_dup(keep, f->values, f->nvalues * sizeof(float)) : 0 };
        }
        blocks[i] = (fx_shader_block){ kept(keep, b->name.p, b->name.n), b->slot, b->size, fields, b->nfields };
    }
    for (uint32_t i = 0; i < p->ntextures; i++)
        textures[i] = (fx_shader_texture){ kept(keep, p->textures[i].name.p, p->textures[i].name.n), p->textures[i].slot, p->textures[i].ty };
    m->attributes = attributes, m->attribute_count = p->nattributes;
    m->blocks = blocks, m->block_count = p->nblocks;
    m->textures = textures, m->texture_count = p->ntextures;
}

/* Tokens, tree and types; false when something was reported. */
static bool front(Ctx *c, Program *program, bool depth_only) {
    static const char *const lex_messages[] = { "", "this is not part of anything the language has", "this is not a number", "this comment reaches the end of the source" };
    uint32_t cap = c->len / 4 + 16, where = 0;
    int what = 0;
    Token *tokens = arena_alloc(c->scratch, cap * sizeof(Token));
    if (!tokens) return false;
    uint32_t n = tokenize(c->src, c->len, tokens, cap, &where, &what);
    if (n > cap) {
        if (!(tokens = arena_alloc(c->scratch, n * sizeof(Token)))) return false;
        n = tokenize(c->src, c->len, tokens, n, &where, &what);
    }
    if (!n) {
        report(c, where, "%s", lex_messages[what]);
        return false;
    }
    if (!parse(c, tokens, n, program)) return false;
    program->depth_only = depth_only;
    check(c, program);
    return c->count == 0;
}

int fx_shader_compile(const char *source, size_t length, const fx_shader_options *options, const fx_shader_allocator *allocator,
                      const fx_shader_module **module) {
    if (module) *module = 0;
    if ((!source && length) || !options || !allocator || !allocator->realloc_fn || !module || length > 0xFFFFFFF0u) return FX_SHADER_INVALID_ARGUMENT;
    Arena keep = { allocator, 0, 0, 0, false }, scratch = { allocator, 0, 0, 0, false };
    Owned *owned = arena_alloc(&keep, sizeof *owned);
    if (!owned) return FX_SHADER_OUT_OF_MEMORY;
    memset(owned, 0, sizeof *owned);
    owned->alloc = *allocator;
    keep.alloc = scratch.alloc = &owned->alloc;
    fx_shader_module *m = &owned->m;

    Ctx c = { source ? source : "", (uint32_t)length, &scratch, &keep, { 0, 0, 0, &keep }, { 0 }, 0, false };
    Program program;
    bool ok = front(&c, &program, options->depth_only != 0);
    if (ok) {
        Buf text = { 0, 0, 0, &scratch };
        Spirv *spirv = 0;
        for (int t = 0; t < FX_SHADER_TARGET_COUNT && ok; t++) {
            if (!(options->targets & FX_SHADER_TARGET_BIT(t))) continue;
            fx_shader_output *o = &m->outputs[t];
            for (int stage = WHERE_VERTEX; stage <= WHERE_FRAGMENT && ok; stage++) {
                const void *out;
                size_t n;
                if (t == FX_SHADER_SPIRV_VULKAN) {
                    const char *reason = "";
                    out = emit_spirv(&c, &spirv, &program, stage, options->uniform_set, options->texture_set, options->debug_names != 0, &n, &reason);
                    if (!out && !oom(&c)) {
                        /* About what the target can say, not a line: no caret. */
                        put(&c.log, "the ");
                        put(&c.log, target_names[t]);
                        put(&c.log, " target cannot express this shader (");
                        put(&c.log, stage == WHERE_VERTEX ? "vertex" : "fragment");
                        put(&c.log, " stage): ");
                        put(&c.log, reason);
                        put(&c.log, "\n");
                        ok = false;
                    }
                    o->kind = FX_SHADER_OUTPUT_WORDS;
                } else {
                    text.n = 0;
                    if (t == FX_SHADER_HLSL_50) emit_hlsl(&program, stage, &text);
                    else emit_glsl(&program, stage, t == FX_SHADER_GLSL_ES_300, &text);
                    fx_shader_string s = kept(&keep, text.p, text.n);
                    out = s.ptr, n = s.len;
                    o->kind = FX_SHADER_OUTPUT_TEXT;
                }
                if (stage == WHERE_VERTEX) o->vertex = out, o->vertex_length = n;
                else o->fragment = out, o->fragment_length = n;
            }
        }
        if (ok) metadata(&keep, &program, m);
        else memset(m->outputs, 0, sizeof m->outputs);
    }

    /* The log, and where each message is in it. */
    m->log = kept(&keep, c.log.p, c.log.n);
    fx_shader_problem *problems = arena_alloc(&keep, c.problems.n * sizeof *problems + 1);
    if (problems && m->log.ptr) {
        memcpy(problems, c.problems.items, c.problems.n * sizeof *problems);
        for (uint32_t i = 0; i < c.problems.n; i++) problems[i].message.ptr = m->log.ptr + (uintptr_t)problems[i].message.ptr;
    }
    m->problems = problems;
    m->problem_count = c.problems.n;
    m->status = ok ? FX_SHADER_OK : FX_SHADER_COMPILE_FAILED;

    bool failed = oom(&c);
    arena_free_all(&scratch);
    if (failed) {
        /* The module is in what is freed: free from the caller's copy. */
        keep.alloc = allocator;
        arena_free_all(&keep);
        return FX_SHADER_OUT_OF_MEMORY;
    }
    owned->keep = keep;
    *module = m;
    return (int)m->status;
}

void fx_shader_free(const fx_shader_module *module) {
    if (!module) return;
    Owned *owned = (Owned *)module;
    Arena keep = owned->keep;
    keep.alloc = &(fx_shader_allocator){ owned->alloc.realloc_fn, owned->alloc.context };
    arena_free_all(&keep);
}

/* ------------------------------------------------------------------ tokens */

int fx_shader_tokenize(const char *source, size_t length, fx_shader_token *tokens, size_t capacity, size_t *count, uint32_t *error,
                       uint32_t *error_offset) {
    if ((!source && length) || (!tokens && capacity) || !count || length > 0xFFFFFFF0u) return FX_SHADER_INVALID_ARGUMENT;
    uint32_t where = 0;
    int what = 0;
    uint32_t n = tokenize(source ? source : "", (uint32_t)length, (Token *)tokens, capacity > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)capacity, &where, &what);
    *count = n;
    if (n) return FX_SHADER_OK;
    if (error) *error = (uint32_t)what;
    if (error_offset) *error_offset = where;
    return FX_SHADER_COMPILE_FAILED;
}

const char *fx_shader_token_describe(uint32_t kind) { return kind <= K_EOF ? token_describe[kind] : ""; }

const char *fx_shader_type_spelling(uint32_t type, uint32_t language) {
    if (type >= T_COUNT || language > 2) return "";
    return (language == 0 ? type_name : language == 1 ? type_glsl : type_hlsl)[type];
}
