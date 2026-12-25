/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/*
 * Fluxion Shader - the C core.
 *
 * One shader source in, written out as GLSL 3.30 core, GLSL ES 3.00, HLSL
 * for shader models 5.0 and 6.6, DXIL and SPIR-V for Vulkan, with the
 * numbers a pipeline is described with beside them: which location each
 * attribute is at, which slot each block, texture, buffer and image is bound
 * to, where each field starts, how large a group of threads is. The Zig
 * module, the C3 module and the C# binding are this, so every one of them
 * writes the same bytes for the same source.
 *
 *   fx_shader_options options = fx_shader_default_options();
 *   options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);  // the one wanted
 *   const fx_shader_module *m;
 *   int status = fx_shader_compile(source, length, &options, &allocator, &m);
 *   if (status == FX_SHADER_COMPILE_FAILED) puts(m->log.ptr);  // line:column: what
 *   ...
 *   fx_shader_free(m);
 *
 * Conventions
 *   - Nothing allocates except through the fx_shader_allocator handed in;
 *     a module is one free away from gone.
 *   - Every string a module holds is null-terminated, and its `len` does not
 *     count the terminator.
 *   - A target not asked for is FX_SHADER_OUTPUT_NONE: ask for the backend
 *     that runs, and only it is written.
 */
#ifndef FLUXION_SHADER_H
#define FLUXION_SHADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fluxion_basics.h"

#if !defined(FX_SHADER_SHARED)
# define FX_SHADER_API
#elif defined(FX_SHADER_BUILD)
# define FX_SHADER_API FX_EXPORT
#else
# define FX_SHADER_API FX_IMPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define FX_SHADER_ABI_VERSION 5u

typedef enum fx_shader_status {
    FX_SHADER_OK = 0,
    /* The source is wrong, or a target cannot say it: the module's log and
       problems say what and where. */
    FX_SHADER_COMPILE_FAILED = 1,
    /* The allocator refused. No module. */
    FX_SHADER_OUT_OF_MEMORY = 2,
    /* A null pointer where one is needed. */
    FX_SHADER_INVALID_ARGUMENT = 3
} fx_shader_status;

/* realloc(ptr, old_size, new_size): new_size 0 frees and returns null; ptr
   null allocates. Memory comes back aligned to 16. Null is a refusal. */
typedef void *(*fx_shader_realloc_fn)(void *context, void *ptr, size_t old_size, size_t new_size);
typedef struct fx_shader_allocator {
    fx_shader_realloc_fn realloc_fn;
    void *context;
} fx_shader_allocator;

/* The targets, by number. A vertex and a fragment stage with nothing newer
   is written by every one; a compute, task or mesh stage, a buffer, an
   image, shared memory, an atomic, a barrier, a wave operation, a table or a
   ray query only by HLSL 6.6, DXIL and SPIR-V - and, for a compute stage
   without a task's, a mesh's, a wave's, a table's or a ray's, by HLSL 5.0. A target that
   cannot say a shader fails it, saying what and where. */
typedef enum fx_shader_target {
    FX_SHADER_GLSL_330 = 0,     /* desktop OpenGL 3.3 */
    FX_SHADER_GLSL_ES_300 = 1,  /* WebGL 2, OpenGL ES 3.0 */
    FX_SHADER_HLSL_50 = 2,      /* Direct3D 11: shader model 5.0 */
    FX_SHADER_SPIRV_VULKAN = 3, /* Vulkan: SPIR-V 1.0, or 1.5 for anything newer; one module per stage */
    FX_SHADER_HLSL_66 = 4,      /* Direct3D 12: shader model 6.6, the text DXC compiles */
    FX_SHADER_DXIL = 5,         /* Direct3D 12: that HLSL compiled for shader model 6.5 and signed by DXC, on Windows */
    FX_SHADER_TARGET_COUNT = 6
} fx_shader_target;
#define FX_SHADER_TARGET_BIT(target) (1u << (target))
/* The four targets every shader of a vertex and a fragment stage has. */
#define FX_SHADER_ALL_TARGETS 0xFu
/* The text and words of a shader with anything newer. */
#define FX_SHADER_MODERN_TARGETS (FX_SHADER_TARGET_BIT(FX_SHADER_SPIRV_VULKAN) | FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_66))

/* The stages, by number. */
typedef enum fx_shader_stage {
    FX_SHADER_VERTEX = 0,
    FX_SHADER_FRAGMENT = 1,
    FX_SHADER_COMPUTE = 2,
    FX_SHADER_TASK = 3, /* Direct3D's amplification stage */
    FX_SHADER_MESH = 4,
    FX_SHADER_STAGE_COUNT = 5
} fx_shader_stage;
#define FX_SHADER_STAGE_BIT(stage) (1u << (stage))

/* Every type the language has, in the order of the Zig module's `Type`. */
typedef enum fx_shader_type {
    FX_SHADER_VOID, FX_SHADER_BOOL, FX_SHADER_INT, FX_SHADER_FLOAT,
    FX_SHADER_VEC2, FX_SHADER_VEC3, FX_SHADER_VEC4,
    FX_SHADER_MAT2, FX_SHADER_MAT3, FX_SHADER_MAT4,
    FX_SHADER_UINT, FX_SHADER_IVEC2, FX_SHADER_IVEC3, FX_SHADER_IVEC4,
    FX_SHADER_UVEC2, FX_SHADER_UVEC3, FX_SHADER_UVEC4,
    FX_SHADER_TEXTURE2D, FX_SHADER_TEXTURE2D_SHADOW, FX_SHADER_TEXTURE3D,
    FX_SHADER_TEXTURE2D_ARRAY, FX_SHADER_TEXTURE_CUBE,
    FX_SHADER_IMAGE2D, FX_SHADER_IMAGE3D, FX_SHADER_IMAGE2D_ARRAY,
    FX_SHADER_SAMPLER, /* the table's samplers, `sampler samplers[];` */
    FX_SHADER_RAYTREE, /* the triangles rays are followed through, `raytree world : 0;` */
    FX_SHADER_RAY_QUERY, /* a ray being followed, a local; never in a module's lists */
    FX_SHADER_TYPE_COUNT
} fx_shader_type;

/* What a writable image holds, as the source names it after `image2d`. */
typedef enum fx_shader_image_format {
    FX_SHADER_RGBA32F, FX_SHADER_RGBA16F, FX_SHADER_RGBA8, FX_SHADER_RGBA8_SNORM,
    FX_SHADER_RG32F, FX_SHADER_RG16F, FX_SHADER_R32F, FX_SHADER_R16F,
    FX_SHADER_R11G11B10F, FX_SHADER_RGB10A2,
    FX_SHADER_RGBA32UI, FX_SHADER_RG32UI, FX_SHADER_R32UI, FX_SHADER_RGBA32I, FX_SHADER_R32I,
    FX_SHADER_IMAGE_FORMAT_COUNT
} fx_shader_image_format;

/* Where a program keeps the DXIL DXC wrote, which takes it a second or more
   for a large stage, so that the same stage compiled again is read back: under
   a SHA-256 of what DXC is given (the stage's HLSL 6.6, its shader model and
   DXC's arguments). Its fields are those Fluxion RHI's fx_rhi_shader_cache
   starts with, so one cache can be handed to both. The hooks are called from
   the thread that compiles, which may be any. */
typedef struct fx_shader_cache {
    void *context;
    /* The bytes under key, which stay the cache's until release; false: none. */
    bool (*load)(void *context, const uint8_t key[32], const void **bytes, size_t *size);
    void (*release)(void *context, const void *bytes); /* may be NULL */
    void (*store)(void *context, const uint8_t key[32], const void *bytes, size_t size);
} fx_shader_cache;

typedef struct fx_shader_options {
    /* FX_SHADER_TARGET_BIT of each target to write; 0 checks the source
       and writes nothing, which is what an editor wants for its problems. */
    uint32_t targets;
    /* SPIR-V: the descriptor set of every uniform block (0) and of every
       texture (1). Binding = slot within it. */
    uint32_t uniform_set;
    uint32_t texture_set;
    /* SPIR-V: OpName on everything, so a disassembly reads like the source. */
    uint32_t debug_names;
    /* The fragment stage gives no colour, only depth: a shadow map, a prepass. */
    uint32_t depth_only;
    /* SPIR-V: the set of every buffer, readonly or writable, at binding =
       slot (0 to 7), and of every image, at binding 8 + slot (2). The
       table's set (3): its samplers at binding 0, its textures at binding 1.
       A raytree at slot n is binding 12 + n of the storage set.
       HLSL: buffer slot n is u<n>, image slot n u<8+n>, the table t0 and s0
       of space 1, a raytree t<n> of space 2; everything else is in space 0. */
    uint32_t storage_set;
    uint32_t bindless_set;
    /* For a program that shows the shader to somebody: the module says where
       each thing it lists is and what the comment above it says, and lists
       the functions. Off, those are zero and empty, and cost nothing. */
    uint32_t describe;
    /* The source is functions for other shaders to take in, and what they
       need: no stage is asked for, and nothing is wrong with what is declared
       and never used. With `describe`, a module lists the functions. */
    uint32_t library;
    /* DXIL: the folder dxcompiler.dll and dxil.dll are in, UTF-8; null for
       the one this library is in, then wherever Windows looks. */
    const char *dxc_directory;
    /* DXIL: where what DXC wrote is kept between compiles; null for nowhere. */
    const fx_shader_cache *dxil_cache;
} fx_shader_options;

/* The four targets of every shader, the sets 0, 1, 2 and 3, no names, a
   colour, nothing described, not a library, DXC beside this library, no cache. */
FX_SHADER_API fx_shader_options fx_shader_default_options(void);

typedef struct fx_shader_string {
    const char *ptr;
    size_t len;
} fx_shader_string;

typedef enum fx_shader_output_kind {
    FX_SHADER_OUTPUT_NONE = 0,
    FX_SHADER_OUTPUT_TEXT = 1,  /* each stage's is char, null-terminated; lengths in bytes */
    FX_SHADER_OUTPUT_WORDS = 2, /* each stage's is uint32_t; lengths in words */
    FX_SHADER_OUTPUT_BYTES = 3  /* each stage's is a DXIL container; lengths in bytes */
} fx_shader_output_kind;

/* One target's writing of each stage the source has; null and 0 for one it
   has not. */
typedef struct fx_shader_output {
    uint32_t kind;
    const void *vertex;
    size_t vertex_length;
    const void *fragment;
    size_t fragment_length;
    const void *compute;
    size_t compute_length;
    const void *task;
    size_t task_length;
    const void *mesh;
    size_t mesh_length;
} fx_shader_output;

/* Somewhere in the source: bytes from its start, and the line and the column,
   in characters, from one. All zero where nothing is said. */
typedef struct fx_shader_place {
    uint32_t offset;
    uint32_t line;
    uint32_t column;
} fx_shader_place;

typedef enum fx_shader_argument_kind {
    FX_SHADER_ARGUMENT_NUMBER = 0, /* `0.5`, `-1` */
    FX_SHADER_ARGUMENT_TEXT = 1,   /* `"Base colour"` */
    FX_SHADER_ARGUMENT_WORD = 2    /* `linear`, `true` */
} fx_shader_argument_kind;

typedef struct fx_shader_hint_argument {
    uint32_t kind;         /* an fx_shader_argument_kind */
    float number;          /* a number's; 0 for the others */
    fx_shader_string text; /* a text without its quotes, a word, a number as it is written */
    fx_shader_place place;
} fx_shader_hint_argument;

/* `[[range(0, 1), name("Roughness")]]` before a declaration is two of these.
   The compiler knows none of them and changes nothing by them: they are for
   whoever reads the module, who says so, at `place`, of one it does not know. */
typedef struct fx_shader_hint {
    fx_shader_string name;
    const fx_shader_hint_argument *arguments;
    size_t argument_count;
    fx_shader_place place;
} fx_shader_hint;

/* What the source says of something it declares, beside what it is. */
typedef struct fx_shader_about {
    const fx_shader_hint *hints; /* in the order they are written */
    size_t hint_count;
    fx_shader_string comment;    /* with `describe`: the comment right above, a line of it to a line, without what marks it as one */
    fx_shader_place place;       /* with `describe`: the declared name, a stage's word */
} fx_shader_about;

typedef struct fx_shader_attribute {
    fx_shader_string name;
    uint32_t type;
    uint32_t location; /* layout(location = n), ATTRn, Location n */
    fx_shader_about about;
} fx_shader_attribute;

typedef struct fx_shader_field {
    fx_shader_string name;
    uint32_t type;           /* of the field, or of each element of an array */
    uint32_t count;          /* elements, for an array; 0 for one value */
    uint32_t offset;         /* bytes from the block's start, under std140 */
    uint32_t default_count;  /* floats in `defaults`, 0 when it says nothing */
    const float *defaults;   /* `float strength = 0.5;`: one per component */
    fx_shader_about about;
} fx_shader_field;

typedef struct fx_shader_block {
    fx_shader_string name;
    uint32_t slot;
    uint32_t size; /* bytes, a multiple of sixteen */
    const fx_shader_field *fields;
    size_t field_count;
    fx_shader_about about;
} fx_shader_block;

typedef struct fx_shader_texture {
    fx_shader_string name;
    uint32_t slot;     /* 0 for the table's */
    uint32_t type;     /* one of the FX_SHADER_TEXTURE* types, or FX_SHADER_SAMPLER */
    uint32_t bindless; /* `texture2d pictures[];`, `sampler samplers[];`: the table's */
    fx_shader_about about;
} fx_shader_texture;

/* A storage buffer: of a type's values, or of a struct's. */
typedef struct fx_shader_buffer {
    fx_shader_string name;
    uint32_t slot;                /* 0 to 7, of the storage slots */
    uint32_t writable;            /* 0 for a `readonly buffer` */
    uint32_t bindless;            /* always 0: the table holds textures and samplers */
    uint32_t type;                /* the element's; FX_SHADER_VOID when it is a struct */
    uint32_t stride;              /* bytes from one element to the next, under std430 */
    fx_shader_string struct_name; /* empty unless it is a struct */
    const fx_shader_field *fields; /* the struct's, offsets under std430 */
    size_t field_count;
    fx_shader_about about;
} fx_shader_buffer;

/* A writable image. */
typedef struct fx_shader_image {
    fx_shader_string name;
    uint32_t slot;
    uint32_t type;   /* one of the FX_SHADER_IMAGE* types */
    uint32_t format; /* an fx_shader_image_format */
    fx_shader_about about;
} fx_shader_image;

/* What rays are followed through: a top level acceleration structure. */
typedef struct fx_shader_raytree {
    fx_shader_string name;
    uint32_t slot; /* 0: there is one */
    fx_shader_about about;
} fx_shader_raytree;

typedef struct fx_shader_parameter {
    fx_shader_string name;
    uint32_t type;
    fx_shader_about about;
} fx_shader_parameter;

/* A function the source has, whether a stage calls it or not. */
typedef struct fx_shader_function {
    fx_shader_string name;
    uint32_t returns; /* a type; FX_SHADER_VOID for one that gives nothing back */
    const fx_shader_parameter *parameters;
    size_t parameter_count;
    /* All of it, from its type to its closing brace: bytes of the source. */
    uint32_t source_offset;
    uint32_t source_length;
    fx_shader_about about;
} fx_shader_function;

/* What a shader asks of a device beyond its shader model and its SPIR-V. */
typedef enum fx_shader_feature {
    /* It follows rays: Direct3D 12's inline raytracing (tier 1.1), Vulkan's
       VK_KHR_ray_query. Without it, the shader is not made. */
    FX_SHADER_FEATURE_RAYS = 1u << 0
} fx_shader_feature;

/* How many threads a group of a compute, task or mesh stage is. */
typedef struct fx_shader_group {
    uint32_t x, y, z;
} fx_shader_group;

typedef enum fx_shader_topology {
    FX_SHADER_TRIANGLES = 0,
    FX_SHADER_LINES = 1
} fx_shader_topology;

/* One message, as data: where, from one, and what. `message` is the text
   after `line:column: ` in the log. */
typedef struct fx_shader_problem {
    uint32_t offset;
    uint32_t line;
    uint32_t column;
    fx_shader_string message;
} fx_shader_problem;

typedef struct fx_shader_module {
    /* What fx_shader_compile returned: FX_SHADER_OK or FX_SHADER_COMPILE_FAILED. */
    uint32_t status;
    /* By target number. */
    fx_shader_output outputs[FX_SHADER_TARGET_COUNT];
    /* In the order the source declared them; empty unless it compiled. */
    const fx_shader_attribute *attributes;
    size_t attribute_count;
    const fx_shader_block *blocks;
    size_t block_count;
    const fx_shader_texture *textures;
    size_t texture_count;
    /* Everything wrong, as a reader would want it printed: each message
       with its line under it and a caret at the column. Empty when nothing
       was. */
    fx_shader_string log;
    const fx_shader_problem *problems;
    size_t problem_count;
    /* What the stages are and want; empty unless it compiled. */
    uint32_t stages;                     /* FX_SHADER_STAGE_BIT of each the source has */
    fx_shader_group groups[FX_SHADER_STAGE_COUNT]; /* by stage; zero for a vertex or fragment stage */
    uint32_t mesh_vertices;              /* the most a mesh stage writes of each */
    uint32_t mesh_primitives;
    uint32_t mesh_topology;              /* an fx_shader_topology */
    uint32_t shared_bytes;               /* group-shared memory */
    uint32_t payload_bytes;              /* what a task stage hands its mesh stage */
    uint32_t spirv_version;              /* 0x00010000 or 0x00010500, as the SPIR-V says */
    const fx_shader_buffer *buffers;
    size_t buffer_count;
    const fx_shader_image *images;
    size_t image_count;
    uint32_t features;                   /* FX_SHADER_FEATURE_* of each it asks for */
    const fx_shader_raytree *raytrees;
    size_t raytree_count;
    uint32_t colours;                    /* 1u << n: the fragment stage writes colour n, `target`, `target1` to `target7` */
    fx_shader_about about_stages[FX_SHADER_STAGE_COUNT]; /* by stage; empty for one the source has not */
    /* With `describe`: every function whose first line could be read, in the
       order of the source, whether it compiled or not. */
    const fx_shader_function *functions;
    size_t function_count;
} fx_shader_module;

FX_SHADER_API uint32_t fx_shader_abi_version(void);

/* Compile `source`. FX_SHADER_OK and FX_SHADER_COMPILE_FAILED both give a
   module, which fx_shader_free gives back; FX_SHADER_OUT_OF_MEMORY and
   FX_SHADER_INVALID_ARGUMENT give none. */
FX_SHADER_API int fx_shader_compile(const char *source, size_t length, const fx_shader_options *options,
                                    const fx_shader_allocator *allocator, const fx_shader_module **module);
FX_SHADER_API void fx_shader_free(const fx_shader_module *module);

/* ----------------------------------------------------------------- tokens */

/* Token kinds, in the order of the Zig module's `lex.Kind`. */
typedef enum fx_shader_token_kind {
    FX_SHADER_TOKEN_IDENTIFIER = 41,
    FX_SHADER_TOKEN_NUMBER = 42,
    FX_SHADER_TOKEN_EOF = 58,
    FX_SHADER_TOKEN_TEXT = 59 /* `"Base colour"`, its quotes with it: a hint's argument */
} fx_shader_token_kind;

typedef struct fx_shader_token {
    uint32_t kind;
    uint32_t offset;
    uint32_t length;
} fx_shader_token;

typedef enum fx_shader_lex_error {
    FX_SHADER_LEX_UNEXPECTED_BYTE = 1,
    FX_SHADER_LEX_MALFORMED_NUMBER = 2,
    FX_SHADER_LEX_UNTERMINATED_COMMENT = 3,
    FX_SHADER_LEX_UNTERMINATED_TEXT = 4
} fx_shader_lex_error;

/* The tokens of `source`, ending with one FX_SHADER_TOKEN_EOF, into
   `tokens`: *count is how many there are, of which the first `capacity` are
   written - call again with more room when it is larger. On a mistake,
   FX_SHADER_COMPILE_FAILED with *error (an fx_shader_lex_error) and
   *error_offset. Never more than length + 1 tokens. */
FX_SHADER_API int fx_shader_tokenize(const char *source, size_t length, fx_shader_token *tokens, size_t capacity,
                                     size_t *count, uint32_t *error, uint32_t *error_offset);

/* What a message calls a token kind: "`(`", "a name", "the end of the source". */
FX_SHADER_API const char *fx_shader_token_describe(uint32_t kind);
/* A type as the source (0), GLSL (1) or HLSL (2) spells it; "" out of range. */
FX_SHADER_API const char *fx_shader_type_spelling(uint32_t type, uint32_t language);

#ifdef __cplusplus
}
#endif
#endif
