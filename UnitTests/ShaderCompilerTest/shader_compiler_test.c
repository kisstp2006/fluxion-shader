/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The C API from C: the sprite shader compiled to every target and to one,
   its numbers read, a mistake reported, a refusing allocator survived; and
   a compute shader, the file the first argument names, compiled to the
   targets that say it - to DXIL too when the second names DXC's folder,
   and that DXIL kept in a cache and read back from it. */
#include "fluxion_test.h"
#include "fluxion_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t live = 0;
static size_t budget = (size_t)-1;

/* A heap that counts what is live, refuses past a budget, and keeps sixteen
   guard bytes after every block, checked when it comes back: the core is
   held to the sizes it asked for. */
static void *heap(void *context, void *ptr, size_t old_size, size_t new_size) {
    (void)context;
    unsigned char *p = ptr;
    if (p) {
        for (size_t i = 0; i < 16; i++) FX_CHECK(p[old_size + i] == 0xA5);
        FX_CHECK(((uintptr_t)p & 15) == 0);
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
    FX_CHECK(fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    FX_CHECK(m->status == FX_SHADER_OK);
    FX_CHECK(m->log.len == 0 && m->problem_count == 0);

    const fx_shader_output *glsl = &m->outputs[FX_SHADER_GLSL_330];
    FX_CHECK(glsl->kind == FX_SHADER_OUTPUT_TEXT);
    FX_CHECK(has(glsl, 0, "#version 330 core"));
    FX_CHECK(has(glsl, 0, "layout(location = 2) in vec4 tint;"));
    FX_CHECK(has(glsl, 0, "gl_Position = (projection * vec4(world, 0.0, 1.0));"));
    FX_CHECK(has(glsl, 1, "out vec4 fluxion_target;"));
    FX_CHECK(strlen((const char *)glsl->vertex) == glsl->vertex_length);
    FX_CHECK(has(&m->outputs[FX_SHADER_GLSL_ES_300], 0, "#version 300 es"));
    FX_CHECK(has(&m->outputs[FX_SHADER_HLSL_50], 0, "cbuffer Frame : register(b0)"));

    const fx_shader_output *spirv = &m->outputs[FX_SHADER_SPIRV_VULKAN];
    FX_CHECK(spirv->kind == FX_SHADER_OUTPUT_WORDS);
    FX_CHECK(spirv->vertex_length > 5 && ((const uint32_t *)spirv->vertex)[0] == 0x07230203u);
    FX_CHECK(spirv->fragment_length > 5 && ((const uint32_t *)spirv->fragment)[1] == 0x00010000u);

    FX_CHECK(m->attribute_count == 3);
    FX_CHECK(m->attribute_count == 3 && strcmp(m->attributes[1].name.ptr, "placement") == 0);
    FX_CHECK(m->attribute_count == 3 && m->attributes[2].location == 2 && m->attributes[2].type == FX_SHADER_VEC4);
    FX_CHECK(m->block_count == 1);
    if (m->block_count == 1) {
        const fx_shader_block *b = &m->blocks[0];
        FX_CHECK(strcmp(b->name.ptr, "Frame") == 0 && b->slot == 0 && b->size == 80);
        FX_CHECK(b->field_count == 2);
        FX_CHECK(b->fields[0].type == FX_SHADER_MAT4 && b->fields[0].offset == 0 && b->fields[0].default_count == 0);
        FX_CHECK(b->fields[1].offset == 64 && b->fields[1].default_count == 1 && b->fields[1].defaults[0] == 0.5f);
    }
    FX_CHECK(m->texture_count == 1 && m->textures[0].type == FX_SHADER_TEXTURE2D);
    fx_shader_free(m);
}

static void one_target(void) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    for (int t = 0; t < FX_SHADER_TARGET_COUNT; t++)
        FX_CHECK((m->outputs[t].kind != FX_SHADER_OUTPUT_NONE) == (t == FX_SHADER_HLSL_50));
    fx_shader_free(m);
}

/* A second colour: both outputs placed in GLSL, SV_TARGET1 in HLSL; outside the fragment stage it is refused. */
static void two_targets(void) {
    static const char two[] =
        "varying vec2 uv;\n"
        "vertex { uv = vec2(0.0); position = vec4(0.0); }\n"
        "fragment { target = vec4(uv, 0.0, 1.0); target1 = vec4(1.0); }\n";
    fx_shader_options options = fx_shader_default_options();
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(two, sizeof two - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    FX_CHECK(has(&m->outputs[FX_SHADER_GLSL_330], 1, "layout(location = 1) out vec4 fluxion_target1;"));
    FX_CHECK(has(&m->outputs[FX_SHADER_GLSL_ES_300], 1, "layout(location = 0) out vec4 fluxion_target;"));
    FX_CHECK(has(&m->outputs[FX_SHADER_HLSL_50], 1, "float4 fluxion_target1 : SV_TARGET1;"));
    fx_shader_free(m);

    static const char misplaced[] = "vertex { target1 = vec4(1.0); position = vec4(0.0); }\nfragment { target = vec4(1.0); }\n";
    FX_CHECK(fx_shader_compile(misplaced, sizeof misplaced - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "`target1` belongs to the fragment stage") != NULL);
    fx_shader_free(m);
}

/* The colours after the second: written at their own numbers in every target, `target3`, which is left out, in none;
   a name of the program's own where one is declared; and refused where one is read that nothing writes. */
static void more_targets(void) {
    static const char more[] =
        "vertex { position = vec4(0.0); }\n"
        "fragment { target = vec4(0.0); target2 = vec4(2.0); if (target2.x > 1.0) { target7 = vec4(7.0); } }\n";
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_ALL_TARGETS | FX_SHADER_MODERN_TARGETS;
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(more, sizeof more - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    static const int glsls[] = { FX_SHADER_GLSL_330, FX_SHADER_GLSL_ES_300 }, hlsls[] = { FX_SHADER_HLSL_50, FX_SHADER_HLSL_66 };
    for (int i = 0; i < 2; i++) {
        const fx_shader_output *glsl = &m->outputs[glsls[i]], *hlsl = &m->outputs[hlsls[i]];
        FX_CHECK(has(glsl, 1, "layout(location = 0) out vec4 fluxion_target;\nlayout(location = 2) out vec4 fluxion_target2;\nlayout(location = 7) out vec4 fluxion_target7;\n\n"));
        FX_CHECK(has(hlsl, 1, "    float4 fluxion_target : SV_TARGET;\n    float4 fluxion_target2 : SV_TARGET2;\n    float4 fluxion_target7 : SV_TARGET7;\n};"));
        FX_CHECK(has(hlsl, 1, "    float4 fluxion_target7 = float4(0.0, 0.0, 0.0, 0.0);\n"));
        FX_CHECK(has(hlsl, 1, "    fluxion_out.fluxion_target7 = fluxion_target7;\n"));
        FX_CHECK(!has(glsl, 1, "fluxion_target3") && !has(hlsl, 1, "fluxion_target3"));
    }
    FX_CHECK(m->colours == (1u << 0 | 1u << 2 | 1u << 7));
    fx_shader_free(m);

    static const char own[] = "vertex { position = vec4(0.0); }\nfragment { vec4 target2 = vec4(2.0); target = target2; }\n";
    FX_CHECK(fx_shader_compile(own, sizeof own - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    FX_CHECK(m->colours == 1u && !has(&m->outputs[FX_SHADER_HLSL_50], 1, "SV_TARGET2"));
    fx_shader_free(m);

    static const char unwritten[] = "vertex { position = vec4(0.0); }\nfragment { target = target3; }\n";
    FX_CHECK(fx_shader_compile(unwritten, sizeof unwritten - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "2:21: `target3` is read here, and this stage never writes it") != NULL);
    fx_shader_free(m);

    static const char beyond[] = "vertex { position = vec4(0.0); }\nfragment { target = vec4(1.0); target8 = vec4(1.0); }\n";
    FX_CHECK(fx_shader_compile(beyond, sizeof beyond - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "`target8` is not anything this shader declared") != NULL);
    fx_shader_free(m);
}

/* A slot the source does not say is the least that is free, once every one it does say is known. */
static void given_slots(void) {
    static const char drawn[] =
        "attribute mat4 placement;\nattribute vec2 corner : 1;\nattribute vec2 other;\n"
        "uniform First { vec4 a; }\nuniform Second : 0 { vec4 b; }\nuniform Third { vec4 c; }\n"
        "texture2d one;\ntexture2d two : 1;\ntexture2d three;\ntexture2d four : 0;\n"
        "vertex { position = placement * vec4(corner + other, 0.0, 1.0) + a; }\n"
        "fragment { target = b + c + sample(one, vec2(0.0)) + sample(two, vec2(0.0)) + sample(three, vec2(0.0)) + sample(four, vec2(0.0)); }\n";
    fx_shader_options options = fx_shader_default_options();
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(drawn, sizeof drawn - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    /* Four locations in a row for the matrix, past the one at 1; the hole before it for the vec2. */
    FX_CHECK(m->attributes[0].location == 2 && m->attributes[1].location == 1 && m->attributes[2].location == 0);
    FX_CHECK(m->blocks[0].slot == 1 && m->blocks[1].slot == 0 && m->blocks[2].slot == 2);
    FX_CHECK(m->textures[0].slot == 2 && m->textures[1].slot == 1 && m->textures[2].slot == 3 && m->textures[3].slot == 0);
    FX_CHECK(has(&m->outputs[FX_SHADER_HLSL_50], 1, "Texture2D three : register(t3);"));
    FX_CHECK(has(&m->outputs[FX_SHADER_GLSL_330], 0, "layout(location = 2) in mat4 placement;"));
    fx_shader_free(m);

    /* The same slots written out are the same shader. */
    static const char worked[] = "buffer uint a;\nreadonly buffer uint b : 0;\nimage2d r32ui c;\nimage2d r32ui d;\nraytree world;\n"
                                 "compute(8) { ray_query r; ray_begin(r, world, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0); a[0] = b[0]; c[ivec2(0)] = 1u; d[ivec2(0)] = 1u; }\n";
    static const char written[] = "buffer uint a : 1;\nreadonly buffer uint b : 0;\nimage2d r32ui c : 0;\nimage2d r32ui d : 1;\nraytree world : 0;\n"
                                  "compute(8) { ray_query r; ray_begin(r, world, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0); a[0] = b[0]; c[ivec2(0)] = 1u; d[ivec2(0)] = 1u; }\n";
    options.targets = FX_SHADER_MODERN_TARGETS;
    const fx_shader_module *given = NULL, *said = NULL;
    FX_CHECK(fx_shader_compile(worked, sizeof worked - 1, &options, &allocator, &given) == FX_SHADER_OK);
    FX_CHECK(fx_shader_compile(written, sizeof written - 1, &options, &allocator, &said) == FX_SHADER_OK);
    if (given && said) {
        FX_CHECK(given->buffers[0].slot == 1 && given->images[1].slot == 1 && given->raytrees[0].slot == 0);
        const fx_shader_output *left = &given->outputs[FX_SHADER_HLSL_66], *right = &said->outputs[FX_SHADER_HLSL_66];
        FX_CHECK(left->compute_length == right->compute_length && !memcmp(left->compute, right->compute, left->compute_length));
    }
    fx_shader_free(given);
    fx_shader_free(said);

    static const char many[] = "image2d r32ui a;\nimage2d r32ui b;\nimage2d r32ui c;\nimage2d r32ui d;\nimage2d r32ui e;\n"
                               "compute(8) { a[ivec2(0)] = 1u; b[ivec2(0)] = 1u; c[ivec2(0)] = 1u; d[ivec2(0)] = 1u; e[ivec2(0)] = 1u; }\n";
    FX_CHECK(fx_shader_compile(many, sizeof many - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "5:1: an image's slot is 0 to 3") != NULL);
    fx_shader_free(m);
}

/* What is said of a declaration: hints always, the rest when asked. */
static void said_of_things(void) {
    static const char source[] =
        "/* How bright\n * it is. */\n[[range(0, 2), name(\"Bright\\nness\")]] uniform Look { float strength; }\n"
        "[[node(true)]] float half_of(float x) { return x * 0.5; }\n"
        "[[draws]] vertex { position = vec4(half_of(strength)); }\nfragment { target = vec4(1.0); }\n";
    fx_shader_options options = fx_shader_default_options();
    FX_CHECK(!options.describe && !options.library);
    options.targets = 0;
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(source, sizeof source - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    const fx_shader_about *look = &m->blocks[0].about;
    FX_CHECK(look->hint_count == 2 && !look->comment.len && !look->place.line && !m->function_count);
    FX_CHECK(!strcmp(look->hints[0].name.ptr, "range") && look->hints[0].argument_count == 2 && look->hints[0].place.line == 3 && look->hints[0].place.column == 3);
    FX_CHECK(look->hints[0].arguments[1].kind == FX_SHADER_ARGUMENT_NUMBER && look->hints[0].arguments[1].number == 2.0f);
    FX_CHECK(look->hints[1].arguments[0].kind == FX_SHADER_ARGUMENT_TEXT && !strcmp(look->hints[1].arguments[0].text.ptr, "Bright\nness"));
    FX_CHECK(m->about_stages[FX_SHADER_VERTEX].hint_count == 1 && !m->about_stages[FX_SHADER_FRAGMENT].hint_count);
    fx_shader_free(m);

    options.describe = 1;
    FX_CHECK(fx_shader_compile(source, sizeof source - 1, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    FX_CHECK(!strcmp(m->blocks[0].about.comment.ptr, "How bright\nit is.") && m->blocks[0].about.place.line == 3);
    FX_CHECK(m->function_count == 1 && m->functions[0].parameter_count == 1 && m->functions[0].returns == FX_SHADER_FLOAT);
    if (m->function_count == 1) {
        const fx_shader_function *f = &m->functions[0];
        FX_CHECK(f->about.hints[0].arguments[0].kind == FX_SHADER_ARGUMENT_WORD && !strcmp(f->parameters[0].name.ptr, "x"));
        FX_CHECK(!memcmp(source + f->source_offset, "float half_of", 13) && source[f->source_offset + f->source_length - 1] == '}');
    }
    fx_shader_free(m);
}

static void mistakes(void) {
    static const char wrong[] = "vertex {\n    position = vec4(nothing);\n}\nfragment { target = vec4(1.0); }\n";
    fx_shader_options options = fx_shader_default_options();
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(wrong, sizeof wrong - 1, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(m->status == FX_SHADER_COMPILE_FAILED);
    FX_CHECK(m->problem_count >= 1);
    if (m->problem_count) {
        FX_CHECK(m->problems[0].line == 2 && m->problems[0].column == 21);
        FX_CHECK(strstr(m->problems[0].message.ptr, "nothing") != NULL);
    }
    FX_CHECK(strncmp(m->log.ptr, "2:21: ", 6) == 0);
    for (int t = 0; t < FX_SHADER_TARGET_COUNT; t++) FX_CHECK(m->outputs[t].kind == FX_SHADER_OUTPUT_NONE);
    fx_shader_free(m);

    FX_CHECK(fx_shader_compile(NULL, 1, &options, &allocator, &m) == FX_SHADER_INVALID_ARGUMENT);
}

static void tokens(void) {
    static const char source[] = "float x = 1.5;";
    fx_shader_token t[8];
    size_t count = 0;
    uint32_t error = 0, offset = 0;
    FX_CHECK(fx_shader_tokenize(source, sizeof source - 1, t, 8, &count, &error, &offset) == FX_SHADER_OK);
    FX_CHECK(count == 6);
    FX_CHECK(t[1].kind == FX_SHADER_TOKEN_IDENTIFIER && t[1].offset == 6 && t[1].length == 1);
    FX_CHECK(t[3].kind == FX_SHADER_TOKEN_NUMBER && t[3].length == 3);
    FX_CHECK(t[5].kind == FX_SHADER_TOKEN_EOF);
    FX_CHECK(strcmp(fx_shader_token_describe(FX_SHADER_TOKEN_IDENTIFIER), "a name") == 0);
    FX_CHECK(fx_shader_tokenize("a $", 3, t, 8, &count, &error, &offset) == FX_SHADER_COMPILE_FAILED);
    FX_CHECK(error == FX_SHADER_LEX_UNEXPECTED_BYTE && offset == 2);
    FX_CHECK(strcmp(fx_shader_type_spelling(FX_SHADER_VEC3, 2), "float3") == 0);
}

/* Every allocation the compiler makes refused in turn: each refusal is an
   FX_SHADER_OUT_OF_MEMORY with nothing left behind, never a crash. */
static void refusals(const char *source, size_t length, uint32_t targets) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = targets;
    for (size_t limit = 0;; limit += 4096) {
        const fx_shader_module *m = NULL;
        budget = limit;
        int status = fx_shader_compile(source, length, &options, &allocator, &m);
        budget = (size_t)-1;
        if (status == FX_SHADER_OK) {
            fx_shader_free(m);
            break;
        }
        FX_CHECK(status == FX_SHADER_OUT_OF_MEMORY && m == NULL);
        FX_CHECK(live == 0);
    }
    FX_CHECK(live == 0);
}

/* The whole of a file, null-terminated, from malloc; null if it
   cannot be read. */
static char *read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    char *text = NULL;
    size_t used = 0, room = 0, got;
    do {
        if (room - used < 4096) {
            char *grown = realloc(text, room += 65536);
            if (!grown) break;
            text = grown;
        }
        used += got = fread(text + used, 1, room - used - 1, file);
    } while (got);
    fclose(file);
    if (text) text[used] = 0;
    *length = used;
    return text;
}

static void compute(const char *source, size_t length, const char *dxc) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_MODERN_TARGETS | FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);
    if (dxc) options.targets |= FX_SHADER_TARGET_BIT(FX_SHADER_DXIL), options.dxc_directory = dxc;
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(source, length, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    if (m->status != FX_SHADER_OK) printf("%s\n", m->log.ptr);
    FX_CHECK(m->stages == FX_SHADER_STAGE_BIT(FX_SHADER_COMPUTE));
    FX_CHECK(m->groups[FX_SHADER_COMPUTE].x == 64 && m->groups[FX_SHADER_COMPUTE].y == 1);
    FX_CHECK(m->spirv_version == 0x00010500u);
    FX_CHECK(m->features == 0 && m->raytree_count == 0);
    FX_CHECK(m->buffer_count == 2);
    if (m->buffer_count == 2) {
        const fx_shader_buffer *particles = &m->buffers[0];
        FX_CHECK(particles->writable && particles->type == FX_SHADER_VOID && particles->stride == 48);
        FX_CHECK(strcmp(particles->struct_name.ptr, "Particle") == 0 && particles->field_count == 4);
        FX_CHECK(particles->field_count == 4 && particles->fields[3].offset == 36 && particles->fields[3].type == FX_SHADER_UINT);
        FX_CHECK(!m->buffers[1].writable && m->buffers[1].type == FX_SHADER_VEC4 && m->buffers[1].field_count == 0);
    }
    const fx_shader_output *spirv = &m->outputs[FX_SHADER_SPIRV_VULKAN];
    FX_CHECK(spirv->vertex == NULL && spirv->compute_length > 5 && ((const uint32_t *)spirv->compute)[1] == 0x00010500u);
    const fx_shader_output *hlsl = &m->outputs[FX_SHADER_HLSL_66];
    FX_CHECK(hlsl->kind == FX_SHADER_OUTPUT_TEXT && strstr(hlsl->compute, "[numthreads(64, 1, 1)]") != NULL);
    FX_CHECK(strstr(m->outputs[FX_SHADER_HLSL_50].compute, "RWByteAddressBuffer particles : register(u0);") != NULL);
    if (dxc) {
        const fx_shader_output *dxil = &m->outputs[FX_SHADER_DXIL];
        FX_CHECK(dxil->kind == FX_SHADER_OUTPUT_BYTES && dxil->compute_length > 4 && memcmp(dxil->compute, "DXBC", 4) == 0);
    }
    fx_shader_free(m);

    /* GLSL has no compute stage, and says so where it starts. */
    options = fx_shader_default_options();
    FX_CHECK(fx_shader_compile(source, length, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "the glsl_330 target cannot say a compute stage") != NULL);
    FX_CHECK(m->outputs[FX_SHADER_SPIRV_VULKAN].kind == FX_SHADER_OUTPUT_NONE);
    fx_shader_free(m);
}

static void rays(const char *source, size_t length, const char *dxc) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_MODERN_TARGETS;
    if (dxc) options.targets |= FX_SHADER_TARGET_BIT(FX_SHADER_DXIL), options.dxc_directory = dxc;
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(source, length, &options, &allocator, &m) == FX_SHADER_OK);
    if (!m) return;
    FX_CHECK(m->features == FX_SHADER_FEATURE_RAYS);
    FX_CHECK(m->raytree_count == 1 && strcmp(m->raytrees[0].name.ptr, "world") == 0 && m->raytrees[0].slot == 0);
    FX_CHECK(m->spirv_version == 0x00010500u);
    if (dxc) FX_CHECK(m->outputs[FX_SHADER_DXIL].compute_length > 4 && memcmp(m->outputs[FX_SHADER_DXIL].compute, "DXBC", 4) == 0);
    fx_shader_free(m);

    options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);
    FX_CHECK(fx_shader_compile(source, length, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED);
    if (!m) return;
    FX_CHECK(strstr(m->log.ptr, "the hlsl_50 target cannot say a ray query") != NULL);
    FX_CHECK(m->features == 0 && m->raytree_count == 0);
    fx_shader_free(m);
}

/* A cache of one entry that counts what it is asked. */
typedef struct one_entry {
    uint8_t key[32];
    uint8_t *bytes;
    size_t size;
    int hits, stores;
} one_entry;

static bool entry_load(void *context, const uint8_t key[32], const void **bytes, size_t *size) {
    one_entry *entry = context;
    if (!entry->bytes || memcmp(entry->key, key, 32) != 0) return false;
    entry->hits++;
    *bytes = entry->bytes, *size = entry->size;
    return true;
}

static void entry_store(void *context, const uint8_t key[32], const void *bytes, size_t size) {
    one_entry *entry = context;
    free(entry->bytes);
    entry->bytes = malloc(size);
    if (!entry->bytes) return;
    memcpy(entry->key, key, 32), memcpy(entry->bytes, bytes, size);
    entry->size = size, entry->stores++;
}

/* The compute stage's DXIL with the cache given; its bytes copied out, or
   null where it did not compile. */
static uint8_t *dxil_with(const char *source, size_t length, const char *dxc, const fx_shader_cache *cache, size_t *size) {
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_DXIL), options.dxc_directory = dxc, options.dxil_cache = cache;
    const fx_shader_module *m = NULL;
    if (fx_shader_compile(source, length, &options, &allocator, &m) != FX_SHADER_OK || !m) return NULL;
    const fx_shader_output *dxil = &m->outputs[FX_SHADER_DXIL];
    uint8_t *copy = dxil->compute_length ? malloc(dxil->compute_length) : NULL;
    if (copy) memcpy(copy, dxil->compute, dxil->compute_length);
    *size = dxil->compute_length;
    fx_shader_free(m);
    return copy;
}

static void dxil_kept(const char *source, size_t length, const char *dxc) {
    one_entry entry = { 0 };
    fx_shader_cache cache = { &entry, entry_load, NULL, entry_store };
    size_t plain_size = 0, first_size = 0, again_size = 0, mended_size = 0;
    uint8_t *plain = dxil_with(source, length, dxc, NULL, &plain_size);
    uint8_t *first = dxil_with(source, length, dxc, &cache, &first_size);
    FX_CHECK(plain && first && entry.stores == 1 && entry.hits == 0);
    FX_CHECK(first && plain && first_size == plain_size && memcmp(first, plain, plain_size) == 0);
    uint8_t *again = dxil_with(source, length, dxc, &cache, &again_size);
    FX_CHECK(again && entry.hits == 1 && entry.stores == 1 && again_size == plain_size && memcmp(again, plain, plain_size) == 0);
    /* What is under the key and is not DXIL is compiled again, in its place. */
    if (entry.bytes) memcpy(entry.bytes, "nope", 4);
    uint8_t *mended = dxil_with(source, length, dxc, &cache, &mended_size);
    FX_CHECK(mended && entry.stores == 2 && mended_size == plain_size && memcmp(mended, plain, plain_size) == 0);
    /* Each stage of another shader is a key of its own: the sprites' two are compiled and kept. */
    fx_shader_options options = fx_shader_default_options();
    options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_DXIL), options.dxc_directory = dxc, options.dxil_cache = &cache;
    const fx_shader_module *m = NULL;
    FX_CHECK(fx_shader_compile(sprites, sizeof sprites - 1, &options, &allocator, &m) == FX_SHADER_OK && entry.stores == 4);
    if (m) fx_shader_free(m);
    free(plain), free(first), free(again), free(mended), free(entry.bytes);
}

int main(int argc, char **argv) {
    FX_CHECK(fx_shader_abi_version() == FX_SHADER_ABI_VERSION);
    every_target();
    one_target();
    two_targets();
    more_targets();
    given_slots();
    said_of_things();
    mistakes();
    tokens();
    refusals(sprites, sizeof sprites - 1, FX_SHADER_ALL_TARGETS);
    const char *dxc = argc > 3 ? argv[3] : NULL;
    size_t length = 0;
    char *particles = argc > 1 ? read_file(argv[1], &length) : NULL;
    FX_CHECK(particles != NULL);
    if (particles) {
        compute(particles, length, dxc);
        if (dxc) dxil_kept(particles, length, dxc);
        refusals(particles, length, FX_SHADER_MODERN_TARGETS);
        free(particles);
    }
    char *followed = argc > 2 ? read_file(argv[2], &length) : NULL;
    FX_CHECK(followed != NULL);
    if (followed) {
        rays(followed, length, dxc);
        refusals(followed, length, FX_SHADER_MODERN_TARGETS);
        free(followed);
    }
    FX_CHECK(live == 0);
    return fx_test_result("fluxion-shader C tests");
}
