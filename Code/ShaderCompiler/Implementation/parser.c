/* SPDX-License-Identifier: BSL-1.0 */
/* Tokens into a tree. */
#include "internal.h"

/* Recursive descent, one token of lookahead, stopping at the first thing it
   cannot read: a parser that carried on would have to guess. */
typedef struct P {
    Ctx *c;
    const Token *t;
    uint32_t n, i;
} P;

static const Token *peek(P *p) { return &p->t[p->i]; }
static const Token *peek_at(P *p, uint32_t ahead) { return &p->t[p->i + ahead < p->n ? p->i + ahead : p->n - 1]; }
static const Token *advance(P *p) {
    const Token *t = &p->t[p->i];
    if (t->kind != K_EOF) p->i++;
    return t;
}
static bool is(P *p, int kind) { return p->t[p->i].kind == (uint32_t)kind; }
static bool eat(P *p, int kind) {
    if (!is(p, kind)) return false;
    advance(p);
    return true;
}
static Str text_of(P *p, const Token *t) { return (Str){ p->c->src + t->offset, t->len }; }
#define FAIL(offset, ...) (report(p->c, (offset), __VA_ARGS__), (void *)0)
#define TRY(x) do { if (!(x)) return 0; } while (0)

static const Token *expect(P *p, int kind) {
    if (is(p, kind)) return advance(p);
    const Token *found = peek(p);
    return FAIL(found->offset, "expected %s, found %s", token_describe[kind], token_describe[found->kind]);
}

static int type_ahead(P *p, uint32_t ahead) {
    const Token *t = peek_at(p, ahead);
    return t->kind == K_IDENTIFIER ? type_from_name(text_of(p, t)) : -1;
}

static bool type_name_(P *p, uint8_t *out) {
    const Token *t = peek(p);
    if (t->kind == K_IDENTIFIER) {
        int ty = type_from_name(text_of(p, t));
        if (ty >= 0) {
            advance(p);
            *out = (uint8_t)ty;
            return true;
        }
    }
    report(p->c, t->offset, "expected a type, found %s", t->kind == K_IDENTIFIER ? "a name that is not one" : token_describe[t->kind]);
    return false;
}

static bool is_float_literal(Str s) {
    if (s.n >= 2 && s.p[0] == '0' && (s.p[1] == 'x' || s.p[1] == 'X')) return false;
    for (uint32_t i = 0; i < s.n; i++)
        if (s.p[i] == '.' || s.p[i] == 'e' || s.p[i] == 'E') return true;
    return false;
}

bool parse_u32(Str s, unsigned base, uint32_t *out) {
    if (s.n == 0) return false;
    uint64_t v = 0;
    for (uint32_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        unsigned d = is_digit(c) ? (unsigned)(c - '0') : (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) : (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 99;
        if (d >= base) return false;
        v = v * base + d;
        if (v > 0xFFFFFFFFu) return false;
    }
    *out = (uint32_t)v;
    return true;
}

/* The number after a `:`, which is a slot, and so a plain whole number. */
static bool slot_number(P *p, uint32_t *out) {
    const Token *t = expect(p, K_NUMBER);
    TRY(t);
    Str s = text_of(p, t);
    if (is_float_literal(s)) return FAIL(t->offset, "a binding slot is a whole number, not `%S`", s), false;
    if (!parse_u32(s, 10, out)) return FAIL(t->offset, "`%S` is too large for a binding slot", s), false;
    return true;
}

static Expr *expression(P *p);

static Expr *node(P *p, uint32_t offset, int kind) {
    Expr *e = arena_alloc(p->c->scratch, sizeof *e);
    if (!e) return 0;
    memset(e, 0, sizeof *e);
    e->kind = (uint8_t)kind;
    e->offset = offset;
    return e;
}

static Expr *primary(P *p) {
    const Token *t = peek(p);
    Expr *e;
    switch (t->kind) {
    case K_NUMBER: {
        advance(p);
        TRY(e = node(p, t->offset, E_NUMBER));
        e->text = text_of(p, t);
        e->is_float = is_float_literal(e->text);
        e->is_unsigned = e->text.n > 0 && (e->text.p[e->text.n - 1] == 'u' || e->text.p[e->text.n - 1] == 'U');
        return e;
    }
    case K_TRUE:
    case K_FALSE:
        advance(p);
        TRY(e = node(p, t->offset, E_BOOL));
        e->value = t->kind == K_TRUE;
        return e;
    case K_L_PAREN:
        advance(p);
        TRY(e = expression(p));
        TRY(expect(p, K_R_PAREN));
        return e;
    case K_IDENTIFIER: {
        advance(p);
        if (!is(p, K_L_PAREN)) {
            TRY(e = node(p, t->offset, E_NAME));
            e->text = text_of(p, t);
            return e;
        }
        advance(p);
        Vec args = { 0 };
        if (!is(p, K_R_PAREN)) {
            for (;;) {
                Expr *arg = expression(p);
                TRY(arg);
                Expr **slot = VEC_PUSH(p->c->scratch, &args, Expr *);
                TRY(slot);
                *slot = arg;
                if (!eat(p, K_COMMA)) break;
            }
        }
        TRY(expect(p, K_R_PAREN));
        TRY(e = node(p, t->offset, E_CALL));
        e->text = text_of(p, t);
        e->args = args.items;
        e->nargs = args.n;
        return e;
    }
    default:
        return FAIL(t->offset, "expected a value, found %s", token_describe[t->kind]);
    }
}

static Expr *postfix(P *p) {
    Expr *v = primary(p);
    for (;;) {
        TRY(v);
        if (eat(p, K_DOT)) {
            const Token *name = expect(p, K_IDENTIFIER);
            TRY(name);
            Expr *f = node(p, name->offset, E_FIELD);
            TRY(f);
            f->x = v;
            f->text = text_of(p, name);
            v = f;
        } else if (is(p, K_L_BRACKET)) {
            const Token *open = advance(p);
            Expr *which = expression(p);
            TRY(which);
            TRY(expect(p, K_R_BRACKET));
            Expr *ix = node(p, open->offset, E_INDEX);
            TRY(ix);
            ix->x = v;
            ix->y = which;
            v = ix;
        } else return v;
    }
}

static Expr *unary(P *p) {
    int op = is(p, K_MINUS) ? U_NEGATE : is(p, K_BANG) ? U_NOT : is(p, K_TILDE) ? U_BIT_NOT : -1;
    if (op < 0) return postfix(p);
    const Token *at = advance(p);
    Expr *operand = unary(p);
    TRY(operand);
    Expr *e = node(p, at->offset, E_UNARY);
    TRY(e);
    e->op = (uint8_t)op;
    e->x = operand;
    return e;
}

/* The binary operators, lowest precedence first, as the C family has them:
   each level's tokens and the operators they are. */
static const struct { uint8_t count, kind[4], op[4]; } levels[] = {
    { 1, { K_OR_OR }, { O_OR } },
    { 1, { K_AND_AND }, { O_AND } },
    { 1, { K_PIPE }, { O_BIT_OR } },
    { 1, { K_CARET }, { O_BIT_XOR } },
    { 1, { K_AMP }, { O_BIT_AND } },
    { 2, { K_EQUAL_EQUAL, K_BANG_EQUAL }, { O_EQ, O_NE } },
    { 4, { K_LESS, K_LESS_EQUAL, K_GREATER, K_GREATER_EQUAL }, { O_LT, O_LE, O_GT, O_GE } },
    { 2, { K_LESS_LESS, K_GREATER_GREATER }, { O_SHL, O_SHR } },
    { 2, { K_PLUS, K_MINUS }, { O_ADD, O_SUB } },
    { 3, { K_STAR, K_SLASH, K_PERCENT }, { O_MUL, O_DIV, O_REM } },
};
#define LEVELS (sizeof levels / sizeof levels[0])

static Expr *binary(P *p, unsigned level) {
    Expr *lhs = level + 1 < LEVELS ? binary(p, level + 1) : unary(p);
    for (;;) {
        TRY(lhs);
        int op = -1;
        for (unsigned k = 0; k < levels[level].count; k++)
            if (is(p, levels[level].kind[k])) op = levels[level].op[k];
        if (op < 0) return lhs;
        const Token *at = advance(p);
        Expr *rhs = level + 1 < LEVELS ? binary(p, level + 1) : unary(p);
        TRY(rhs);
        Expr *e = node(p, at->offset, E_BINARY);
        TRY(e);
        e->op = (uint8_t)op;
        e->x = lhs;
        e->y = rhs;
        lhs = e;
    }
}

static Expr *ternary(P *p) {
    Expr *cond = binary(p, 0);
    TRY(cond);
    if (!is(p, K_QUESTION)) return cond;
    const Token *at = advance(p);
    Expr *then = expression(p);
    TRY(then);
    TRY(expect(p, K_COLON));
    Expr *other = ternary(p);
    TRY(other);
    Expr *e = node(p, at->offset, E_TERNARY);
    TRY(e);
    e->x = cond;
    e->y = then;
    e->z = other;
    return e;
}

static Expr *expression(P *p) { return ternary(p); }

static bool block(P *p, Body *out);
static bool statement(P *p, Stmt *s);

static bool declaration(P *p, Declare *d) {
    TRY(type_name_(p, &d->ty));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    d->name = text_of(p, name);
    d->value = 0;
    if (eat(p, K_EQUAL)) TRY(d->value = expression(p));
    return true;
}

static bool assignment_or_call(P *p, const Token *token, Stmt *s) {
    Expr *target = expression(p);
    TRY(target);
    static const struct { uint8_t kind, op; } compound[] = {
        { K_EQUAL, A_SET }, { K_PLUS_EQUAL, O_ADD + 1 }, { K_MINUS_EQUAL, O_SUB + 1 }, { K_STAR_EQUAL, O_MUL + 1 },
        { K_SLASH_EQUAL, O_DIV + 1 }, { K_AMP_EQUAL, O_BIT_AND + 1 }, { K_PIPE_EQUAL, O_BIT_OR + 1 },
        { K_CARET_EQUAL, O_BIT_XOR + 1 }, { K_LESS_LESS_EQUAL, O_SHL + 1 }, { K_GREATER_GREATER_EQUAL, O_SHR + 1 },
    };
    s->offset = token->offset;
    for (unsigned k = 0; k < sizeof compound / sizeof compound[0]; k++) {
        if (!is(p, compound[k].kind)) continue;
        advance(p);
        s->kind = S_ASSIGN;
        s->assign.target = target;
        s->assign.op = compound[k].op;
        TRY(s->assign.value = expression(p));
        return true;
    }
    if (target->kind != E_CALL) return FAIL(token->offset, "this is a value, not a statement; assign it to something or take it out"), false;
    s->kind = S_EXPRESSION;
    s->expr = target;
    return true;
}

static bool conditional(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_CONDITIONAL;
    s->offset = keyword->offset;
    TRY(expect(p, K_L_PAREN));
    TRY(s->expr = expression(p));
    TRY(expect(p, K_R_PAREN));
    TRY(block(p, &s->body));
    if (eat(p, K_ELSE)) {
        s->has_else = true;
        if (is(p, K_IF)) {
            /* `else if` is one statement in a block of its own. */
            Stmt *nested = arena_alloc(p->c->scratch, sizeof *nested);
            TRY(nested);
            memset(nested, 0, sizeof *nested);
            s->other = (Body){ nested, 1 };
            return conditional(p, nested);
        }
        return block(p, &s->other);
    }
    return true;
}

static bool for_loop(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_LOOP;
    s->offset = keyword->offset;
    TRY(expect(p, K_L_PAREN));
    if (!is(p, K_SEMICOLON)) {
        if (type_ahead(p, 0) < 0) return FAIL(peek(p)->offset, "a `for` starts by declaring its counter, as in `for (int i = 0; ...)`"), false;
        TRY(declaration(p, &s->decl));
        s->has_init = true;
    }
    TRY(expect(p, K_SEMICOLON));
    if (!is(p, K_SEMICOLON)) TRY(s->expr = expression(p));
    TRY(expect(p, K_SEMICOLON));
    if (!is(p, K_R_PAREN)) {
        const Token *at = peek(p);
        Stmt step;
        memset(&step, 0, sizeof step);
        TRY(assignment_or_call(p, at, &step));
        if (step.kind != S_ASSIGN) return FAIL(at->offset, "the last part of a `for` assigns to its counter, as in `i += 1`"), false;
        s->assign = step.assign;
        s->has_step = true;
    }
    TRY(expect(p, K_R_PAREN));
    return block(p, &s->body);
}

static bool while_loop(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_WHILE;
    s->offset = keyword->offset;
    TRY(expect(p, K_L_PAREN));
    TRY(s->expr = expression(p));
    TRY(expect(p, K_R_PAREN));
    return block(p, &s->body);
}

/* `[[unroll]]` or `[[dont_unroll]]`, and the loop it is said of. */
static bool attributed_loop(P *p, Stmt *s) {
    const Token *open = advance(p);
    if (!is(p, K_L_BRACKET)) return FAIL(open->offset, "a statement starts with `[` only as a loop's attribute, as in `[[dont_unroll]] for (...)`"), false;
    advance(p);
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    Str word = text_of(p, name);
    uint8_t unroll;
    if (str_is(word, "unroll")) unroll = UNROLL_YES;
    else if (str_is(word, "dont_unroll")) unroll = UNROLL_NO;
    else return FAIL(name->offset, "`%S` is not a loop's attribute: `unroll` and `dont_unroll` are", word), false;
    TRY(expect(p, K_R_BRACKET));
    TRY(expect(p, K_R_BRACKET));
    if (is(p, K_FOR)) TRY(for_loop(p, s));
    else if (is(p, K_WHILE)) TRY(while_loop(p, s));
    else return FAIL(peek(p)->offset, "`[[%S]]` is said of a `for` or a `while`", word), false;
    s->unroll = unroll;
    return true;
}

static bool statement(P *p, Stmt *s) {
    const Token *t = peek(p);
    memset(s, 0, sizeof *s);
    s->offset = t->offset;
    switch (t->kind) {
    case K_L_BRACE: s->kind = S_BLOCK; return block(p, &s->body);
    case K_IF: return conditional(p, s);
    case K_FOR: return for_loop(p, s);
    case K_WHILE: return while_loop(p, s);
    case K_L_BRACKET: return attributed_loop(p, s);
    case K_RETURN:
        advance(p);
        s->kind = S_RETURN;
        if (!is(p, K_SEMICOLON)) TRY(s->expr = expression(p));
        return expect(p, K_SEMICOLON) != 0;
    case K_DISCARD:
        advance(p);
        s->kind = S_DISCARD;
        return expect(p, K_SEMICOLON) != 0;
    default:
        /* A type and a name is a declaration; anything else an assignment
           or a bare call. */
        if (type_ahead(p, 0) >= 0 && peek_at(p, 1)->kind == K_IDENTIFIER) {
            s->kind = S_DECLARE;
            TRY(declaration(p, &s->decl));
        } else TRY(assignment_or_call(p, t, s));
        return expect(p, K_SEMICOLON) != 0;
    }
}

static bool block(P *p, Body *out) {
    const Token *open = expect(p, K_L_BRACE);
    TRY(open);
    Vec list = { 0 };
    while (!is(p, K_R_BRACE)) {
        if (is(p, K_EOF)) return FAIL(open->offset, "this block was never closed"), false;
        Stmt *s = VEC_PUSH(p->c->scratch, &list, Stmt);
        TRY(s);
        TRY(statement(p, s));
    }
    advance(p);
    *out = (Body){ list.items, list.n };
    return true;
}

/* `attribute vec2 corner : 0;`, `varying vec2 uv;`, `private vec4 coat;`,
   `texture2d atlas : 0;`: a keyword or a texture type, a type unless it was
   one, a name, and a slot for the first and the last. */
static bool global(P *p, Global *g, int texture_type, bool slot) {
    const Token *keyword = advance(p);
    g->offset = keyword->offset;
    if (texture_type >= 0) g->ty = (uint8_t)texture_type;
    else TRY(type_name_(p, &g->ty));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    g->name = text_of(p, name);
    g->slot = 0;
    if (slot) {
        TRY(expect(p, K_COLON));
        TRY(slot_number(p, &g->slot));
    }
    return expect(p, K_SEMICOLON) != 0;
}

static bool uniform_block(P *p, Block *b) {
    const Token *keyword = advance(p);
    b->offset = keyword->offset;
    b->size = 0;
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    b->name = text_of(p, name);
    TRY(expect(p, K_COLON));
    TRY(slot_number(p, &b->slot));
    TRY(expect(p, K_L_BRACE));
    Vec fields = { 0 };
    while (!is(p, K_R_BRACE)) {
        if (is(p, K_EOF)) return FAIL(keyword->offset, "this uniform block was never closed"), false;
        Field *f = VEC_PUSH(p->c->scratch, &fields, Field);
        TRY(f);
        memset(f, 0, sizeof *f);
        f->offset = peek(p)->offset;
        TRY(type_name_(p, &f->ty));
        const Token *fname = expect(p, K_IDENTIFIER);
        TRY(fname);
        f->name = text_of(p, fname);
        if (eat(p, K_L_BRACKET)) {
            const Token *t = expect(p, K_NUMBER);
            TRY(t);
            Str s = text_of(p, t);
            if (is_float_literal(s)) return FAIL(t->offset, "how many elements an array has is a whole number, not `%S`", s), false;
            if (!parse_u32(s, 10, &f->count)) return FAIL(t->offset, "`%S` is too many elements", s), false;
            if (f->count == 0) return FAIL(t->offset, "an array has one element or more"), false;
            TRY(expect(p, K_R_BRACKET));
        }
        if (eat(p, K_EQUAL)) TRY(f->def = expression(p));
        TRY(expect(p, K_SEMICOLON));
    }
    advance(p);
    b->fields = fields.items;
    b->nfields = fields.n;
    return true;
}

static bool function(P *p, Function *f) {
    f->offset = peek(p)->offset;
    TRY(type_name_(p, &f->returns));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    f->name = text_of(p, name);
    TRY(expect(p, K_L_PAREN));
    Vec params = { 0 };
    if (!is(p, K_R_PAREN)) {
        for (;;) {
            Global *g = VEC_PUSH(p->c->scratch, &params, Global);
            TRY(g);
            g->offset = peek(p)->offset;
            g->slot = 0;
            TRY(type_name_(p, &g->ty));
            const Token *param = expect(p, K_IDENTIFIER);
            TRY(param);
            g->name = text_of(p, param);
            if (!eat(p, K_COMMA)) break;
        }
    }
    TRY(expect(p, K_R_PAREN));
    f->params = params.items;
    f->nparams = params.n;
    return block(p, &f->body);
}

#define PUSH_INTO(vec, T, call) do { T *item_ = VEC_PUSH(c->scratch, &vec, T); TRY(item_); TRY(call); } while (0)

bool parse(Ctx *c, const Token *tokens, uint32_t ntokens, Program *out) {
    P parser = { c, tokens, ntokens, 0 }, *p = &parser;
    Vec attributes = { 0 }, varyings = { 0 }, blocks = { 0 }, textures = { 0 }, constants = { 0 }, privates = { 0 }, functions = { 0 };
    memset(out, 0, sizeof *out);
    while (!is(p, K_EOF)) {
        const Token *t = peek(p);
        switch (t->kind) {
        case K_ATTRIBUTE: PUSH_INTO(attributes, Global, global(p, item_, -1, true)); break;
        case K_VARYING: PUSH_INTO(varyings, Global, global(p, item_, -1, false)); break;
        case K_UNIFORM: PUSH_INTO(blocks, Block, uniform_block(p, item_)); break;
        case K_PRIVATE: PUSH_INTO(privates, Global, global(p, item_, -1, false)); break;
        case K_CONST: {
            Constant *k = VEC_PUSH(c->scratch, &constants, Constant);
            TRY(k);
            k->offset = advance(p)->offset;
            TRY(type_name_(p, &k->ty));
            const Token *name = expect(p, K_IDENTIFIER);
            TRY(name);
            k->name = text_of(p, name);
            TRY(expect(p, K_EQUAL));
            TRY(k->value = expression(p));
            TRY(expect(p, K_SEMICOLON));
            break;
        }
        case K_VERTEX:
        case K_FRAGMENT: {
            advance(p);
            Stage stage = { { 0, 0 }, t->offset, true };
            TRY(block(p, &stage.body));
            Stage *slot = t->kind == K_VERTEX ? &out->vertex : &out->fragment;
            if (slot->present) return FAIL(t->offset, "a second %s stage; there is one of each", t->kind == K_VERTEX ? "vertex" : "fragment"), false;
            *slot = stage;
            break;
        }
        case K_IDENTIFIER: {
            Str word = text_of(p, t);
            int ty = type_from_name(word);
            if (ty < 0) return FAIL(t->offset, "`%S` is not a type, and nothing else may start a declaration", word), false;
            /* `texture2d atlas : 0;` against `vec4 shade(...) { }`. */
            if (peek_at(p, 2)->kind == K_L_PAREN) PUSH_INTO(functions, Function, function(p, item_));
            else if (ty_texture(ty)) PUSH_INTO(textures, Global, global(p, item_, ty, true));
            else return FAIL(t->offset, "a value declared here has to be `const`, and anything else here has to be a function"), false;
            break;
        }
        default: return FAIL(t->offset, "expected a declaration, found %s", token_describe[t->kind]), false;
        }
    }
    out->attributes = attributes.items, out->nattributes = attributes.n;
    out->varyings = varyings.items, out->nvaryings = varyings.n;
    out->blocks = blocks.items, out->nblocks = blocks.n;
    out->textures = textures.items, out->ntextures = textures.n;
    out->constants = constants.items, out->nconstants = constants.n;
    out->privates = privates.items, out->nprivates = privates.n;
    out->functions = functions.items, out->nfunctions = functions.n;
    return true;
}
