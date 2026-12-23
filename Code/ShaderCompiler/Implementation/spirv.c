/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The tree, written out as SPIR-V for Vulkan: one module per stage.
   Capability Shader, Logical addressing, GLSL450 memory; varyings at
   Location = position in the declaration list; uniform blocks and textures
   in a descriptor set each, binding = slot; std140 offsets from `check`.
   Types and constants are interned, so each is written once and before its
   use; only what the stage reaches is written. A shader of the vertex and
   fragment stages alone, with nothing newer, is SPIR-V 1.0; one with a
   compute, task or mesh stage, a buffer, an image, shared memory, an
   atomic, a barrier, a wave, a table or a ray is SPIR-V 1.5, whose entry
   point lists every global it uses. */
#include "internal.h"

enum {
    OP_EXT_INST_IMPORT = 11, OP_EXT_INST = 12, OP_MEMORY_MODEL = 14, OP_ENTRY_POINT = 15, OP_EXECUTION_MODE = 16,
    OP_CAPABILITY = 17, OP_NAME = 5, OP_MEMBER_NAME = 6,
    OP_TYPE_VOID = 19, OP_TYPE_BOOL, OP_TYPE_INT, OP_TYPE_FLOAT, OP_TYPE_VECTOR, OP_TYPE_MATRIX, OP_TYPE_IMAGE,
    OP_TYPE_SAMPLER, OP_TYPE_SAMPLED_IMAGE, OP_TYPE_ARRAY = 28, OP_TYPE_STRUCT = 30, OP_TYPE_POINTER = 32, OP_TYPE_FUNCTION = 33,
    OP_CONSTANT_TRUE = 41, OP_CONSTANT_FALSE, OP_CONSTANT, OP_CONSTANT_COMPOSITE,
    OP_FUNCTION = 54, OP_FUNCTION_PARAMETER, OP_FUNCTION_END, OP_FUNCTION_CALL,
    OP_VARIABLE = 59, OP_LOAD = 61, OP_STORE = 62, OP_ACCESS_CHAIN = 65, OP_DECORATE = 71, OP_MEMBER_DECORATE = 72,
    OP_VECTOR_SHUFFLE = 79, OP_COMPOSITE_CONSTRUCT, OP_COMPOSITE_EXTRACT, OP_COMPOSITE_INSERT,
    OP_SAMPLED_IMAGE = 86, OP_SAMPLE_IMPLICIT = 87, OP_SAMPLE_EXPLICIT = 88, OP_SAMPLE_DREF_EXPLICIT = 90, OP_IMAGE_FETCH = 95, OP_IMAGE = 100,
    OP_IMAGE_QUERY_SIZE_LOD = 103, OP_CONVERT_F_TO_U = 109, OP_CONVERT_F_TO_S, OP_CONVERT_S_TO_F, OP_CONVERT_U_TO_F,
    OP_BITCAST = 124, OP_F_SUB = 131, OP_F_MUL = 133, OP_F_DIV = 136,
    OP_VECTOR_TIMES_SCALAR = 142, OP_MATRIX_TIMES_SCALAR, OP_VECTOR_TIMES_MATRIX, OP_MATRIX_TIMES_VECTOR, OP_MATRIX_TIMES_MATRIX,
    OP_DOT = 148, OP_SELECT = 169, OP_I_NOT_EQUAL = 171, OP_F_UNORD_NOT_EQUAL = 183, OP_DPDX = 207, OP_DPDY = 208,
    OP_LOOP_MERGE = 246, OP_SELECTION_MERGE, OP_LABEL, OP_BRANCH, OP_BRANCH_CONDITIONAL, OP_KILL = 252,
    OP_RETURN = 253, OP_RETURN_VALUE, OP_UNREACHABLE,
};
enum {
    OP_EXTENSION = 10, OP_TYPE_RUNTIME_ARRAY = 29, OP_IMAGE_TEXEL_POINTER = 60, OP_ARRAY_LENGTH = 68, OP_IMAGE_READ = 98,
    OP_IMAGE_WRITE = 99, OP_IMAGE_QUERY_SIZE = 104, OP_CONTROL_BARRIER = 224, OP_ATOMIC_COMPARE_EXCHANGE = 230,
    OP_GROUP_ELECT = 333, OP_GROUP_ALL = 334, OP_GROUP_ANY = 335, OP_GROUP_BROADCAST_FIRST = 338, OP_GROUP_BALLOT = 339,
    OP_GROUP_BALLOT_BIT_COUNT = 342, OP_GROUP_SHUFFLE = 345, OP_EMIT_MESH_TASKS = 5294, OP_SET_MESH_OUTPUTS = 5295,
    OP_I_EQUAL = 170, OP_TYPE_RAY_QUERY = 4472, OP_RAY_QUERY_INITIALIZE = 4473, OP_RAY_QUERY_CONFIRM_INTERSECTION = 4476,
    OP_RAY_QUERY_PROCEED = 4477, OP_RAY_QUERY_INTERSECTION_TYPE = 4479, OP_TYPE_ACCELERATION_STRUCTURE = 5341,
};
enum { SC_UNIFORM_CONSTANT = 0, SC_INPUT = 1, SC_UNIFORM = 2, SC_OUTPUT = 3, SC_WORKGROUP = 4, SC_PRIVATE = 6, SC_FUNCTION = 7, SC_IMAGE = 11, SC_STORAGE_BUFFER = 12, SC_TASK_PAYLOAD = 5402 };
enum { D_BLOCK = 2, D_COL_MAJOR = 5, D_ARRAY_STRIDE = 6, D_MATRIX_STRIDE = 7, D_BUILT_IN = 11, D_FLAT = 14, D_NON_WRITABLE = 24, D_LOCATION = 30, D_BINDING = 33, D_DESCRIPTOR_SET = 34, D_OFFSET = 35, D_PER_PRIMITIVE = 5271, D_NON_UNIFORM = 5300 };
enum {
    BI_POSITION = 0, BI_FRAG_COORD = 15, BI_FRONT_FACING = 17, BI_FRAG_DEPTH = 22, BI_WORKGROUP_ID = 26, BI_LOCAL_INVOCATION_ID = 27,
    BI_GLOBAL_INVOCATION_ID = 28, BI_LOCAL_INVOCATION_INDEX = 29, BI_SUBGROUP_SIZE = 36, BI_SUBGROUP_LOCAL_ID = 41,
    BI_VERTEX_INDEX = 42, BI_INSTANCE_INDEX = 43, BI_LINE_INDICES = 5295, BI_TRIANGLE_INDICES = 5296, BI_CULL_PRIMITIVE = 5299
};
enum { STD_FLOOR = 8 };
enum { VERSION_1_0 = 0x00010000u, VERSION_1_5 = 0x00010500u };
enum { MODE_ORIGIN_UPPER_LEFT = 7, MODE_DEPTH_REPLACING = 12, MODE_LOCAL_SIZE = 17, MODE_OUTPUT_VERTICES = 26, MODE_OUTPUT_LINES = 5269, MODE_OUTPUT_PRIMITIVES = 5270, MODE_OUTPUT_TRIANGLES = 5298 };
enum { SCOPE_DEVICE = 1, SCOPE_WORKGROUP = 2, SCOPE_SUBGROUP = 3 };
enum { GROUP_REDUCE = 0, GROUP_EXCLUSIVE_SCAN = 2 };
/* What each stage is to OpEntryPoint, by WHERE_*. */
static const uint32_t execution_model[STAGE_COUNT] = { 0, 4, 5, 5364, 5365 };

/* The capabilities after Shader, in the order they are written. */
enum {
    CAP_IMAGE_QUERY, CAP_EXTENDED_FORMATS, CAP_MESH, CAP_GROUP, CAP_VOTE, CAP_ARITHMETIC, CAP_BALLOT, CAP_SHUFFLE,
    CAP_RUNTIME_ARRAY, CAP_NON_UNIFORM, CAP_SAMPLED_NON_UNIFORM, CAP_STORAGE_NON_UNIFORM, CAP_RAY_QUERY, CAP_COUNT
};
static const uint16_t capability_number[CAP_COUNT] = { 50, 49, 5283, 61, 62, 63, 64, 65, 5302, 5301, 5307, 5308, 4472 };

/* An atomic's instruction, for an int and for a uint, from B_ATOMIC_ADD on. */
static const uint16_t atomic_ops[][2] = {
    { 234, 234 }, { 236, 237 }, { 238, 239 }, { 240, 240 }, { 241, 241 }, { 242, 242 }, { 229, 229 }, { 230, 230 },
};
/* A wave's arithmetic, for an int, a uint and a float, from B_WAVE_SUM on. */
static const uint16_t wave_ops[][3] = {
    { 349, 349, 350 }, { 351, 351, 352 }, { 353, 354, 355 }, { 356, 357, 358 }, { 359, 359, 0 }, { 360, 360, 0 },
    { 361, 361, 0 }, { 349, 349, 350 }, { 351, 351, 352 },
};
/* A barrier's memory scope and its semantics, from B_GROUP_BARRIER on:
   AcquireRelease (8) of WorkgroupMemory (0x100), or of UniformMemory and
   ImageMemory (0x40 | 0x800), or of all three. */
static const uint32_t barrier_scope[3] = { SCOPE_WORKGROUP, SCOPE_DEVICE, SCOPE_DEVICE };
static const uint32_t barrier_semantics[3] = { 0x108, 0x848, 0x948 };
/* What a ray query is read by, for its candidate and for the hit it kept
   alike, from B_RAY_DISTANCE and from B_CANDIDATE_DISTANCE on: the distance,
   the instance's custom index, the geometry, the triangle, the barycentrics
   and the front face. */
static const uint16_t ray_ops[] = { 6018, 6019, 6022, 6023, 6024, 6025 };
/* Which of the two is asked about, and the kind of a hit kept that is a triangle. */
enum { INTERSECTION_CANDIDATE = 0, INTERSECTION_COMMITTED = 1 };
enum { COMMITTED_TRIANGLE = 1 };
/* The inputs a group's thread is told, in BIND_GLOBAL_ID's order, then a
   wave's lane count and lane. */
enum { GROUP_INPUTS = 6 };
static const uint16_t group_builtin[GROUP_INPUTS] = {
    BI_GLOBAL_INVOCATION_ID, BI_WORKGROUP_ID, BI_LOCAL_INVOCATION_ID, BI_LOCAL_INVOCATION_INDEX, BI_SUBGROUP_SIZE, BI_SUBGROUP_LOCAL_ID
};

/* The instruction an operator is, by the kind of number it works on:
   int, uint, float, bool. 0 is a combination the language does not have. */
static const uint16_t binary_ops[18][4] = {
    { 128, 128, 129, 0 }, { 130, 130, 131, 0 }, { 132, 132, 133, 0 }, { 135, 134, 136, 0 }, { 138, 137, 0, 0 },
    { 177, 176, 184, 0 }, { 179, 178, 188, 0 }, { 173, 172, 186, 0 }, { 175, 174, 190, 0 },
    /* `!=` is true for a NaN and `==` false: ordered one, unordered the other. */
    { 170, 170, 180, 164 }, { 171, 171, 183, 165 }, { 0, 0, 0, 167 }, { 0, 0, 0, 166 },
    { 199, 199, 0, 0 }, { 197, 197, 0, 0 }, { 198, 198, 0, 0 }, { 196, 196, 0, 0 }, { 195, 194, 0, 0 },
};
static const uint16_t unary_ops[3][4] = { { 126, 126, 127, 0 }, { 0, 0, 0, 168 }, { 200, 200, 0, 0 } };

static unsigned kind_of(int ty) {
    int s = ty_base(ty);
    return s == T_INT ? 0 : s == T_UINT ? 1 : s == T_BOOL ? 3 : 2;
}

enum { KNOWN_NONE, KNOWN_FLOAT, KNOWN_INT, KNOWN_UINT };
typedef struct Value {
    uint32_t id;
    uint8_t ty, known;
    union { float f; int32_t i; uint32_t u; } v;
} Value;

typedef struct Local { Str name; uint32_t variable, depth; uint8_t ty; } Local;
typedef struct Slot { uint32_t hash, key, id; } Slot; /* key: where in the pool, + 1 */

struct Spirv {
    Arena *a;
    const Program *p;
    int stage;
    SpirvSets sets;
    bool names, modern;
    uint32_t caps; /* a bit per CAP_* */
    const char *reason;
    uint32_t next_id, std450;
    Vec entry_points, execution_modes, debug, annotations, globals, functions, head;
    Vec pool;
    Slot *table;
    uint32_t mask, count;
    uint32_t type_ids[T_COUNT];
    uint32_t *attribute_vars, *varying_vars, *block_vars, *texture_vars, *function_ids, *private_vars;
    uint8_t *function_state;
    bool *constant_active, *constant_seen;
    uint32_t position_var, target_var, target1_var, vertex_index_var, instance_index_var, frag_coord_var, front_facing_var, frag_depth_var;
    uint32_t *buffer_vars, *buffer_elements, *image_vars, *shared_vars, *raytree_vars;
    uint32_t payload_var, indices_var, cull_var, group_vars[GROUP_INPUTS];
    Vec interface, function_order, vars, code, locals;
    uint32_t depth;
    bool terminated;
};
typedef struct Spirv X;

static void unsupported(X *x, const char *reason) {
    if (!x->reason) x->reason = reason;
}

static void needs(X *x, int capability) { x->caps |= 1u << capability; }

/* ------------------------------------------------------------------ words */

static void put_words(X *x, Vec *v, const uint32_t *w, uint32_t n) {
    if (v->cap - v->n < n && !vec_grow(x->a, v, 4, v->n + n)) return;
    if (n) memcpy((uint32_t *)v->items + v->n, w, n * 4);
    v->n += n;
}
static void put_word(X *x, Vec *v, uint32_t w) {
    uint32_t *at = VEC_PUSH(x->a, v, uint32_t);
    if (at) *at = w;
}

static uint32_t new_id(X *x) { return x->next_id++; }

static void emit(X *x, Vec *sec, uint32_t opcode, const uint32_t *ops, uint32_t n) {
    put_word(x, sec, (n + 1) << 16 | opcode);
    put_words(x, sec, ops, n);
}
static uint32_t emit_result(X *x, Vec *sec, uint32_t opcode, uint32_t type, const uint32_t *ops, uint32_t n) {
    uint32_t id = new_id(x), head[3] = { (n + 3) << 16 | opcode, type, id };
    put_words(x, sec, head, 3);
    put_words(x, sec, ops, n);
    return id;
}
#define N(...) (uint32_t[]){ __VA_ARGS__ }, (uint32_t)(sizeof((uint32_t[]){ __VA_ARGS__ }) / 4)
#define EMIT(sec, opcode, ...) emit(x, (sec), (opcode), N(__VA_ARGS__))
#define RESULT(sec, opcode, type, ...) emit_result(x, (sec), (opcode), (type), N(__VA_ARGS__))

/* The words that spell `text`: its bytes, a terminator, zeros to a word. */
static void put_string(X *x, Vec *v, const char *text, uint32_t len) {
    for (uint32_t i = 0; i < len / 4 + 1; i++) {
        uint32_t word = 0;
        for (uint32_t b = 0; b < 4; b++)
            if (i * 4 + b < len) word |= (uint32_t)(uint8_t)text[i * 4 + b] << (b * 8);
        put_word(x, v, word);
    }
}

static void name_of(X *x, uint32_t id, Str text) {
    put_word(x, &x->debug, (2 + text.n / 4 + 1) << 16 | OP_NAME);
    put_word(x, &x->debug, id);
    put_string(x, &x->debug, text.p, text.n);
}
static Str S(const char *z) {
    uint32_t n = 0;
    while (z[n]) n++;
    return (Str){ z, n };
}

static void decorate(X *x, uint32_t target, uint32_t decoration, const uint32_t *args, uint32_t n) {
    put_word(x, &x->annotations, (n + 3) << 16 | OP_DECORATE);
    put_word(x, &x->annotations, target);
    put_word(x, &x->annotations, decoration);
    put_words(x, &x->annotations, args, n);
}
#define DECORATE(target, decoration, ...) decorate(x, (target), (decoration), N(__VA_ARGS__))
#define DECORATE0(target, decoration) decorate(x, (target), (decoration), 0, 0)

static void decorate_member(X *x, uint32_t s, uint32_t member, uint32_t decoration, uint32_t arg, bool has_arg) {
    uint32_t w[5] = { (has_arg ? 5u : 4u) << 16 | OP_MEMBER_DECORATE, s, member, decoration, arg };
    put_words(x, &x->annotations, w, has_arg ? 5 : 4);
}

/* The id of this type or constant, written the first time it is asked for;
   *made says whether it was. The key is looked up where it is, and copied
   into the pool only when it is new. */
static uint32_t intern_made(X *x, uint32_t opcode, const uint32_t *ops, uint32_t n, bool *made) {
    uint32_t h = opcode * 0x9E3779B1u ^ n;
    for (uint32_t i = 0; i < n; i++) h = (h ^ ops[i]) * 0x01000193u + (h >> 15);
    *made = false;
    uint32_t i = h & x->mask;
    for (;; i = (i + 1) & x->mask) {
        Slot *s = &x->table[i];
        if (!s->key) break;
        if (s->hash != h) continue;
        const uint32_t *k = (const uint32_t *)x->pool.items + s->key - 1;
        if (k[0] == n && k[1] == opcode && memcmp(k + 2, ops, n * 4) == 0) return s->id;
    }
    uint32_t id = new_id(x);
    *made = true;
    uint32_t key = x->pool.n + 1;
    put_word(x, &x->pool, n);
    put_word(x, &x->pool, opcode);
    put_words(x, &x->pool, ops, n);
    if (x->a->failed) return id;
    x->table[i] = (Slot){ h, key, id };
    if (++x->count * 5 > (x->mask + 1) * 4) {
        /* Twice the room, every key where it now belongs. */
        uint32_t size = (x->mask + 1) * 2;
        Slot *grown = arena_alloc(x->a, size * sizeof(Slot));
        if (!grown) return id;
        memset(grown, 0, size * sizeof(Slot));
        for (uint32_t j = 0; j <= x->mask; j++) {
            Slot s = x->table[j];
            if (!s.key) continue;
            uint32_t k = s.hash & (size - 1);
            while (grown[k].key) k = (k + 1) & (size - 1);
            grown[k] = s;
        }
        x->table = grown;
        x->mask = size - 1;
    }
    /* A constant's type comes before its id; anything else's after. */
    uint32_t head = opcode >= OP_CONSTANT_TRUE && opcode <= OP_CONSTANT_COMPOSITE ? 1 : 0;
    put_word(x, &x->globals, (n + 2) << 16 | opcode);
    put_words(x, &x->globals, ops, head);
    put_word(x, &x->globals, id);
    put_words(x, &x->globals, ops + head, n - head);
    return id;
}
static uint32_t intern(X *x, uint32_t opcode, const uint32_t *ops, uint32_t n) {
    bool made;
    return intern_made(x, opcode, ops, n, &made);
}
#define INTERN(opcode, ...) intern(x, (opcode), N(__VA_ARGS__))

static uint32_t std450(X *x) {
    if (!x->std450) x->std450 = new_id(x);
    return x->std450;
}

/* ------------------------------------------------------- types, constants */

static uint32_t type_id(X *x, int ty);

static uint32_t image_type(X *x, int ty) {
    uint32_t f = type_id(x, T_FLOAT);
    return INTERN(OP_TYPE_IMAGE, f, ty == T_TEXTURE3D ? 2u : ty == T_TEXTURE_CUBE ? 3u : 1u, ty == T_TEXTURE2D_SHADOW, ty == T_TEXTURE2D_ARRAY, 0, 1, 0);
}

static uint32_t type_id(X *x, int ty) {
    /* No type: a value from an operand that already failed, thrown away. */
    if (ty < 0) return 0;
    uint32_t *slot = &x->type_ids[ty], id, inner;
    if (*slot) return *slot;
    switch (ty) {
    case T_VOID: id = intern(x, OP_TYPE_VOID, 0, 0); break;
    case T_BOOL: id = intern(x, OP_TYPE_BOOL, 0, 0); break;
    case T_INT: id = INTERN(OP_TYPE_INT, 32, 1); break;
    case T_UINT: id = INTERN(OP_TYPE_INT, 32, 0); break;
    case T_FLOAT: id = INTERN(OP_TYPE_FLOAT, 32); break;
    case T_SAMPLER: id = intern(x, OP_TYPE_SAMPLER, 0, 0); break;
    case T_RAYTREE:
    case T_RAY_QUERY:
        needs(x, CAP_RAY_QUERY);
        id = intern(x, ty == T_RAYTREE ? OP_TYPE_ACCELERATION_STRUCTURE : OP_TYPE_RAY_QUERY, 0, 0);
        break;
    default:
        if (ty_matrix(ty)) {
            inner = type_id(x, ty_vector_of(T_FLOAT, ty_dimension(ty)));
            id = INTERN(OP_TYPE_MATRIX, inner, ty_dimension(ty));
        } else if (ty_texture(ty)) {
            inner = image_type(x, ty);
            id = INTERN(OP_TYPE_SAMPLED_IMAGE, inner);
        } else {
            inner = type_id(x, ty_base(ty));
            id = INTERN(OP_TYPE_VECTOR, inner, ty_components(ty));
        }
    }
    return *slot = id;
}

static uint32_t pointer_to(X *x, uint32_t class, uint32_t ty) { return INTERN(OP_TYPE_POINTER, class, ty); }

static Value const_float(X *x, float f) {
    uint32_t t = type_id(x, T_FLOAT), bits;
    memcpy(&bits, &f, 4);
    Value v = { INTERN(OP_CONSTANT, t, bits), T_FLOAT, KNOWN_FLOAT, { 0 } };
    v.v.f = f;
    return v;
}
static Value const_int(X *x, int32_t i) {
    uint32_t t = type_id(x, T_INT);
    Value v = { INTERN(OP_CONSTANT, t, (uint32_t)i), T_INT, KNOWN_INT, { 0 } };
    v.v.i = i;
    return v;
}
static Value const_uint(X *x, uint32_t u) {
    uint32_t t = type_id(x, T_UINT);
    Value v = { INTERN(OP_CONSTANT, t, u), T_UINT, KNOWN_UINT, { 0 } };
    v.v.u = u;
    return v;
}
static Value const_bool(X *x, bool b) {
    uint32_t t = type_id(x, T_BOOL);
    return (Value){ INTERN(b ? OP_CONSTANT_TRUE : OP_CONSTANT_FALSE, t), T_BOOL, KNOWN_NONE, { 0 } };
}

/* A field's type: its own, or an array of it, decorated the first time. */
static uint32_t field_type(X *x, const Field *f) {
    uint32_t each = type_id(x, f->ty);
    if (!f->count) return each;
    Value length = const_int(x, (int32_t)f->count);
    bool made;
    uint32_t array = intern_made(x, OP_TYPE_ARRAY, N(each, length.id), &made);
    if (made) DECORATE(array, D_ARRAY_STRIDE, align_up(ty_size_in_block(f->ty), 16));
    return array;
}

/* ------------------------------------------------------------- variables */

/* From SPIR-V 1.4 the entry point lists every global, not only its inputs
   and outputs; a module that is 1.5 lists each as it is made. */
static uint32_t global_variable(X *x, uint32_t class, uint32_t ty) {
    uint32_t pointer = pointer_to(x, class, ty);
    uint32_t v = RESULT(&x->globals, OP_VARIABLE, pointer, class);
    if (x->modern) put_word(x, &x->interface, v);
    return v;
}

static uint32_t interface_variable(X *x, uint32_t class, int ty) {
    uint32_t t = type_id(x, ty), v = global_variable(x, class, t);
    if (!x->modern) put_word(x, &x->interface, v);
    return v;
}

/* An array that is a type of its own, never another's: an array in shared
   memory, the payload or an output has no stride, and a uniform's has. */
static uint32_t fresh_array(X *x, uint32_t element, uint32_t length) {
    Value count = const_uint(x, length);
    uint32_t id = new_id(x);
    EMIT(&x->globals, OP_TYPE_ARRAY, id, element, count.id);
    return id;
}

static uint32_t fresh_struct(X *x, const uint32_t *members, uint32_t n) {
    uint32_t id = new_id(x);
    put_word(x, &x->globals, (n + 2) << 16 | OP_TYPE_STRUCT);
    put_word(x, &x->globals, id);
    put_words(x, &x->globals, members, n);
    return id;
}

static void member_name(X *x, uint32_t id, uint32_t member, Str name) {
    put_word(x, &x->debug, (3 + name.n / 4 + 1) << 16 | OP_MEMBER_NAME);
    put_word(x, &x->debug, id);
    put_word(x, &x->debug, member);
    put_string(x, &x->debug, name.p, name.n);
}

static void bind_at(X *x, uint32_t variable, uint32_t set, uint32_t binding) {
    DECORATE(variable, D_DESCRIPTOR_SET, set);
    DECORATE(variable, D_BINDING, binding);
}

/* A buffer's matrix member: its columns at std430's stride, a mat2's 8
   bytes apart and a mat3's and a mat4's 16. */
static void matrix_layout(X *x, uint32_t id, uint32_t member, int ty) {
    if (!ty_matrix(ty)) return;
    decorate_member(x, id, member, D_COL_MAJOR, 0, false);
    decorate_member(x, id, member, D_MATRIX_STRIDE, ty_align_in_buffer(ty), true);
}

/* The type a buffer keeps a value as: a bool as a uint, a word that is 0 or
   not, since SPIR-V gives a bool no size. */
static uint32_t stored_type(X *x, int ty) { return type_id(x, ty == T_BOOL ? T_UINT : ty); }

static uint32_t storage_image_type(X *x, const Global *image) {
    const Format *f = &formats[image->format];
    if (f->extended) needs(x, CAP_EXTENDED_FORMATS);
    uint32_t sampled = type_id(x, ty_base(f->value));
    return INTERN(OP_TYPE_IMAGE, sampled, image->ty == T_IMAGE3D ? 2u : 1u, 0, image->ty == T_IMAGE2D_ARRAY, 0, 2, f->spirv);
}

/* A buffer: a Block of one runtime array of its elements, at the stride
   `check` laid them out at, in the storage set at its slot - readonly or
   writable, as the rhi binds every buffer as storage. */
static void declare_buffer(X *x, uint32_t index) {
    const Program *p = x->p;
    const Global *b = &p->buffers[index];
    uint32_t element, stride;
    if (b->ty == T_STRUCT) {
        const Struct *st = &p->structs[b->structure];
        uint32_t *members = arena_alloc(x->a, (st->nfields + 1) * 4);
        if (!members) return;
        for (uint32_t i = 0; i < st->nfields; i++) members[i] = stored_type(x, st->fields[i].ty);
        element = fresh_struct(x, members, st->nfields);
        for (uint32_t i = 0; i < st->nfields; i++) {
            decorate_member(x, element, i, D_OFFSET, st->fields[i].byte_offset, true);
            matrix_layout(x, element, i, st->fields[i].ty);
            if (x->names) member_name(x, element, i, st->fields[i].name);
        }
        if (x->names) name_of(x, element, st->name);
        stride = st->size;
    } else {
        element = stored_type(x, b->ty);
        stride = buffer_stride(p, b);
    }
    uint32_t runtime = new_id(x);
    EMIT(&x->globals, OP_TYPE_RUNTIME_ARRAY, runtime, element);
    DECORATE(runtime, D_ARRAY_STRIDE, stride);
    uint32_t block = fresh_struct(x, &runtime, 1);
    DECORATE0(block, D_BLOCK);
    decorate_member(x, block, 0, D_OFFSET, 0, true);
    if (!b->writable) decorate_member(x, block, 0, D_NON_WRITABLE, 0, false);
    if (b->ty != T_STRUCT) matrix_layout(x, block, 0, b->ty);
    uint32_t v = global_variable(x, SC_STORAGE_BUFFER, block);
    bind_at(x, v, x->sets.storage, b->slot);
    if (x->names) name_of(x, v, b->name);
    x->buffer_vars[index] = v;
    x->buffer_elements[index] = element;
}

/* The payload a task stage hands its mesh stage: a struct of what the source
   declared, in its order. */
static void declare_payload(X *x) {
    const Program *p = x->p;
    uint32_t *members = arena_alloc(x->a, (p->npayload + 1) * 4);
    if (!members) return;
    for (uint32_t i = 0; i < p->npayload; i++) {
        uint32_t each = type_id(x, p->payload[i].ty);
        members[i] = p->payload[i].count ? fresh_array(x, each, p->payload[i].count) : each;
    }
    uint32_t type = fresh_struct(x, members, p->npayload);
    x->payload_var = global_variable(x, SC_TASK_PAYLOAD, type);
    if (x->names) {
        name_of(x, type, S("FluxionPayload"));
        name_of(x, x->payload_var, S("fluxion_payload"));
        for (uint32_t i = 0; i < p->npayload; i++) member_name(x, type, i, p->payload[i].name);
    }
}

/* A mesh stage's outputs: arrays of a vertex's and of a primitive's. */
static uint32_t output_array(X *x, int ty, uint32_t length, Str name) {
    uint32_t array = fresh_array(x, type_id(x, ty), length), v = global_variable(x, SC_OUTPUT, array);
    if (x->names) name_of(x, v, name);
    return v;
}

static void declare_mesh_outputs(X *x) {
    const Program *p = x->p;
    const Stage *st = &p->stages[WHERE_MESH];
    for (uint32_t i = 0; i < p->nvaryings; i++) {
        uint32_t v = x->varying_vars[i] = output_array(x, p->varyings[i].ty, st->vertices, p->varyings[i].name);
        DECORATE(v, D_LOCATION, i);
        if (p->varyings[i].ty == T_INT) DECORATE0(v, D_FLAT);
    }
    x->position_var = output_array(x, T_VEC4, st->vertices, S("fluxion_position"));
    DECORATE(x->position_var, D_BUILT_IN, BI_POSITION);
    bool lines = st->topology == TOPOLOGY_LINES;
    x->indices_var = output_array(x, lines ? T_UVEC2 : T_UVEC3, st->primitives, S("fluxion_indices"));
    DECORATE(x->indices_var, D_BUILT_IN, lines ? BI_LINE_INDICES : BI_TRIANGLE_INDICES);
}

static uint32_t cull_variable(X *x) {
    if (x->cull_var) return x->cull_var;
    x->cull_var = output_array(x, T_BOOL, x->p->stages[WHERE_MESH].primitives, S("fluxion_cull_primitive"));
    DECORATE(x->cull_var, D_BUILT_IN, BI_CULL_PRIMITIVE);
    DECORATE0(x->cull_var, D_PER_PRIMITIVE);
    return x->cull_var;
}

/* What a group's thread is told: `which` is 0 to 3 for BIND_GLOBAL_ID on,
   and 4 and 5 for a wave's lane count and lane. */
static uint32_t group_input(X *x, uint32_t which) {
    uint32_t *slot = &x->group_vars[which];
    if (*slot) return *slot;
    static const char *const label[GROUP_INPUTS] = {
        "fluxion_global_id", "fluxion_group_id", "fluxion_local_id", "fluxion_local_index", "fluxion_lane_count", "fluxion_lane_index"
    };
    *slot = global_variable(x, SC_INPUT, type_id(x, which == 0 || which == 1 || which == 2 ? T_UVEC3 : T_UINT));
    DECORATE(*slot, D_BUILT_IN, group_builtin[which]);
    /* A fragment stage's whole-number inputs are not interpolated. */
    if (x->stage == WHERE_FRAGMENT) DECORATE0(*slot, D_FLAT);
    if (x->names) name_of(x, *slot, S(label[which]));
    return *slot;
}

static uint32_t private_variable(X *x, uint32_t index) {
    uint32_t *slot = &x->private_vars[index];
    if (!*slot) {
        uint32_t t = type_id(x, x->p->privates[index].ty);
        *slot = global_variable(x, SC_PRIVATE, t);
    }
    return *slot;
}

/* A raytree, declared the first time a ray is begun in it: a stage that
   follows none asks for no ray query. */
static uint32_t raytree_variable(X *x, uint32_t index) {
    uint32_t *slot = &x->raytree_vars[index];
    if (*slot) return *slot;
    const Global *raytree = &x->p->raytrees[index];
    *slot = global_variable(x, SC_UNIFORM_CONSTANT, type_id(x, T_RAYTREE));
    bind_at(x, *slot, x->sets.storage, RAYTREE_BINDING_BASE + raytree->slot);
    if (x->names) name_of(x, *slot, raytree->name);
    return *slot;
}

/* One of the fragment stage's own, declared the first time it is reached. */
static uint32_t fragment_builtin(X *x, uint32_t which) {
    uint32_t *slot = which == BI_FRAG_COORD ? &x->frag_coord_var : which == BI_FRONT_FACING ? &x->front_facing_var : &x->frag_depth_var;
    if (*slot) return *slot;
    *slot = which == BI_FRAG_COORD ? interface_variable(x, SC_INPUT, T_VEC4)
          : which == BI_FRONT_FACING ? interface_variable(x, SC_INPUT, T_BOOL) : interface_variable(x, SC_OUTPUT, T_FLOAT);
    DECORATE(*slot, D_BUILT_IN, which);
    if (x->names) name_of(x, *slot, S(which == BI_FRAG_COORD ? "fluxion_frag_coord" : which == BI_FRONT_FACING ? "fluxion_front_facing" : "fluxion_frag_depth"));
    return *slot;
}

static uint32_t builtin_input(X *x, uint32_t which) {
    uint32_t *slot = which == BI_VERTEX_INDEX ? &x->vertex_index_var : &x->instance_index_var;
    if (*slot) return *slot;
    *slot = interface_variable(x, SC_INPUT, T_INT);
    DECORATE(*slot, D_BUILT_IN, which);
    if (x->names) name_of(x, *slot, S(which == BI_VERTEX_INDEX ? "fluxion_vertex_index" : "fluxion_instance_index"));
    return *slot;
}

static void declare_interface(X *x) {
    const Program *p = x->p;
    if (x->stage == WHERE_MESH) declare_mesh_outputs(x);
    if (x->stage != WHERE_VERTEX && x->stage != WHERE_FRAGMENT) return;
    if (x->stage == WHERE_VERTEX)
        for (uint32_t i = 0; i < p->nattributes; i++) {
            uint32_t v = x->attribute_vars[i] = interface_variable(x, SC_INPUT, p->attributes[i].ty);
            DECORATE(v, D_LOCATION, p->attributes[i].slot);
            if (x->names) name_of(x, v, p->attributes[i].name);
        }
    for (uint32_t i = 0; i < p->nvaryings; i++) {
        uint32_t v = x->varying_vars[i] = interface_variable(x, x->stage == WHERE_VERTEX ? SC_OUTPUT : SC_INPUT, p->varyings[i].ty);
        DECORATE(v, D_LOCATION, i);
        /* Vulkan wants an integer that crosses stages not interpolated. */
        if (p->varyings[i].ty == T_INT) DECORATE0(v, D_FLAT);
        if (x->names) name_of(x, v, p->varyings[i].name);
    }
    if (x->stage == WHERE_VERTEX) {
        x->position_var = interface_variable(x, SC_OUTPUT, T_VEC4);
        DECORATE(x->position_var, D_BUILT_IN, BI_POSITION);
        if (x->names) name_of(x, x->position_var, S("fluxion_position"));
    } else if (!p->depth_only) {
        x->target_var = interface_variable(x, SC_OUTPUT, T_VEC4);
        DECORATE(x->target_var, D_LOCATION, 0);
        if (x->names) name_of(x, x->target_var, S("fluxion_target"));
        if (writes_to(&p->stages[WHERE_FRAGMENT].body, BIND_TARGET1)) {
            x->target1_var = interface_variable(x, SC_OUTPUT, T_VEC4);
            DECORATE(x->target1_var, D_LOCATION, 1);
            if (x->names) name_of(x, x->target1_var, S("fluxion_target1"));
        }
    }
}

static void declare_resources(X *x) {
    const Program *p = x->p;
    for (uint32_t i = 0; i < p->nblocks; i++) {
        const Block *b = &p->blocks[i];
        uint32_t *members = arena_alloc(x->a, (b->nfields + 1) * 4);
        if (!members) return;
        for (uint32_t j = 0; j < b->nfields; j++) members[j] = field_type(x, &b->fields[j]);
        uint32_t id = new_id(x);
        put_word(x, &x->globals, (b->nfields + 2) << 16 | OP_TYPE_STRUCT);
        put_word(x, &x->globals, id);
        put_words(x, &x->globals, members, b->nfields);
        DECORATE0(id, D_BLOCK);
        for (uint32_t j = 0; j < b->nfields; j++) {
            const Field *f = &b->fields[j];
            decorate_member(x, id, j, D_OFFSET, f->byte_offset, true);
            if (ty_matrix(f->ty)) {
                decorate_member(x, id, j, D_COL_MAJOR, 0, false);
                decorate_member(x, id, j, D_MATRIX_STRIDE, 16, true);
            }
            if (x->names) {
                put_word(x, &x->debug, (3 + f->name.n / 4 + 1) << 16 | OP_MEMBER_NAME);
                put_word(x, &x->debug, id);
                put_word(x, &x->debug, j);
                put_string(x, &x->debug, f->name.p, f->name.n);
            }
        }
        uint32_t v = x->block_vars[i] = global_variable(x, SC_UNIFORM, id);
        DECORATE(v, D_DESCRIPTOR_SET, x->sets.uniform);
        DECORATE(v, D_BINDING, b->slot);
        if (x->names) {
            name_of(x, id, b->name);
            char *label = arena_alloc(x->a, 8 + b->name.n);
            if (!label) return;
            memcpy(label, "fluxion_", 8);
            memcpy(label + 8, b->name.p, b->name.n);
            name_of(x, v, (Str){ label, 8 + b->name.n });
        }
    }
    for (uint32_t i = 0; i < p->ntextures; i++) {
        const Global *texture = &p->textures[i];
        uint32_t v;
        if (texture->bindless) {
            /* The table: its textures as images and its samplers apart, each
               a runtime array at its binding of the table's set. */
            needs(x, CAP_RUNTIME_ARRAY);
            needs(x, CAP_NON_UNIFORM);
            needs(x, CAP_SAMPLED_NON_UNIFORM);
            bool sampler = texture->ty == T_SAMPLER;
            uint32_t table = new_id(x);
            EMIT(&x->globals, OP_TYPE_RUNTIME_ARRAY, table, sampler ? type_id(x, T_SAMPLER) : image_type(x, texture->ty));
            v = global_variable(x, SC_UNIFORM_CONSTANT, table);
            bind_at(x, v, x->sets.bindless, sampler ? TABLE_SAMPLER_BINDING : TABLE_TEXTURE_BINDING);
        } else {
            v = global_variable(x, SC_UNIFORM_CONSTANT, type_id(x, texture->ty));
            bind_at(x, v, x->sets.texture, texture->slot);
        }
        x->texture_vars[i] = v;
        if (x->names) name_of(x, v, texture->name);
    }
    for (uint32_t i = 0; i < p->nbuffers; i++) declare_buffer(x, i);
    for (uint32_t i = 0; i < p->nimages; i++) {
        uint32_t v = x->image_vars[i] = global_variable(x, SC_UNIFORM_CONSTANT, storage_image_type(x, &p->images[i]));
        bind_at(x, v, x->sets.storage, IMAGE_BINDING_BASE + p->images[i].slot);
        if (x->names) name_of(x, v, p->images[i].name);
    }
    if (stage_has_group(x->stage))
        for (uint32_t i = 0; i < p->nshared; i++) {
            const Global *g = &p->shared[i];
            uint32_t each = type_id(x, g->ty);
            uint32_t v = x->shared_vars[i] = global_variable(x, SC_WORKGROUP, g->count ? fresh_array(x, each, g->count) : each);
            if (x->names) name_of(x, v, g->name);
        }
    if ((x->stage == WHERE_TASK || x->stage == WHERE_MESH) && p->npayload) declare_payload(x);
}

/* ------------------------------------------------ what the stage reaches */

static void reach_body(X *x, Body b);

static void reach_expr(X *x, const Expr *e);

static void reach(X *x, uint32_t index) {
    if (x->function_state[index] == 2) return;
    const char *why = x->function_state[index] == 1 ? "a function that calls itself, directly or through another; SPIR-V has no recursion" : 0;
    const Function *f = &x->p->functions[index];
    for (uint32_t i = 0; i < f->nparams && !why; i++)
        if (ty_texture(f->params[i].ty) || f->params[i].ty == T_VOID) why = "a function parameter that is a texture or void";
    if (!why && ty_texture(f->returns)) why = "a function that returns a texture";
    if (why) {
        unsupported(x, why);
        return;
    }
    x->function_state[index] = 1;
    x->function_ids[index] = new_id(x);
    reach_body(x, f->body);
    if (x->reason) return;
    x->function_state[index] = 2;
    put_word(x, &x->function_order, index);
}

static void reach_expr(X *x, const Expr *e) {
    if (x->reason) return;
    switch (e->kind) {
    case E_NAME:
        /* A constant is written where it is used, so what it calls is
           reached from its uses. */
        if (e->bind == BIND_CONSTANT && !x->constant_seen[e->a]) {
            x->constant_seen[e->a] = true;
            reach_expr(x, x->p->constants[e->a].value);
        }
        break;
    case E_FIELD: case E_UNARY: reach_expr(x, e->x); break;
    case E_INDEX: case E_BINARY: reach_expr(x, e->x); reach_expr(x, e->y); break;
    case E_TERNARY: reach_expr(x, e->x); reach_expr(x, e->y); reach_expr(x, e->z); break;
    case E_CALL:
        for (uint32_t i = 0; i < e->nargs; i++) reach_expr(x, e->args[i]);
        if (e->call == CALL_USER && !x->reason) reach(x, e->a);
        break;
    }
}

static void reach_body(X *x, Body b) {
    for (uint32_t i = 0; i < b.n && !x->reason; i++) {
        const Stmt *s = &b.items[i];
        switch (s->kind) {
        case S_DECLARE: if (s->decl.value) reach_expr(x, s->decl.value); break;
        case S_ASSIGN: reach_expr(x, s->assign.target); reach_expr(x, s->assign.value); break;
        case S_EXPRESSION: case S_RETURN: if (s->expr) reach_expr(x, s->expr); break;
        case S_CONDITIONAL:
            reach_expr(x, s->expr);
            reach_body(x, s->body);
            if (s->has_else) reach_body(x, s->other);
            break;
        case S_LOOP:
            if (s->has_init && s->decl.value) reach_expr(x, s->decl.value);
            if (s->expr) reach_expr(x, s->expr);
            if (s->has_step) {
                reach_expr(x, s->assign.target);
                reach_expr(x, s->assign.value);
            }
            reach_body(x, s->body);
            break;
        case S_WHILE: reach_expr(x, s->expr); reach_body(x, s->body); break;
        case S_BLOCK: reach_body(x, s->body); break;
        }
    }
}

/* ------------------------------------------------------------ expressions */

static Value evaluate(X *x, const Expr *e);

static Value load(X *x, uint32_t variable, int ty) {
    uint32_t t = type_id(x, ty);
    return (Value){ RESULT(&x->code, OP_LOAD, t, variable), (uint8_t)ty, KNOWN_NONE, { 0 } };
}

static Value emit_value(X *x, uint32_t opcode, int ty, const uint32_t *ops, uint32_t n) {
    uint32_t t = type_id(x, ty);
    return (Value){ emit_result(x, &x->code, opcode, t, ops, n), (uint8_t)ty, KNOWN_NONE, { 0 } };
}
#define VALUE(opcode, ty, ...) emit_value(x, (opcode), (ty), N(__VA_ARGS__))

static const Local *lookup(X *x, Str name) {
    const Local *l = x->locals.items;
    for (uint32_t i = x->locals.n; i-- > 0;)
        if (str_eq(l[i].name, name)) return &l[i];
    return 0;
}

static uint32_t swizzle_index(char letter) {
    for (uint32_t i = 0; i < 8; i++)
        if ("xyzwrgba"[i] == letter) return i % 4;
    return 0;
}

/* A component or several out of a vector: an extract, or a shuffle. */
static Value pick(X *x, Value base, const uint32_t *components, uint32_t n) {
    int lane = ty_base(base.ty);
    if (n == 1) {
        uint32_t t = type_id(x, lane);
        return (Value){ RESULT(&x->code, OP_COMPOSITE_EXTRACT, t, base.id, components[0]), (uint8_t)lane, KNOWN_NONE, { 0 } };
    }
    bool identity = n == ty_components(base.ty);
    for (uint32_t i = 0; i < n; i++) identity = identity && components[i] == i;
    if (identity) return base;
    uint32_t words[6] = { base.id, base.id };
    memcpy(words + 2, components, n * 4);
    return emit_value(x, OP_VECTOR_SHUFFLE, ty_vector_of(lane, n), words, 2 + n);
}

static Value as_float(X *x, Value v) {
    if (v.ty == T_UINT) {
        if (v.known) return const_float(x, (float)v.v.u);
        return VALUE(OP_CONVERT_U_TO_F, T_FLOAT, v.id);
    }
    if (v.ty != T_INT) return v;
    if (v.known) return const_float(x, (float)v.v.i);
    return VALUE(OP_CONVERT_S_TO_F, T_FLOAT, v.id);
}

/* A scalar as a vector of `width` of it: a constant when it is one. */
static Value splat(X *x, Value v, uint32_t width) {
    if (width == 1) return v;
    int ty = ty_vector_of(v.ty, width);
    uint32_t t = type_id(x, ty), ops[5] = { t, v.id, v.id, v.id, v.id };
    if (v.known) return (Value){ intern(x, OP_CONSTANT_COMPOSITE, ops, width + 1), (uint8_t)ty, KNOWN_NONE, { 0 } };
    return (Value){ emit_result(x, &x->code, OP_COMPOSITE_CONSTRUCT, t, ops + 1, width), (uint8_t)ty, KNOWN_NONE, { 0 } };
}

/* A matrix operation, a column at a time: SPIR-V's arithmetic takes none. */
static Value each_column(X *x, uint32_t opcode, Value m, const Value *other) {
    uint32_t dim = ty_dimension(m.ty), column = type_id(x, ty_vector_of(T_FLOAT, dim)), columns[4];
    for (uint32_t i = 0; i < dim; i++) {
        uint32_t first = RESULT(&x->code, OP_COMPOSITE_EXTRACT, column, m.id, i);
        if (other) {
            uint32_t second = RESULT(&x->code, OP_COMPOSITE_EXTRACT, column, other->id, i);
            columns[i] = RESULT(&x->code, opcode, column, first, second);
        } else columns[i] = RESULT(&x->code, opcode, column, first);
    }
    return emit_value(x, OP_COMPOSITE_CONSTRUCT, m.ty, columns, dim);
}

static Value arithmetic(X *x, int op, Value l, Value r) {
    const uint16_t *row = binary_ops[op];
    if (op == O_AND || op == O_OR) return VALUE(row[3], T_BOOL, l.id, r.id);
    if (op >= O_LT && op <= O_NE) {
        uint32_t opcode = row[kind_of(l.ty)];
        if (!opcode) return unsupported(x, "a comparison this type does not have"), l;
        return VALUE(opcode, T_BOOL, l.id, r.id);
    }
    if (ty_integer(l.ty) && ty_integer(r.ty)) {
        uint32_t opcode = row[kind_of(l.ty)];
        if (!opcode) return unsupported(x, "an operator that whole numbers do not have"), l;
        if (l.ty == r.ty) return VALUE(opcode, l.ty, l.id, r.id);
        if (ty_scalar(r.ty)) {
            Value spread = splat(x, r, ty_components(l.ty));
            return VALUE(opcode, l.ty, l.id, spread.id);
        }
        Value spread = splat(x, l, ty_components(r.ty));
        return VALUE(opcode, r.ty, spread.id, r.id);
    }
    l = as_float(x, l);
    r = as_float(x, r);
    uint32_t opcode = row[2];
    if (!opcode) return unsupported(x, "an operator that has no float form"), l;
    if (l.ty == r.ty) {
        if (ty_matrix(l.ty)) {
            if (op == O_MUL) return VALUE(OP_MATRIX_TIMES_MATRIX, l.ty, l.id, r.id);
            return each_column(x, opcode, l, &r);
        }
        return VALUE(opcode, l.ty, l.id, r.id);
    }
    if (op == O_MUL) {
        if (ty_matrix(l.ty) && ty_vector(r.ty)) return VALUE(OP_MATRIX_TIMES_VECTOR, r.ty, l.id, r.id);
        if (ty_vector(l.ty) && ty_matrix(r.ty)) return VALUE(OP_VECTOR_TIMES_MATRIX, l.ty, l.id, r.id);
    }
    /* A bare float against a vector or a matrix, on either side. */
    bool scalar_first = l.ty == T_FLOAT;
    Value scalar = scalar_first ? l : r, whole = scalar_first ? r : l;
    if (ty_vector(whole.ty)) {
        if (op == O_MUL) return VALUE(OP_VECTOR_TIMES_SCALAR, whole.ty, whole.id, scalar.id);
        Value spread = splat(x, scalar, ty_components(whole.ty));
        return scalar_first ? VALUE(opcode, whole.ty, spread.id, whole.id) : VALUE(opcode, whole.ty, whole.id, spread.id);
    }
    if (op == O_MUL) return VALUE(OP_MATRIX_TIMES_SCALAR, whole.ty, whole.id, scalar.id);
    uint32_t dim = ty_dimension(whole.ty);
    Value spread = splat(x, scalar, dim);
    uint32_t column = type_id(x, ty_vector_of(T_FLOAT, dim)), columns[4];
    for (uint32_t i = 0; i < dim; i++) {
        uint32_t taken = RESULT(&x->code, OP_COMPOSITE_EXTRACT, column, whole.id, i);
        columns[i] = scalar_first ? RESULT(&x->code, opcode, column, spread.id, taken) : RESULT(&x->code, opcode, column, taken, spread.id);
    }
    return emit_value(x, OP_COMPOSITE_CONSTRUCT, whole.ty, columns, dim);
}

/* `cond ? a : b`: a vector's condition spread, a matrix column by column. */
static Value choose(X *x, Value cond, Value then, Value other) {
    if (ty_matrix(then.ty)) {
        uint32_t dim = ty_dimension(then.ty), columns[4];
        int ct = ty_vector_of(T_FLOAT, dim);
        uint32_t column = type_id(x, ct);
        for (uint32_t i = 0; i < dim; i++) {
            uint32_t a = RESULT(&x->code, OP_COMPOSITE_EXTRACT, column, then.id, i);
            uint32_t b = RESULT(&x->code, OP_COMPOSITE_EXTRACT, column, other.id, i);
            columns[i] = choose(x, cond, (Value){ a, (uint8_t)ct, 0, { 0 } }, (Value){ b, (uint8_t)ct, 0, { 0 } }).id;
        }
        return emit_value(x, OP_COMPOSITE_CONSTRUCT, then.ty, columns, dim);
    }
    uint32_t width = ty_components(then.ty), condition = cond.id;
    if (width > 1) {
        uint32_t b = type_id(x, T_BOOL), bv = INTERN(OP_TYPE_VECTOR, b, width), parts[4] = { cond.id, cond.id, cond.id, cond.id };
        condition = emit_result(x, &x->code, OP_COMPOSITE_CONSTRUCT, bv, parts, width);
    }
    return VALUE(OP_SELECT, then.ty, condition, then.id, other.id);
}

static Value number(X *x, const Expr *e) {
    Str s = e->text;
    if (e->is_float) {
        float f;
        if (!parse_f32(s, &f)) return unsupported(x, "a number that is not a float"), (Value){ 0 };
        return const_float(x, f);
    }
    if (s.n && (s.p[s.n - 1] == 'u' || s.p[s.n - 1] == 'U')) s.n--;
    bool hex = s.n >= 2 && s.p[0] == '0' && (s.p[1] == 'x' || s.p[1] == 'X');
    uint32_t bits;
    if (e->is_unsigned || hex) {
        if (!parse_u32(hex ? (Str){ s.p + 2, s.n - 2 } : s, hex ? 16 : 10, &bits)) return unsupported(x, "a whole number that does not fit in 32 bits"), (Value){ 0 };
        return e->is_unsigned ? const_uint(x, bits) : const_int(x, (int32_t)bits);
    }
    if (!parse_u32(s, 10, &bits) || bits > 0x7FFFFFFFu) return unsupported(x, "an integer that does not fit in 32 bits"), (Value){ 0 };
    return const_int(x, (int32_t)bits);
}

static Value uniform_field(X *x, uint32_t block, uint32_t field, const Value *which) {
    const Field *f = &x->p->blocks[block].fields[field];
    uint32_t t = type_id(x, f->ty), pointer = pointer_to(x, SC_UNIFORM, t);
    Value member = const_int(x, (int32_t)field);
    uint32_t chain = which ? RESULT(&x->code, OP_ACCESS_CHAIN, pointer, x->block_vars[block], member.id, which->id)
                           : RESULT(&x->code, OP_ACCESS_CHAIN, pointer, x->block_vars[block], member.id);
    return load(x, chain, f->ty);
}

/* ---------------------------------------------- buffers, images, outputs */

static uint32_t chain(X *x, uint32_t class, uint32_t pointee, const uint32_t *ids, uint32_t n) {
    return emit_result(x, &x->code, OP_ACCESS_CHAIN, pointer_to(x, class, pointee), ids, n);
}
#define CHAIN(class, pointee, ...) chain(x, (class), (pointee), N(__VA_ARGS__))

static uint32_t non_uniform(X *x, uint32_t id) {
    DECORATE0(id, D_NON_UNIFORM);
    return id;
}

/* Where an element or a field is, for what is read and written through a
   pointer: a buffer's element or its field, shared memory, the payload, a
   mesh stage's vertex or primitive. 0 for anything else. */
static uint32_t pointer_of(X *x, const Expr *e, int *ty) {
    const Program *p = x->p;
    if (e->kind == E_FIELD) {
        int element;
        uint32_t base = pointer_of(x, e->x, &element);
        const Struct *st = &p->structs[p->buffers[base_name(e->x)->a].structure];
        *ty = st->fields[e->a].ty;
        Value member = const_int(x, (int32_t)e->a);
        return base ? CHAIN(SC_STORAGE_BUFFER, stored_type(x, *ty), base, member.id) : 0;
    }
    if (e->kind == E_NAME) {
        if (e->bind == BIND_SHARED) return *ty = p->shared[e->a].ty, x->shared_vars[e->a];
        if (e->bind != BIND_PAYLOAD) return 0;
        *ty = p->payload[e->a].ty;
        Value member = const_int(x, (int32_t)e->a);
        return CHAIN(SC_TASK_PAYLOAD, type_id(x, *ty), x->payload_var, member.id);
    }
    if (e->kind != E_INDEX) return 0;
    const Expr *base = e->x;
    Value zero = const_int(x, 0);
    if (base->kind != E_NAME) return 0;
    uint32_t variable, class = SC_OUTPUT;
    Value member = zero;
    switch (base->bind) {
    case BIND_BUFFER: {
        const Global *b = &p->buffers[base->a];
        Value which = evaluate(x, e->y);
        *ty = b->ty;
        uint32_t element = b->ty == T_STRUCT ? x->buffer_elements[base->a] : stored_type(x, b->ty);
        return CHAIN(SC_STORAGE_BUFFER, element, x->buffer_vars[base->a], zero.id, which.id);
    }
    case BIND_SHARED: {
        Value which = evaluate(x, e->y);
        *ty = p->shared[base->a].ty;
        return CHAIN(SC_WORKGROUP, type_id(x, *ty), x->shared_vars[base->a], which.id);
    }
    case BIND_PAYLOAD: {
        member = const_int(x, (int32_t)base->a);
        Value which = evaluate(x, e->y);
        *ty = p->payload[base->a].ty;
        return CHAIN(SC_TASK_PAYLOAD, type_id(x, *ty), x->payload_var, member.id, which.id);
    }
    case BIND_POSITION: variable = x->position_var, *ty = T_VEC4; break;
    case BIND_VARYING: variable = x->varying_vars[base->a], *ty = p->varyings[base->a].ty; break;
    case BIND_INDICES: variable = x->indices_var, *ty = base->ty; break;
    case BIND_CULL_PRIMITIVE: variable = cull_variable(x), *ty = T_BOOL; break;
    default: return 0;
    }
    Value which = evaluate(x, e->y);
    return CHAIN(class, type_id(x, *ty), variable, which.id);
}

/* Whether `e`, of type `ty`, is a bool a buffer keeps as a word. */
static bool kept_as_word(const Expr *e, int ty) {
    const Expr *base = base_name(e);
    return ty == T_BOOL && base->kind == E_NAME && base->bind == BIND_BUFFER;
}

/* What a pointer holds: a bool a buffer keeps as a word turned back. */
static Value load_kept(X *x, uint32_t pointer, int ty, bool word) {
    if (!word) return load(x, pointer, ty);
    Value kept = load(x, pointer, T_UINT), zero = const_uint(x, 0);
    return VALUE(OP_I_NOT_EQUAL, T_BOOL, kept.id, zero.id);
}

/* A bool as the word a buffer keeps it as. */
static uint32_t word_of(X *x, uint32_t id) {
    Value one = const_uint(x, 1), zero = const_uint(x, 0);
    return RESULT(&x->code, OP_SELECT, type_id(x, T_UINT), id, one.id, zero.id);
}

/* A texel of a writable image, read as four components and cut to what its
   format holds; written widened to four. */
static uint32_t image_loaded(X *x, uint32_t index) {
    uint32_t type = storage_image_type(x, &x->p->images[index]);
    return RESULT(&x->code, OP_LOAD, type, x->image_vars[index]);
}

static Value image_read(X *x, uint32_t index, Value at) {
    int value = formats[x->p->images[index].format].value, lane = ty_base(value);
    uint32_t image = image_loaded(x, index);
    Value texel = VALUE(OP_IMAGE_READ, ty_vector_of(lane, 4), image, at.id);
    static const uint32_t leading[3] = { 0, 1, 2 };
    uint32_t width = ty_components(value);
    return width == 4 ? texel : pick(x, texel, leading, width);
}

static void image_write(X *x, uint32_t index, Value at, Value v) {
    uint32_t image = image_loaded(x, index), width = ty_components(v.ty), texel = v.id;
    if (width < 4) {
        int lane = ty_base(v.ty);
        Value zero = lane == T_FLOAT ? const_float(x, 0.0f) : lane == T_INT ? const_int(x, 0) : const_uint(x, 0);
        uint32_t parts[4] = { v.id, zero.id, zero.id, zero.id };
        texel = emit_result(x, &x->code, OP_COMPOSITE_CONSTRUCT, type_id(x, ty_vector_of(lane, 4)), parts, 5 - width);
    }
    EMIT(&x->code, OP_IMAGE_WRITE, image, at.id, texel);
}

/* A texture or a sampler out of the table, non-uniform: a texture as the
   image alone, which a sampler of the table combines with to be sampled. */
static Value table_texture(X *x, const Expr *e) {
    uint32_t index = e->x->a;
    int ty = x->p->textures[index].ty;
    uint32_t type = ty == T_SAMPLER ? type_id(x, T_SAMPLER) : image_type(x, ty);
    Value which = evaluate(x, e->y);
    uint32_t pointer = non_uniform(x, CHAIN(SC_UNIFORM_CONSTANT, type, x->texture_vars[index], which.id));
    uint32_t loaded = non_uniform(x, RESULT(&x->code, OP_LOAD, type, pointer));
    return (Value){ loaded, (uint8_t)ty, KNOWN_NONE, { 0 } };
}

/* `texture2d(pictures[i], samplers[j])`: a texture of the table and one of
   its samplers, combined to be sampled. */
static Value combined(X *x, int ty, Expr *const *args) {
    Value image = evaluate(x, args[0]), sampler = evaluate(x, args[1]);
    uint32_t id = non_uniform(x, RESULT(&x->code, OP_SAMPLED_IMAGE, type_id(x, ty), image.id, sampler.id));
    return (Value){ id, (uint8_t)ty, KNOWN_NONE, { 0 } };
}

static Value element_value(X *x, const Expr *e) {
    const Expr *base = e->x;
    if (base->kind == E_NAME && base->bind == BIND_TEXTURE) return table_texture(x, e);
    if (base->kind == E_NAME && base->bind == BIND_IMAGE) return image_read(x, base->a, evaluate(x, e->y));
    int ty;
    uint32_t pointer = pointer_of(x, e, &ty);
    if (!pointer) return unsupported(x, "an element of what is not an array"), (Value){ 0 };
    return load_kept(x, pointer, ty, kept_as_word(e, ty));
}

static Value name_value(X *x, const Expr *e) {
    const Program *p = x->p;
    switch (e->bind) {
    case BIND_LOCAL: {
        const Local *l = lookup(x, e->text);
        if (!l) return unsupported(x, "a name that was not declared"), (Value){ 0 };
        return load(x, l->variable, l->ty);
    }
    case BIND_ATTRIBUTE: return load(x, x->attribute_vars[e->a], p->attributes[e->a].ty);
    case BIND_VARYING: return load(x, x->varying_vars[e->a], p->varyings[e->a].ty);
    case BIND_PRIVATE: return load(x, private_variable(x, e->a), p->privates[e->a].ty);
    case BIND_POSITION: return load(x, x->position_var, T_VEC4);
    case BIND_TARGET: return load(x, x->target_var, T_VEC4);
    case BIND_TARGET1: return load(x, x->target1_var, T_VEC4);
    case BIND_VERTEX_INDEX: return load(x, builtin_input(x, BI_VERTEX_INDEX), T_INT);
    case BIND_INSTANCE_INDEX: return load(x, builtin_input(x, BI_INSTANCE_INDEX), T_INT);
    case BIND_FRAG_DEPTH: return load(x, fragment_builtin(x, BI_FRAG_DEPTH), T_FLOAT);
    case BIND_FRONT_FACING: return load(x, fragment_builtin(x, BI_FRONT_FACING), T_BOOL);
    case BIND_FRAG_COORD: {
        Value coord = load(x, fragment_builtin(x, BI_FRAG_COORD), T_VEC4);
        return VALUE(OP_VECTOR_SHUFFLE, T_VEC2, coord.id, coord.id, 0, 1);
    }
    case BIND_TEXTURE: return load(x, x->texture_vars[e->a], p->textures[e->a].ty);
    case BIND_UNIFORM_FIELD: return uniform_field(x, e->a, e->b, 0);
    case BIND_GLOBAL_ID: case BIND_GROUP_ID: case BIND_LOCAL_ID: case BIND_LOCAL_INDEX:
        return load(x, group_input(x, e->bind - BIND_GLOBAL_ID), e->ty);
    case BIND_SHARED: case BIND_PAYLOAD: {
        int ty;
        uint32_t pointer = pointer_of(x, e, &ty);
        return load(x, pointer, ty);
    }
    default: { /* BIND_CONSTANT: its expression, written where it is used. */
        if (x->constant_active[e->a]) return unsupported(x, "a constant that refers to itself"), (Value){ 0 };
        x->constant_active[e->a] = true;
        Value v = evaluate(x, p->constants[e->a].value);
        x->constant_active[e->a] = false;
        return v;
    }
    }
}

static Value convert(X *x, Value v, int to) {
    if (v.ty == to) return v;
    switch (to) {
    case T_FLOAT:
        if (v.ty == T_INT || v.ty == T_UINT) return as_float(x, v);
        if (v.ty == T_BOOL) {
            Value one = const_float(x, 1.0f), zero = const_float(x, 0.0f);
            return VALUE(OP_SELECT, T_FLOAT, v.id, one.id, zero.id);
        }
        break;
    case T_INT:
    case T_UINT: {
        bool i = to == T_INT;
        if (v.ty == T_FLOAT) return VALUE(i ? OP_CONVERT_F_TO_S : OP_CONVERT_F_TO_U, to, v.id);
        if (v.ty == (i ? T_UINT : T_INT)) {
            if (v.known) return i ? const_int(x, (int32_t)v.v.u) : const_uint(x, (uint32_t)v.v.i);
            return VALUE(OP_BITCAST, to, v.id);
        }
        if (v.ty == T_BOOL) {
            Value one = i ? const_int(x, 1) : const_uint(x, 1), zero = i ? const_int(x, 0) : const_uint(x, 0);
            return VALUE(OP_SELECT, to, v.id, one.id, zero.id);
        }
        break;
    }
    case T_BOOL:
        /* Anything that is not zero is true, as in GLSL. */
        if (v.ty == T_INT || v.ty == T_UINT || v.ty == T_FLOAT) {
            Value zero = v.ty == T_INT ? const_int(x, 0) : v.ty == T_UINT ? const_uint(x, 0) : const_float(x, 0.0f);
            return VALUE(v.ty == T_FLOAT ? OP_F_UNORD_NOT_EQUAL : OP_I_NOT_EQUAL, T_BOOL, v.id, zero.id);
        }
        break;
    }
    return unsupported(x, "a conversion between these scalars"), v;
}

static Value construct(X *x, int ty, Expr *const *args, uint32_t n) {
    if (ty_scalar(ty)) return convert(x, evaluate(x, args[0]), ty);
    uint32_t width = ty_components(ty);
    int base = ty_base(ty);
    if (n == 1) {
        Value only = evaluate(x, args[0]);
        if (only.ty == ty) return only;
        if (ty_scalar(only.ty)) return splat(x, convert(x, only, base), width);
        if (ty_components(only.ty) == width) {
            int from = ty_base(only.ty);
            if (from == base) return only;
            uint32_t opcode = base == T_FLOAT ? (from == T_UINT ? OP_CONVERT_U_TO_F : OP_CONVERT_S_TO_F)
                            : base == T_INT ? (from == T_FLOAT ? OP_CONVERT_F_TO_S : OP_BITCAST)
                            : base == T_UINT ? (from == T_FLOAT ? OP_CONVERT_F_TO_U : OP_BITCAST) : 0;
            if (!opcode) return unsupported(x, "a vector of that kind"), only;
            return VALUE(opcode, ty, only.id);
        }
    }
    uint32_t *ops = arena_alloc(x->a, (n + 1) * 4);
    if (!ops) return (Value){ 0 };
    bool all_known = true;
    for (uint32_t i = 0; i < n; i++) {
        Value given = evaluate(x, args[i]);
        if (ty_scalar(given.ty)) given = convert(x, given, base);
        all_known = all_known && given.known;
        ops[i + 1] = given.id;
    }
    ops[0] = type_id(x, ty);
    /* Made of constants, it is one. */
    if (all_known && n == width) return (Value){ intern(x, OP_CONSTANT_COMPOSITE, ops, n + 1), (uint8_t)ty, KNOWN_NONE, { 0 } };
    return (Value){ emit_result(x, &x->code, OP_COMPOSITE_CONSTRUCT, ops[0], ops + 1, n), (uint8_t)ty, KNOWN_NONE, { 0 } };
}

static Value extended(X *x, int ty, uint32_t inst, const uint32_t *ops, uint32_t n) {
    uint32_t words[8] = { std450(x), inst };
    memcpy(words + 2, ops, n * 4);
    return emit_value(x, OP_EXT_INST, ty, words, n + 2);
}

/* The image out of a texture's combined image and sampler; a texture of the
   table is one already. */
static uint32_t image_of(X *x, const Expr *texture) {
    texture = texture_part(texture);
    if (texture->kind == E_INDEX) return evaluate(x, texture).id;
    Value combined = evaluate(x, texture);
    uint32_t t = image_type(x, texture->ty);
    return RESULT(&x->code, OP_IMAGE, t, combined.id);
}

static Value atomic(X *x, const Expr *e) {
    const Expr *dest = e->args[0], *base = base_name(dest);
    int ty = dest->ty;
    uint32_t pointer, scope = base->bind == BIND_SHARED ? SCOPE_WORKGROUP : SCOPE_DEVICE;
    if (base->bind == BIND_IMAGE) {
        Value at = evaluate(x, dest->y), sample = const_uint(x, 0);
        uint32_t texel = pointer_to(x, SC_IMAGE, type_id(x, ty));
        pointer = RESULT(&x->code, OP_IMAGE_TEXEL_POINTER, texel, x->image_vars[base->a], at.id, sample.id);
    } else {
        int unused;
        pointer = pointer_of(x, dest, &unused);
    }
    Value first = evaluate(x, e->args[1]), relaxed = const_uint(x, 0), where = const_uint(x, scope);
    uint32_t opcode = atomic_ops[e->a - B_ATOMIC_ADD][ty == T_UINT];
    if (opcode != OP_ATOMIC_COMPARE_EXCHANGE) return VALUE(opcode, ty, pointer, where.id, relaxed.id, first.id);
    /* `atomic_compare_exchange(dest, compare, value)`: the value, then what it is compared with. */
    Value value = evaluate(x, e->args[2]);
    return VALUE(opcode, ty, pointer, where.id, relaxed.id, relaxed.id, value.id, first.id);
}

static Value wave(X *x, const Expr *e) {
    int which = (int)e->a;
    needs(x, CAP_GROUP);
    if (which == B_WAVE_LANE_COUNT || which == B_WAVE_LANE_INDEX) return load(x, group_input(x, which == B_WAVE_LANE_COUNT ? 4 : 5), T_UINT);
    Value scope = const_uint(x, SCOPE_SUBGROUP);
    if (which == B_WAVE_IS_FIRST_LANE) return VALUE(OP_GROUP_ELECT, T_BOOL, scope.id);
    Value v = evaluate(x, e->args[0]);
    switch (which) {
    case B_WAVE_ANY:
    case B_WAVE_ALL:
        needs(x, CAP_VOTE);
        return VALUE(which == B_WAVE_ANY ? OP_GROUP_ANY : OP_GROUP_ALL, T_BOOL, scope.id, v.id);
    case B_WAVE_BALLOT:
    case B_WAVE_COUNT_BITS:
    case B_WAVE_PREFIX_COUNT_BITS: {
        needs(x, CAP_BALLOT);
        Value ballot = VALUE(OP_GROUP_BALLOT, T_UVEC4, scope.id, v.id);
        if (which == B_WAVE_BALLOT) return ballot;
        return VALUE(OP_GROUP_BALLOT_BIT_COUNT, T_UINT, scope.id, which == B_WAVE_COUNT_BITS ? GROUP_REDUCE : GROUP_EXCLUSIVE_SCAN, ballot.id);
    }
    case B_WAVE_READ_FIRST:
        needs(x, CAP_BALLOT);
        return VALUE(OP_GROUP_BROADCAST_FIRST, v.ty, scope.id, v.id);
    case B_WAVE_READ_LANE: {
        needs(x, CAP_SHUFFLE);
        Value lane = evaluate(x, e->args[1]);
        return VALUE(OP_GROUP_SHUFFLE, v.ty, scope.id, v.id, lane.id);
    }
    default: {
        needs(x, CAP_ARITHMETIC);
        uint32_t operation = which >= B_WAVE_PREFIX_SUM ? GROUP_EXCLUSIVE_SCAN : GROUP_REDUCE;
        return VALUE(wave_ops[which - B_WAVE_SUM][kind_of(v.ty)], v.ty, scope.id, operation, v.id);
    }
    }
}

/* A ray builtin. The query is a variable the instructions are handed, never
   loaded; the raytree is loaded where a ray is begun in it. */
static Value ray(X *x, const Expr *e) {
    Expr *const *args = e->args;
    int which = (int)e->a;
    Value nothing = { 0, T_VOID, KNOWN_NONE, { 0 } };
    const Local *local = lookup(x, args[0]->text);
    if (!local) return unsupported(x, "a name that was not declared"), nothing;
    uint32_t query = local->variable;
    switch (which) {
    case B_RAY_BEGIN: {
        Value world = load(x, raytree_variable(x, args[1]->a), T_RAYTREE), flags = const_uint(x, e->b);
        Value mask = evaluate(x, args[2]), origin = evaluate(x, args[3]), least = evaluate(x, args[4]);
        Value direction = evaluate(x, args[5]), most = evaluate(x, args[6]);
        EMIT(&x->code, OP_RAY_QUERY_INITIALIZE, query, world.id, flags.id, mask.id, origin.id, least.id, direction.id, most.id);
        return nothing;
    }
    case B_RAY_NEXT: return VALUE(OP_RAY_QUERY_PROCEED, T_BOOL, query);
    case B_RAY_ACCEPT:
        EMIT(&x->code, OP_RAY_QUERY_CONFIRM_INTERSECTION, query);
        return nothing;
    case B_RAY_MET: {
        Value committed = const_uint(x, INTERSECTION_COMMITTED), triangle = const_uint(x, COMMITTED_TRIANGLE);
        Value kind = VALUE(OP_RAY_QUERY_INTERSECTION_TYPE, T_UINT, query, committed.id);
        return VALUE(OP_I_EQUAL, T_BOOL, kind.id, triangle.id);
    }
    default: {
        bool candidate = which >= B_CANDIDATE_DISTANCE;
        Value intersection = const_uint(x, candidate ? INTERSECTION_CANDIDATE : INTERSECTION_COMMITTED);
        return VALUE(ray_ops[which - (candidate ? B_CANDIDATE_DISTANCE : B_RAY_DISTANCE)], e->ty, query, intersection.id);
    }
    }
}

/* What a buffer, an image, a group, a mesh, a wave or a ray brings. */
static Value new_builtin(X *x, const Expr *e) {
    Expr *const *args = e->args;
    int which = (int)e->a;
    Value nothing = { 0, T_VOID, KNOWN_NONE, { 0 } };
    if (builtin_atomic(which)) return atomic(x, e);
    if (builtin_wave(which)) return wave(x, e);
    if (builtin_ray(which)) return ray(x, e);
    if (builtin_barrier(which)) {
        uint32_t k = (uint32_t)(which - B_GROUP_BARRIER);
        Value execution = const_uint(x, SCOPE_WORKGROUP), memory = const_uint(x, barrier_scope[k]), semantics = const_uint(x, barrier_semantics[k]);
        EMIT(&x->code, OP_CONTROL_BARRIER, execution.id, memory.id, semantics.id);
        return nothing;
    }
    switch (which) {
    case B_BUFFER_LENGTH: return VALUE(OP_ARRAY_LENGTH, T_UINT, x->buffer_vars[args[0]->a], 0);
    case B_IMAGE_SIZE:
        needs(x, CAP_IMAGE_QUERY);
        return VALUE(OP_IMAGE_QUERY_SIZE, e->ty, image_loaded(x, args[0]->a));
    case B_SET_MESH_OUTPUTS: {
        Value vertices = evaluate(x, args[0]), primitives = evaluate(x, args[1]);
        EMIT(&x->code, OP_SET_MESH_OUTPUTS, vertices.id, primitives.id);
        return nothing;
    }
    default: { /* B_DISPATCH_MESH, which ends the task stage */
        Value groups[3];
        for (int i = 0; i < 3; i++) groups[i] = evaluate(x, args[i]);
        if (x->payload_var) EMIT(&x->code, OP_EMIT_MESH_TASKS, groups[0].id, groups[1].id, groups[2].id, x->payload_var);
        else EMIT(&x->code, OP_EMIT_MESH_TASKS, groups[0].id, groups[1].id, groups[2].id);
        x->terminated = true;
        return nothing;
    }
    }
}

static Value builtin_call(X *x, const Expr *e) {
    if (e->a >= B_FIRST_NEW) return new_builtin(x, e);
    const Builtin *row = &builtins[e->a];
    Expr *const *args = e->args;
    if (row->lower == L_RECIPE && row->spirv != B_MOD && row->spirv != B_DOT) {
        Value image, coordinate, third;
        switch (row->spirv) {
        case B_SAMPLE:
            image = evaluate(x, args[0]);
            coordinate = evaluate(x, args[1]);
            if (x->stage == WHERE_FRAGMENT) return VALUE(OP_SAMPLE_IMPLICIT, T_VEC4, image.id, coordinate.id);
            third = const_float(x, 0.0f);
            return VALUE(OP_SAMPLE_EXPLICIT, T_VEC4, image.id, coordinate.id, 0x2, third.id);
        case B_SAMPLE_LEVEL:
        case B_SAMPLE_BIAS: {
            bool bias = row->spirv == B_SAMPLE_BIAS;
            if (bias && x->stage != WHERE_FRAGMENT) return unsupported(x, "`sample_bias` outside the fragment stage"), (Value){ 0 };
            image = evaluate(x, args[0]);
            coordinate = evaluate(x, args[1]);
            third = as_float(x, evaluate(x, args[2]));
            return VALUE(bias ? OP_SAMPLE_IMPLICIT : OP_SAMPLE_EXPLICIT, T_VEC4, image.id, coordinate.id, bias ? 0x1 : 0x2, third.id);
        }
        case B_SAMPLE_COMPARE: {
            image = evaluate(x, args[0]);
            coordinate = evaluate(x, args[1]);
            third = as_float(x, evaluate(x, args[2]));
            Value level = const_float(x, 0.0f);
            return VALUE(OP_SAMPLE_DREF_EXPLICIT, T_FLOAT, image.id, coordinate.id, third.id, 0x2, level.id);
        }
        case B_TEXEL_FETCH: {
            uint32_t img = image_of(x, args[0]);
            Value at = evaluate(x, args[1]), level = evaluate(x, args[2]);
            return VALUE(OP_IMAGE_FETCH, T_VEC4, img, at.id, 0x2, level.id);
        }
        default: { /* B_TEXTURE_SIZE */
            needs(x, CAP_IMAGE_QUERY);
            uint32_t img = image_of(x, args[0]);
            Value level = evaluate(x, args[1]);
            return VALUE(OP_IMAGE_QUERY_SIZE_LOD, e->ty, img, level.id);
        }
        }
    }
    Value values[3];
    uint32_t n = e->nargs, ops[5], width = 1;
    for (uint32_t i = 0; i < n; i++) values[i] = as_float(x, evaluate(x, args[i]));
    for (uint32_t i = 0; i < n; i++)
        if (ty_components(values[i].ty) > width) width = ty_components(values[i].ty);
    for (uint32_t i = 0; i < n; i++) {
        if (row->widen && values[i].ty == T_FLOAT) values[i] = splat(x, values[i], width);
        ops[i] = values[i].id;
    }
    if (row->clamp01) {
        /* `saturate` is a clamp to 0 and 1, each as wide as the argument. */
        ops[n++] = splat(x, const_float(x, 0.0f), ty_components(values[0].ty)).id;
        ops[n++] = splat(x, const_float(x, 1.0f), ty_components(values[0].ty)).id;
    }
    switch (row->lower) {
    case L_EXT: return extended(x, e->ty, row->spirv, ops, n);
    case L_EXT_BY_ARITY: return extended(x, e->ty, e->nargs == 2 ? row->spirv2 : row->spirv, ops, n);
    case L_CORE:
        if ((row->spirv == OP_DPDX || row->spirv == OP_DPDY) && x->stage != WHERE_FRAGMENT)
            return unsupported(x, "a derivative (`ddx`, `ddy`) outside the fragment stage"), (Value){ 0 };
        return emit_value(x, row->spirv, e->ty, ops, n);
    default:
        if (row->spirv == B_MOD) {
            /* GLSL's `mod`: x - y * floor(x / y). */
            Value quotient = VALUE(OP_F_DIV, e->ty, values[0].id, values[1].id);
            Value floor = extended(x, e->ty, STD_FLOOR, &quotient.id, 1);
            Value product = VALUE(OP_F_MUL, e->ty, values[1].id, floor.id);
            return VALUE(OP_F_SUB, e->ty, values[0].id, product.id);
        }
        /* `OpDot` is on vectors; two scalars multiply. */
        return VALUE(values[0].ty == T_FLOAT ? OP_F_MUL : OP_DOT, T_FLOAT, values[0].id, values[1].id);
    }
}

static Value evaluate(X *x, const Expr *e) {
    if (x->reason) return (Value){ 0 };
    switch (e->kind) {
    case E_NUMBER: return number(x, e);
    case E_BOOL: return const_bool(x, e->value);
    case E_NAME: return name_value(x, e);
    case E_FIELD: {
        if (e->x->ty == T_STRUCT) {
            int ty;
            uint32_t pointer = pointer_of(x, e, &ty);
            return load_kept(x, pointer, ty, kept_as_word(e, ty));
        }
        Value base = evaluate(x, e->x);
        uint32_t picked[4];
        for (uint32_t i = 0; i < e->text.n && i < 4; i++) picked[i] = swizzle_index(e->text.p[i]);
        return pick(x, base, picked, e->text.n);
    }
    case E_INDEX: {
        if (e->x->kind != E_NAME || e->x->bind != BIND_UNIFORM_FIELD) return element_value(x, e);
        Value which = evaluate(x, e->y);
        return uniform_field(x, e->x->a, e->x->b, &which);
    }
    case E_CALL:
        if (combined_texture(e)) return combined(x, (int)e->a, e->args);
        if (e->call == CALL_CONSTRUCT) return construct(x, (int)e->a, e->args, e->nargs);
        if (e->call == CALL_BUILTIN) return builtin_call(x, e);
        {
            uint32_t *words = arena_alloc(x->a, (e->nargs + 1) * 4);
            if (!words) return (Value){ 0 };
            words[0] = x->function_ids[e->a];
            for (uint32_t i = 0; i < e->nargs; i++) words[i + 1] = evaluate(x, e->args[i]).id;
            return emit_value(x, OP_FUNCTION_CALL, x->p->functions[e->a].returns, words, e->nargs + 1);
        }
    case E_UNARY: {
        Value v = evaluate(x, e->x);
        uint32_t opcode = unary_ops[e->op][kind_of(v.ty)];
        if (!opcode) return unsupported(x, "an operator on a type it does not have"), v;
        if (e->op == U_NEGATE) {
            if (v.known == KNOWN_FLOAT) return const_float(x, -v.v.f);
            if (v.known == KNOWN_INT) return const_int(x, (int32_t)(0u - (uint32_t)v.v.i));
            if (v.known == KNOWN_UINT) return const_uint(x, 0u - v.v.u);
            if (ty_matrix(v.ty)) return each_column(x, opcode, v, 0);
        }
        return VALUE(opcode, v.ty, v.id);
    }
    case E_BINARY: {
        Value l = evaluate(x, e->x), r = evaluate(x, e->y);
        return arithmetic(x, e->op, l, r);
    }
    default: {
        Value cond = evaluate(x, e->x), then = evaluate(x, e->y), other = evaluate(x, e->z);
        return choose(x, cond, then, other);
    }
    }
}

/* ------------------------------------------------------------- statements */

static void begin_block(X *x, uint32_t label) {
    EMIT(&x->code, OP_LABEL, label);
    x->terminated = false;
}

static void branch_to(X *x, uint32_t label) {
    if (x->terminated) return;
    EMIT(&x->code, OP_BRANCH, label);
    x->terminated = true;
}

static uint32_t new_variable(X *x, int ty, Str name) {
    uint32_t t = type_id(x, ty), pointer = pointer_to(x, SC_FUNCTION, t);
    uint32_t id = RESULT(&x->vars, OP_VARIABLE, pointer, SC_FUNCTION);
    if (x->names) name_of(x, id, name);
    return id;
}

static void push_local(X *x, Str name, uint32_t variable, int ty, uint32_t depth) {
    Local *l = VEC_PUSH(x->a, &x->locals, Local);
    if (l) *l = (Local){ name, variable, depth, (uint8_t)ty };
}

static void pop_scope(X *x) {
    const Local *l = x->locals.items;
    while (x->locals.n > 0 && l[x->locals.n - 1].depth >= x->depth) x->locals.n--;
    x->depth--;
}

static void statement(X *x, const Stmt *s);

static void scoped(X *x, Body b) {
    x->depth++;
    for (uint32_t i = 0; i < b.n && !x->terminated && !x->reason; i++) statement(x, &b.items[i]);
    pop_scope(x);
}

static void declare(X *x, const Declare *d) {
    /* The value is read before the name exists, as `check` reads it. */
    Value v = d->value ? evaluate(x, d->value) : (Value){ 0 };
    uint32_t variable = new_variable(x, d->ty, d->name);
    if (d->value) EMIT(&x->code, OP_STORE, variable, v.id);
    push_local(x, d->name, variable, d->ty, x->depth);
}

/* Where a write goes: a variable, or a texel of an image; and which of its
   components. */
typedef struct Place { uint32_t variable, count, components[4]; int ty; bool image, word; uint32_t image_index; Value at; } Place;

static bool place(X *x, const Expr *e, Place *out) {
    const Expr *base = e->kind == E_INDEX ? e->x : 0;
    if (base && base->kind == E_NAME && base->bind == BIND_IMAGE) {
        out->image = true;
        out->image_index = base->a;
        out->at = evaluate(x, e->y);
        out->ty = formats[x->p->images[base->a].format].value;
        out->count = 0;
        return true;
    }
    if ((e->kind == E_FIELD && e->x->ty == T_STRUCT) || e->kind == E_INDEX || (e->kind == E_NAME && (e->bind == BIND_SHARED || e->bind == BIND_PAYLOAD))) {
        out->variable = pointer_of(x, e, &out->ty);
        out->count = 0;
        out->word = kept_as_word(e, out->ty);
        if (!out->variable) return unsupported(x, "a write to something that cannot be written"), false;
        return true;
    }
    if (e->kind == E_FIELD) {
        if (!place(x, e->x, out)) return false;
        uint32_t picked[4], n = e->text.n;
        for (uint32_t i = 0; i < n && i < 4; i++) picked[i] = swizzle_index(e->text.p[i]);
        if (out->count == 0) memcpy(out->components, picked, sizeof picked);
        else {
            uint32_t mapped[4];
            for (uint32_t i = 0; i < n; i++) mapped[i] = out->components[picked[i]];
            memcpy(out->components, mapped, sizeof mapped);
        }
        out->count = n;
        return true;
    }
    if (e->kind != E_NAME) return unsupported(x, "a write to a value"), false;
    const Program *p = x->p;
    out->count = 0;
    switch (e->bind) {
    case BIND_LOCAL: {
        const Local *l = lookup(x, e->text);
        if (!l) return unsupported(x, "a name that was not declared"), false;
        out->variable = l->variable, out->ty = l->ty;
        return true;
    }
    case BIND_VARYING: out->variable = x->varying_vars[e->a], out->ty = p->varyings[e->a].ty; return true;
    case BIND_PRIVATE: out->variable = private_variable(x, e->a), out->ty = p->privates[e->a].ty; return true;
    case BIND_POSITION: out->variable = x->position_var, out->ty = T_VEC4; return true;
    case BIND_TARGET: out->variable = x->target_var, out->ty = T_VEC4; return true;
    case BIND_TARGET1: out->variable = x->target1_var, out->ty = T_VEC4; return true;
    case BIND_FRAG_DEPTH: out->variable = fragment_builtin(x, BI_FRAG_DEPTH), out->ty = T_FLOAT; return true;
    default: return unsupported(x, "a write to something that cannot be written"), false;
    }
}

static Value read_place(X *x, const Place *to) {
    return to->image ? image_read(x, to->image_index, to->at) : load_kept(x, to->variable, to->ty, to->word);
}

static void write_place(X *x, const Place *to, uint32_t id) {
    if (to->image) image_write(x, to->image_index, to->at, (Value){ id, (uint8_t)to->ty, KNOWN_NONE, { 0 } });
    else EMIT(&x->code, OP_STORE, to->variable, to->word ? word_of(x, id) : id);
}

static void assignment(X *x, const Assign *a) {
    Value value = evaluate(x, a->value);
    Place to;
    memset(&to, 0, sizeof to);
    if (x->reason || !place(x, a->target, &to)) return;
    if (to.count == 0) {
        if (a->op != A_SET) value = arithmetic(x, a->op - 1, read_place(x, &to), value);
        write_place(x, &to, value.id);
        return;
    }
    Value whole = read_place(x, &to);
    if (a->op != A_SET) value = arithmetic(x, a->op - 1, pick(x, whole, to.components, to.count), value);
    /* One component is an insert; several, a shuffle of the old vector and
       the new one, whose lanes come after the old one's. */
    uint32_t whole_type = type_id(x, to.ty), updated;
    if (to.count == 1) updated = RESULT(&x->code, OP_COMPOSITE_INSERT, whole_type, value.id, whole.id, to.components[0]);
    else {
        uint32_t width = ty_components(to.ty), words[6] = { whole.id, value.id };
        for (uint32_t i = 0; i < width; i++) words[2 + i] = i;
        for (uint32_t lane = 0; lane < to.count; lane++) words[2 + to.components[lane]] = width + lane;
        updated = emit_result(x, &x->code, OP_VECTOR_SHUFFLE, whole_type, words, 2 + width);
    }
    write_place(x, &to, updated);
}

static void conditional(X *x, const Stmt *s) {
    Value cond = evaluate(x, s->expr);
    uint32_t then_label = new_id(x), merge = new_id(x), else_label = s->has_else ? new_id(x) : merge;
    EMIT(&x->code, OP_SELECTION_MERGE, merge, 0);
    EMIT(&x->code, OP_BRANCH_CONDITIONAL, cond.id, then_label, else_label);
    x->terminated = true;
    begin_block(x, then_label);
    scoped(x, s->body);
    bool then_open = !x->terminated, else_open = true;
    branch_to(x, merge);
    if (s->has_else) {
        begin_block(x, else_label);
        scoped(x, s->other);
        else_open = !x->terminated;
        branch_to(x, merge);
    }
    begin_block(x, merge);
    /* With an `else`, the merge is reached only by an arm left open. */
    if (s->has_else && !then_open && !else_open) {
        emit(x, &x->code, OP_UNREACHABLE, 0, 0);
        x->terminated = true;
    }
}

/* A header that says where the loop merges and continues, and whether it
   asks to be unrolled; a block that tests; the body; a continue block. */
static void loop(X *x, const Stmt *s) {
    uint32_t header = new_id(x), test = new_id(x), body = new_id(x), cont = new_id(x), merge = new_id(x);
    branch_to(x, header);
    begin_block(x, header);
    EMIT(&x->code, OP_LOOP_MERGE, merge, cont, s->unroll == UNROLL_YES ? 1u : s->unroll == UNROLL_NO ? 2u : 0u);
    branch_to(x, test);
    begin_block(x, test);
    if (s->expr) {
        Value v = evaluate(x, s->expr);
        EMIT(&x->code, OP_BRANCH_CONDITIONAL, v.id, body, merge);
        x->terminated = true;
    } else branch_to(x, body);
    begin_block(x, body);
    scoped(x, s->body);
    branch_to(x, cont);
    begin_block(x, cont);
    if (s->kind == S_LOOP && s->has_step) assignment(x, &s->assign);
    branch_to(x, header);
    begin_block(x, merge);
    /* With no condition, it leaves only by returning or discarding. */
    if (!s->expr) {
        emit(x, &x->code, OP_UNREACHABLE, 0, 0);
        x->terminated = true;
    }
}

static void statement(X *x, const Stmt *s) {
    switch (s->kind) {
    case S_DECLARE: declare(x, &s->decl); break;
    case S_ASSIGN: assignment(x, &s->assign); break;
    case S_EXPRESSION: evaluate(x, s->expr); break;
    case S_BLOCK: scoped(x, s->body); break;
    case S_DISCARD:
        emit(x, &x->code, OP_KILL, 0, 0);
        x->terminated = true;
        break;
    case S_RETURN:
        if (s->expr) {
            Value v = evaluate(x, s->expr);
            EMIT(&x->code, OP_RETURN_VALUE, v.id);
        } else emit(x, &x->code, OP_RETURN, 0, 0);
        x->terminated = true;
        break;
    case S_CONDITIONAL: conditional(x, s); break;
    case S_LOOP:
        x->depth++;
        if (s->has_init) declare(x, &s->decl);
        loop(x, s);
        pop_scope(x);
        break;
    default: loop(x, s); break;
    }
}

/* ------------------------------------------------------------- functions */

static void begin_function(X *x) {
    x->vars.n = x->code.n = x->locals.n = 0;
    x->depth = 0;
    x->terminated = false;
}

/* The header and parameters, the entry block with the variables first,
   then the rest. */
static void finish_function(X *x, const Vec *head, uint32_t entry) {
    put_words(x, &x->functions, head->items, head->n);
    EMIT(&x->functions, OP_LABEL, entry);
    put_words(x, &x->functions, x->vars.items, x->vars.n);
    put_words(x, &x->functions, x->code.items, x->code.n);
    emit(x, &x->functions, OP_FUNCTION_END, 0, 0);
}

static void emit_function(X *x, uint32_t index) {
    const Function *f = &x->p->functions[index];
    begin_function(x);
    uint32_t n = f->nparams, *signature = arena_alloc(x->a, (2 * n + 1) * 4), *params = signature + n + 1;
    if (!signature) return;
    signature[0] = type_id(x, f->returns);
    for (uint32_t i = 0; i < n; i++) signature[i + 1] = type_id(x, f->params[i].ty);
    uint32_t function_type = intern(x, OP_TYPE_FUNCTION, signature, n + 1), id = x->function_ids[index];
    Vec head = { 0 };
    emit(x, &head, OP_FUNCTION, N(signature[0], id, 0, function_type));
    for (uint32_t i = 0; i < n; i++) params[i] = emit_result(x, &head, OP_FUNCTION_PARAMETER, signature[i + 1], 0, 0);
    uint32_t entry = new_id(x);
    if (x->names) name_of(x, id, f->name);
    /* A parameter is a value in SPIR-V and a variable here: copied into one. */
    for (uint32_t i = 0; i < n; i++) {
        uint32_t variable = new_variable(x, f->params[i].ty, f->params[i].name);
        EMIT(&x->code, OP_STORE, variable, params[i]);
        push_local(x, f->params[i].name, variable, f->params[i].ty, 0);
    }
    scoped(x, f->body);
    if (!x->terminated) emit(x, &x->code, f->returns == T_VOID ? OP_RETURN : OP_UNREACHABLE, 0, 0);
    finish_function(x, &head, entry);
}

static uint32_t emit_main(X *x, const Body *body) {
    begin_function(x);
    uint32_t void_type = type_id(x, T_VOID), function_type = INTERN(OP_TYPE_FUNCTION, void_type), id = new_id(x);
    Vec head = { 0 };
    EMIT(&head, OP_FUNCTION, void_type, id, 0, function_type);
    uint32_t entry = new_id(x);
    /* A depth written on one path is the rasterizer's on the others. */
    if (x->stage == WHERE_FRAGMENT && writes_to(body, BIND_FRAG_DEPTH)) {
        Value coord = load(x, fragment_builtin(x, BI_FRAG_COORD), T_VEC4);
        uint32_t f = type_id(x, T_FLOAT), z = RESULT(&x->code, OP_COMPOSITE_EXTRACT, f, coord.id, 2);
        uint32_t depth = fragment_builtin(x, BI_FRAG_DEPTH);
        EMIT(&x->code, OP_STORE, depth, z);
    }
    scoped(x, *body);
    if (!x->terminated) emit(x, &x->code, OP_RETURN, 0, 0);
    finish_function(x, &head, entry);
    return id;
}

/* ------------------------------------------------------------------ module */

#define CLEAR(p, n) memset((p), 0, (size_t)(n) * sizeof *(p))

static void extension(X *x, Str name) {
    put_word(x, &x->head, (1 + name.n / 4 + 1) << 16 | OP_EXTENSION);
    put_string(x, &x->head, name.p, name.n);
}

const uint32_t *emit_spirv(Ctx *c, Spirv **state, const Program *p, int stage, SpirvSets sets, bool names, size_t *count,
                           const char **reason) {
    X *x = *state;
    Arena *a = c->scratch;
    if (!x) {
        /* What both stages of one compile share: the room, made once. */
        x = arena_alloc(a, sizeof *x);
        if (!x) return 0;
        memset(x, 0, sizeof *x);
        x->a = a;
        uint32_t size = 256;
        x->table = arena_alloc(a, size * sizeof(Slot));
        x->mask = size - 1;
        uint32_t words = p->nattributes + p->nvaryings + p->nblocks + p->ntextures + p->nfunctions * 2 + p->nprivates;
        words += p->nbuffers * 2 + p->nimages + p->nshared + p->nraytrees;
        uint32_t *all = arena_alloc(a, (words + 1) * 4);
        x->function_state = arena_alloc(a, p->nfunctions + 2 * p->nconstants + 1);
        if (!x->table || !all || !x->function_state) return 0;
        x->attribute_vars = all, all += p->nattributes;
        x->varying_vars = all, all += p->nvaryings;
        x->block_vars = all, all += p->nblocks;
        x->texture_vars = all, all += p->ntextures;
        x->function_ids = all, all += p->nfunctions;
        x->private_vars = all, all += p->nprivates;
        x->buffer_vars = all, all += p->nbuffers;
        x->buffer_elements = all, all += p->nbuffers;
        x->image_vars = all, all += p->nimages;
        x->shared_vars = all, all += p->nshared;
        x->raytree_vars = all;
        x->constant_active = (bool *)x->function_state + p->nfunctions;
        x->constant_seen = x->constant_active + p->nconstants;
        *state = x;
    }
    x->p = p;
    x->stage = stage;
    x->sets = sets;
    x->names = names;
    x->modern = p->uses != 0;
    x->caps = 0;
    x->reason = 0;
    x->next_id = 1;
    x->std450 = 0;
    x->entry_points.n = x->execution_modes.n = x->debug.n = x->annotations.n = x->globals.n = x->functions.n = x->head.n = 0;
    x->pool.n = x->interface.n = x->function_order.n = 0;
    x->count = 0;
    CLEAR(x->table, x->mask + 1);
    CLEAR(x->type_ids, T_COUNT);
    CLEAR(x->function_ids, p->nfunctions);
    CLEAR(x->private_vars, p->nprivates);
    CLEAR(x->raytree_vars, p->nraytrees);
    CLEAR(x->function_state, p->nfunctions + 2 * p->nconstants);
    x->position_var = x->target_var = x->target1_var = x->vertex_index_var = x->instance_index_var = 0;
    x->frag_coord_var = x->front_facing_var = x->frag_depth_var = 0;
    x->payload_var = x->indices_var = x->cull_var = 0;
    CLEAR(x->group_vars, GROUP_INPUTS);
    if (stage == WHERE_TASK || stage == WHERE_MESH) needs(x, CAP_MESH);

    const Body *body = &p->stages[stage].body;
    declare_interface(x);
    declare_resources(x);
    /* Only what the stage reaches is written. */
    reach_body(x, *body);
    for (uint32_t i = 0; i < x->function_order.n && !x->reason; i++) emit_function(x, ((uint32_t *)x->function_order.items)[i]);
    uint32_t main_id = x->reason ? 0 : emit_main(x, body);
    if (x->reason) {
        *reason = x->reason;
        return 0;
    }

    /* The entry point, and what the fragment stage says of itself. */
    put_word(x, &x->entry_points, (3 + 2 + x->interface.n) << 16 | OP_ENTRY_POINT);
    put_word(x, &x->entry_points, execution_model[stage]);
    put_word(x, &x->entry_points, main_id);
    put_string(x, &x->entry_points, "main", 4);
    put_words(x, &x->entry_points, x->interface.items, x->interface.n);
    if (stage == WHERE_FRAGMENT) {
        EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, MODE_ORIGIN_UPPER_LEFT);
        if (x->frag_depth_var) EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, MODE_DEPTH_REPLACING);
    }
    if (stage_has_group(stage)) {
        const Stage *st = &p->stages[stage];
        EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, MODE_LOCAL_SIZE, st->threads[0], st->threads[1], st->threads[2]);
        if (stage == WHERE_MESH) {
            EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, MODE_OUTPUT_VERTICES, st->vertices);
            EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, MODE_OUTPUT_PRIMITIVES, st->primitives);
            EMIT(&x->execution_modes, OP_EXECUTION_MODE, main_id, st->topology == TOPOLOGY_LINES ? MODE_OUTPUT_LINES : MODE_OUTPUT_TRIANGLES);
        }
    }
    if (names) name_of(x, main_id, S("main"));

    EMIT(&x->head, OP_CAPABILITY, 1);
    for (int i = 0; i < CAP_COUNT; i++)
        if (x->caps & (1u << i)) EMIT(&x->head, OP_CAPABILITY, capability_number[i]);
    if (x->caps & (1u << CAP_MESH)) extension(x, S("SPV_EXT_mesh_shader"));
    if (x->caps & (1u << CAP_RAY_QUERY)) extension(x, S("SPV_KHR_ray_query"));
    if (x->std450) {
        put_word(x, &x->head, (2 + 4) << 16 | OP_EXT_INST_IMPORT);
        put_word(x, &x->head, x->std450);
        put_string(x, &x->head, "GLSL.std.450", 12);
    }
    EMIT(&x->head, OP_MEMORY_MODEL, 0, 1);
    if (a->failed) return 0;

    const Vec *sections[] = { &x->head, &x->entry_points, &x->execution_modes, &x->debug, &x->annotations, &x->globals, &x->functions };
    size_t total = 5;
    for (unsigned i = 0; i < 7; i++) total += sections[i]->n;
    uint32_t *out = arena_alloc(c->keep, total * 4);
    if (!out) return 0;
    out[0] = 0x07230203u;
    out[1] = x->modern ? VERSION_1_5 : VERSION_1_0;
    out[2] = 0;
    out[3] = x->next_id;
    out[4] = 0;
    size_t at = 5;
    for (unsigned i = 0; i < 7; i++) {
        memcpy(out + at, sections[i]->items, sections[i]->n * 4);
        at += sections[i]->n;
    }
    *count = total;
    return out;
}
