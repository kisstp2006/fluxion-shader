# Fluxion Shader

One shader, in the language of whichever backend asks. A C core, with APIs
for Zig 0.17, C# (.NET 10) and C3.

The compiler is C11, in `Code/ShaderCompiler/Implementation/`, one file a
stage:

| File | What it is |
| --- | --- |
| `lexer.c` | Source text into tokens, over [Fluxion Text](https://github.com/kisstp2006/fluxion-text)'s cursor. |
| `parser.c` | Tokens into a tree. Recursive descent, one token of lookahead, and it stops at the first thing it cannot read. |
| `check.c` | What the tree means: every name resolved, every expression typed, every call matched. Reports as many mistakes as it finds, not just the first. |
| `common.c` | Memory, the types, and the functions the language brings with it, as one table: name, arity, typing, and how each target spells or lowers it. Where a complaint goes, with the line under it and a caret at the column. |
| `text.c`, `glsl.c` | The tree as GLSL 3.30 core, and as GLSL ES 3.00 for WebGL 2. |
| `hlsl.c` | The tree as HLSL for shader model 5.0. |
| `spirv.c` | The tree as SPIR-V 1.0 for Vulkan 1.0: one module per stage, as words. |
| `api.c` | `fx_shader_compile` and the rest of `Code/ShaderCompiler/fluxion_shader.h`. |

The Zig module, `src/`, is that core behind the API it has always had:

| Module | What it is |
| --- | --- |
| `lex` | Source text into tokens. |
| `target` | The outputs, by number, and which ones to write. |
| `glsl` | The two GLSL dialects' first lines. |
| `ast` | Every type the language has, and every builtin. |
| `spirv` | SPIR-V's numbers, and a reader that checks a module's structure. |
| `Module` | What comes out: what every target wrote, and the numbers a pipeline is described with. |
| `service` | What an editor asks of a shader being written. |

The benchmark is in `Tools/Bench/` (`zig build bench`).

```zig
const shader = @import("fluxion_shader");

var log: std.Io.Writer.Allocating = .init(gpa);
defer log.deinit();

var module = shader.compile(gpa, source, &log.writer) catch {
    std.debug.print("{s}\n", .{log.written()});
    return error.ShaderFailed;
};
defer module.deinit();

const handle = try device.createShader(.{
    .glsl = .{ .vertex = module.glsl.vertex, .fragment = module.glsl.fragment },
    .glsl_es = .{ .vertex = module.glsl_es.vertex, .fragment = module.glsl_es.fragment },
    .hlsl = .{ .vertex = module.hlsl.vertex, .fragment = module.hlsl.fragment },
    .spirv = .{ .vertex = module.spirv.vertex, .fragment = module.spirv.fragment },
});
```

The one shader, handed over whole: whichever backend the device is -
OpenGL, WebGL, Direct3D 11 or 12, Vulkan - it takes the language it draws
with, and nothing in the program asks which one it is on.

And the source it read:

```
attribute vec2 corner : 0;

varying vec2 uv;

uniform Frame : 0 {
    mat4 projection;
}

texture2d atlas : 0;

vertex {
    uv = corner;
    position = projection * vec4(corner, 0.0, 1.0);
}

fragment {
    target = sample(atlas, uv);
}
```

Five decisions run through it:

**It is a compiler, not a translator.** The source is lexed, parsed, checked
and emitted. A mistake is a message with a line and a column on it, in the
language the author actually wrote — not something a driver says later about
text nobody typed.

**One tree, as many backs as there are rows.** The same checked tree is
written out as GLSL, as GLSL ES, as HLSL and as SPIR-V, and the types on it
are what decide the difference: `a * b` on two floats is `*` in every one of
them, and on a matrix and a vector it is `*` in GLSL, `mul` in HLSL and
`OpMatrixTimesVector` in SPIR-V. Nothing is textually substituted. The two
GLSLs differ only in their first lines - `#version 300 es`, and the
precisions ES leaves undeclared - and a test holds the rest of the two to
being the same text, byte for byte.

**Everything that varies is a row in a table.** What a builtin is called in
each target is a row of the builtin table in `common.c`
([the functions it brings](#the-functions-it-brings)). Adding a builtin is
adding a row, not finding the `switch` in five files that has to learn about
it.

**The bindings are written once.** A location, a slot, a block name, a
texture name and the byte offset of every uniform field are in the shader, and
`Module` hands them back. `uniformBlockNames` and `textureNames` are the two
lists a `PipelineDesc` wants, in slot order, so the pipeline is described out
of the shader rather than beside it. The SPIR-V descriptors are a function of
the same slots, and nothing else.

**What the targets do not agree on is left out.** No structs, no arrays
outside a uniform block, no integer vectors, no matrix literals, no
`frag_coord`. Each of those is a
place where the languages differ in a way this library cannot hide, and a
library that emitted all of them from one description would be promising
something it could not keep. [What is not here](#what-is-not-here) names each
one and why.

Nothing here allocates except through the allocator handed to `compile`,
and nothing here talks to a driver.

## Install

```bash
zig fetch --save git+https://github.com/kisstp2006/fluxion-shader
```

Or, for a checkout next to your project, add to `build.zig.zon`:

```zig
.dependencies = .{
    .fluxion_shader = .{ .path = "../fluxion-shader" },
},
```

Either way, wire it up in `build.zig`:

```zig
const fluxion = b.dependency("fluxion_shader", .{
    .target = target,
    .optimize = optimize,
});
exe_mod.addImport("fluxion_shader", fluxion.module("fluxion_shader"));
```

One dependency comes with it, fetched the same way and needing nothing from
you: [Fluxion Text](https://github.com/kisstp2006/fluxion-text), whose
`Parser` the lexer reads with and whose `locationAt` puts a line and a column
on every message.

Nothing else. The examples draw the compiled shader with
[Fluxion RHI](https://github.com/kisstp2006/fluxion-rhi), in a window of
[Fluxion Platform](https://github.com/kisstp2006/fluxion-platform), and write
a picture with [Fluxion Image](https://github.com/kisstp2006/fluxion-image):
all three are above this package, so the examples are in
[Fluxion Examples](https://github.com/kisstp2006/fluxion-examples) and this
package does not name them.

## The language

Familiar on purpose. It is GLSL's syntax with the parts that do not survive
the crossing taken out, and the stage boundaries made explicit.

### Declarations

| Written | Means |
| --- | --- |
| `attribute vec2 corner : 0;` | A vertex input at location 0. `layout(location = 0)` there, `ATTR0` in HLSL, `Location 0` in SPIR-V. |
| `varying vec2 uv;` | Written by the vertex stage, read by the fragment stage. |
| `uniform Frame : 0 { mat4 projection; }` | A uniform block at slot 0. Its fields are in scope by name, as they are in every target. |
| `uniform Lights : 1 { vec4 colours[16]; }` | A field that is an array: read an element at a time, `colours[i]`, by an `int` - a number out of its range is refused. It has no first value; the program fills it. |
| `uniform Look : 1 { float strength = 0.5; }` | A field with a first value, written in numbers: a number, a negated one, or a vector made of them (`vec4(1.0)`). Not emitted - a block has nowhere to keep it - but handed back as `Field.default`, for the program filling the buffer to start from. |
| `texture2d atlas : 0;` | A texture at slot 0, and the sampler that goes with it. |
| `texture2d_shadow shadows : 1;` | A depth texture at slot 1, read by comparing with it, and a sampler that compares. `Module.Texture.shadow` says so, for the program binding it. |
| `texture3d fog : 2;` | A volume at slot 2 - slices of a picture - read at a place inside it, a `vec3`, with `sample` or `sample_level`. `Module.Texture.volume` says so. |
| `texture2d_array maps : 3;` | Layers of a picture at slot 3, all of one size, read at a place and which layer, a `vec3`, with `sample`, `sample_level` or `sample_bias`. `Module.Texture.layered` says it is one, so what binds it knows to bind layers. |
| `private vec4 coat;` | A value of one stage's run, one pixel's or one vertex's, that its functions read and write: `coat` in GLSL, `static` in HLSL, the `Private` storage class in SPIR-V. What it holds before it is written is not said. |
| `const float pi = 3.14159;` | A compile-time constant. |
| `vec2 scale(vec2 v, float s) { … }` | A function. |
| `vertex { … }` / `fragment { … }` | The two stages. One of each, and both are required. |

### Types

`float`, `int`, `bool`, `vec2`, `vec3`, `vec4`, `mat2`, `mat3`, `mat4`,
`texture2d`, `texture2d_shadow`, `texture3d`, `texture2d_array`. Swizzles are `xyzw` or `rgba`, up to four components, and the two
sets may not be mixed.

`int` is there for loop counters. A whole number written where a float belongs
becomes one — `vec4(1, 0, 0, 1)` comes out as `vec4(1.0, 0.0, 0.0, 1.0)` —
and everything else needs `float(x)`.

### Loops

`for` and `while`, as in GLSL. A loop may say how it wants to be compiled,
before its keyword, as GL_EXT_control_flow_attributes writes it:

```glsl
[[dont_unroll]] for (int i = 0; i < 8; i += 1) { light = light + lamp(i); }
```

`[[dont_unroll]]` keeps it a loop: `[loop]` in HLSL, `DontUnroll` in the
SPIR-V loop merge. `[[unroll]]` asks for the opposite: `[unroll]`, and
`Unroll`. GLSL 3.30 and GLSL ES 3.00 have no way to say either, and their loops
are written as they are. A loop that says nothing is left to the compiler.
`[[dont_unroll]]` is worth saying of a loop with a large body - a light, with
its shadow - run a few times: `d3dcompiler` unrolls such a loop, and every call
in it, until compiling the shader takes seconds.

### What each stage has

| | vertex | fragment |
| --- | --- | --- |
| attributes | read | — |
| varyings | write | read |
| uniforms, textures, constants | read | read |
| `position` | write, and it must | — |
| `target` | — | write, and it must - unless compiled `depth_only` |
| `vertex_index`, `instance_index` | read | — |
| `discard` | — | yes |

**A shader may give no colour.** Compiled with `Options.depth_only`, its
fragment stage writes no `target` and none is declared for it - no `out`, no
`SV_TARGET`, no output variable - which is what a pass with no colour
attachment draws with: a shadow map, a depth prepass. The stage still runs,
to `discard` what it leaves out, and `Module.depth_only` says it was made so.

**A function may touch neither stage.** Parameters, locals, constants, uniform
fields and textures, and nothing else. That is not tidiness: every function is
emitted into both the vertex and the fragment source, and one that read an
attribute could not be.

### The functions it brings

`sample`, `sample_level`, `sample_compare`, `abs`, `floor`, `ceil`, `fract`, `sqrt`, `inversesqrt`, `sin`,
`cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `exp`, `log`, `exp2`, `log2`,
`sign`, `normalize`, `saturate`, `ddx`, `ddy`, `min`, `max`, `pow`, `mod`,
`step`, `reflect`, `clamp`, `mix`, `smoothstep`, `length`, `distance`, `dot`,
`cross`, `transpose`.

A list rather than "whatever the driver has", because a name is only in it
once it is known to mean the same thing everywhere. It is one table,
`builtins` in `Code/ShaderCompiler/Implementation/common.c`, with a row per
function:

```c
/*   name    arity  typing            glsl hlsl    hlsl, 2 args  lowered as      widen  1 arg  2 args */
ROW("atan", 1, 2, TY_UNIFORM_WIDTH, 0,   "atan", "atan2",      L_EXT_BY_ARITY, 0,     18,    25),
```

The checker reads the arity and the typing, each text emitter reads its own
column - a name, a name that depends on how many arguments there are, or a
template with `{0}` and `{1}` where the arguments go - and the SPIR-V emitter
reads an extended-instruction number or a core opcode, and whether scalar
operands are widened to the vector they sit among. Where every target spells
it the same, the row says nothing about it. Adding one is adding a tag to
`ast.Builtin`, a `B_` number and a line to the table.

Where the spelling differs the emitter deals with it, and where the *meaning*
differs it is written out:

| This language | GLSL | HLSL | SPIR-V |
| --- | --- | --- | --- |
| `sample(t, uv)` | `texture(t, uv)` | `t.Sample(t_sampler, uv)` | `OpImageSampleImplicitLod`, and level 0 in the vertex stage |
| `sample_level(t, uv, lod)` | `textureLod(t, uv, lod)` | `t.SampleLevel(t_sampler, uv, lod)` | `OpImageSampleExplicitLod` |
| `sample_compare(s, uv, depth)` | `textureLod(s, vec3(uv, depth), 0.0)` | `s.SampleCmpLevelZero(s_sampler, uv, depth)` | `OpImageSampleDrefExplicitLod` at level 0 |
| `fract`, `mix`, `inversesqrt` | the same | `frac`, `lerp`, `rsqrt` | `Fract`, `FMix`, `InverseSqrt` |
| `saturate(x)` | `clamp(x, 0.0, 1.0)` | the same | `FClamp(x, 0, 1)` |
| `ddx`, `ddy` | `dFdx`, `dFdy` | the same | `OpDPdx`, `OpDPdy` |
| `atan2(y, x)` | `atan(y, x)` | the same | `Atan2` |
| `mod(a, b)` | the same | `a - b * floor(a / b)` | `a - b * floor(a / b)` |
| `m * v` | the same | `mul(m, v)` | `OpMatrixTimesVector` |
| `vec4(x)` for one scalar `x` | the same | `((float4)(x))` | `OpCompositeConstruct`, or one constant |

**The two reads that name a level work anywhere.** `sample` takes its level
from the derivatives a fragment has, which a loop or a branch that pixels take
differently leaves undefined. `sample_level` is told the level, and
`sample_compare` always reads level zero - which a shadow map, having one, is
read at anyway - so a filter that takes nine readings in a loop is the same in
every stage and every target. GLSL ES gives `sampler2DShadow` no precision of
its own, so the GLSL declares it `highp`, in both GLSLs: 3.30 reads the word
and does nothing.

The `mod` and `*` rows are the ones that would be wrong rather than merely
misspelled. HLSL's `fmod` takes the sign of the numerator and GLSL's `mod`
does not (SPIR-V's `FRem` is HLSL's), so what comes out is GLSL's definition
written down, in every target that has a choice. HLSL has no `*` that means a matrix product. And `float4(x)` with one
scalar is `error X3014` in HLSL, where GLSL fills the vector — so a cast goes
out instead, which is the spelling that broadcasts.

## Targets

`compile` writes every target here - so a shader that one of them cannot
express is refused at once, rather than on the one machine that draws with
it. `compileWith` writes whichever you ask for, and `Module.output` hands
back what each wrote:

```zig
var module = try shader.compileWith(gpa, source, &log.writer, .{
    .targets = .of(&.{ .glsl_330, .spirv_vulkan }),
});
defer module.deinit();

const spv = module.output(.spirv_vulkan).words;   // .vertex, .fragment: []const u32
const bytes = spv.vertexBytes();                   // []align(4) const u8, for vkCreateShaderModule
```

| Target | Family | Output | Is |
| --- | --- | --- | --- |
| `glsl_330` | `glsl` | text | GLSL 3.30 core, for desktop OpenGL. `module.glsl`. |
| `glsl_es_300` | `glsl` | text | GLSL ES 3.00, for WebGL 2. `module.glsl_es`. |
| `hlsl_50` | `hlsl` | text | HLSL for shader model 5.0, for Direct3D 11 - and the text the Direct3D 12 toolchain compiles. `module.hlsl`. |
| `spirv_vulkan` | `spirv` | words | SPIR-V 1.0 for Vulkan 1.0. `module.spirv`. |

`module.glsl`, `module.glsl_es`, `module.hlsl` and `module.spirv` are four of
the rows of `module.output`, kept as fields because every caller wants them.
`target.Set.every` is all of them and the default; `text_targets` is the
three text ones. A target that was not asked for leaves its field empty and
its output `.none`.
The reflection - `attributes`, `blocks`, `textures` - is the same whichever
targets ran.

### From C, from C#, and from C3

`Code/ShaderCompiler/fluxion_shader.h` is the whole API: `fx_shader_compile`
takes the source, an `fx_shader_options` (the target bits, the two SPIR-V
sets, names, depth only) and an allocator, and gives a module - every target
asked for, the reflection, the log and the problems as data - that one
`fx_shader_free` gives back. Every Zig, C# and C3 call is this one, so they
all write the same bytes for the same source.

```c
fx_shader_options options = fx_shader_default_options();
options.targets = FX_SHADER_TARGET_BIT(FX_SHADER_HLSL_50);   // only what the backend runs
const fx_shader_module *m;
if (fx_shader_compile(source, length, &options, &allocator, &m) == FX_SHADER_COMPILE_FAILED)
    fputs(m->log.ptr, stderr);
fx_shader_free(m);
```

`zig build native` builds it as a shared library (`fluxion_shader.dll`,
`libfluxion_shader.so`, `.dylib`) and a static one
(`fluxion_shader_static`), with the header. The static one is built without
a C library - it needs only `memcpy`, `memset` and `memcmp` from the program
it is linked into - and optimised whatever the program is built as. The C#
binding, `Code/ShaderCompiler/Managed` (`Fluxion.ShaderCompiler`), loads the
shared one and copies a module out into records:

```csharp
var compiled = ShaderCompiler.Compile(source, new ShaderOptions { Targets = ShaderTargets.SpirvVulkan });
if (!compiled.Ok) Console.Error.Write(compiled.Log);
uint[] words = compiled[ShaderTarget.SpirvVulkan].VertexWords!;
```

The C3 module is `Code/ShaderCompiler/C3/fluxion_shader.c3`,
`module fluxion::shadercompiler`, linked against either library:

```c3
shadercompiler::Module* m = shadercompiler::compile(source)!;
defer m.free();
String vertex = m.text(shadercompiler::GLSL_330, VERTEX);
```

Their tests are in `UnitTests/ShaderCompilerTest/`.

## SPIR-V

One module per stage, from the same checked tree the text targets read.

**The environment is Vulkan 1.0.** SPIR-V 1.0, capability `Shader`,
addressing `Logical`, memory model `GLSL450`, one entry point named `main`,
execution model `Vertex` or `Fragment`, and `OriginUpperLeft` on a fragment
stage. Nothing that needs a later version, and no extension. The words are in
memory as `u32`s, which on every machine this runs on is little-endian and
four-aligned, so `words.vertexBytes()` goes straight to
`vkCreateShaderModule`.

### The interface

| This language | SPIR-V |
| --- | --- |
| `attribute t x : n` | an `Input` variable, `Location n` |
| `varying t x` | an `Output` in the vertex module and an `Input` in the fragment module, `Location` = its position in the declaration list, from 0 |
| `position` | an `Output` `vec4`, `BuiltIn Position` |
| `target` | an `Output` `vec4`, `Location 0` |
| `vertex_index`, `instance_index` | an `Input` `int`, `BuiltIn VertexIndex`, `InstanceIndex` |
| `discard` | `OpKill` |

Varyings are matched by position, and both modules declare every one whether
or not the stage reads it, so the interface is a property of the shader and not
of what a stage happens to touch. An `int` varying is `Flat`, which Vulkan
requires.

**`vertex_index` is Vulkan's.** `BuiltIn VertexIndex` includes the draw's first
vertex: it is the index into the vertex buffer, which is what the RHI's `draw`
gives it, and not the index of the vertex within the draw.

**Clip space is not touched.** `position` is written as it is. Vulkan's y
points down and its depth is `[0, 1]`; making an OpenGL projection into that
is the projection's job, or a negative-height viewport's.

### Resources

**A descriptor set per kind of resource, and binding = slot.**

| | Set | Binding | Storage class |
| --- | --- | --- | --- |
| `uniform Frame : n { … }` | 0 | `n` | `Uniform`, the struct decorated `Block` |
| `texture2d atlas : n;` | 1 | `n` | `UniformConstant`, a combined image sampler (`OpTypeSampledImage` over a 2D float image) |
| `texture2d_shadow shadows : n;` | 1 | `n` | the same over a 2D depth image |
| `texture3d fog : n;` | 1 | `n` | the same over a 3D float image |
| `texture2d_array maps : n;` | 1 | `n` | the same over a 2D float image, arrayed |

That matches the RHI, which has two slot spaces (`setUniformBuffer(slot)` and
`setTexture(slot)`), needs no magic base numbers, and keeps the binding of a
resource a pure function of what it is and its slot. The two set numbers are
`Options.binding`, a `BindingLayout` with those defaults, and `Module.binding`
hands back the ones a module was written with. Every block and texture is in
both modules, used or not, so one pipeline layout serves both stages.

**A block's layout is the one `Module.Block` says.** Every member is `Offset`ed
at its `byte_offset`, a matrix is `ColMajor` with `MatrixStride 16`, and that is
`std140`. A test reads the decorations back out of the words and holds them to
the module's offsets for every block of every shader it compiles.

### What it lowers to

Locals are `Function` variables at the top of the entry block. `if` is
`OpSelectionMerge`, a loop is `OpLoopMerge` (its loop control `Unroll` or
`DontUnroll` where it says `[[unroll]]` or `[[dont_unroll]]`, and `None`
otherwise), a ternary is `OpSelect` (with its
condition spread over a vector, and a matrix taken a column at a time, because
SPIR-V 1.0 wants that), and a return or a discard ends its block with whatever
follows it dropped. Arithmetic on a matrix that SPIR-V has no instruction for
- `+`, `-`, `/`, negation, and a scalar against a matrix - is done a column at
a time. The one implicit conversion the language has, a whole number meeting a
float, is an `OpConvertSToF`, or a constant when it can be.

A function is written into a module only if that stage reaches it. SPIR-V has no
recursion, so a shader that has some is refused by this target, with a line in
the log saying so (GLSL and HLSL have none either, and the checker does not check);
so is a derivative in the vertex stage, which does not exist there.

Types and constants are written once. Ids come from one counter and `Bound` is
one past the last. `Options.debug_names` adds `OpName` for every variable,
function and member, and is off by default.

## What is not here

Each of these is left out for the same reason, and each would come back the
moment there is one answer rather than several. **The language does not grow in
this step**; the ones that are next are marked.

| Missing | Because |
| --- | --- |
| Structs, and arrays outside a block (next) | A struct is rounded to sixteen in `std140` and not in a constant buffer; an array in a function is another kind of local in four targets. An array in a uniform block is here: see [the block layout](#the-block-layout). |
| Integer vectors (next) | Nothing needs them yet, and every one is another set of conversion rules to get right in four targets. |
| Cube samplers (next) | `texture2d`, `texture2d_shadow`, `texture3d` and `texture2d_array` are the image types; each other is another `OpTypeImage` and another method in HLSL. |
| A compute stage (next) | The RHI has no compute pass yet either. When it does. |
| `frag_coord` (next) | Its origin is the bottom left in OpenGL and the top left everywhere else, and correcting it needs the viewport height, which a shader cannot invent. |
| Matrix literals | `mat4(a, b, c, d)` builds from columns in GLSL and from rows in HLSL, and `mat4(x)` is a diagonal in one and a splat in the other. Matrices arrive in a uniform block, where they agree. |
| `==` on vectors | GLSL returns one `bool` and HLSL returns a vector of them. Compare the components you mean. |
| `%` on floats | `mod` is the one for those. `%` is whole numbers. |
| DXBC and DXIL as targets | They are one more emitter, beside `hlsl.c`, when someone writes it. Until then the HLSL is what `d3dcompiler` and `dxc` take. |

## What comes out

`Module` holds what every target wrote and what a program has to know to bind
it:

```zig
module.glsl.vertex     // and .fragment - OpenGL 3.3
module.glsl_es.vertex  // and .fragment - WebGL 2
module.hlsl.vertex     // and .fragment - Direct3D 11
module.output(.spirv_vulkan).words.vertex   // Vulkan, when asked for

module.attributes      // name, type, location
module.blocks          // name, slot, size, and every field's byte offset
module.textures        // name, slot
module.binding         // the descriptor sets SPIR-V was written with

try module.uniformBlockNames()   // the names in slot order, for PipelineDesc
try module.textureNames()
```

### The block layout

`block.offsetOf("time")` is the byte offset of a field under `std140`: a value
is aligned to its own size up to sixteen bytes (a `vec3` occupies twelve and
starts on sixteen), a `float` after a `vec3` packs into the four bytes that follow
it, a matrix is a register per column, and the block is rounded up to sixteen.
That is what OpenGL, WebGL and Vulkan use - the SPIR-V is decorated with exactly
these numbers - and a program can check it against the struct it uploads:

```zig
try testing.expectEqual(@as(?u32, @offsetOf(Frame, "time")), frame.offsetOf("time"));
```

**A Direct3D constant buffer is not `std140` on its own.** It puts a member at
the next four bytes where it does not cross a sixteen-byte register, and it
gives a matrix a register per column but leaves the rest of the last one free:
left to itself it would put `b` of `{ float a; vec3 b; }` at 4, where `std140`
says 16. So the HLSL this library writes says where every member is -
`float3 direction : packoffset(c0.x);` - with `std140`'s offset, and `offsetOf`
is the same number on every backend.

**An array is an element a register.** Both say every element of an array
starts on a register: `vec4 colours[4]` is sixty-four bytes, `float weights[3]`
forty-eight, and `mat4 bones[2]` a hundred and twenty-eight. A constant buffer
would let the member after an array pack into the end of its last register;
`std140` starts it on the next, and so does the `packoffset` written for it.
`Field.count` says how many elements there are, and `Type.strideInArray` how
far apart; the SPIR-V says it with `ArrayStride`.

## What it refuses

Beyond the types not adding up, three checks exist because of what happens
without them:

- **A texture or a block nothing reads.** The driver removes it, and the
  binding a program then asks for by name is not there — a failure at pipeline
  creation, a long way from the line that caused it.
- **A varying the vertex stage never writes.** The fragment stage would read
  whatever was in the register.
- **A name the emitter uses, or one either language keeps.** Every keyword
  and every word kept for later of GLSL 3.30, GLSL ES 3.00 and HLSL, as their
  specifications list them - `packed`, `filter`, `common`, `input`, `linear`,
  `highp`, HLSL's primitive words `line`, `point`, `triangle`, its C++ words
  `class`, `template` -; their numbered types, `dvec3`, `float2x3`,
  `sampler2DMS`; the built-ins one of the compilers this library is tried
  with will not have redeclared - GLSL ES a constant called `length`, HLSL a
  function called `clip` -; every function a builtin is written as, `lerp`,
  `frac`, `dFdx`; a name with two underscores in a row; and anything
  starting `gl_` or `fluxion`. A driver is stricter than the reference
  compiler here: `packed` passes `glslangValidator` as a 3.30 name and is
  refused by a driver that keeps to the specification, so the list is the
  specifications' rather than what one compiler happens to let by.

And two that SPIR-V needed the checker to say, because nothing else could
lower them: `<` and its kin are for numbers and not bools, and a whole number
against a float is a float, whichever side it is on (it used to be typed as the
left operand, so `lane * 0.5` was an `int`).

## In an editor

`service` is what an editor asks about a shader being written, and it never
stops at a source that does not read - a half-written shader is what an
editor has most of the time:

- **`analyze`** gives the colours, every declaration and what is wrong. The
  colours and the declarations come from a scan that takes any bytes: each
  name is coloured by what it names, a block's field, a varying, a parameter,
  and a declaration's doc is the `//` comment right above it. What is wrong is
  the compiler's own messages, as data - `shader.problems` - the same ones
  the log has.
- **`complete`** offers what the caret can see - the braces' own first, then
  the source's, then the builtins, the stage outputs, the types and the
  keywords - and a vector's components after a `.`.
- **`signature`** is the call the caret is in, a builtin's or the source's own
  function's, with the argument it is at; **`hover`** says what a name is.

Every builtin has what it takes and what it does in `builtin_docs`, and a test
fails if a new one does not.

`service.check` is the compiler's first half - read and checked, nothing
written out: `compileWith` with no targets.

## Validation

There is no GPU work in what this library does, so what it writes is only as
trustworthy as what reads it. The tests ask the readers that exist, when they
are installed - the Vulkan SDK's `spirv-val`, `spirv-cross` and `dxc`, found on
`PATH`, in `%VULKAN_SDK%\Bin`, or in the SDK's default directory - and report
**skipped**, visibly, when they are not:

| Question | Asked of | About |
| --- | --- | --- |
| Is it valid for Vulkan 1.0? | `spirv-val --target-env vulkan1.0` | both modules of every shader |
| Can a second reader read it? | `spirv-cross` to Vulkan GLSL, HLSL and MSL | both modules of every shader |
| Is the text a valid input for the Direct3D 12 toolchain? | `dxc -T vs_6_0` / `ps_6_0`, and `-T vs_5_1` / `ps_5_1` | the HLSL of both stages of every shader; entry point `main` |

Every shader the library's own tests compile is asked all three, once, and so are
the ones in `src/corpus.zig`, which exist to be validated: every type and every
builtin, five varyings of every width, loops and an early `discard` in every
position, `mat2` and `mat3` in a block, both index builtins, whole numbers
meeting floats, swizzled assignment, and the ternary on every type. Without the
tools the structural checks still run - the header, that every instruction's
length lands on the end of the stream, that every id is under `Bound`, defined
once and never used undefined, that the sections are in the specification's
order, that each block of each function ends in one terminator - and so do the
decorations read back out of the words and held to `Module.Block`.

Two things `dxc` says that are worth knowing. `-T vs_5_1` is accepted with a
warning that dxc *promoted* it to 6.0, so it is the same compile again and not a
shader model 5.1 one; and HLSL is stricter than the language in two places (a
texture sampled in the vertex stage, and a loop that only leaves by
discarding), which `corpus.zig` marks and holds to SPIR-V instead.

## Known gaps

Found by asking the readers above rather than by reading the code, and not
changed here, because the text the existing emitters write is pinned:

- An `int` varying is not `flat` in GLSL, and GLSL says it must be. (SPIR-V's
  is.)
- GLSL ES 3.00 has no implicit conversion from `int`, and the text emitters leave
  one in wherever a whole number is used against a float in arithmetic:
  `x * 2`, `x * lane` and `t -= 1` are written as they are, which GLSL 3.30 takes
  and WebGL 2 does not.
- `const` in GLSL has to be a constant expression, and the language lets one read
  a uniform.
- `ddx` and `ddy` are accepted in the vertex stage, and in a function that is
  emitted into both.
- A function may take a `texture2d`, and HLSL has nowhere to put its sampler.
  SPIR-V refuses it.

## Examples

They are in [Fluxion Examples](https://github.com/kisstp2006/fluxion-examples),
and run from there.

| Example | What it shows |
| --- | --- |
| `zig build example-shader` | One source, all three text languages, and the reflection printed underneath. No window, no driver, no graphics card. `-- --stage fragment` prints the other stage; `-- --refuse` shows what three mistakes look like on the way out. |
| `zig build example-shader-spirv` | The same shader as SPIR-V, written to `zig-out/demo.vert.spv` and `zig-out/demo.frag.spv`, with the descriptor each resource became. `-- --stage fragment` writes one stage. Read it with `spirv-dis zig-out/demo.frag.spv`. |
| `zig build example-shader-quad` | The compiled shader given to a real driver, through Fluxion RHI, with the pipeline described out of the module's own reflection. `-- --backend gl` or `d3d11`; `-- --capture out.png` draws one frame to a file. |

The last one carries the test that matters for the text targets. Everything the
library's own suite checks is what the emitted *text* says; whether a driver will
take it is a question only a driver answers. So `examples/shader/quad.zig` asks both —
the HLSL through `d3dcompiler_47` and the GLSL through a real OpenGL context —
draws the same shader on each, and compares the two pictures. On a machine with
no display or no graphics card those skip rather than fail, and the rest of the
suite still runs.

That test found two real bugs on its first run, which is the argument for
having it: `float4(1.0)` does not compile in HLSL, and a projection matrix
that looks right is not.

## Build

```bash
zig build test                  # run the test suite (and the validators, if installed)
zig build docs                  # generate API docs into zig-out/docs
zig build bench                 # time the lexer, the checker and each target (-- --out shader.json)
zig build test-native           # the C API, from C
zig build test-managed          # the C# binding, against the shared library (needs the .NET 10 SDK)
zig build test-c3 -Dc3c=path/to/c3c   # the C3 module
zig build native                # the shared and static libraries, and the header
```

and, in Fluxion Examples:

```bash
zig build example-shader        # one source, three languages, printed
zig build example-shader-spirv  # the same shader as SPIR-V, in zig-out/
zig build example-shader-quad   # the same shader, drawn on a real driver
zig build example-shader-quad -- --backend gl
zig build examples              # every example of every library, in turn
```

## Licence

`BSL-1.0`. See [LICENSE](LICENSE).
