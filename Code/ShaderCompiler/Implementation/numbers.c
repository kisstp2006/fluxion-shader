/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Numbers as the source writes them, as Zig's parseFloat reads them. */
#include "internal.h"

/* A big unsigned number, 32 bits a limb, least first: enough for any
   literal that is not plainly too large or too small for a float. */
#define LIMBS 48
typedef struct Big { uint32_t n, d[LIMBS]; } Big;

static void big_mul_add(Big *b, uint32_t m, uint32_t add) {
    uint64_t carry = add;
    for (uint32_t i = 0; i < b->n; i++) {
        carry += (uint64_t)b->d[i] * m;
        b->d[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry && b->n < LIMBS) b->d[b->n++] = (uint32_t)carry;
}

static uint32_t big_bits(const Big *b) {
    if (!b->n) return 0;
    uint32_t top = b->d[b->n - 1], bits = 32 * (b->n - 1);
    while (top) bits++, top >>= 1;
    return bits;
}

static void big_shl(Big *b, uint32_t s) {
    uint32_t words = s / 32, bits = s % 32, n = b->n + words + 1;
    if (n > LIMBS) n = LIMBS;
    for (uint32_t i = n; i-- > 0;) {
        uint64_t hi = i >= words && i - words < b->n ? b->d[i - words] : 0;
        uint64_t lo = bits && i >= words + 1 && i - words - 1 < b->n ? b->d[i - words - 1] : 0;
        b->d[i] = (uint32_t)((hi << bits) | (lo >> (32 - bits)));
    }
    b->n = n;
    while (b->n && !b->d[b->n - 1]) b->n--;
}

static void big_shr1(Big *b) {
    for (uint32_t i = 0; i < b->n; i++) b->d[i] = b->d[i] >> 1 | (i + 1 < b->n ? b->d[i + 1] << 31 : 0);
    while (b->n && !b->d[b->n - 1]) b->n--;
}

static int big_cmp(const Big *a, const Big *b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (uint32_t i = a->n; i-- > 0;)
        if (a->d[i] != b->d[i]) return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}

static void big_sub(Big *a, const Big *b) {
    int64_t borrow = 0;
    for (uint32_t i = 0; i < a->n; i++) {
        int64_t v = (int64_t)a->d[i] - (i < b->n ? b->d[i] : 0) - borrow;
        borrow = v < 0;
        a->d[i] = (uint32_t)v;
    }
    while (a->n && !a->d[a->n - 1]) a->n--;
}

/* num / den, correctly rounded to the nearest float, ties to even; `sticky`
   says something nonzero was cut off below num. */
static float big_to_float(Big *num, Big *den, bool sticky) {
    if (!num->n) return 0.0f;
    /* A quotient of 25 bits or more: 24 for the float and one to round by. */
    int e2 = (int)big_bits(num) - (int)big_bits(den) - 26;
    if (e2 < 0) big_shl(num, (uint32_t)-e2);
    else big_shl(den, (uint32_t)e2);
    uint32_t q = 0;
    big_shl(den, 27);
    for (int bit = 27; bit >= 0; bit--) {
        if (big_cmp(num, den) >= 0) {
            big_sub(num, den);
            q |= 1u << bit;
        }
        big_shr1(den);
    }
    sticky |= num->n != 0;
    while (q >= 1u << 25) {
        sticky |= q & 1;
        q >>= 1;
        e2++;
    }
    /* q * 2^e2: drop to the float's last bit, or the subnormals'. */
    int te = e2 + 1 < -149 ? -149 : e2 + 1, drop = te - e2;
    uint32_t m = drop >= 32 ? 0 : q >> drop, round = drop > 32 ? 0 : (q >> (drop - 1)) & 1;
    sticky |= drop >= 32 ? q != 0 && drop > 32 ? 1 : (q & 0x7FFFFFFFu) != 0 : (q & ((1u << (drop - 1)) - 1)) != 0;
    if (round && (sticky || (m & 1))) m++;
    if (m == 1u << 24) m >>= 1, te++;
    uint32_t bits = m >= 1u << 23 ? (uint32_t)(te + 150) << 23 | (m & 0x7FFFFF) : m;
    if (m >= 1u << 23 && te + 150 >= 255) bits = 0x7F800000u;
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

/* A number of the source as a float, rounded as Zig's `parseFloat` rounds
   it: decimal with a fraction and an exponent, or a hex whole number. */
bool parse_f32(Str s, float *out) {
    const char *p = s.p, *end = s.p + s.n;
    if (s.n > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        Big num = { 0 }, den = { 1, { 1 } };
        uint32_t digits = 0;
        for (p += 2; p < end; p++) {
            char c = *p;
            uint32_t v = is_digit(c) ? (uint32_t)(c - '0') : (c >= 'a' && c <= 'f') ? (uint32_t)(c - 'a' + 10) : (c >= 'A' && c <= 'F') ? (uint32_t)(c - 'A' + 10) : 99;
            if (v > 15) return false;
            if (!num.n && !v) continue;
            if (++digits > 40) {
                *out = __builtin_inff();
                continue;
            }
            if (!num.n) num.n = 1, num.d[0] = 0;
            big_mul_add(&num, 16, v);
        }
        if (digits <= 40) *out = big_to_float(&num, &den, false);
        return true;
    }

    /* The significant digits, up to 200 of them, and the power of ten. */
    char d[200];
    uint32_t nd = 0;
    int exp10 = 0;
    bool sticky = false, any = false;
    for (; p < end && is_digit(*p); p++, any = true) {
        if (!nd && *p == '0') continue;
        if (nd < sizeof d) d[nd++] = *p;
        else exp10++, sticky |= *p != '0';
    }
    if (p < end && *p == '.') {
        p++;
        if (p >= end || !is_digit(*p)) return false;
        for (; p < end && is_digit(*p); p++) {
            if (!nd && *p == '0') {
                exp10--;
                continue;
            }
            if (nd < sizeof d) d[nd++] = *p, exp10--;
            else sticky |= *p != '0';
        }
    }
    if (!any) return false;
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        bool negative = p < end && *p == '-';
        if (p < end && (*p == '-' || *p == '+')) p++;
        if (p >= end || !is_digit(*p)) return false;
        int e = 0;
        for (; p < end && is_digit(*p); p++)
            if (e < 100000) e = e * 10 + (*p - '0');
        exp10 += negative ? -e : e;
    }
    if (p != end) return false;
    while (nd && d[nd - 1] == '0') nd--, exp10++;
    if (!nd) {
        *out = 0.0f;
        return true;
    }
    if ((int)nd + exp10 > 39) {
        *out = __builtin_inff();
        return true;
    }
    if ((int)nd + exp10 < -45) {
        *out = 0.0f;
        return true;
    }
    /* Seven digits and a small power of ten are exact as floats, and one
       IEEE operation on them is the rounding wanted. */
    static const float powers[] = { 1e0f, 1e1f, 1e2f, 1e3f, 1e4f, 1e5f, 1e6f, 1e7f, 1e8f, 1e9f, 1e10f };
    if (nd <= 7 && !sticky && exp10 >= -10 && exp10 <= 10) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < nd; i++) v = v * 10 + (uint32_t)(d[i] - '0');
        volatile float f = (float)v;
        *out = exp10 >= 0 ? f * powers[exp10] : f / powers[-exp10];
        return true;
    }
    Big num = { 1, { 0 } }, den = { 1, { 1 } };
    for (uint32_t i = 0; i < nd; i++) big_mul_add(&num, 10, (uint32_t)(d[i] - '0'));
    for (int i = 0; i < (exp10 < 0 ? -exp10 : exp10); i++) big_mul_add(exp10 < 0 ? &den : &num, 10, 0);
    *out = big_to_float(&num, &den, sticky);
    return true;
}

