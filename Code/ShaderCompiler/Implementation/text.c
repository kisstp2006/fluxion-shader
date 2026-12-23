/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The walk of the tree both text targets share: statements and
   expressions, where GLSL and HLSL part named where it happens. */
#include "internal.h"

static const char *const binary_spelling[] = { "+", "-", "*", "/", "%", "<", "<=", ">", ">=", "==", "!=", "&&", "||", "&", "|", "^", "<<", ">>" };

/* `put` of several pieces at once. */
void text_put_n(Buf *w, int n, ...) {
    va_list ap;
    va_start(ap, n);
    while (n--) put(w, va_arg(ap, const char *));
    va_end(ap);
}

static void indent(E *e) {
    for (uint32_t i = 0; i < e->depth; i++) put_bytes(e->w, "    ", 4);
}

static const char *type_of(E *e, int t) { return e->hlsl ? type_hlsl[t] : type_glsl[t]; }

/* What ES gives no precision of its own; written in both GLSLs alike. */
const char *text_precision(int t) {
    return t == T_TEXTURE2D_SHADOW || t == T_TEXTURE3D || t == T_TEXTURE2D_ARRAY || t == T_TEXTURE_CUBE ? "highp " : "";
}

/* A whole number where a float or a `uint` belongs says so. */
static void number(Buf *w, const Expr *x) {
    put_str(w, x->text);
    char last = x->text.p[x->text.n - 1];
    if (x->is_unsigned) {
        if (last != 'u' && last != 'U') put_c(w, 'u');
        return;
    }
    if (!x->is_float) return;
    for (uint32_t i = 0; i < x->text.n; i++)
        if (x->text.p[i] == '.' || x->text.p[i] == 'e' || x->text.p[i] == 'E') return;
    put_bytes(w, ".0", 2);
}

static bool needs_mul(int l, int r) { return (ty_matrix(l) && (ty_matrix(r) || ty_vector(r))) || (ty_vector(l) && ty_matrix(r)); }

static void expression(E *e, const Expr *x);

static void arguments(E *e, Expr *const *args, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        if (i) put_bytes(e->w, ", ", 2);
        expression(e, args[i]);
    }
}

static void name(E *e, const Expr *x) {
    Buf *w = e->w;
    if (!e->hlsl) {
        switch (x->bind) {
        case BIND_POSITION: put(w, "gl_Position"); return;
        case BIND_TARGET: put(w, "fluxion_target"); return;
        case BIND_TARGET1: put(w, "fluxion_target1"); return;
        case BIND_VERTEX_INDEX: put(w, "gl_VertexID"); return;
        case BIND_INSTANCE_INDEX: put(w, "gl_InstanceID"); return;
        case BIND_FRAG_DEPTH: put(w, "gl_FragDepth"); return;
        case BIND_FRAG_COORD: put(w, "gl_FragCoord.xy"); return;
        case BIND_FRONT_FACING: put(w, "gl_FrontFacing"); return;
        }
    } else {
        switch (x->bind) {
        case BIND_ATTRIBUTE: put(w, "fluxion_in."); break;
        case BIND_VARYING: put(w, e->stage == WHERE_VERTEX ? "fluxion_out." : "fluxion_in."); break;
        case BIND_POSITION: put(w, "fluxion_out.fluxion_position"); return;
        case BIND_TARGET: put(w, "fluxion_target"); return;
        case BIND_TARGET1: put(w, "fluxion_target1"); return;
        case BIND_VERTEX_INDEX: put(w, "((int)fluxion_in.fluxion_vertex_index)"); return;
        case BIND_INSTANCE_INDEX: put(w, "((int)fluxion_in.fluxion_instance_index)"); return;
        case BIND_FRAG_DEPTH: put(w, "fluxion_depth"); return;
        case BIND_FRAG_COORD: put(w, "fluxion_in.fluxion_position.xy"); return;
        case BIND_FRONT_FACING: put(w, "fluxion_front_facing"); return;
        case BIND_PAYLOAD: put(w, "fluxion_payload."); break;
        case BIND_GLOBAL_ID: put(w, "fluxion_global_id"); return;
        case BIND_GROUP_ID: put(w, "fluxion_group_id"); return;
        case BIND_LOCAL_ID: put(w, "fluxion_local_id"); return;
        case BIND_LOCAL_INDEX: put(w, "fluxion_local_index"); return;
        case BIND_INDICES: put(w, "fluxion_indices"); return;
        }
    }
    put_str(w, x->text);
}

/* Whether `x` is an element of the table: a texture or a sampler. */
static bool table_element(const Program *p, const Expr *x) {
    if (x->kind != E_INDEX || x->x->kind != E_NAME) return false;
    const Expr *base = x->x;
    return base->bind == BIND_TEXTURE && p->textures[base->a].bindless;
}

/* ---- HLSL's buffers, raw bytes: what an element or a field is, where */

typedef struct Access {
    const Global *buffer;
    const Expr *index;
    uint32_t offset, stride; /* the field's bytes into the element, and the element's size */
    int ty;
} Access;

/* `b[i]` or `b[i].field`, as the bytes it is; false for anything else. */
static bool buffer_access(const Program *p, const Expr *x, Access *out) {
    bool field = x->kind == E_FIELD && x->x->ty == T_STRUCT;
    const Expr *element = field ? x->x : x;
    if (element->kind != E_INDEX || element->x->kind != E_NAME || element->x->bind != BIND_BUFFER || x->ty == T_STRUCT) return false;
    const Global *b = &p->buffers[element->x->a];
    uint32_t offset = field ? p->structs[b->structure].fields[x->a].byte_offset : 0;
    *out = (Access){ b, element->y, offset, buffer_stride(p, b), x->ty };
    return true;
}

/* `(uint)(i) * 48u + 16u`: the access's first byte. */
static void address(E *e, const Access *a) {
    put(e->w, "(uint)(");
    expression(e, a->index);
    put(e->w, ") * ");
    put_u(e->w, a->stride);
    put_c(e->w, 'u');
    if (!a->offset) return;
    put(e->w, " + ");
    put_u(e->w, a->offset);
    put_c(e->w, 'u');
}

static const char *const load_width[5] = { "", "", "2", "3", "4" };

/* `asfloat(b.Load4(`, up to the address, giving back what closes it: a
   matrix through its helper, a bool from the word it is kept as. */
static const char *load_open(E *e, const Access *a) {
    Buf *w = e->w;
    if (ty_matrix(a->ty)) {
        PUT(w, "fluxion_load_", type_glsl[a->ty], "(");
        put_str(w, a->buffer->name);
        put_bytes(w, ", ", 2);
        return ")";
    }
    if (a->ty == T_BOOL) {
        put_c(w, '(');
        put_str(w, a->buffer->name);
        put(w, ".Load(");
        return ") != 0u)";
    }
    int base = ty_base(a->ty);
    const char *cast = base == T_FLOAT ? "asfloat(" : base == T_INT ? "asint(" : "";
    put(w, cast);
    put_str(w, a->buffer->name);
    PUT(w, ".Load", load_width[ty_components(a->ty)], "(");
    return *cast ? "))" : ")";
}

/* An element or a field of a buffer, read; false for anything else. */
static bool hlsl_buffer_read(E *e, const Expr *x) {
    Access a;
    if (!buffer_access(e->p, x, &a)) return false;
    const char *close = load_open(e, &a);
    address(e, &a);
    put(e->w, close);
    return true;
}

/* `b.Store4(at, asuint(value))`, the address and the value written by the
   caller between the parts. */
static void store_open(E *e, const Access *a) {
    if (ty_matrix(a->ty)) {
        PUT(e->w, "fluxion_store_", type_glsl[a->ty], "(");
        put_str(e->w, a->buffer->name);
        put_bytes(e->w, ", ", 2);
        return;
    }
    put_str(e->w, a->buffer->name);
    PUT(e->w, ".Store", load_width[ty_components(a->ty)], "(");
}
static const char *store_value(const Access *a) { return ty_matrix(a->ty) ? ", " : a->ty == T_BOOL ? ", (uint)(" : ", asuint("; }
static const char *store_close(const Access *a) { return ty_matrix(a->ty) ? ");\n" : "));\n"; }

/* `name[NonUniformResourceIndex(i)]`, with `suffix` after the name: a table
   is indexed by whatever a thread has, and HLSL wants to be told. */
static void table_entry(E *e, const Expr *x, const char *suffix) {
    put_str(e->w, x->x->text);
    PUT(e->w, suffix, "[NonUniformResourceIndex(");
    expression(e, x->y);
    put(e->w, ")]");
}

/* HLSL's elements that are not written as they read: a table's, a buffer's
   bytes, and a mesh stage's vertex or primitive, which is a struct in an
   array. */
static bool hlsl_element(E *e, const Expr *x) {
    const Expr *base = x->x;
    if (table_element(e->p, x)) {
        table_entry(e, x, "");
        return true;
    }
    if (hlsl_buffer_read(e, x)) return true;
    if (e->stage != WHERE_MESH || base->kind != E_NAME) return false;
    bool vertex = base->bind == BIND_POSITION || base->bind == BIND_VARYING;
    if (!vertex && base->bind != BIND_CULL_PRIMITIVE) return false;
    put(e->w, vertex ? "fluxion_vertices[" : "fluxion_primitives[");
    expression(e, x->y);
    put(e->w, "].");
    if (base->bind == BIND_VARYING) put_str(e->w, base->text);
    else put(e->w, vertex ? "fluxion_position" : "fluxion_cull");
    return true;
}

/* What HLSL asks a helper for: a buffer's length, an image's size, and a
   texture's out of a table. */
static bool hlsl_measure(E *e, const Expr *x) {
    if (x->a != B_BUFFER_LENGTH && x->a != B_IMAGE_SIZE && x->a != B_TEXTURE_SIZE) return false;
    const Expr *arg = texture_part(x->args[0]);
    bool table = table_element(e->p, arg);
    if (x->a == B_TEXTURE_SIZE && !table) return false;
    put(e->w, x->a == B_BUFFER_LENGTH ? "fluxion_length_" : x->a == B_IMAGE_SIZE ? "fluxion_image_size_" : "fluxion_size_");
    put_str(e->w, base_name(arg)->text);
    put_c(e->w, '(');
    if (table) expression(e, arg->y);
    if (x->a == B_TEXTURE_SIZE) {
        put_bytes(e->w, ", ", 2);
        expression(e, x->args[1]);
    }
    put_c(e->w, ')');
    return true;
}

/* `ray.TraceRayInline(world, FLAGS, mask, fluxion_ray(origin, least, direction, most))`. */
static void hlsl_ray_begin(E *e, const Expr *x) {
    enum { MASK = 2, ORIGIN = 3, DESCRIBED = 4 }; /* where the mask is, and the first of the four that say where the ray goes */
    Buf *w = e->w;
    expression(e, x->args[0]);
    put(w, ".TraceRayInline(");
    expression(e, x->args[1]);
    put_bytes(w, ", ", 2);
    if (!x->b) put(w, "RAY_FLAG_NONE");
    bool more = false;
    for (int i = 0; i < RAY_WORD_COUNT; i++) {
        if (!(x->b & ray_words[i].bit)) continue;
        PUT(w, more ? " | " : "", ray_words[i].hlsl);
        more = true;
    }
    put_bytes(w, ", ", 2);
    expression(e, x->args[MASK]);
    put(w, ", fluxion_ray(");
    arguments(e, x->args + ORIGIN, DESCRIBED);
    put_bytes(w, "))", 2);
}

/* A builtin, as its row's column for this language says: the source's name,
   another name, or a template with `{0}` where the first argument goes. */
static void builtin_call(E *e, const Expr *x) {
    if (e->hlsl && hlsl_measure(e, x)) return;
    if (x->a == B_RAY_BEGIN) {
        hlsl_ray_begin(e, x);
        return;
    }
    const Builtin *b = &builtins[x->a];
    const char *spell = e->hlsl ? (x->nargs == 2 && b->hlsl2 ? b->hlsl2 : b->hlsl) : b->glsl;
    if (!spell) spell = b->name;
    bool template = false;
    for (const char *c = spell; *c; c++) template |= *c == '{';
    if (!template) {
        PUT(e->w, spell, "(");
        arguments(e, x->args, x->nargs);
        put_c(e->w, ')');
        return;
    }
    static const char sampler[] = "_sampler";
    for (const char *c = spell; *c; c++) {
        if (c[0] == '{' && c[1] >= '0' && c[1] <= '9' && c[1] && c[2] == '}') {
            const Expr *arg = x->args[c[1] - '0'];
            c += 2;
            /* A texture of the table and one of its samplers, each chosen by
               its own index: `{0}` is the texture and `{0}_sampler` the sampler. */
            unsigned matched = 0;
            if (e->hlsl && combined_texture(arg))
                while (matched < sizeof sampler - 1 && c[1 + matched] == sampler[matched]) matched++;
            if (matched == sizeof sampler - 1) {
                expression(e, arg->args[1]);
                c += matched;
            } else expression(e, texture_part(arg));
        } else put_c(e->w, *c);
    }
}

static void expression(E *e, const Expr *x) {
    Buf *w = e->w;
    switch (x->kind) {
    case E_NUMBER: number(w, x); break;
    case E_BOOL: put(w, x->value ? "true" : "false"); break;
    case E_NAME: name(e, x); break;
    case E_FIELD:
        if (e->hlsl && hlsl_buffer_read(e, x)) break;
        expression(e, x->x);
        put_c(w, '.');
        put_str(w, x->text);
        break;
    case E_CALL:
        if (x->call == CALL_BUILTIN) {
            builtin_call(e, x);
            break;
        }
        if (x->call == CALL_CONSTRUCT) {
            /* `float4(x)` of one scalar is not HLSL's: a cast broadcasts. */
            if (e->hlsl && x->nargs == 1 && ty_scalar(x->args[0]->ty)) {
                PUT(w, "((", type_hlsl[x->a], ")(");
                expression(e, x->args[0]);
                put_bytes(w, "))", 2);
                break;
            }
            put(w, type_of(e, (int)x->a));
        } else put_str(w, x->text);
        put_c(w, '(');
        arguments(e, x->args, x->nargs);
        put_c(w, ')');
        break;
    case E_INDEX:
        if (e->hlsl && hlsl_element(e, x)) break;
        expression(e, x->x);
        put_c(w, '[');
        expression(e, x->y);
        put_c(w, ']');
        break;
    case E_UNARY:
        put_c(w, '(');
        put_c(w, x->op == U_NEGATE ? '-' : x->op == U_NOT ? '!' : '~');
        expression(e, x->x);
        put_c(w, ')');
        break;
    case E_BINARY:
        if (e->hlsl && x->op == O_MUL && needs_mul(x->x->ty, x->y->ty)) {
            put(w, "mul(");
            expression(e, x->x);
            put_bytes(w, ", ", 2);
            expression(e, x->y);
            put_c(w, ')');
            break;
        }
        put_c(w, '(');
        expression(e, x->x);
        PUT(w, " ", binary_spelling[x->op], " ");
        expression(e, x->y);
        put_c(w, ')');
        break;
    default:
        put_c(w, '(');
        expression(e, x->x);
        put(w, " ? ");
        expression(e, x->y);
        put(w, " : ");
        expression(e, x->z);
        put_c(w, ')');
        break;
    }
}

static void assignment(E *e, const Assign *a) {
    /* `m *= n` on matrices is a product, which HLSL spells as a call. */
    if (e->hlsl && a->op == O_MUL + 1 && needs_mul(a->target->ty, a->value->ty)) {
        expression(e, a->target);
        put(e->w, " = mul(");
        expression(e, a->target);
        put_bytes(e->w, ", ", 2);
        expression(e, a->value);
        put_c(e->w, ')');
        return;
    }
    expression(e, a->target);
    if (a->op == A_SET) put(e->w, " = ");
    else PUT(e->w, " ", binary_spelling[a->op - 1], "= ");
    expression(e, a->value);
}

/* Which component a swizzle's letter names. */
static uint32_t component_of(char letter) {
    switch (letter) {
    case 'x': case 'r': return 0;
    case 'y': case 'g': return 1;
    case 'z': case 'b': return 2;
    default: return 3;
    }
}

/* The value a buffer write stores: the source's, or the temporary an atomic
   handed back what was there in. */
static void written_value(E *e, const Expr *value, uint32_t atomic) {
    if (value) {
        expression(e, value);
        return;
    }
    put(e->w, "fluxion_atomic");
    put_u(e->w, atomic);
}

/* A write into a buffer's bytes - `b[i].f = v`, `b[i].f.xy += v` - in HLSL,
   which stores raw bytes: the address and the value worked out once, then
   the value stored whole, or a component at a time where a swizzle names
   some, so that the components it leaves out are not written. A whole
   `= v` is one store. False when the target is not in a buffer. */
static bool hlsl_buffer_write(E *e, const Expr *target, uint8_t op, const Expr *value, uint32_t atomic) {
    enum { MOST_SWIZZLES = 4 };
    const Expr *swizzles[MOST_SWIZZLES], *at = target;
    uint32_t levels = 0;
    while (at->kind == E_FIELD && ty_any_vector(at->x->ty) && levels < MOST_SWIZZLES) swizzles[levels++] = at, at = at->x;
    Access a;
    if (!buffer_access(e->p, at, &a)) return false;
    Buf *w = e->w;
    if (!levels && op == A_SET) {
        store_open(e, &a);
        address(e, &a);
        put(w, store_value(&a));
        written_value(e, value, atomic);
        put(w, store_close(&a));
        return true;
    }
    uint32_t temp = e->temp++;
    put(w, "{\n");
    e->depth++;
    indent(e);
    put(w, "uint fluxion_at");
    put_u(w, temp);
    put(w, " = ");
    address(e, &a);
    put(w, ";\n");
    indent(e);
    PUT(w, type_hlsl[target->ty], " fluxion_value");
    put_u(w, temp);
    put(w, " = ");
    if (op == A_SET) written_value(e, value, atomic);
    else {
        bool product = op == O_MUL + 1 && needs_mul(target->ty, value->ty);
        if (product) put(w, "mul(");
        const char *close = load_open(e, &a);
        put(w, "fluxion_at");
        put_u(w, temp);
        put(w, close);
        for (uint32_t i = levels; i-- > 0;) {
            put_c(w, '.');
            put_str(w, swizzles[i]->text);
        }
        if (product) put_bytes(w, ", ", 2);
        else PUT(w, " ", binary_spelling[op - 1], " ");
        put_c(w, '(');
        expression(e, value);
        put_c(w, ')');
        if (product) put_c(w, ')');
    }
    put(w, ";\n");
    if (!levels) {
        indent(e);
        store_open(e, &a);
        put(w, "fluxion_at");
        put_u(w, temp);
        put(w, store_value(&a));
        put(w, "fluxion_value");
        put_u(w, temp);
        put(w, store_close(&a));
    } else {
        /* The components each swizzle names, innermost first. */
        uint32_t components[4] = { 0, 1, 2, 3 }, count = 4;
        for (uint32_t i = levels; i-- > 0;) {
            uint32_t picked[4];
            Str letters = swizzles[i]->text;
            for (uint32_t k = 0; k < letters.n; k++) picked[k] = components[component_of(letters.p[k])];
            memcpy(components, picked, sizeof picked);
            count = letters.n;
        }
        for (uint32_t k = 0; k < count; k++) {
            indent(e);
            put_str(w, a.buffer->name);
            put(w, ".Store(fluxion_at");
            put_u(w, temp);
            if (components[k]) {
                put(w, " + ");
                put_u(w, components[k] * 4);
                put_c(w, 'u');
            }
            put(w, ", asuint(fluxion_value");
            put_u(w, temp);
            if (count > 1) PUT(w, ".", (const char *[]){ "x", "y", "z", "w" }[k]);
            put(w, "));\n");
        }
    }
    e->depth--;
    indent(e);
    put(w, "}\n");
    return true;
}

/* Whether an assignment writes into a buffer. */
static bool writes_buffer(const Expr *target) {
    const Expr *base = base_name(target);
    return base->kind == E_NAME && base->bind == BIND_BUFFER;
}

/* An atomic, which HLSL writes as a statement handing back what was there
   through its last argument: into the declared name, the local assigned to,
   or a temporary. */
static bool hlsl_atomic(E *e, const Stmt *s) {
    if (!e->hlsl) return false;
    const Expr *call = s->kind == S_EXPRESSION ? s->expr : s->kind == S_DECLARE ? s->decl.value : s->kind == S_ASSIGN && s->assign.op == A_SET ? s->assign.value : 0;
    if (!call || call->kind != E_CALL || call->call != CALL_BUILTIN || !builtin_atomic((int)call->a)) return false;
    Buf *w = e->w;
    const char *type = type_hlsl[call->ty];
    bool exchange = call->a == B_ATOMIC_EXCHANGE, compare = call->a == B_ATOMIC_COMPARE_EXCHANGE;
    const Expr *target = s->kind == S_ASSIGN ? s->assign.target : 0;
    bool direct = target && target->kind == E_NAME && (target->bind == BIND_LOCAL || target->bind == BIND_PRIVATE);
    bool temporary = (s->kind == S_EXPRESSION && exchange) || (target && !direct);
    uint32_t temp = e->temp++;
    if (s->kind == S_DECLARE) {
        PUT(w, type, " ");
        put_str(w, s->decl.name);
        put(w, ";\n");
        indent(e);
    } else if (temporary) {
        PUT(w, type, " fluxion_atomic");
        put_u(w, temp);
        put(w, ";\n");
        indent(e);
    }
    /* On a buffer's bytes, the buffer's method at the address. */
    const char *method = s->kind == S_EXPRESSION && compare ? "InterlockedCompareStore" : builtins[call->a].hlsl;
    Access a;
    if (buffer_access(e->p, call->args[0], &a)) {
        put_str(w, a.buffer->name);
        PUT(w, ".", method, "(");
        address(e, &a);
        put_bytes(w, ", ", 2);
        arguments(e, call->args + 1, call->nargs - 1);
    } else {
        PUT(w, method, "(");
        arguments(e, call->args, call->nargs);
    }
    if (s->kind == S_DECLARE) {
        put_bytes(w, ", ", 2);
        put_str(w, s->decl.name);
    } else if (temporary) {
        put(w, ", fluxion_atomic");
        put_u(w, temp);
    } else if (direct) {
        put_bytes(w, ", ", 2);
        expression(e, target);
    }
    put(w, ");\n");
    if (target && !direct) {
        indent(e);
        if (hlsl_buffer_write(e, target, A_SET, 0, temp)) return true;
        expression(e, target);
        put(w, " = fluxion_atomic");
        put_u(w, temp);
        put(w, ";\n");
    }
    return true;
}

static void nested(E *e, Body b) {
    e->depth++;
    text_body(e, b);
    e->depth--;
}

static void declaration(E *e, const Declare *d) {
    PUT(e->w, type_of(e, d->ty), " ");
    put_str(e->w, d->name);
    if (d->value) {
        put(e->w, " = ");
        expression(e, d->value);
    }
}

static void statement(E *e, const Stmt *s) {
    Buf *w = e->w;
    indent(e);
    if (hlsl_atomic(e, s)) return;
    switch (s->kind) {
    case S_DECLARE: declaration(e, &s->decl); put(w, ";\n"); break;
    case S_ASSIGN:
        if (e->hlsl && hlsl_buffer_write(e, s->assign.target, s->assign.op, s->assign.value, 0)) break;
        assignment(e, &s->assign);
        put(w, ";\n");
        break;
    case S_EXPRESSION: expression(e, s->expr); put(w, ";\n"); break;
    case S_CONDITIONAL:
        put(w, "if (");
        expression(e, s->expr);
        put(w, ") {\n");
        nested(e, s->body);
        if (s->has_else) {
            indent(e);
            put(w, "} else {\n");
            nested(e, s->other);
        }
        indent(e);
        put(w, "}\n");
        break;
    case S_LOOP:
    case S_WHILE: {
        /* A step that writes a buffer is a block in HLSL, so it ends the
           body instead: the language has no `continue` to skip it. */
        bool step_last = e->hlsl && s->kind == S_LOOP && s->has_step && writes_buffer(s->assign.target);
        if (e->hlsl) put(w, s->unroll == UNROLL_YES ? "[unroll] " : s->unroll == UNROLL_NO ? "[loop] " : "");
        if (s->kind == S_WHILE) {
            put(w, "while (");
            expression(e, s->expr);
        } else {
            put(w, "for (");
            if (s->has_init) declaration(e, &s->decl);
            put(w, "; ");
            if (s->expr) expression(e, s->expr);
            put(w, "; ");
            if (s->has_step && !step_last) assignment(e, &s->assign);
        }
        put(w, ") {\n");
        nested(e, s->body);
        if (step_last) {
            e->depth++;
            indent(e);
            hlsl_buffer_write(e, s->assign.target, s->assign.op, s->assign.value, 0);
            e->depth--;
        }
        indent(e);
        put(w, "}\n");
        break;
    }
    case S_RETURN:
        put(w, "return");
        if (s->expr) {
            put_c(w, ' ');
            expression(e, s->expr);
        }
        put(w, ";\n");
        break;
    case S_DISCARD: put(w, "discard;\n"); break;
    default:
        put(w, "{\n");
        nested(e, s->body);
        indent(e);
        put(w, "}\n");
        break;
    }
}

void text_body(E *e, Body b) {
    for (uint32_t i = 0; i < b.n; i++) statement(e, &b.items[i]);
}

static void signature(E *e, const Function *f) {
    PUT(e->w, type_of(e, f->returns), " ");
    put_str(e->w, f->name);
    put_c(e->w, '(');
    for (uint32_t i = 0; i < f->nparams; i++) {
        if (i) put_bytes(e->w, ", ", 2);
        PUT(e->w, e->hlsl ? "" : text_precision(f->params[i].ty), type_of(e, f->params[i].ty), " ");
        put_str(e->w, f->params[i].name);
    }
    put_c(e->w, ')');
}

void text_declarations(E *e, const char *constant, const char *private_) {
    const Program *p = e->p;
    Buf *w = e->w;
    for (uint32_t i = 0; i < p->nconstants; i++) {
        PUT(w, constant, type_of(e, p->constants[i].ty), " ");
        put_str(w, p->constants[i].name);
        put(w, " = ");
        expression(e, p->constants[i].value);
        put(w, ";\n");
    }
    if (p->nconstants) put_c(w, '\n');
    for (uint32_t i = 0; i < p->nprivates; i++) {
        PUT(w, private_, type_of(e, p->privates[i].ty), " ");
        put_str(w, p->privates[i].name);
        put(w, ";\n");
    }
    if (p->nprivates) put_c(w, '\n');
}

void text_functions(E *e, bool reached_only) {
    const Program *p = e->p;
    uint32_t written = 0;
    for (uint32_t i = 0; i < p->nfunctions; i++) written += !reached_only || (p->reach[i] & (1u << e->stage));
    if (!written) return;
    /* Prototypes first, so a function may call one declared after it. */
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        if (reached_only && !(p->reach[i] & (1u << e->stage))) continue;
        signature(e, &p->functions[i]);
        put(e->w, ";\n");
    }
    put_c(e->w, '\n');
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        if (reached_only && !(p->reach[i] & (1u << e->stage))) continue;
        signature(e, &p->functions[i]);
        put(e->w, " {\n");
        text_body(e, p->functions[i].body);
        put(e->w, "}\n\n");
    }
}

