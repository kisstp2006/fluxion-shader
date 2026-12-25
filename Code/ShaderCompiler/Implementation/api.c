/* SPDX-License-Identifier: MIT OR Apache-2.0 */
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
    return (fx_shader_options){ .targets = FX_SHADER_ALL_TARGETS, .texture_set = 1, .storage_set = 2, .bindless_set = 3 };
}

static const char *const target_names[FX_SHADER_TARGET_COUNT] = { "glsl_330", "glsl_es_300", "hlsl_50", "spirv_vulkan", "hlsl_66", "dxil" };

static fx_shader_field kept_field(Arena *keep, const Field *f) {
    return (fx_shader_field){ kept(keep, f->name.p, f->name.n), f->ty, f->count, f->byte_offset, f->def ? f->nvalues : 0,
                              f->def ? arena_dup(keep, f->values, f->nvalues * sizeof(float)) : 0, f->about };
}

/* The functions, for whoever shows them: also of a source that did not
   compile, whose mistakes may be in another. */
static void functions(Arena *keep, const Program *p, fx_shader_module *m) {
    fx_shader_function *all = arena_alloc(keep, p->nfunctions * sizeof *all + 1);
    if (!all) return;
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        const Function *f = &p->functions[i];
        fx_shader_parameter *parameters = arena_alloc(keep, f->nparams * sizeof *parameters + 1);
        if (!parameters) return;
        for (uint32_t j = 0; j < f->nparams; j++)
            parameters[j] = (fx_shader_parameter){ kept(keep, f->params[j].name.p, f->params[j].name.n), f->params[j].ty, f->params[j].about };
        all[i] = (fx_shader_function){ kept(keep, f->name.p, f->name.n), f->returns, parameters, f->nparams, f->offset, f->end - f->offset, f->about };
    }
    m->functions = all, m->function_count = p->nfunctions;
}

/* The buffers, the images, the raytree and what the stages are, for whoever lays out
   the pipeline. */
static void newer_metadata(Arena *keep, const Program *p, fx_shader_module *m) {
    fx_shader_buffer *buffers = arena_alloc(keep, p->nbuffers * sizeof *buffers + 1);
    fx_shader_image *images = arena_alloc(keep, p->nimages * sizeof *images + 1);
    fx_shader_raytree *raytrees = arena_alloc(keep, p->nraytrees * sizeof *raytrees + 1);
    if (!buffers || !images || !raytrees) return;
    for (uint32_t i = 0; i < p->nbuffers; i++) {
        const Global *b = &p->buffers[i];
        fx_shader_buffer *out = &buffers[i];
        *out = (fx_shader_buffer){ kept(keep, b->name.p, b->name.n), b->slot, b->writable, b->bindless, b->ty, buffer_stride(p, b),
                                   { "", 0 }, 0, 0, b->about };
        if (b->ty != T_STRUCT) continue;
        const Struct *st = &p->structs[b->structure];
        fx_shader_field *fields = arena_alloc(keep, st->nfields * sizeof *fields + 1);
        if (!fields) return;
        for (uint32_t j = 0; j < st->nfields; j++) fields[j] = kept_field(keep, &st->fields[j]);
        out->type = T_VOID, out->stride = st->size;
        out->struct_name = kept(keep, st->name.p, st->name.n);
        out->fields = fields, out->field_count = st->nfields;
    }
    for (uint32_t i = 0; i < p->nimages; i++)
        images[i] = (fx_shader_image){ kept(keep, p->images[i].name.p, p->images[i].name.n), p->images[i].slot, p->images[i].ty, p->images[i].format,
                                       p->images[i].about };
    m->buffers = buffers, m->buffer_count = p->nbuffers;
    m->images = images, m->image_count = p->nimages;
    for (uint32_t i = 0; i < p->nraytrees; i++)
        raytrees[i] = (fx_shader_raytree){ kept(keep, p->raytrees[i].name.p, p->raytrees[i].name.n), p->raytrees[i].slot, p->raytrees[i].about };
    m->raytrees = raytrees, m->raytree_count = p->nraytrees;
    m->colours = p->depth_only ? 0 : p->colours;
    if (p->uses & USES(USES_RAYS)) m->features |= FX_SHADER_FEATURE_RAYS;
    for (int stage = 0; stage < STAGE_COUNT; stage++) {
        const Stage *st = &p->stages[stage];
        if (!st->present) continue;
        m->stages |= FX_SHADER_STAGE_BIT(stage);
        m->about_stages[stage] = st->about;
        if (stage_has_group(stage)) m->groups[stage] = (fx_shader_group){ st->threads[0], st->threads[1], st->threads[2] };
    }
    const Stage *mesh = &p->stages[WHERE_MESH];
    if (mesh->present) m->mesh_vertices = mesh->vertices, m->mesh_primitives = mesh->primitives, m->mesh_topology = mesh->topology;
    m->shared_bytes = p->shared_size;
    m->payload_bytes = p->payload_size;
    m->spirv_version = p->uses ? 0x00010500u : 0x00010000u;
}

/* Everything the program declared, for whoever lays out the pipeline. */
static void metadata(Arena *keep, const Program *p, fx_shader_module *m) {
    fx_shader_attribute *attributes = arena_alloc(keep, p->nattributes * sizeof *attributes + 1);
    fx_shader_block *blocks = arena_alloc(keep, p->nblocks * sizeof *blocks + 1);
    fx_shader_texture *textures = arena_alloc(keep, p->ntextures * sizeof *textures + 1);
    if (!attributes || !blocks || !textures) return;
    for (uint32_t i = 0; i < p->nattributes; i++)
        attributes[i] = (fx_shader_attribute){ kept(keep, p->attributes[i].name.p, p->attributes[i].name.n), p->attributes[i].ty, p->attributes[i].slot,
                                               p->attributes[i].about };
    for (uint32_t i = 0; i < p->nblocks; i++) {
        const Block *b = &p->blocks[i];
        fx_shader_field *fields = arena_alloc(keep, b->nfields * sizeof *fields + 1);
        if (!fields) return;
        for (uint32_t j = 0; j < b->nfields; j++) fields[j] = kept_field(keep, &b->fields[j]);
        blocks[i] = (fx_shader_block){ kept(keep, b->name.p, b->name.n), b->slot, b->size, fields, b->nfields, b->about };
    }
    for (uint32_t i = 0; i < p->ntextures; i++)
        textures[i] = (fx_shader_texture){ kept(keep, p->textures[i].name.p, p->textures[i].name.n), p->textures[i].slot, p->textures[i].ty,
                                           p->textures[i].bindless, p->textures[i].about };
    m->attributes = attributes, m->attribute_count = p->nattributes;
    m->blocks = blocks, m->block_count = p->nblocks;
    m->textures = textures, m->texture_count = p->ntextures;
    newer_metadata(keep, p, m);
}

/* Whether target `t` can say the program; when not, a message at the first
   thing it cannot. GLSL says nothing newer than a vertex and a fragment
   stage; HLSL 5.0 says a compute stage's buffers, images, shared memory,
   atomics and barriers, and no more; HLSL 6.6, DXIL and SPIR-V say all. */
static bool target_says(Ctx *c, const Program *p, int t) {
    const uint32_t stages = USES(USES_COMPUTE) | USES(USES_TASK) | USES(USES_MESH);
    bool glsl = t == FX_SHADER_GLSL_330 || t == FX_SHADER_GLSL_ES_300, compute = p->stages[WHERE_COMPUTE].present;
    uint32_t refused = glsl ? p->uses : t != FX_SHADER_HLSL_50 ? 0 : compute ? p->uses & USES_MODEL_6 : p->uses;
    if (!refused) return true;
    /* A stage it cannot say, or else what comes first in the source. */
    if (refused & stages) refused &= stages;
    int first = -1;
    for (int bit = 0; bit < USES_COUNT; bit++)
        if ((refused & USES(bit)) && (first < 0 || p->uses_at[bit] < p->uses_at[first])) first = bit;
    const char *where = glsl || compute || (refused & stages) || first == USES_RAYS ? "" : " outside a compute stage";
    report(c, p->uses_at[first], "the %s target cannot say %s%s; hlsl_66, dxil and spirv_vulkan can", target_names[t], uses_name[first], where);
    return false;
}

/* About what the target can say, not a line: no caret. */
static void cannot_express(Ctx *c, int t, int stage, const char *reason) {
    put(&c->log, "the ");
    put(&c->log, target_names[t]);
    put(&c->log, " target cannot express this shader (");
    put(&c->log, stage_name[stage]);
    put(&c->log, " stage): ");
    put(&c->log, reason);
    put(&c->log, "\n");
}

/* One stage written by one target: the words, the text or the bytes. */
static const void *emit_stage(Ctx *c, const Program *p, const fx_shader_options *options, Spirv **spirv, Buf *text, int t, int stage,
                              size_t *n, uint32_t *kind) {
    const char *reason = "";
    const void *out;
    switch (t) {
    case FX_SHADER_SPIRV_VULKAN: {
        SpirvSets sets = { options->uniform_set, options->texture_set, options->storage_set, options->bindless_set };
        *kind = FX_SHADER_OUTPUT_WORDS;
        out = emit_spirv(c, spirv, p, stage, sets, options->debug_names != 0, n, &reason);
        break;
    }
    case FX_SHADER_DXIL:
        text->n = 0;
        emit_hlsl(p, stage, 66, text);
        *kind = FX_SHADER_OUTPUT_BYTES;
        out = oom(c) ? 0 : emit_dxil(c, text->p, text->n, stage, options->dxc_directory, options->dxil_cache, n, &reason);
        break;
    default: {
        text->n = 0;
        if (t == FX_SHADER_HLSL_50 || t == FX_SHADER_HLSL_66) emit_hlsl(p, stage, t == FX_SHADER_HLSL_66 ? 66 : 50, text);
        else emit_glsl(p, stage, t == FX_SHADER_GLSL_ES_300, text);
        fx_shader_string s = kept(c->keep, text->p, text->n);
        *kind = FX_SHADER_OUTPUT_TEXT;
        *n = s.len;
        return s.ptr;
    }
    }
    if (!out && !oom(c)) cannot_express(c, t, stage, reason);
    return out;
}

/* Tokens, tree and types; false when something was reported. */
static bool front(Ctx *c, Program *program, bool depth_only) {
    uint32_t cap = c->len / 4 + 16, where = 0;
    int what = 0;
    Token *tokens = arena_alloc(c->scratch, cap * sizeof(Token));
    if (!tokens) return false;
    uint32_t n = tokenize(c->src, c->len, tokens, cap, &where, &what, 0);
    if (n > cap || !n) {
        /* Again, with room: for all there are, or, where something is not a
           token at all, for the most there can be, each such place said once. */
        cap = n ? n : c->len + 2;
        if (!(tokens = arena_alloc(c->scratch, cap * sizeof(Token)))) return false;
        n = tokenize(c->src, c->len, tokens, cap, &where, &what, n ? 0 : c);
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

    Ctx c = { .src = source ? source : "", .len = (uint32_t)length, .describe = options->describe != 0, .library = options->library != 0,
              .scratch = &scratch, .keep = &keep, .log = { 0, 0, 0, &keep } };
    Program program;
    memset(&program, 0, sizeof program);
    bool ok = front(&c, &program, options->depth_only != 0);
    if (c.describe) functions(&keep, &program, m);
    if (ok) {
        Buf text = { 0, 0, 0, &scratch };
        Spirv *spirv = 0;
        if (options->targets & (FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_66) | FX_SHADER_TARGET_BIT(FX_SHADER_DXIL))) reach_functions(&program);
        for (int t = 0; t < FX_SHADER_TARGET_COUNT; t++)
            if ((options->targets & FX_SHADER_TARGET_BIT(t)) && !target_says(&c, &program, t)) ok = false;
        for (int t = 0; t < FX_SHADER_TARGET_COUNT && ok; t++) {
            if (!(options->targets & FX_SHADER_TARGET_BIT(t))) continue;
            fx_shader_output *o = &m->outputs[t];
            /* Each stage's place in the output, by WHERE_*. */
            const void **where[STAGE_COUNT] = { &o->vertex, &o->fragment, &o->compute, &o->task, &o->mesh };
            size_t *length[STAGE_COUNT] = { &o->vertex_length, &o->fragment_length, &o->compute_length, &o->task_length, &o->mesh_length };
            for (int stage = 0; stage < STAGE_COUNT && ok; stage++) {
                if (!program.stages[stage].present) continue;
                size_t n = 0;
                const void *out = emit_stage(&c, &program, options, &spirv, &text, t, stage, &n, &o->kind);
                if (!out) ok = false;
                *where[stage] = out, *length[stage] = n;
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
    uint32_t n = tokenize(source ? source : "", (uint32_t)length, (Token *)tokens, capacity > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)capacity, &where, &what, 0);
    *count = n;
    if (n) return FX_SHADER_OK;
    if (error) *error = (uint32_t)what;
    if (error_offset) *error_offset = where;
    return FX_SHADER_COMPILE_FAILED;
}

const char *fx_shader_token_describe(uint32_t kind) { return kind < K_BAD ? token_describe[kind] : ""; }

const char *fx_shader_type_spelling(uint32_t type, uint32_t language) {
    if (type >= T_COUNT || language > 2) return "";
    return (language == 0 ? type_name : language == 1 ? type_glsl : type_hlsl)[type];
}
