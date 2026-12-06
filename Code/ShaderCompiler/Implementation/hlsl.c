/* SPDX-License-Identifier: BSL-1.0 */
/* The tree as HLSL for shader model 5.0: a stage takes a struct and
   returns one, and the semantics tie the two ends together. */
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
    return in_body(p->vertex.body, -1, which) || in_body(p->fragment.body, -1, which);
}

void emit_hlsl(const Program *p, int stage, Buf *w) {
    E state = { p, w, stage, true, 1 }, *e = &state;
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
        put_str(w, t->name);
        put(w, " : register(t");
        put_u(w, t->slot);
        PUT(w, ");\n", t->ty == T_TEXTURE2D_SHADOW ? "SamplerComparisonState " : "SamplerState ");
        put_str(w, t->name);
        put(w, "_sampler : register(s");
        put_u(w, t->slot);
        put(w, ");\n");
    }
    if (p->ntextures) put_c(w, '\n');
    if (uses_builtin(p, B_TEXEL_FETCH))
        put(w, "int3 fluxion_texel(int2 at, int level) { return int3(at, level); }\n"
               "int4 fluxion_texel(int3 at, int level) { return int4(at, level); }\n\n");
    if (uses_builtin(p, B_TEXTURE_SIZE)) {
        for (uint32_t i = 0; i < p->ntextures; i++) {
            const Global *t = &p->textures[i];
            bool three = t->ty == T_TEXTURE3D || t->ty == T_TEXTURE2D_ARRAY;
            put(w, three ? "int3 fluxion_size_" : "int2 fluxion_size_");
            put_str(w, t->name);
            put(w, three ? "(int level) { uint w, h, d, levels; " : "(int level) { uint w, h, levels; ");
            put_str(w, t->name);
            put(w, three ? ".GetDimensions((uint)level, w, h, d, levels); return int3(w, h, d); }\n"
                         : ".GetDimensions((uint)level, w, h, levels); return int2(w, h); }\n");
        }
        put_c(w, '\n');
    }
    text_declarations(e, "static const ", "static ");
    /* The vertex stage takes the first struct and returns the second; the
       fragment stage takes the second. Functions after them. */
    if (stage == WHERE_VERTEX) {
        put(w, "struct FluxionInput {\n");
        for (uint32_t i = 0; i < p->nattributes; i++) {
            PUT(w, "    ", type_hlsl[p->attributes[i].ty], " ");
            put_str(w, p->attributes[i].name);
            put(w, " : ATTR");
            put_u(w, p->attributes[i].slot);
            put(w, ";\n");
        }
        if (in_body(p->vertex.body, BIND_VERTEX_INDEX, 0)) put(w, "    uint fluxion_vertex_index : SV_VertexID;\n");
        if (in_body(p->vertex.body, BIND_INSTANCE_INDEX, 0)) put(w, "    uint fluxion_instance_index : SV_InstanceID;\n");
        put(w, "};\n\n");
    }
    put(w, "struct FluxionVaryings {\n    float4 fluxion_position : SV_POSITION;\n");
    for (uint32_t i = 0; i < p->nvaryings; i++) {
        PUT(w, "    ", type_hlsl[p->varyings[i].ty], " ");
        put_str(w, p->varyings[i].name);
        put(w, " : TEXCOORD");
        put_u(w, i);
        put(w, ";\n");
    }
    put(w, "};\n\n");
    text_functions(e);

    Body fragment = p->fragment.body;
    bool gives_depth = stage == WHERE_FRAGMENT && writes_to(&fragment, BIND_FRAG_DEPTH);
    const char *facing = stage == WHERE_FRAGMENT && in_body(fragment, BIND_FRONT_FACING, 0) ? ", bool fluxion_front_facing : SV_IsFrontFace" : "";
    if (stage == WHERE_VERTEX) {
        put(w, "FluxionVaryings main(FluxionInput fluxion_in) {\n    FluxionVaryings fluxion_out;\n");
        text_body(e, p->vertex.body);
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
