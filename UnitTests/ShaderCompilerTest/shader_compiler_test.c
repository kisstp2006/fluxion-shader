/* SPDX-License-Identifier: BSL-1.0 */
/* The C API from C: the sprite shader compiled to every target and to one,
   its numbers read, a mistake reported, a refusing allocator survived. */
#include "fluxion_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
#define CHECK(x)                                                                  \
    do {                                                                          \
        if (!(x)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static size_t live = 0;
static size_t budget = (size_t)-1;

/* A heap that counts what is live, refuses past a budget, and keeps sixteen
   guard bytes after every block, checked when it comes back: the core is
   held to the sizes it asked for. */
static void *heap(void *context, void *ptr, size_t old_size, size_t new_size) {
    (void)context;
    unsigned char *p = ptr;
    if (p) {
        for (size_t i = 0; i < 16; i++) CHECK(p[old_size + i] == 0xA5);
        CHECK(((uintptr_t)p & 15) == 0);
    }
    if (!new_size) {
        live -= old_size;
        free(p);
        return NULL;
    }
    if (new_size > old_size && new_size - old_size > budget) return NULL;
    if (new_size > old_size) budget -= new_size - old_size;
    p = realloc(p, new_size + 16);
    if (!p) return NULL;
    live += new_size - old_size;
    memset(p + new_size, 0xA5, 16);
    return p;
}

static const fx_shader_allocator allocator = {heap, NULL};

static const char sprites[] =
    "attribute vec2 corner : 0;\n"
    "attribute vec4 placement : 1;\n"
    "attribute vec4 tint : 2;\n"
    "varying vec2 uv;\n"
    "varying vec4 colour;\n"
    "uniform Frame : 0 {\n"
    "    mat4 projection;\n"
    "    float strength = 0.5;\n"
    "}\n"
    "texture2d atlas : 0;\n"
    "vertex {\n"
    "    vec2 world = placement.xy + corner * placement.zw;\n"
    "    uv = corner;\n"
    "    colour = tint;\n"
    "    position = projection * vec4(world, 0.0, 1.0);\n"
    "}\n"
    "fragment {\n"
    "    target = sample(atlas, uv) * colour * strength;\n"
    "}\n";

static int has(const fx_shader_output *o, int fragment, const char *needle) {
    return strstr((const char *)(fragment ? o->fragment : o->vertex), needle) != NULL;
}

static void every_target(void) {
    fx_shader_options options = fx_shader_default_options();
    const fx_shader_module *m = NULL;
    CHECK(fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    CHECK(m->status == FX_SHADER_OK);
    CHECK(m->log.len == 0 && m->problem_count == 0);

    const fx_shader_output *glsl = &m->outputs[FX_SHADER_GLSL_330];
    CHECK(glsl->kind == FX_SHADER_OUTPUT_TEXT);
    CHECK(has(glsl, 0, "#version 330 core"));
    CHECK(has(glsl, 0, "layout(location = 2) in vec4 tint;"));
    CHECK(has(glsl, 0, "gl_Position = (projection * vec4(world, 0.0, 1.0));"));
    CHECK(has(glsl, 1, "out vec4 fluxion_target;"));
    CHECK(strlen((const char *)glsl->vertex) == glsl->vertex_length);
    CHECK(has(&m->outputs[FX_SHADER_GLSL_ES_300], 0, "#version 300 es"));
    CHECK(has(&m->outputs[FX_SHADER_HLSL_50], 0, "cbuffer Frame : register(b0)"));

    const fx_shader_output *spirv = &m->outputs[FX_SHADER_SPIRV_VULKAN];
    CHECK(spirv->kind == FX_SHADER_OUTPUT_WORDS);
    CHECK(spirv->vertex_length > 5 && ((const uint32_t *)spirv->vertex)[0] == 0x07230203u);
    CHECK(spirv->fragment_length > 5 && ((const uint32_t *)spirv->fragment)[1] == 0x00010000u);

    CHECK(m->attribute_count == 3);
    CHECK(m->attribute_count == 3 && strcmp(m->attributes[1].name.ptr, "placement") == 0);
    CHECK(m->attribute_count == 3 && m->attributes[2].location == 2 && m->attributes[2].type == FX_SHADER_VEC4);
    CHECK(m->block_count == 1);
    if (m->block_count == 1) {
        const fx_shader_block *b = &m->blocks[0];
        CHECK(strcmp(b->name.ptr, "Frame") == 0 && b->slot == 0 && b->size == 80);
        CHECK(b->field_count == 2);
        CHECK(b->fields[0].type == FX_SHADER_MAT4 && b->fields[0].offset == 0 && b->fields[0].default_count == 0);
        CHECK(b->fields[1].offset == 64 && b->fields[1].default_count == 1 && b->fields[1].defaults[0] == 0.5f);
    }
    CHECK(m->texture_count == 1 && m->textures[0].type == FX_SHADER_TEXTURE2D);
    fx_shader_free(m);
}

static void one_target(void) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);
    const fx_shader_module *m = NULL;
    CHECK(fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    for (int t = 0; t < FX_SHADER_TARGET_COUNT; t++)
        CHECK((m->outputs[t].kind != FX_SHADER_OUTPUT_NONE) == (t == FX_SHADER_HLSL_50));
    fx_shader_free(m);
}

static void mistakes(void) {
    static const char wrong[] = "vertex {\n    position = vec4(nothing);\n}\nfragment { target = vec4(1.0); }\n";
    fx_shader_options options = fx_shader_default_options();
    const fx_shader_module *m = NULL;
    CHECK(fx_shader_compile(wrong, sizeof wrong - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    CHECK(m->status == FX_SHADER_COMPILE_FAILED);
    CHECK(m->problem_count >= 1);
    if (m->problem_count) {
        CHECK(m->problems[0].line == 2 && m->problems[0].column == 21);
        CHECK(strstr(m->problems[0].message.ptr, "nothing") != NULL);
    }
    CHECK(strncmp(m->log.ptr, "2:21: ", 6) == 0);
    for (int t = 0; t < FX_SHADER_TARGET_COUNT; t++) CHECK(m->outputs[t].kind == FX_SHADER_OUTPUT_NONE);
    fx_shader_free(m);

    CHECK(fx_shader_compile(NULL, 1, &options, &allocator, &m) == FX_SHADER_INVALID_ARGUMENT);
}

static void tokens(void) {
    static const char source[] = "float x = 1.5;";
    fx_shader_token t[8];
    size_t count = 0;
    uint32_t error = 0, offset = 0;
    CHECK(fx_shader_tokenize(source, sizeof source - 1, t, 8, &count, &error, &offset) == FX_SHADER_OK);
    CHECK(count == 6);
    CHECK(t[1].kind == FX_SHADER_TOKEN_IDENTIFIER && t[1].offset == 6 && t[1].length == 1);
    CHECK(t[3].kind == FX_SHADER_TOKEN_NUMBER && t[3].length == 3);
    CHECK(t[5].kind == FX_SHADER_TOKEN_EOF);
    CHECK(strcmp(fx_shader_token_describe(FX_SHADER_TOKEN_IDENTIFIER), "a name") == 0);
    CHECK(fx_shader_tokenize("a $", 3, t, 8, &count, &error, &offset) == FX_SHADER_COMPILE_FAILED);
    CHECK(error == FX_SHADER_LEX_UNEXPECTED_BYTE && offset == 2);
    CHECK(strcmp(fx_shader_type_spelling(FX_SHADER_VEC3, 2), "float3") == 0);
}

/* Every allocation the compiler makes refused in turn: each refusal is an
   FX_SHADER_OUT_OF_MEMORY with nothing left behind, never a crash. */
static void refusals(void) {
    fx_shader_options options = fx_shader_default_options();
    for (size_t limit = 0;; limit += 4096) {
        const fx_shader_module *m = NULL;
        budget = limit;
        int status = fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m);
        budget = (size_t)-1;
        if (status == FX_SHADER_OK) {
            fx_shader_free(m);
            break;
        }
        CHECK(status == FX_SHADER_OUT_OF_MEMORY && m == NULL);
        CHECK(live == 0);
    }
    CHECK(live == 0);
}

int main(void) {

    CHECK(fx_shader_abi_version() == FX_SHADER_ABI_VERSION);
    every_target();
    one_target();
    mistakes();
    tokens();
    refusals();
    CHECK(live == 0);
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("fluxion-shader C tests passed");
    return 0;
}
