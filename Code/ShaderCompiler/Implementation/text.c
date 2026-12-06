/* SPDX-License-Identifier: BSL-1.0 */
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
        case BIND_VERTEX_INDEX: put(w, "((int)fluxion_in.fluxion_vertex_index)"); return;
        case BIND_INSTANCE_INDEX: put(w, "((int)fluxion_in.fluxion_instance_index)"); return;
        case BIND_FRAG_DEPTH: put(w, "fluxion_depth"); return;
        case BIND_FRAG_COORD: put(w, "fluxion_in.fluxion_position.xy"); return;
        case BIND_FRONT_FACING: put(w, "fluxion_front_facing"); return;
        }
    }
    put_str(w, x->text);
}

/* A builtin, as its row's column for this language says: the source's name,
   another name, or a template with `{0}` where the first argument goes. */
static void builtin_call(E *e, const Expr *x) {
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
    for (const char *c = spell; *c; c++) {
        if (c[0] == '{' && c[1] >= '0' && c[1] <= '9' && c[1] && c[2] == '}') {
            expression(e, x->args[c[1] - '0']);
            c += 2;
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
    switch (s->kind) {
    case S_DECLARE: declaration(e, &s->decl); put(w, ";\n"); break;
    case S_ASSIGN: assignment(e, &s->assign); put(w, ";\n"); break;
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
    case S_WHILE:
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
            if (s->has_step) assignment(e, &s->assign);
        }
        put(w, ") {\n");
        nested(e, s->body);
        indent(e);
        put(w, "}\n");
        break;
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

void text_functions(E *e) {
    const Program *p = e->p;
    if (!p->nfunctions) return;
    /* Prototypes first, so a function may call one declared after it. */
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        signature(e, &p->functions[i]);
        put(e->w, ";\n");
    }
    put_c(e->w, '\n');
    for (uint32_t i = 0; i < p->nfunctions; i++) {
        signature(e, &p->functions[i]);
        put(e->w, " {\n");
        text_body(e, p->functions[i].body);
        put(e->w, "}\n\n");
    }
}

