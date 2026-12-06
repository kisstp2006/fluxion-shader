// SPDX-License-Identifier: BSL-1.0
<*
 Fluxion Shader for C3: one shader source compiled to GLSL 3.30, GLSL ES
 3.00, HLSL 5.0 and SPIR-V through the C core (fluxion_shader.h). Link the
 static library (`zig build native` -> zig-out/lib/fluxion_shader_static.lib
 or libfluxion_shader_static.a) or the shared one.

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

const uint ABI_VERSION = 1;

const uint GLSL_330 = 0;
const uint GLSL_ES_300 = 1;
const uint HLSL_50 = 2;
const uint SPIRV_VULKAN = 3;
const uint TARGET_COUNT = 4;
const uint ALL_TARGETS = 0xF;

const uint OUTPUT_NONE = 0;
const uint OUTPUT_TEXT = 1;
const uint OUTPUT_WORDS = 2;

const uint TOKEN_IDENTIFIER = 41;
const uint TOKEN_NUMBER = 42;
const uint TOKEN_EOF = 58;

enum Stage
{
	VERTEX,
	FRAGMENT,
}

alias ReallocFn = fn void*(void* context, void* ptr, usz old_size, usz new_size);

struct Allocator
{
	ReallocFn realloc_fn;
	void* context;
}

<* Which targets to write (bit n for target n; 0 checks only), the SPIR-V descriptor sets, names, and a depth-only fragment stage. *>
struct Options
{
	uint targets;
	uint uniform_set;
	uint texture_set;
	uint debug_names;
	uint depth_only;
}

struct CString
{
	char* ptr;
	usz len;
}

struct Output
{
	uint kind;
	void* vertex;
	usz vertex_length;
	void* fragment;
	usz fragment_length;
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

struct Texture
{
	CString name;
	uint slot;
	uint type;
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
<* Every target, sets 0 and 1, no names, a colour. *>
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

<* A text target's source for one stage; empty when it was not written. *>
fn String Module.text(&self, uint target, Stage stage)
{
	Output* o = &self.outputs[target];
	if (o.kind != OUTPUT_TEXT) return "";
	return stage == VERTEX ? (String)((char*)o.vertex)[:o.vertex_length] : (String)((char*)o.fragment)[:o.fragment_length];
}

<* SPIR-V words for one stage; empty when they were not written. *>
fn uint[] Module.words(&self, uint target, Stage stage)
{
	Output* o = &self.outputs[target];
	if (o.kind != OUTPUT_WORDS) return {};
	return stage == VERTEX ? ((uint*)o.vertex)[:o.vertex_length] : ((uint*)o.fragment)[:o.fragment_length];
}

fn String CString.str(self) => (String)self.ptr[:self.len];
fn float[] Field.default_values(&self) => self.defaults[:self.default_count];
fn Field[] Block.field_list(&self) => self.fields[:self.field_count];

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
