// SPDX-License-Identifier: MIT OR Apache-2.0
// The C3 module: the sprite shader to every target and to one, a mistake,
// the tokens, a compute shader of the corpus and one that follows rays to the
// targets that say them, and DXIL read from a cache with no DXC loaded.
// Run with `zig build test-c3 -Dc3c=<path to c3c>`.
module fluxion::shadercompiler::tests;
import fluxion::shadercompiler;
import std::core::test;

const String SPRITES = `attribute vec2 corner : 0;
attribute vec4 placement : 1;
attribute vec4 tint : 2;
varying vec2 uv;
varying vec4 colour;
uniform Frame : 0 {
    mat4 projection;
    float strength = 0.5;
}
texture2d atlas : 0;
vertex {
    vec2 world = placement.xy + corner * placement.zw;
    uv = corner;
    colour = tint;
    position = projection * vec4(world, 0.0, 1.0);
}
fragment {
    target = sample(atlas, uv) * colour * strength;
}
`;

const String PARTICLES = (String)$embed("../../src/corpus/particles.fxs");
const String RAYS = (String)$embed("../../src/corpus/rays.fxs");

fn void every_target() @test
{
	shadercompiler::Module* m = shadercompiler::compile(SPRITES)!!;
	defer m.free();
	assert(shadercompiler::abi_version() == shadercompiler::ABI_VERSION);
	assert(m.log_text().len == 0);
	assert(m.text(shadercompiler::GLSL_330, VERTEX).contains("#version 330 core"));
	assert(m.text(shadercompiler::GLSL_330, VERTEX).contains("gl_Position = (projection * vec4(world, 0.0, 1.0));"));
	assert(m.text(shadercompiler::GLSL_ES_300, FRAGMENT).contains("#version 300 es"));
	assert(m.text(shadercompiler::HLSL_50, VERTEX).contains("cbuffer Frame : register(b0)"));
	uint[] words = m.words(shadercompiler::SPIRV_VULKAN, FRAGMENT);
	assert(words.len > 5 && words[0] == 0x07230203);
	assert(m.attribute_list().len == 3 && m.attribute_list()[1].name.str() == "placement" && m.attribute_list()[2].location == 2);
	shadercompiler::Block b = m.block_list()[0];
	assert(b.name.str() == "Frame" && b.size == 80 && b.field_list().len == 2);
	assert(b.field_list()[1].offset == 64 && b.field_list()[1].default_values() == (float[]){ 0.5 });
	assert(m.texture_list().len == 1 && m.texture_list()[0].name.str() == "atlas");
}

fn void one_target() @test
{
	shadercompiler::Options o = shadercompiler::default_options();
	o.targets = 1 << shadercompiler::SPIRV_VULKAN;
	shadercompiler::Module* m = shadercompiler::compile(SPRITES, o)!!;
	defer m.free();
	assert(m.text(shadercompiler::GLSL_330, VERTEX).len == 0);
	assert(m.words(shadercompiler::SPIRV_VULKAN, VERTEX).len > 5);
}

fn void mistakes() @test
{
	String wrong = "vertex {\n    position = vec4(nothing);\n}\nfragment { target = vec4(1.0); }\n";
	test::@error(shadercompiler::compile(wrong), shadercompiler::COMPILE_FAILED);
	shadercompiler::Module* m = shadercompiler::compile_module(wrong)!!;
	defer m.free();
	assert(!m.ok());
	assert(m.log_text().starts_with("2:21: "));
	assert(m.problem_list()[0].line == 2 && m.problem_list()[0].column == 21 && m.problem_list()[0].message.str().contains("nothing"));
}

fn void compute() @test
{
	shadercompiler::Options o = shadercompiler::default_options();
	o.targets = shadercompiler::MODERN_TARGETS | 1 << shadercompiler::HLSL_50;
	shadercompiler::Module* m = shadercompiler::compile(PARTICLES, o)!!;
	defer m.free();
	assert(m.has(COMPUTE) && !m.has(VERTEX) && m.group(COMPUTE).x == 64);
	assert(m.spirv_version == 0x00010500 && m.words(shadercompiler::SPIRV_VULKAN, COMPUTE)[1] == 0x00010500);
	assert(m.words(shadercompiler::SPIRV_VULKAN, VERTEX).len == 0);
	assert(m.text(shadercompiler::HLSL_66, COMPUTE).contains("[numthreads(64, 1, 1)]"));
	shadercompiler::Buffer particles = m.buffer_list()[0];
	assert(particles.struct_name.str() == "Particle" && particles.writable == 1 && particles.stride == 48);
	assert(particles.field_list().len == 4 && particles.field_list()[3].offset == 36);
	assert(m.buffer_list()[1].writable == 0 && m.buffer_list()[1].stride == 16);
	test::@error(shadercompiler::compile(PARTICLES), shadercompiler::COMPILE_FAILED);
}

fn void rays() @test
{
	shadercompiler::Options o = shadercompiler::default_options();
	o.targets = shadercompiler::MODERN_TARGETS;
	shadercompiler::Module* m = shadercompiler::compile(RAYS, o)!!;
	defer m.free();
	assert(m.uses_rays());
	assert(m.raytree_list().len == 1 && m.raytree_list()[0].name.str() == "world" && m.raytree_list()[0].slot == 0);
	assert(m.text(shadercompiler::HLSL_66, COMPUTE).contains("RaytracingAccelerationStructure world : register(t0, space2);"));
	shadercompiler::Module* without = shadercompiler::compile(PARTICLES, o)!!;
	defer without.free();
	assert(!without.uses_rays() && without.raytree_list().len == 0);
	o.targets = 1 << shadercompiler::HLSL_50;
	test::@error(shadercompiler::compile(RAYS, o), shadercompiler::COMPILE_FAILED);
}

// A cache that has, under every key, the same few bytes of a container, and
// keeps the last key it was asked for.
struct AnyKey
{
	char[32] key;
	int loads;
}

const char[8] KEPT = { 'D', 'X', 'B', 'C', 1, 2, 3, 4 };

fn bool any_key_load(void* context, char* key, void** bytes, usz* size)
{
	AnyKey* cache = context;
	cache.key[..] = key[:32];
	cache.loads++;
	*bytes = &KEPT;
	*size = KEPT.len;
	return true;
}

fn void never_store(void* context, char* key, void* bytes, usz size)
{
	unreachable("a stage found in the cache is not stored again");
}

fn void dxil_from_cache() @test
{
	AnyKey asked;
	shadercompiler::Cache cache = { .context = &asked, .load = &any_key_load, .store = &never_store };
	shadercompiler::Options o = shadercompiler::default_options();
	o.targets = 1 << shadercompiler::DXIL;
	o.dxil_cache = &cache;
	shadercompiler::Module* m = shadercompiler::compile(PARTICLES, o)!!;
	defer m.free();
	assert(asked.loads == 1 && m.bytes(shadercompiler::DXIL, COMPUTE) == KEPT[..]);
	char[32] first = asked.key;
	shadercompiler::Module* again = shadercompiler::compile(PARTICLES, o)!!;
	defer again.free();
	assert(asked.loads == 2 && asked.key == first);
	shadercompiler::Module* sprites = shadercompiler::compile(SPRITES, o)!!;
	defer sprites.free();
	assert(asked.loads == 4 && asked.key != first && sprites.bytes(shadercompiler::DXIL, FRAGMENT) == KEPT[..]);
}

const String HINTED = `
// How it is lit.
[[node, name("Half")]] float half_of([[range(0, 1)]] float x) { return x * 0.5; }
vertex { position = vec4(half_of(1.0)); }
[[once]] fragment { target = vec4(1.0); target3 = vec4(3.0); }
`;

fn void hints() @test
{
	shadercompiler::Options o = shadercompiler::default_options();
	o.describe = 1;
	shadercompiler::Module* m = shadercompiler::compile(HINTED, o)!!;
	defer m.free();
	assert(m.colours == (1 | 1 << 3) && m.about_stages[FRAGMENT.ordinal].hint_list()[0].name.str() == "once");
	shadercompiler::Function half_of = m.function_list()[0];
	assert(half_of.name.str() == "half_of" && half_of.about.comment.str() == "How it is lit.");
	assert(half_of.about.hint_list()[1].argument_list()[0].text.str() == "Half");
	assert(half_of.parameter_list()[0].about.hint_list()[0].argument_list()[1].number == 1.0);
}

fn void tokens() @test
{
	shadercompiler::Token[8] t;
	assert(shadercompiler::tokenize("float x = 1.5;", &t)!! == 6);
	assert(t[1].kind == shadercompiler::TOKEN_IDENTIFIER && t[3].kind == shadercompiler::TOKEN_NUMBER && t[5].kind == shadercompiler::TOKEN_EOF);
	uint at;
	test::@error(shadercompiler::tokenize("a $", &t, &at), shadercompiler::UNEXPECTED_BYTE);
	assert(at == 2);
	assert(shadercompiler::token_describe(shadercompiler::TOKEN_IDENTIFIER).str_view() == "a name");
	assert(shadercompiler::type_spelling(5, 2).str_view() == "float3");
}
