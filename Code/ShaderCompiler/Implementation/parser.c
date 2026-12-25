/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Tokens into a tree. */
#include "internal.h"

/* Recursive descent, one token of lookahead. What cannot be read is reported
   and left out of the tree, a statement, a field or a declaration at a time,
   and reading goes on after it: a program being written is wrong in more than
   one place, and whoever writes it wants to see them all. */
typedef struct P {
    Ctx *c;
    const Token *t;
    uint32_t n, i;
    bool unclosed; /* a `}` is missing, and that has been said */
    bool past;     /* what was read is not kept, and there is nothing of it left to go past */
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
/* Whether to say what is wrong here: not of what the lexer already did. */
static bool worth_saying(P *p) { return !is(p, K_BAD) && p->c->count < MOST_READING_FAULTS; }
#define FAIL(offset, ...) ((worth_saying(p) ? report(p->c, (offset), __VA_ARGS__) : (void)0), (void *)0)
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
    return FAIL(t->offset, "expected a type, found %s", t->kind == K_IDENTIFIER ? "a name that is not one" : token_describe[t->kind]), false;
}

/* ------------------------------------------------------- after a mistake */

/* What only starts a declaration, so that a block it is found in was never
   closed. */
static bool starts_declaration(P *p) {
    switch (peek(p)->kind) {
    case K_ATTRIBUTE: case K_VARYING: case K_UNIFORM: case K_PRIVATE: case K_VERTEX: case K_FRAGMENT: return true;
    default: return false;
    }
}

static bool starts_statement(P *p) {
    switch (peek(p)->kind) {
    case K_IF: case K_FOR: case K_WHILE: case K_RETURN: case K_DISCARD: return true;
    default: return false;
    }
}

/* Whether the next token is on a line after the last one's. */
static bool on_new_line(P *p) {
    if (p->i == 0) return true;
    const Token *last = &p->t[p->i - 1];
    for (uint32_t at = last->offset + last->len; at < peek(p)->offset; at++)
        if (p->c->src[at] == '\n') return true;
    return false;
}

/* Too many mistakes to go on: at the end, with nothing more to say. */
static bool gave_up(P *p) {
    if (p->c->count < MOST_READING_FAULTS && !oom(p->c)) return false;
    p->i = p->n - 1;
    return true;
}

/* What was not read, from the token `from` to here. */
static void not_read(P *p, uint32_t from) {
    if (from >= p->i) return;
    Unread *unread = VEC_PUSH(p->c->scratch, &p->c->unread, Unread);
    const Token *last = &p->t[p->i - 1];
    if (unread) *unread = (Unread){ p->t[from].offset, last->offset + last->len };
}

/* Past a `{` and everything in it. */
static void skip_braces(P *p) {
    uint32_t depth = 0;
    do {
        if (is(p, K_L_BRACE)) depth++;
        else if (is(p, K_R_BRACE)) depth--;
        else if (is(p, K_EOF) || starts_declaration(p)) return;
        advance(p);
    } while (depth);
}

/* After a mistake in a statement or a field that starts at the token `from`:
   past its `;`, or past the block it goes on with, or to where the next one
   plainly starts. */
static void skip_statement(P *p, uint32_t from) {
    if (gave_up(p)) return;
    for (;;) {
        if (is(p, K_EOF) || is(p, K_R_BRACE) || starts_declaration(p) || (p->i > from && starts_statement(p))) break;
        if (eat(p, K_SEMICOLON)) break;
        if (is(p, K_L_BRACE)) {
            skip_braces(p);
            break;
        }
        advance(p);
    }
    not_read(p, from);
}

/* After a mistake in what comes before a block, `if (a > ) {`: to its `{`.
   False when there is none before something else starts. */
static bool skip_to_block(P *p, uint32_t from) {
    if (gave_up(p)) return false;
    while (!is(p, K_L_BRACE)) {
        if (is(p, K_EOF) || is(p, K_R_BRACE) || starts_declaration(p) || starts_statement(p)) return false;
        advance(p);
    }
    not_read(p, from);
    return true;
}

/* The `;` a statement, a field or a declaration ends with. One that is left
   out at the end of a line is only said to be: what it ends was read. */
static bool ending(P *p) {
    if (eat(p, K_SEMICOLON)) return true;
    expect(p, K_SEMICOLON);
    return !gave_up(p) && !is(p, K_BAD) && (is(p, K_R_BRACE) || is(p, K_EOF) || on_new_line(p));
}

/* Whether a list in braces ends here: at its `}`, or where something else
   starts that cannot be in it, its `}` left out. Then `what` was never closed,
   and that is said once, of the innermost. */
static bool closes(P *p, uint32_t offset, const char *what, bool something_else) {
    if (eat(p, K_R_BRACE)) return true;
    if (p->unclosed) return true;
    if (!is(p, K_EOF) && !starts_declaration(p) && !something_else) return false;
    p->unclosed = true;
    /* An unfinished comment took the `}` with it, if there was one. */
    if (p->i > 0 && p->t[p->i - 1].kind != K_BAD) FAIL(offset, "this %s was never closed", what);
    return true;
}

/* ----------------------------------------------- what is said of a thing */

/* The text of `"Base \"colour\""`: without its quotes, and with what each `\`
   stands for. */
static bool quoted(P *p, const Token *t, fx_shader_string *out) {
    Str s = text_of(p, t);
    char *text = arena_alloc(p->c->keep, s.n);
    TRY(text);
    size_t n = 0;
    for (uint32_t i = 1; i + 1 < s.n; i++) {
        char c = s.p[i];
        if (c == '\\') {
            c = s.p[++i];
            if (c == 'n') c = '\n';
            else if (c != '"' && c != '\\') return FAIL(t->offset + i - 1, "a `\\` in a text is followed by `n`, for a line's end, by `\"` or by another `\\`"), false;
        }
        text[n++] = c;
    }
    text[n] = 0;
    *out = (fx_shader_string){ text, n };
    return true;
}

static bool is_word(const Token *t) { return t->kind >= K_IDENTIFIER && t->kind < K_EOF && t->kind != K_NUMBER; }
static fx_shader_string kept_token(P *p, const Token *t) { return kept(p->c->keep, p->c->src + t->offset, t->len); }

static bool hint_argument(P *p, fx_shader_hint_argument *out) {
    memset(out, 0, sizeof *out);
    const Token *first = peek(p), *t = first;
    out->place = place_of(p->c, first->offset);
    bool negative = eat(p, K_MINUS);
    if (negative) t = peek(p);
    if (t->kind == K_NUMBER) {
        advance(p);
        if (!parse_f32(text_of(p, t), &out->number)) return FAIL(t->offset, "`%S` is not a number", text_of(p, t)), false;
        if (negative) out->number = -out->number;
        out->kind = FX_SHADER_ARGUMENT_NUMBER;
        out->text = kept(p->c->keep, p->c->src + first->offset, t->offset + t->len - first->offset);
        return true;
    }
    if (negative) return expect(p, K_NUMBER) != 0;
    if (t->kind == K_TEXT) {
        advance(p);
        out->kind = FX_SHADER_ARGUMENT_TEXT;
        return quoted(p, t, &out->text);
    }
    if (!is_word(t)) return FAIL(t->offset, "a hint is told a number, a text in quotes or a word, and this is %s", token_describe[t->kind]), false;
    advance(p);
    out->kind = FX_SHADER_ARGUMENT_WORD;
    out->text = kept_token(p, t);
    return true;
}

/* `name` or `name(argument, argument)`. */
static bool hint(P *p, fx_shader_hint *out) {
    memset(out, 0, sizeof *out);
    const Token *name = peek(p);
    if (!is_word(name)) return FAIL(name->offset, "expected the name of a hint, found %s", token_describe[name->kind]), false;
    advance(p);
    out->name = kept_token(p, name);
    out->place = place_of(p->c, name->offset);
    if (!eat(p, K_L_PAREN)) return true;
    Vec arguments = { 0 };
    if (!is(p, K_R_PAREN)) {
        do {
            fx_shader_hint_argument *argument = VEC_PUSH(p->c->scratch, &arguments, fx_shader_hint_argument);
            TRY(argument);
            TRY(hint_argument(p, argument));
        } while (eat(p, K_COMMA));
    }
    TRY(expect(p, K_R_PAREN));
    out->argument_count = arguments.n;
    out->arguments = arena_dup(p->c->keep, arguments.items, arguments.n * sizeof(fx_shader_hint_argument));
    return true;
}

static bool hint_group(P *p, Vec *hints) {
    do {
        fx_shader_hint one;
        TRY(hint(p, &one));
        fx_shader_hint *slot = VEC_PUSH(p->c->scratch, hints, fx_shader_hint);
        TRY(slot);
        *slot = one;
    } while (eat(p, K_COMMA));
    return expect(p, K_R_BRACKET) && expect(p, K_R_BRACKET);
}

/* A line of a comment, without the space it starts with; one in stars, without
   its star too. */
static void comment_line(Buf *out, const char *from, const char *to, bool stars) {
    if (stars) {
        while (from < to && (*from == ' ' || *from == '\t')) from++;
        if (from < to && *from == '*') from++;
    }
    if (from < to && *from == ' ') from++;
    while (to > from && (to[-1] == ' ' || to[-1] == '\t' || to[-1] == '\r')) to--;
    static const char licence[] = "SPDX-License-Identifier:";
    if ((size_t)(to - from) >= sizeof licence - 1 && !memcmp(from, licence, sizeof licence - 1)) return;
    if (out->n) put_c(out, '\n');
    else if (from == to) return; /* no empty line at the start */
    put_bytes(out, from, (size_t)(to - from));
}

/* The comment right above the token `at`, in slashes or in stars, with no empty
   line between. One that has something else before it on its line is about that. */
static fx_shader_string comment_above(P *p, uint32_t at) {
    const char *src = p->c->src;
    uint32_t i = at ? p->t[at - 1].offset + p->t[at - 1].len : 0, end = p->t[at].offset;
    bool beside = at > 0; /* still on the last token's line */
    uint32_t lines = 0;   /* line ends since the last comment */
    Buf text = { 0, 0, 0, p->c->scratch };
    while (i < end) {
        if (src[i] != '/') {
            if (src[i++] != '\n') continue;
            beside = false;
            if (++lines > 1) text.n = 0;
            continue;
        }
        bool line = src[i + 1] == '/';
        uint32_t from = i + 2, to = from;
        if (line) while (to < end && src[to] != '\n') to++;
        else while (src[to] != '*' || src[to + 1] != '/') to++;
        i = line ? to : to + 2;
        if (beside) continue;
        lines = 0;
        if (line) {
            while (from < to && src[from] == '/') from++;
            comment_line(&text, src + from, src + to, false);
            continue;
        }
        while (from <= to) {
            uint32_t stop = from;
            while (stop < to && src[stop] != '\n') stop++;
            comment_line(&text, src + from, src + stop, true);
            from = stop + 1;
        }
    }
    while (text.n && text.p[text.n - 1] == '\n') text.n--;
    return text.n ? kept(p->c->keep, text.p, text.n) : (fx_shader_string){ "", 0 };
}

/* `[[range(0, 1), name("Roughness")]]` before a declaration, as many as there
   are, and the comment above them. One that cannot be read is left out. */
static fx_shader_about about(P *p) {
    fx_shader_about out = { 0 };
    out.comment = p->c->describe ? comment_above(p, p->i) : (fx_shader_string){ "", 0 };
    if (!is(p, K_L_BRACKET)) return out;
    Vec hints = { 0 };
    while (is(p, K_L_BRACKET)) {
        uint32_t from = p->i;
        advance(p);
        uint32_t brackets = is(p, K_L_BRACKET) ? 2 : 1;
        if (expect(p, K_L_BRACKET) && hint_group(p, &hints)) continue;
        if (gave_up(p)) break;
        /* To what they are said of: past the `]]` before the declaration ends,
           or, when that is what is missing, right here. */
        uint32_t stopped = p->i;
        while (!is(p, K_EOF) && !is(p, K_SEMICOLON) && !is(p, K_L_BRACE) && !is(p, K_R_BRACE) && !(is(p, K_R_BRACKET) && peek_at(p, brackets - 1)->kind == K_R_BRACKET)) advance(p);
        if (is(p, K_R_BRACKET)) p->i += brackets;
        else p->i = stopped;
        not_read(p, from);
    }
    out.hint_count = hints.n;
    out.hints = arena_dup(p->c->keep, hints.items, hints.n * sizeof(fx_shader_hint));
    return out;
}

/* Where the thing is, once its name is read. */
static void named(P *p, fx_shader_about *it, const Token *name) {
    if (p->c->describe) it->place = place_of(p->c, name->offset);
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

/* `: 3`, or nothing, and the slot is given once every one written is known. */
static bool slot_after(P *p, uint32_t *slot, bool *placed) {
    *placed = eat(p, K_COLON);
    return !*placed || slot_number(p, slot);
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

/* What a condition that could not be read is taken for, so that what it is of
   is still looked at. */
static Expr *some_condition(P *p, uint32_t offset) { return node(p, offset, E_BOOL); }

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

/* `(a > b)`: what an `if` and a `while` go by. */
static bool condition(P *p, Expr **out) {
    uint32_t from = p->i;
    if (expect(p, K_L_PAREN) && (*out = expression(p)) && expect(p, K_R_PAREN)) return true;
    TRY(skip_to_block(p, from));
    *out = some_condition(p, p->t[from].offset);
    return *out != 0;
}

static bool conditional(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_CONDITIONAL;
    s->offset = keyword->offset;
    TRY(condition(p, &s->expr));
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

static bool loop_header(P *p, Stmt *s) {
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
    return expect(p, K_R_PAREN) != 0;
}

static bool for_loop(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_LOOP;
    s->offset = keyword->offset;
    uint32_t from = p->i;
    if (!loop_header(p, s)) TRY(skip_to_block(p, from));
    return block(p, &s->body);
}

static bool while_loop(P *p, Stmt *s) {
    const Token *keyword = advance(p);
    s->kind = S_WHILE;
    s->offset = keyword->offset;
    TRY(condition(p, &s->expr));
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
        return ending(p);
    case K_DISCARD:
        advance(p);
        s->kind = S_DISCARD;
        return ending(p);
    default:
        /* A type and a name is a declaration; anything else an assignment
           or a bare call. */
        if (type_ahead(p, 0) >= 0 && peek_at(p, 1)->kind == K_IDENTIFIER) {
            s->kind = S_DECLARE;
            TRY(declaration(p, &s->decl));
        } else TRY(assignment_or_call(p, t, s));
        return ending(p);
    }
}

/* `vec4 shade(vec2 at) {` in a block: the function before it was never closed. */
static bool starts_function(P *p) {
    /* Of the three the parenthesis is the rarest, and the type takes longest to look up. */
    if (peek_at(p, 2)->kind != K_L_PAREN || peek_at(p, 1)->kind != K_IDENTIFIER || type_ahead(p, 0) < 0) return false;
    uint32_t ahead = 3;
    while (peek_at(p, ahead)->kind != K_R_PAREN && peek_at(p, ahead)->kind != K_EOF) ahead++;
    return peek_at(p, ahead + 1)->kind == K_L_BRACE;
}

/* A block from after its `{`, which is at `open`. */
static bool rest_of_block(P *p, uint32_t open, Body *out) {
    Vec list = { 0 };
    while (!closes(p, open, "block", starts_function(p))) {
        uint32_t from = p->i;
        Stmt *s = VEC_PUSH(p->c->scratch, &list, Stmt);
        TRY(s);
        if (statement(p, s)) continue;
        list.n--;
        skip_statement(p, from);
    }
    *out = (Body){ list.items, list.n };
    return !oom(p->c);
}

static bool block(P *p, Body *out) {
    const Token *open = expect(p, K_L_BRACE);
    return open && rest_of_block(p, open->offset, out);
}

/* The block of a stage or a function, which has one even where its `{` was
   left out: that is said, and what is in it is read. */
static bool own_block(P *p, Body *out) {
    uint32_t open = peek(p)->offset;
    if (!expect(p, K_L_BRACE) && (gave_up(p) || is(p, K_SEMICOLON) || is(p, K_EOF) || starts_declaration(p))) return false;
    return rest_of_block(p, open, out);
}

/* `attribute vec2 corner : 0;`, `varying vec2 uv;`, `private vec4 coat;`,
   `texture2d atlas : 0;`: a keyword or a texture type, a type unless it was
   one, a name, and a slot, which may be left out, for the first and the last. An image says what it
   holds after its type, `image2d rgba16f lit : 0;`. The table's textures and
   samplers have no slot, there being one table: `texture2d pictures[];`,
   `sampler samplers[];`. A raytree has a slot, `raytree world : 0;`. */
static bool global(P *p, Global *g, const fx_shader_about *it, int texture_type, bool slot) {
    const Token *keyword = advance(p);
    memset(g, 0, sizeof *g);
    g->offset = keyword->offset;
    g->about = *it;
    if (texture_type >= 0) g->ty = (uint8_t)texture_type;
    else TRY(type_name_(p, &g->ty));
    if (ty_image(g->ty)) {
        const Token *format = expect(p, K_IDENTIFIER);
        TRY(format);
        int f = format_find(text_of(p, format));
        if (f < 0) return FAIL(format->offset, "an image says what it holds, as `rgba16f`, `rgba8`, `r32f` or `r32ui`, and `%S` is not one of them", text_of(p, format)), false;
        g->format = (uint8_t)f;
    }
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    g->name = text_of(p, name);
    named(p, &g->about, name);
    if (ty_bound(g->ty) && eat(p, K_L_BRACKET)) {
        TRY(expect(p, K_R_BRACKET));
        g->bindless = true;
        if (is(p, K_COLON)) return FAIL(peek(p)->offset, "the table has no slot: a shader has one table, of textures and of samplers, and `%S[i]` picks from it", g->name), false;
        return ending(p);
    }
    if ((ty_image(g->ty) || g->ty == T_RAYTREE) && is(p, K_L_BRACKET))
        return FAIL(peek(p)->offset, "`%S` is bound to a slot of its own: the table holds textures and samplers", g->name), false;
    if (g->ty == T_SAMPLER)
        return FAIL(keyword->offset, "a sampler is the table's, `sampler %S[];`: a texture bound to a slot brings its own", g->name), false;
    if (slot) TRY(slot_after(p, &g->slot, &g->placed));
    return ending(p);
}

/* A count the source writes in whole numbers: a group's threads, an array's
   elements. */
static bool count_number(P *p, uint32_t *out, const char *what) {
    const Token *t = expect(p, K_NUMBER);
    TRY(t);
    Str s = text_of(p, t);
    if (is_float_literal(s)) return FAIL(t->offset, "%s is a whole number, not `%S`", what, s), false;
    if (!parse_u32(s, 10, out)) return FAIL(t->offset, "`%S` is too many for %s", s, what), false;
    if (*out == 0) return FAIL(t->offset, "%s is one or more", what), false;
    return true;
}

/* `[16]` after a shared or payload value's name: how many elements. */
static bool array_count(P *p, uint32_t *count) {
    if (!eat(p, K_L_BRACKET)) return true;
    TRY(count_number(p, count, "how many elements an array has"));
    return expect(p, K_R_BRACKET) != 0;
}

static int struct_named(const Vec *structs, Str name) {
    for (uint32_t i = 0; i < structs->n; i++)
        if (str_eq(((const Struct *)structs->items)[i].name, name)) return (int)i;
    return -1;
}

bool in_unread(const Ctx *c, Str name) {
    const Unread *unread = c->unread.items;
    for (uint32_t i = 0; i < c->unread.n; i++)
        for (uint32_t at = unread[i].from; at < unread[i].to; at++) {
            size_t end = at;
            fx_text_take_identifier((const uint8_t *)c->src, unread[i].to, &end);
            if (end == at) continue;
            if (str_eq((Str){ c->src + at, (uint32_t)end - at }, name)) return true;
            at = (uint32_t)end - 1;
        }
    return false;
}

/* The words that start a declaration without being a keyword, so that
   outside a declaration they are names like any other. */
static int new_stage(Str word) {
    return str_is(word, "compute") ? WHERE_COMPUTE : str_is(word, "task") ? WHERE_TASK : str_is(word, "mesh") ? WHERE_MESH : -1;
}

static bool starts_named_declaration(P *p) {
    static const char *const words[] = { "struct", "buffer", "readonly", "shared", "payload" };
    if (!is(p, K_IDENTIFIER)) return false;
    Str word = text_of(p, peek(p));
    for (unsigned i = 0; i < sizeof words / sizeof words[0]; i++)
        if (str_is(word, words[i])) return true;
    return new_stage(word) >= 0 && peek_at(p, 1)->kind == K_L_PAREN;
}

/* The fields between braces, of a struct or a uniform block; `one` reads one
   up to its `;`. */
static bool field_list(P *p, uint32_t offset, const char *what, bool (*one)(P *p, Field *f), Field **out, uint32_t *n) {
    Vec fields = { 0 };
    while (!closes(p, offset, what, starts_function(p) || is(p, K_CONST) || starts_named_declaration(p))) {
        Field *f = VEC_PUSH(p->c->scratch, &fields, Field);
        TRY(f);
        memset(f, 0, sizeof *f);
        f->about = about(p);
        uint32_t from = p->i;
        f->offset = peek(p)->offset;
        if (one(p, f) && ending(p)) continue;
        fields.n--;
        skip_statement(p, from);
    }
    *out = fields.items;
    *n = fields.n;
    return !oom(p->c);
}

static bool field_name(P *p, Field *f) {
    TRY(type_name_(p, &f->ty));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    f->name = text_of(p, name);
    named(p, &f->about, name);
    return true;
}

static bool struct_field(P *p, Field *f) {
    TRY(field_name(p, f));
    if (is(p, K_L_BRACKET)) return FAIL(peek(p)->offset, "a struct's field is one value: HLSL and SPIR-V lay an array in a struct out differently"), false;
    return true;
}

static bool uniform_field(P *p, Field *f) {
    TRY(field_name(p, f));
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
    return true;
}

/* `struct Particle { vec3 position; float life; }`: what a buffer holds. */
static bool structure(P *p, Struct *out) {
    const Token *keyword = advance(p);
    memset(out, 0, sizeof *out);
    out->offset = keyword->offset;
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    out->name = text_of(p, name);
    TRY(expect(p, K_L_BRACE));
    TRY(field_list(p, keyword->offset, "struct", struct_field, &out->fields, &out->nfields));
    eat(p, K_SEMICOLON);
    return true;
}

/* `buffer Particle particles : 0;`, `readonly buffer uint indices : 1;`:
   what it holds - a type, or a struct declared above - a name and a slot. */
static bool buffer(P *p, Global *g, const fx_shader_about *it, const Vec *structs) {
    const Token *first = advance(p);
    memset(g, 0, sizeof *g);
    g->offset = first->offset;
    g->about = *it;
    g->writable = !str_is(text_of(p, first), "readonly");
    if (!g->writable) {
        const Token *word = expect(p, K_IDENTIFIER);
        TRY(word);
        if (!str_is(text_of(p, word), "buffer")) return FAIL(word->offset, "`readonly` is said of a buffer: `readonly buffer TYPE NAME : SLOT;`"), false;
    }
    const Token *what = expect(p, K_IDENTIFIER);
    TRY(what);
    int ty = type_from_name(text_of(p, what));
    if (ty >= 0) g->ty = (uint8_t)ty;
    else {
        int at = struct_named(structs, text_of(p, what));
        if (at < 0) {
            if (!in_unread(p->c, text_of(p, what))) FAIL(what->offset, "a buffer holds a type or a struct declared above it, and `%S` is neither", text_of(p, what));
            return false;
        }
        g->ty = T_STRUCT;
        g->structure = (uint32_t)at;
    }
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    g->name = text_of(p, name);
    named(p, &g->about, name);
    if (is(p, K_L_BRACKET))
        return FAIL(peek(p)->offset, "a buffer is bound to a slot of its own, and the table holds textures and samplers: put the elements of many in one buffer"), false;
    TRY(slot_after(p, &g->slot, &g->placed));
    return ending(p);
}

/* `shared uint counts[64];`, `payload uint meshlets[32];`. */
static bool group_value(P *p, Global *g) {
    const Token *keyword = advance(p);
    memset(g, 0, sizeof *g);
    g->offset = keyword->offset;
    TRY(type_name_(p, &g->ty));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    g->name = text_of(p, name);
    TRY(array_count(p, &g->count));
    return ending(p);
}

/* `compute(8, 8) { }`, `task(32) { }`, `mesh(32) triangles(64, 124) { }`:
   a group's threads, then for a mesh stage what it draws and the most
   vertices and primitives it writes. */
static bool stage_header(P *p, Stage *stage, int which) {
    TRY(expect(p, K_L_PAREN));
    for (uint32_t i = 0; i < 3; i++) stage->threads[i] = 1;
    for (uint32_t i = 0;; i++) {
        if (i == 3) return FAIL(peek(p)->offset, "a group is at most three numbers of threads across: x, y and z"), false;
        TRY(count_number(p, &stage->threads[i], "a group's threads"));
        if (!eat(p, K_COMMA)) break;
    }
    TRY(expect(p, K_R_PAREN));
    if (which != WHERE_MESH) return true;
    const Token *shape = expect(p, K_IDENTIFIER);
    TRY(shape);
    Str word = text_of(p, shape);
    if (str_is(word, "triangles")) stage->topology = TOPOLOGY_TRIANGLES;
    else if (str_is(word, "lines")) stage->topology = TOPOLOGY_LINES;
    else return FAIL(shape->offset, "a mesh stage draws `triangles` or `lines`, and the most of each it writes: `mesh(32) triangles(64, 124)`"), false;
    TRY(expect(p, K_L_PAREN));
    TRY(count_number(p, &stage->vertices, "how many vertices a mesh stage writes"));
    TRY(expect(p, K_COMMA));
    TRY(count_number(p, &stage->primitives, "how many primitives a mesh stage writes"));
    return expect(p, K_R_PAREN) != 0;
}

static bool uniform_block(P *p, Block *b, const fx_shader_about *it) {
    const Token *keyword = advance(p);
    memset(b, 0, sizeof *b);
    b->offset = keyword->offset;
    b->about = *it;
    uint32_t from = p->i;
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    b->name = text_of(p, name);
    named(p, &b->about, name);
    if (!slot_after(p, &b->slot, &b->placed) || !expect(p, K_L_BRACE)) {
        TRY(skip_to_block(p, from));
        advance(p);
        b->placed = false;
    }
    return field_list(p, keyword->offset, "uniform block", uniform_field, &b->fields, &b->nfields);
}

static bool parameters(P *p, Function *f) {
    TRY(expect(p, K_L_PAREN));
    Vec params = { 0 };
    if (!is(p, K_R_PAREN)) {
        do {
            Global *g = VEC_PUSH(p->c->scratch, &params, Global);
            TRY(g);
            memset(g, 0, sizeof *g);
            g->about = about(p);
            g->offset = peek(p)->offset;
            TRY(type_name_(p, &g->ty));
            const Token *param = expect(p, K_IDENTIFIER);
            TRY(param);
            g->name = text_of(p, param);
            named(p, &g->about, param);
        } while (eat(p, K_COMMA));
    }
    TRY(expect(p, K_R_PAREN));
    f->params = params.items;
    f->nparams = params.n;
    return true;
}

static bool function(P *p, Function *f, const fx_shader_about *it) {
    memset(f, 0, sizeof *f);
    f->offset = peek(p)->offset;
    f->about = *it;
    uint32_t from = p->i;
    TRY(type_name_(p, &f->returns));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    f->name = text_of(p, name);
    named(p, &f->about, name);
    bool whole = parameters(p, f);
    if (!whole) TRY(skip_to_block(p, from));
    TRY(own_block(p, &f->body));
    f->end = p->t[p->i - 1].offset + p->t[p->i - 1].len;
    p->past = !whole;
    return whole;
}

/* A stage's body, once: the one each kind of stage has. */
static bool stage_body(P *p, Program *out, int which, const Token *t, const fx_shader_about *it) {
    Stage stage;
    memset(&stage, 0, sizeof stage);
    stage.offset = t->offset;
    stage.present = true;
    stage.about = *it;
    named(p, &stage.about, t);
    uint32_t from = p->i;
    if (which >= WHERE_COMPUTE && !stage_header(p, &stage, which)) TRY(skip_to_block(p, from));
    TRY(own_block(p, &stage.body));
    Stage *slot = &out->stages[which];
    if (slot->present) FAIL(t->offset, "a second %s stage; there is one of each", stage_name[which]);
    else *slot = stage;
    return true;
}

/* `const float half_turn = 3.14;`: what a constant is, up to its `;`. */
static bool constant(P *p, Constant *k) {
    k->offset = advance(p)->offset;
    TRY(type_name_(p, &k->ty));
    const Token *name = expect(p, K_IDENTIFIER);
    TRY(name);
    k->name = text_of(p, name);
    TRY(expect(p, K_EQUAL));
    TRY(k->value = expression(p));
    return ending(p);
}

/* Whether a declaration may start here, as far as its first words say. */
static bool may_declare(P *p) {
    if (starts_declaration(p) || starts_named_declaration(p) || is(p, K_CONST)) return true;
    return type_ahead(p, 0) >= 0 || (is(p, K_L_BRACKET) && peek_at(p, 1)->kind == K_L_BRACKET);
}

/* After a mistake in a declaration that starts at the token `from`: to the
   next one. What is between, which a `}` too many may have left out here, is
   not said to be wrong again. */
static void skip_declaration(P *p, uint32_t from) {
    if (gave_up(p)) return;
    bool ended = false;
    while (!is(p, K_EOF)) {
        if (p->i > from && (starts_declaration(p) || ((ended || on_new_line(p)) && may_declare(p)))) break;
        if (is(p, K_L_BRACE)) skip_braces(p), ended = true;
        else ended = is(p, K_SEMICOLON) || is(p, K_R_BRACE), advance(p);
    }
    not_read(p, from);
}

/* What is read so far, a list for each kind of declaration. */
typedef struct Lists {
    Vec attributes, varyings, blocks, textures, constants, privates, functions, buffers, images, shared, payload, structs, raytrees;
} Lists;

/* One more in `list`, unless `call` cannot read it. */
#define READ_INTO(list, T, call) do { \
        T *item = VEC_PUSH(p->c->scratch, &(list), T); \
        TRY(item); \
        if (call) return true; \
        (list).n--; \
        return false; \
    } while (0)

/* What a hint cannot be said of, there being nothing in a module it would be
   read at. */
static const char *takes_no_hint(P *p, const Token *t) {
    static const struct { const char *word, *what; } none[] = {
        { "varying", "a varying" }, { "const", "a constant" }, { "private", "a private value" }, { "struct", "a struct" },
        { "shared", "a shared value" }, { "payload", "the payload" },
    };
    for (unsigned i = 0; i < sizeof none / sizeof none[0]; i++)
        if (str_is(text_of(p, t), none[i].word)) return none[i].what;
    return 0;
}

static bool one_declaration(P *p, Program *out, Lists *l, const fx_shader_about *it) {
    const Token *t = peek(p);
    switch (t->kind) {
    case K_ATTRIBUTE: READ_INTO(l->attributes, Global, global(p, item, it, -1, true));
    case K_VARYING: READ_INTO(l->varyings, Global, global(p, item, it, -1, false));
    case K_UNIFORM: READ_INTO(l->blocks, Block, uniform_block(p, item, it));
    case K_PRIVATE: READ_INTO(l->privates, Global, global(p, item, it, -1, false));
    case K_CONST: READ_INTO(l->constants, Constant, constant(p, item));
    case K_VERTEX:
    case K_FRAGMENT:
        advance(p);
        return stage_body(p, out, t->kind == K_VERTEX ? WHERE_VERTEX : WHERE_FRAGMENT, t, it);
    case K_IDENTIFIER: break;
    default: return FAIL(t->offset, "expected a declaration, found %s", token_describe[t->kind]), false;
    }
    Str word = text_of(p, t);
    int stage = new_stage(word);
    if (stage >= 0 && peek_at(p, 1)->kind == K_L_PAREN) {
        advance(p);
        return stage_body(p, out, stage, t, it);
    }
    if (str_is(word, "struct")) READ_INTO(l->structs, Struct, structure(p, item));
    if (str_is(word, "buffer") || str_is(word, "readonly")) READ_INTO(l->buffers, Global, buffer(p, item, it, &l->structs));
    if (str_is(word, "shared")) READ_INTO(l->shared, Global, group_value(p, item));
    if (str_is(word, "payload")) READ_INTO(l->payload, Global, group_value(p, item));
    int ty = type_from_name(word);
    if (ty < 0) return FAIL(t->offset, "`%S` is not a type, and nothing else may start a declaration", word), false;
    /* `texture2d atlas : 0;` against `vec4 shade(...) { }`. */
    if (peek_at(p, 2)->kind == K_L_PAREN) READ_INTO(l->functions, Function, function(p, item, it));
    if (ty_bound(ty)) READ_INTO(l->textures, Global, global(p, item, it, ty, true));
    if (ty_image(ty)) READ_INTO(l->images, Global, global(p, item, it, ty, true));
    if (ty == T_RAYTREE) READ_INTO(l->raytrees, Global, global(p, item, it, ty, true));
    if (ty == T_RAY_QUERY) return FAIL(t->offset, "a ray_query is a local: declare it in the stage or the function that follows the ray"), false;
    return FAIL(t->offset, "a value declared here has to be `const`, and anything else here has to be a function"), false;
}

bool parse(Ctx *c, const Token *tokens, uint32_t ntokens, Program *out) {
    P parser = { .c = c, .t = tokens, .n = ntokens }, *p = &parser;
    Lists lists, *l = &lists;
    memset(out, 0, sizeof *out);
    memset(l, 0, sizeof *l);
    while (!is(p, K_EOF)) {
        fx_shader_about it = about(p);
        const char *none = it.hint_count ? takes_no_hint(p, peek(p)) : 0;
        if (none) FAIL(it.hints[0].place.offset, "a hint is for who reads the module, and %s is not in one: it is said of an attribute, a uniform block, a field of one or of a struct, a texture, a buffer, an image, a raytree, a stage, a function or a parameter", none);
        uint32_t from = p->i;
        p->unclosed = p->past = false;
        if (!one_declaration(p, out, l, &it) && !p->past) skip_declaration(p, from);
    }
    out->attributes = l->attributes.items, out->nattributes = l->attributes.n;
    out->varyings = l->varyings.items, out->nvaryings = l->varyings.n;
    out->blocks = l->blocks.items, out->nblocks = l->blocks.n;
    out->textures = l->textures.items, out->ntextures = l->textures.n;
    out->constants = l->constants.items, out->nconstants = l->constants.n;
    out->privates = l->privates.items, out->nprivates = l->privates.n;
    out->functions = l->functions.items, out->nfunctions = l->functions.n;
    out->buffers = l->buffers.items, out->nbuffers = l->buffers.n;
    out->images = l->images.items, out->nimages = l->images.n;
    out->shared = l->shared.items, out->nshared = l->shared.n;
    out->payload = l->payload.items, out->npayload = l->payload.n;
    out->structs = l->structs.items, out->nstructs = l->structs.n;
    out->raytrees = l->raytrees.items, out->nraytrees = l->raytrees.n;
    return !oom(c);
}
