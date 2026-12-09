/* SPDX-License-Identifier: BSL-1.0 */
/* The tree as HLSL: for shader model 5.0, and for 6.6, which DXC compiles
   to DXIL. A vertex or fragment stage takes a struct and returns one, and
   the semantics tie the two ends together; a compute, task or mesh stage
   is told its thread's place, and a mesh stage writes its arrays. */
#include "internal.h"

/* Is a name of this binding read, or builtin `which` called, anywhere here?
   `bind` < 0 asks about the call. */
static bool in_expr(const Expr *x, int bind, int which) {
    switch (x->kind) {
    case E_NAME: return bind >= 0 && x->bind == bind;
    case E_FIELD: return in_expr(x->x, bind, which);
    case E_CALL:
        if (bind < 0 && x->call == CALL_BUILTIN && x->a == (uint32_t)which) return true;
        for (uint32_t i = 0; i < x->nargs; i++)
            if (in_expr(x->args[i], bind, which)) return true;
        return false;
    case E_INDEX: case E_BINARY: return in_expr(x->x, bind, which) || in_expr(x->y, bind, which);
    case E_UNARY: return in_expr(x->x, bind, which);
    case E_TERNARY: return in_expr(x->x, bind, which) || in_expr(x->y, bind, which) || in_expr(x->z, bind, which);
    default: return false;
    }
}

static bool in_body(Body b, int bind, int which) {
    for (uint32_t i = 0; i < b.n; i++) {
        const Stmt *s = &b.items[i];
        bool found = false;
        switch (s->kind) {
        case S_DECLARE: found = s->decl.value && in_expr(s->decl.value, bind, which); break;
        case S_ASSIGN: found = in_expr(s->assign.target, bind, which) || in_expr(s->assign.value, bind, which); break;
        case S_EXPRESSION: case S_WHILE: found = in_expr(s->expr, bind, which) || (s->kind == S_WHILE && in_body(s->body, bind, which)); break;
        case S_CONDITIONAL: found = in_expr(s->expr, bind, which) || in_body(s->body, bind, which) || (s->has_else && in_body(s->other, bind, which)); break;
        case S_LOOP:
            found = (s->has_init && s->decl.value && in_expr(s->decl.value, bind, which)) || (s->expr && in_expr(s->expr, bind, which)) ||
                    (s->has_step && in_expr(s->assign.value, bind, which)) || in_body(s->body, bind, which);
            break;
        case S_RETURN: found = s->expr && in_expr(s->expr, bind, which); break;
        case S_BLOCK: found = in_body(s->body, bind, which); break;
        }
        if (found) return true;
    }
    return false;
}

static bool uses_builtin(const Program *p, int which) {
    for (uint32_t i = 0; i < p->nfunctions; i++)
        if (in_body(p->functions[i].body, -1, which)) return true;
    for (uint32_t i = 0; i < p->nconstants; i++)
        if (in_expr(p->constants[i].value, -1, which)) return true;
    for (int stage = 0; stage < STAGE_COUNT; stage++)
        if (in_body(p->stages[stage].body, -1, which)) return true;
    return false;
}

/* `register(t3)`, or a table's `register(t0, space4)`. */
static void reg(Buf *w, char kind, const Global *g, uint32_t bindless_space) {
    put(w, " : register(");
    put_c(w, kind);
    put_u(w, g->bindless ? 0 : g->slot);
    if (g->bindless) {
        put(w, ", space");
        put_u(w, bindless_space + g->slot);
    }
    put(w, ");\n");
}

static void name_of(Buf *w, const Global *g) {
    put_str(w, g->name);
    if (g->bindless) put(w, "[]");
}

/* A buffer's element under std430, the gaps it leaves filled with `uint`s so
   that HLSL, which packs a struct tight, puts each field where SPIR-V does. */
static void structure(Buf *w, const Struct *st) {
    put(w, "struct ");
    put_str(w, st->name);
    put(w, " {\n");
    uint32_t at = 0, pad = 0;
    for (uint32_t i = 0;; i++) {
        uint32_t next = i < st->nfields ? st->fields[i].byte_offset : st->size;
        for (; at < next; at += 4, pad++) {
            put(w, "    uint fluxion_pad");
            put_u(w, pad);
            put(w, ";\n");
        }
        if (i == st->nfields) break;
        const Field *f = &st->fields[i];
        PUT(w, "    ", type_hlsl[f->ty], " ");
        put_str(w, f->name);
        put(w, ";\n");
        at += ty_size_in_block(f->ty);
    }
    put(w, "};\n\n");
}

/* Buffers, images, shared memory and the payload, which shader model 5.0
   has the first three of. */
static void resources(E *e, uint32_t bindless_space) {
    const Program *p = e->p;
    Buf *w = e->w;
    for (uint32_t i = 0; i < p->nstructs; i++) structure(w, &p->structs[i]);
    for (uint32_t i = 0; i < p->nbuffers; i++) {
        const Global *b = &p->buffers[i];
        PUT(w, b->writable ? "RWStructuredBuffer<" : "StructuredBuffer<");
        if (b->ty == T_STRUCT) put_str(w, p->structs[b->structure].name);
        else put(w, type_hlsl[b->ty]);
        put(w, "> ");
        name_of(w, b);
        reg(w, b->writable ? 'u' : 't', b, bindless_space);
    }
    for (uint32_t i = 0; i < p->nimages; i++) {
        const Global *image = &p->images[i];
        PUT(w, type_hlsl[image->ty], "<", formats[image->format].hlsl, "> ");
        name_of(w, image);
        reg(w, 'u', image, bindless_space);
    }
    if (p->nbuffers || p->nimages) put_c(w, '\n');
    if (stage_has_group(e->stage) && p->nshared) {
        for (uint32_t i = 0; i < p->nshared; i++) {
            const Global *v = &p->shared[i];
            PUT(w, "groupshared ", type_hlsl[v->ty], " ");
            put_str(w, v->name);
            if (v->count) {
                put_c(w, '[');
                put_u(w, v->count);
                put_c(w, ']');
            }
            put(w, ";\n");
        }
        put_c(w, '\n');
    }
    /* A task stage hands its mesh stage a payload even when it says nothing. */
    if (p->stages[WHERE_TASK].present && (e->stage == WHERE_TASK || e->stage == WHERE_MESH)) {
        put(w, "struct FluxionPayload {\n");
        for (uint32_t i = 0; i < p->npayload; i++) {
            const Global *v = &p->payload[i];
            PUT(w, "    ", type_hlsl[v->ty], " ");
            put_str(w, v->name);
            if (v->count) {
                put_c(w, '[');
                put_u(w, v->count);
                put_c(w, ']');
            }
            put(w, ";\n");
        }
        if (!p->npayload) put(w, "    uint fluxion_unused;\n");
        put(w, "};\n\n");
        if (e->stage == WHERE_TASK) put(w, "groupshared FluxionPayload fluxion_payload;\n\n");
    }
}

/* What HLSL asks a method for and the source a function: the length of a
   buffer, the size of an image. A table's takes the index. */
static void measures(E *e) {
    const Program *p = e->p;
    Buf *w = e->w;
    if (p->nbuffers && uses_builtin(p, B_BUFFER_LENGTH)) {
        for (uint32_t i = 0; i < p->nbuffers; i++) {
            const Global *b = &p->buffers[i];
            put(w, "uint fluxion_length_");
            put_str(w, b->name);
            put(w, b->bindless ? "(uint table) { uint count, stride; " : "() { uint count, stride; ");
            put_str(w, b->name);
            if (b->bindless) put(w, "[NonUniformResourceIndex(table)]");
            put(w, ".GetDimensions(count, stride); return count; }\n");
        }
        put_c(w, '\n');
    }
    if (p->nimages && uses_builtin(p, B_IMAGE_SIZE)) {
        for (uint32_t i = 0; i < p->nimages; i++) {
            const Global *image = &p->images[i];
            bool three = image->ty != T_IMAGE2D;
            put(w, three ? "int3 fluxion_image_size_" : "int2 fluxion_image_size_");
            put_str(w, image->name);
            put(w, three ? "() { uint w, h, d; " : "() { uint w, h; ");
            put_str(w, image->name);
            put(w, three ? ".GetDimensions(w, h, d); return int3(w, h, d); }\n" : ".GetDimensions(w, h); return int2(w, h); }\n");
        }
        put_c(w, '\n');
    }
}

/* A compute, task or mesh stage: the group's size, where each thread is,
   and a mesh stage's arrays. */
static void group_main(E *e) {
    const Program *p = e->p;
    const Stage *st = &p->stages[e->stage];
    Buf *w = e->w;
    bool lines = st->topology == TOPOLOGY_LINES;
    if (e->stage == WHERE_MESH) PUT(w, "[outputtopology(\"", lines ? "line" : "triangle", "\")]\n");
    put(w, "[numthreads(");
    for (int i = 0; i < 3; i++) {
        if (i) put_bytes(w, ", ", 2);
        put_u(w, st->threads[i]);
    }
    put(w, ")]\nvoid main(uint3 fluxion_global_id : SV_DispatchThreadID, uint3 fluxion_group_id : SV_GroupID, "
           "uint3 fluxion_local_id : SV_GroupThreadID, uint fluxion_local_index : SV_GroupIndex");
    if (e->stage == WHERE_MESH) {
        put(w, ",\n    out vertices FluxionVaryings fluxion_vertices[");
        put_u(w, st->vertices);
        PUT(w, "], out indices ", lines ? "uint2" : "uint3", " fluxion_indices[");
        put_u(w, st->primitives);
        put(w, "]");
        if (writes_to(&st->body, BIND_CULL_PRIMITIVE)) {
            put(w, ",\n    out primitives FluxionPrimitive fluxion_primitives[");
            put_u(w, st->primitives);
            put(w, "]");
        }
        if (p->stages[WHERE_TASK].present) put(w, ",\n    in payload FluxionPayload fluxion_payload");
    }
    put(w, ") {\n");
    text_body(e, st->body);
    put(w, "}\n");
}

void emit_hlsl(const Program *p, int stage, uint32_t model, uint32_t bindless_space, Buf *w) {
    E state = { p, w, stage, true, 1, model, 0 }, *e = &state;
    for (uint32_t i = 0; i < p->nblocks; i++) {
        const Block *b = &p->blocks[i];
        put(w, "cbuffer ");
        put_str(w, b->name);
        put(w, " : register(b");
        put_u(w, b->slot);
        put(w, ") {\n");
        for (uint32_t j = 0; j < b->nfields; j++) {
            const Field *f = &b->fields[j];
            PUT(w, "    ", type_hlsl[f->ty], " ");
            put_str(w, f->name);
            if (f->count) {
                put_c(w, '[');
                put_u(w, f->count);
                put_c(w, ']');
            }
            put(w, " : packoffset(c");
            put_u(w, f->byte_offset / 16);
            PUT(w, ".", (const char *[]){ "x", "y", "z", "w" }[f->byte_offset % 16 / 4], ");\n");
        }
        put(w, "};\n\n");
    }
    for (uint32_t i = 0; i < p->ntextures; i++) {
        const Global *t = &p->textures[i];
        PUT(w, type_hlsl[t->ty], " ");
        name_of(w, t);
        reg(w, 't', t, bindless_space);
        put(w, t->ty == T_TEXTURE2D_SHADOW ? "SamplerComparisonState " : "SamplerState ");
        put_str(w, t->name);
        put(w, t->bindless ? "_sampler[]" : "_sampler");
        reg(w, 's', t, bindless_space);
    }
    if (p->ntextures) put_c(w, '\n');
    resources(e, bindless_space);
    if (uses_builtin(p, B_TEXEL_FETCH))
        put(w, "int3 fluxion_texel(int2 at, int level) { return int3(at, level); }\n"
               "int4 fluxion_texel(int3 at, int level) { return int4(at, level); }\n\n");
    if (uses_builtin(p, B_TEXTURE_SIZE)) {
        for (uint32_t i = 0; i < p->ntextures; i++) {
            const Global *t = &p->textures[i];
            bool three = t->ty == T_TEXTURE3D || t->ty == T_TEXTURE2D_ARRAY;
            put(w, three ? "int3 fluxion_size_" : "int2 fluxion_size_");
            put_str(w, t->name);
            put(w, t->bindless ? "(uint table, " : "(");
            put(w, three ? "int level) { uint w, h, d, levels; " : "int level) { uint w, h, levels; ");
            put_str(w, t->name);
            if (t->bindless) put(w, "[NonUniformResourceIndex(table)]");
            put(w, three ? ".GetDimensions((uint)level, w, h, d, levels); return int3(w, h, d); }\n"
                         : ".GetDimensions((uint)level, w, h, levels); return int2(w, h); }\n");
        }
        put_c(w, '\n');
    }
    measures(e);
    text_declarations(e, "static const ", "static ");
    /* The vertex stage takes the first struct and returns the second; the
       fragment stage takes the second, and a mesh stage writes an array of
       it. Functions after them. */
    const Body vertex = p->stages[WHERE_VERTEX].body;
    if (stage == WHERE_VERTEX) {
        put(w, "struct FluxionInput {\n");
        for (uint32_t i = 0; i < p->nattributes; i++) {
            PUT(w, "    ", type_hlsl[p->attributes[i].ty], " ");
            put_str(w, p->attributes[i].name);
            put(w, " : ATTR");
            put_u(w, p->attributes[i].slot);
            put(w, ";\n");
        }
        if (in_body(vertex, BIND_VERTEX_INDEX, 0)) put(w, "    uint fluxion_vertex_index : SV_VertexID;\n");
        if (in_body(vertex, BIND_INSTANCE_INDEX, 0)) put(w, "    uint fluxion_instance_index : SV_InstanceID;\n");
        put(w, "};\n\n");
    }
    if (stage == WHERE_VERTEX || stage == WHERE_FRAGMENT || stage == WHERE_MESH) {
        put(w, "struct FluxionVaryings {\n    float4 fluxion_position : SV_POSITION;\n");
        for (uint32_t i = 0; i < p->nvaryings; i++) {
            PUT(w, "    ", type_hlsl[p->varyings[i].ty], " ");
            put_str(w, p->varyings[i].name);
            put(w, " : TEXCOORD");
            put_u(w, i);
            put(w, ";\n");
        }
        put(w, "};\n\n");
    }
    if (stage == WHERE_MESH && writes_to(&p->stages[WHERE_MESH].body, BIND_CULL_PRIMITIVE))
        put(w, "struct FluxionPrimitive {\n    bool fluxion_cull : SV_CullPrimitive;\n};\n\n");
    text_functions(e, model >= 66);

    if (stage_has_group(stage)) {
        group_main(e);
        return;
    }
    Body fragment = p->stages[WHERE_FRAGMENT].body;
    bool gives_depth = stage == WHERE_FRAGMENT && writes_to(&fragment, BIND_FRAG_DEPTH);
    const char *facing = stage == WHERE_FRAGMENT && in_body(fragment, BIND_FRONT_FACING, 0) ? ", bool fluxion_front_facing : SV_IsFrontFace" : "";
    if (stage == WHERE_VERTEX) {
        put(w, "FluxionVaryings main(FluxionInput fluxion_in) {\n    FluxionVaryings fluxion_out;\n");
        text_body(e, vertex);
        put(w, "    return fluxion_out;\n}\n");
    } else if (gives_depth) {
        put(w, "struct FluxionFragmentOutput {\n");
        if (!p->depth_only) put(w, "    float4 fluxion_target : SV_TARGET;\n");
        PUT(w, "    float fluxion_depth : SV_DEPTH;\n};\n\nFluxionFragmentOutput main(FluxionVaryings fluxion_in", facing, ") {\n");
        if (!p->depth_only) put(w, "    float4 fluxion_target;\n");
        put(w, "    float fluxion_depth = fluxion_in.fluxion_position.z;\n");
        text_body(e, fragment);
        put(w, "    FluxionFragmentOutput fluxion_out;\n");
        if (!p->depth_only) put(w, "    fluxion_out.fluxion_target = fluxion_target;\n");
        put(w, "    fluxion_out.fluxion_depth = fluxion_depth;\n    return fluxion_out;\n}\n");
    } else if (p->depth_only) {
        PUT(w, "void main(FluxionVaryings fluxion_in", facing, ") {\n");
        text_body(e, fragment);
        put(w, "}\n");
    } else {
        PUT(w, "float4 main(FluxionVaryings fluxion_in", facing, ") : SV_TARGET {\n    float4 fluxion_target;\n");
        text_body(e, fragment);
        put(w, "    return fluxion_target;\n}\n");
    }
}
