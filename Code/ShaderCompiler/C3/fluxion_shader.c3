// SPDX-License-Identifier: MIT OR Apache-2.0
<*
 Fluxion Shader for C3: one shader source compiled to GLSL 3.30, GLSL ES
 3.00, HLSL 5.0, SPIR-V, HLSL 6.6 and DXIL through the C core
 (fluxion_shader.h). Link the static library (`zig build native` ->
 zig-out/lib/fluxion_shader_static.lib or libfluxion_shader_static.a) or the
 shared one; DXIL wants DXC's dxcompiler.dll and dxil.dll, which the same
 step puts in zig-out/bin.

 ```c3
 import fluxion::shadercompiler;

 shadercompiler::Module* m = shadercompiler::compile(source)!;
 defer m.free();
 String vertex = m.text(shadercompiler::GLSL_330, VERTEX);
 uint[] words = m.words(shadercompiler::SPIRV_VULKAN, FRAGMENT);
 ```

 A source with a mistake is COMPILE_FAILED; `compile_module` gives the
 module anyway, whose `log_text()` and `problem_list()` say what and where.
*>
module fluxion::shadercompiler;
import libc;

// ------------------------------------------------------------------- C ABI

const uint ABI_VERSION = 5;

const uint GLSL_330 = 0;
const uint GLSL_ES_300 = 1;
const uint HLSL_50 = 2;
const uint SPIRV_VULKAN = 3;
const uint HLSL_66 = 4;
const uint DXIL = 5;
const uint TARGET_COUNT = 6;
<* The four targets every shader of a vertex and a fragment stage has. *>
const uint ALL_TARGETS = 0xF;
<* The text and words of a shader with anything newer. *>
const uint MODERN_TARGETS = 1 << SPIRV_VULKAN | 1 << HLSL_66;

const uint OUTPUT_NONE = 0;
const uint OUTPUT_TEXT = 1;
const uint OUTPUT_WORDS = 2;
const uint OUTPUT_BYTES = 3;

const uint STAGE_COUNT = 5;
<* A bit of Module.features: the shader follows rays, which a device has to have. *>
const uint FEATURE_RAYS = 1;
const uint TRIANGLES = 0;
const uint LINES = 1;

const uint TOKEN_IDENTIFIER = 41;
const uint TOKEN_NUMBER = 42;
const uint TOKEN_EOF = 58;

<* TASK is Direct3D's amplification stage. *>
enum Stage
{
	VERTEX,
	FRAGMENT,
	COMPUTE,
	TASK,
	MESH,
}

alias ReallocFn = fn void*(void* context, void* ptr, usz old_size, usz new_size);

struct Allocator
{
	ReallocFn realloc_fn;
	void* context;
}

alias CacheLoadFn = fn bool(void* context, char* key, void** bytes, usz* size);
alias CacheReleaseFn = fn void(void* context, void* bytes);
alias CacheStoreFn = fn void(void* context, char* key, void* bytes, usz size);

<*
 Where the DXIL DXC wrote is kept between compiles, under a 32-byte key of
 what DXC was given: Fluxion RHI's ShaderCache starts with the same fields.
 Bytes load gives stay the cache's until release (which may be null).
*>
struct Cache
{
	void* context;
	CacheLoadFn load;
	CacheReleaseFn release;
	CacheStoreFn store;
}

<*
 Which targets to write (bit n for target n; 0 checks only), the SPIR-V
 descriptor sets, names, a depth-only fragment stage, the sets of writable
 resources and of tables, the folder DXC is in (null: beside the library)
 and where DXIL is kept (null: nowhere).
*>
struct Options
{
	uint targets;
	uint uniform_set;
	uint texture_set;
	uint debug_names;
	uint depth_only;
	uint storage_set;
	uint bindless_set;
	ZString dxc_directory;
	Cache* dxil_cache;
}

struct CString
{
	char* ptr;
	usz len;
}

<* One stage's writing: null and 0 when it was not written. *>
struct Writing
{
	void* data;
	usz length;
}

<* A target's writing of each stage, by Stage ordinal. *>
struct Output
{
	uint kind;
	Writing[STAGE_COUNT] stages;
}

struct Attribute
{
	CString name;
	uint type;
	uint location;
}

struct Field
{
	CString name;
	uint type;
	uint count;
	uint offset;
	uint default_count;
	float* defaults;
}

struct Block
{
	CString name;
	uint slot;
	uint size;
	Field* fields;
	usz field_count;
}

<* A texture at its slot, or the table's textures or samplers (type 25) when `bindless`: then `slot` is 0. *>
struct Texture
{
	CString name;
	uint slot;
	uint type;
	uint bindless;
}

<* A storage buffer at a storage slot (0 to 7): of a type's values, or of a struct's when `type` is 0. `bindless` is always 0. *>
struct Buffer
{
	CString name;
	uint slot;
	uint writable;
	uint bindless;
	uint type;
	uint stride;
	CString struct_name;
	Field* fields;
	usz field_count;
}

struct Image
{
	CString name;
	uint slot;
	uint type;
	uint format;
}

<* What rays are followed through, at slot 0: a top level acceleration structure. *>
struct Raytree
{
	CString name;
	uint slot;
}

<* How many threads a group of a compute, task or mesh stage is. *>
struct Group
{
	uint x;
	uint y;
	uint z;
}

struct Problem
{
	uint offset;
	uint line;
	uint column;
	CString message;
}

struct Module
{
	uint status;
	Output[TARGET_COUNT] outputs;
	Attribute* attributes;
	usz attribute_count;
	Block* blocks;
	usz block_count;
	Texture* textures;
	usz texture_count;
	CString log;
	Problem* problems;
	usz problem_count;
	uint stages;
	Group[STAGE_COUNT] groups;
	uint mesh_vertices;
	uint mesh_primitives;
	uint mesh_topology;
	uint shared_bytes;
	uint payload_bytes;
	uint spirv_version;
	Buffer* buffers;
	usz buffer_count;
	Image* images;
	usz image_count;
	uint features;
	Raytree* raytrees;
	usz raytree_count;
	<* Bit n: the fragment stage writes colour n, `target`, `target1` to `target7`. *>
	uint colours;
}

struct Token
{
	uint kind;
	uint offset;
	uint length;
}

extern fn uint fx_shader_abi_version();
extern fn Options fx_shader_default_options();
extern fn CInt fx_shader_compile(char* source, usz length, Options* options, Allocator* allocator, Module** mod);
extern fn void fx_shader_free(Module* mod);
extern fn CInt fx_shader_tokenize(char* source, usz length, Token* tokens, usz capacity, usz* count, uint* error, uint* error_offset);
extern fn ZString fx_shader_token_describe(uint kind);
extern fn ZString fx_shader_type_spelling(uint type, uint language);

// ------------------------------------------------------------------ status

faultdef COMPILE_FAILED, OUT_OF_MEMORY, INVALID_ARGUMENT, UNEXPECTED_BYTE, MALFORMED_NUMBER, UNTERMINATED_COMMENT;

fn fault status_fault(CInt status) @local
{
	switch (status)
	{
		case 1: return COMPILE_FAILED;
		case 2: return OUT_OF_MEMORY;
		default: return INVALID_ARGUMENT;
	}
}

fn uint abi_version() => fx_shader_abi_version();
<* The four classic targets, sets 0 to 3, no names, a colour. *>
fn Options default_options() => fx_shader_default_options();

// ---------------------------------------------------------------- compile

fn void* heap_realloc(void* context, void* ptr, usz old_size, usz new_size) @local
{
	if (new_size == 0)
	{
		libc::free(ptr);
		return null;
	}
	return libc::realloc(ptr, new_size);
}

Allocator c_heap @local = { &heap_realloc, null };

<*
 Compile `source`: a module whether it compiled or not (see `status`), so
 its log can be read; none only when memory or the arguments ran out.
*>
fn Module*? compile_module(String source, Options options = fx_shader_default_options(), Allocator* allocator = null)
{
	Module* m;
	CInt status = fx_shader_compile(source.ptr, source.len, &options, allocator ? allocator : &c_heap, &m);
	if (!m) return status_fault(status)~;
	return m;
}

<* Compile `source`, or COMPILE_FAILED. *>
fn Module*? compile(String source, Options options = fx_shader_default_options(), Allocator* allocator = null)
{
	Module* m = compile_module(source, options, allocator)!;
	if (m.status == 0) return m;
	fx_shader_free(m);
	return COMPILE_FAILED~;
}

fn void Module.free(&self) => fx_shader_free(self);

fn bool Module.ok(&self) => self.status == 0;
fn String Module.log_text(&self) => (String)self.log.ptr[:self.log.len];
fn Problem[] Module.problem_list(&self) => self.problems[:self.problem_count];
fn Attribute[] Module.attribute_list(&self) => self.attributes[:self.attribute_count];
fn Block[] Module.block_list(&self) => self.blocks[:self.block_count];
fn Texture[] Module.texture_list(&self) => self.textures[:self.texture_count];
fn Buffer[] Module.buffer_list(&self) => self.buffers[:self.buffer_count];
fn Image[] Module.image_list(&self) => self.images[:self.image_count];
fn Raytree[] Module.raytree_list(&self) => self.raytrees[:self.raytree_count];
fn bool Module.uses_rays(&self) => (self.features & FEATURE_RAYS) != 0;
fn bool Module.has(&self, Stage stage) => (self.stages & 1u << stage.ordinal) != 0;
fn Group Module.group(&self, Stage stage) => self.groups[stage.ordinal];

<* A text target's source for one stage; empty when it was not written. *>
fn String Module.text(&self, uint target, Stage stage)
{
	Writing* w = &self.outputs[target].stages[stage.ordinal];
	return self.outputs[target].kind == OUTPUT_TEXT ? (String)((char*)w.data)[:w.length] : "";
}

<* SPIR-V words for one stage; empty when they were not written. *>
fn uint[] Module.words(&self, uint target, Stage stage)
{
	Writing* w = &self.outputs[target].stages[stage.ordinal];
	return self.outputs[target].kind == OUTPUT_WORDS ? ((uint*)w.data)[:w.length] : {};
}

<* DXIL for one stage; empty when it was not written. *>
fn char[] Module.bytes(&self, uint target, Stage stage)
{
	Writing* w = &self.outputs[target].stages[stage.ordinal];
	return self.outputs[target].kind == OUTPUT_BYTES ? ((char*)w.data)[:w.length] : {};
}

fn String CString.str(self) => (String)self.ptr[:self.len];
fn float[] Field.default_values(&self) => self.defaults[:self.default_count];
fn Field[] Block.field_list(&self) => self.fields[:self.field_count];
fn Field[] Buffer.field_list(&self) => self.fields[:self.field_count];

// ----------------------------------------------------------------- tokens

<*
 The tokens of `source` into `tokens`, the last one TOKEN_EOF: how many
 there are, which may be more than `tokens` holds - ask again with room.
*>
fn usz? tokenize(String source, Token[] tokens, uint* error_offset = null)
{
	usz count;
	uint error;
	uint at;
	CInt status = fx_shader_tokenize(source.ptr, source.len, tokens.ptr, tokens.len, &count, &error, &at);
	if (status == 1)
	{
		if (error_offset) *error_offset = at;
		switch (error)
		{
			case 1: return UNEXPECTED_BYTE~;
			case 2: return MALFORMED_NUMBER~;
			default: return UNTERMINATED_COMMENT~;
		}
	}
	if (status != 0) return status_fault(status)~;
	return count;
}

<* What a message calls a token kind: "a name", "`(`". *>
fn ZString token_describe(uint kind) => fx_shader_token_describe(kind);
<* A type as the source (0), GLSL (1) or HLSL (2) spells it. *>
fn ZString type_spelling(uint type, uint language) => fx_shader_type_spelling(type, language);
