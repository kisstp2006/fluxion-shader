/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Source into tokens. */
#include "internal.h"

static const char *const keywords[] = {
    "attribute", "varying", "uniform", "const", "private", "vertex", "fragment", "if", "else", "for",
    "while", "return", "discard", "true", "false",
};

static bool is_alpha_(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_hex(char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

uint32_t tokenize(const char *src, uint32_t len, Token *out, uint32_t cap, uint32_t *where, int *what) {
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i = 0, n = 0;
    for (;;) {
        /* Whitespace and the two kinds of comment. */
        for (;;) {
            i = (uint32_t)fx_text_skip_whitespace(s, len, i);
            if (i + 1 < len && src[i] == '/' && src[i + 1] == '/') {
                while (i < len && src[i] != '\n') i++;
                continue;
            }
            if (i + 1 < len && src[i] == '/' && src[i + 1] == '*') {
                size_t close;
                if (!fx_text_find_pos(s, len, i + 2, (const uint8_t *)"*/", 2, &close)) {
                    *where = i;
                    *what = FX_SHADER_LEX_UNTERMINATED_COMMENT;
                    return 0;
                }
                i = (uint32_t)close + 2;
                continue;
            }
            break;
        }
        uint32_t start = i;
        Token tok = { K_EOF, start, 0 }, *t = &tok;
        if (i >= len) {
            if (n < cap) out[n] = tok;
            return n + 1;
        }
        char c = src[i];
        if (is_alpha_(c)) {
            size_t end = i;
            fx_text_take_identifier(s, len, &end);
            i = (uint32_t)end;
            t->kind = K_IDENTIFIER;
            Str word = { src + start, i - start };
            for (int k = 0; k < 15; k++)
                if (keywords[k][0] == c && str_is(word, keywords[k])) {
                    t->kind = (uint32_t)(K_ATTRIBUTE + k);
                    break;
                }
        } else if (is_digit(c)) {
            t->kind = K_NUMBER;
            bool bad = false;
            if (c == '0' && i + 1 < len && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2;
                uint32_t digits = i;
                while (i < len && is_hex(src[i])) i++;
                bad = i == digits;
                if (!bad && i < len && (src[i] == 'u' || src[i] == 'U')) i++;
            } else {
                bool whole = true;
                while (i < len && is_digit(src[i])) i++;
                if (i + 1 < len && src[i] == '.' && is_digit(src[i + 1])) {
                    i++;
                    while (i < len && is_digit(src[i])) i++;
                    whole = false;
                }
                if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                    i++;
                    if (i < len && (src[i] == '+' || src[i] == '-')) i++;
                    if (i >= len || !is_digit(src[i])) bad = true;
                    while (i < len && is_digit(src[i])) i++;
                    whole = false;
                }
                if (whole && i < len && (src[i] == 'u' || src[i] == 'U')) i++;
            }
            /* `1.2.3` and `1.0abc` are named here rather than three tokens on. */
            if (bad || (i < len && (src[i] == '.' || is_alpha_(src[i])))) {
                *where = start;
                *what = FX_SHADER_LEX_MALFORMED_NUMBER;
                return 0;
            }
        } else {
            char n = i + 1 < len ? src[i + 1] : 0, n2 = i + 2 < len ? src[i + 2] : 0;
            int k, w = 1;
            switch (c) {
            case '(': k = K_L_PAREN; break;
            case ')': k = K_R_PAREN; break;
            case '{': k = K_L_BRACE; break;
            case '}': k = K_R_BRACE; break;
            case '[': k = K_L_BRACKET; break;
            case ']': k = K_R_BRACKET; break;
            case ',': k = K_COMMA; break;
            case ';': k = K_SEMICOLON; break;
            case ':': k = K_COLON; break;
            case '.': k = K_DOT; break;
            case '?': k = K_QUESTION; break;
            case '%': k = K_PERCENT; break;
            case '~': k = K_TILDE; break;
            case '^': k = n == '=' ? (w = 2, K_CARET_EQUAL) : K_CARET; break;
            case '+': k = n == '=' ? (w = 2, K_PLUS_EQUAL) : K_PLUS; break;
            case '-': k = n == '=' ? (w = 2, K_MINUS_EQUAL) : K_MINUS; break;
            case '*': k = n == '=' ? (w = 2, K_STAR_EQUAL) : K_STAR; break;
            case '/': k = n == '=' ? (w = 2, K_SLASH_EQUAL) : K_SLASH; break;
            case '=': k = n == '=' ? (w = 2, K_EQUAL_EQUAL) : K_EQUAL; break;
            case '!': k = n == '=' ? (w = 2, K_BANG_EQUAL) : K_BANG; break;
            case '<':
            case '>': {
                bool lt = c == '<';
                if (n == c) k = n2 == '=' ? (w = 3, lt ? K_LESS_LESS_EQUAL : K_GREATER_GREATER_EQUAL) : (w = 2, lt ? K_LESS_LESS : K_GREATER_GREATER);
                else k = n == '=' ? (w = 2, lt ? K_LESS_EQUAL : K_GREATER_EQUAL) : (lt ? K_LESS : K_GREATER);
                break;
            }
            case '&': k = n == '&' ? (w = 2, K_AND_AND) : n == '=' ? (w = 2, K_AMP_EQUAL) : K_AMP; break;
            case '|': k = n == '|' ? (w = 2, K_OR_OR) : n == '=' ? (w = 2, K_PIPE_EQUAL) : K_PIPE; break;
            default:
                *where = start;
                *what = FX_SHADER_LEX_UNEXPECTED_BYTE;
                return 0;
            }
            t->kind = (uint32_t)k;
            i += (uint32_t)w;
        }
        t->len = i - start;
        if (n < cap) out[n] = tok;
        n++;
    }
}

