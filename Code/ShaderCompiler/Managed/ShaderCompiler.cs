// SPDX-License-Identifier: MIT OR Apache-2.0
using System.Text;
using static Fluxion.ShaderCompiler.Native;

namespace Fluxion.ShaderCompiler;

/// <summary>The outputs, by number: fx_shader_target.</summary>
public enum ShaderTarget : uint { Glsl330 = 0, GlslEs300 = 1, Hlsl50 = 2, SpirvVulkan = 3, Hlsl66 = 4, Dxil = 5 }

/// <summary>
/// Which targets a compile writes, as bits. All is the four every shader of a vertex and a fragment stage has;
/// Modern the two that say every stage and resource; Dxil is DXC's compile of Hlsl66, on Windows.
/// </summary>
[Flags]
public enum ShaderTargets : uint
{
    None = 0, Glsl330 = 1, GlslEs300 = 2, Hlsl50 = 4, SpirvVulkan = 8, Hlsl66 = 16, Dxil = 32,
    All = Glsl330 | GlslEs300 | Hlsl50 | SpirvVulkan, Modern = SpirvVulkan | Hlsl66,
}

/// <summary>The stages, by number: fx_shader_stage. Task is Direct3D's amplification stage.</summary>
public enum ShaderStage : uint { Vertex, Fragment, Compute, Task, Mesh }

[Flags]
public enum ShaderStages : uint { None = 0, Vertex = 1, Fragment = 2, Compute = 4, Task = 8, Mesh = 16 }

/// <summary>
/// What a shader asks of a device beyond its shader model and its SPIR-V: fx_shader_feature. Rays is Direct3D 12's
/// inline raytracing (tier 1.1) and Vulkan's VK_KHR_ray_query.
/// </summary>
[Flags]
public enum ShaderFeatures : uint { None = 0, Rays = 1 }

/// <summary>Every type the language has: fx_shader_type.</summary>
public enum ShaderType : uint
{
    Void, Bool, Int, Float, Vec2, Vec3, Vec4, Mat2, Mat3, Mat4, Uint, IVec2, IVec3, IVec4, UVec2, UVec3, UVec4,
    Texture2D, Texture2DShadow, Texture3D, Texture2DArray, TextureCube, Image2D, Image3D, Image2DArray,
    /// <summary>The table's samplers: <c>sampler samplers[];</c>.</summary>
    Sampler,
    /// <summary>The triangles rays are followed through: <c>raytree world : 0;</c>.</summary>
    Raytree,
    /// <summary>A ray being followed, a local; never in a shader's lists.</summary>
    RayQuery,
}

/// <summary>What a writable image holds: fx_shader_image_format.</summary>
public enum ShaderImageFormat : uint
{
    Rgba32F, Rgba16F, Rgba8, Rgba8Snorm, Rg32F, Rg16F, R32F, R16F, R11G11B10F, Rgb10A2, Rgba32UI, Rg32UI, R32UI, Rgba32I, R32I,
}

public enum ShaderTopology : uint { Triangles, Lines }

public enum ShaderStatus { Ok = 0, CompileFailed = 1, OutOfMemory = 2, InvalidArgument = 3 }

public sealed class ShaderException(ShaderStatus status, string message) : Exception(message)
{
    public ShaderStatus Status { get; } = status;
}

/// <summary>What a compile is asked for. The defaults: the four classic targets, sets 0 to 3, no names, a colour.</summary>
public sealed record ShaderOptions
{
    public ShaderTargets Targets { get; init; } = ShaderTargets.All;
    public uint UniformSet { get; init; } = 0;
    public uint TextureSet { get; init; } = 1;
    /// <summary>SPIR-V: the set of every buffer, readonly or writable, at binding = slot (0 to 7), of every image, at 8 + slot, and of the raytree, at 12.</summary>
    public uint StorageSet { get; init; } = 2;
    /// <summary>SPIR-V: the table's set, its samplers at binding 0 and its textures at 1. HLSL's table is t0 and s0 of space 1.</summary>
    public uint BindlessSet { get; init; } = 3;
    public bool DebugNames { get; init; }
    public bool DepthOnly { get; init; }
    /// <summary>For a program that shows the shader to somebody: every declaration has its Place and the Comment above it,
    /// and the shader its Functions. Off, those are empty and cost nothing; hints are there either way.</summary>
    public bool Describe { get; init; }
    /// <summary>The source is functions for other shaders to take in, and what they need: no stage is asked for, and
    /// nothing is wrong with what is declared and never used.</summary>
    public bool Library { get; init; }
    /// <summary>Where dxcompiler.dll and dxil.dll are, for Dxil; null for beside the native library, then wherever Windows looks.</summary>
    public string? DxcDirectory { get; init; }
    /// <summary>Where the DXIL DXC writes is kept between compiles: a fx_shader_cache*, whose fields Fluxion RHI's
    /// fx_rhi_shader_cache starts with, so a device's cache serves here too; 0 for nowhere.</summary>
    public nint DxilCache { get; init; }
}

/// <summary>
/// One target's writing of each stage the source has: text for GLSL and HLSL, words for SPIR-V, bytes for
/// DXIL; null for a stage it did not write.
/// </summary>
public sealed class ShaderOutput
{
    private readonly object?[] stages;

    internal ShaderOutput(object?[] stages) => this.stages = stages;

    public string? Text(ShaderStage stage) => stages[(int)stage] as string;
    public uint[]? Words(ShaderStage stage) => stages[(int)stage] as uint[];
    public byte[]? Bytes(ShaderStage stage) => stages[(int)stage] as byte[];

    public string? VertexText => Text(ShaderStage.Vertex);
    public string? FragmentText => Text(ShaderStage.Fragment);
    public uint[]? VertexWords => Words(ShaderStage.Vertex);
    public uint[]? FragmentWords => Words(ShaderStage.Fragment);
}

/// <summary>Somewhere in the source: bytes from its start, and the line and the column, in characters, from one. All zero where nothing is said.</summary>
public readonly record struct ShaderPlace(uint Offset, uint Line, uint Column);

public enum ShaderArgumentKind : uint { Number, Text, Word }

/// <summary>What a hint is told: Text is a text without its quotes, a word, or a number as it is written; Number is 0 for the first two.</summary>
public sealed record ShaderHintArgument(ShaderArgumentKind Kind, string Text, float Number, ShaderPlace Place);

/// <summary>
/// <c>[[range(0, 1), name("Roughness")]]</c> before a declaration is two of these. The compiler knows none of them and
/// changes nothing by them: they are for whoever reads the shader, who says so, at Place, of one it does not know.
/// </summary>
public sealed record ShaderHint(string Name, ShaderHintArgument[] Arguments, ShaderPlace Place);

/// <summary>What the source says of something it declares, beside what it is.</summary>
public sealed record ShaderAbout
{
    internal static readonly ShaderAbout Nothing = new();

    /// <summary>In the order they are written.</summary>
    public ShaderHint[] Hints { get; init; } = [];
    /// <summary>With <see cref="ShaderOptions.Describe"/>, the comment right above, a line of it to a line, without what marks it as one; else empty.</summary>
    public string Comment { get; init; } = "";
    /// <summary>With <see cref="ShaderOptions.Describe"/>, where the declared name is, or a stage's word.</summary>
    public ShaderPlace Place { get; init; }

    /// <summary>The first hint of that name, or null.</summary>
    public ShaderHint? Hint(string name) => Array.Find(Hints, hint => hint.Name == name);
}

/// <summary>Something a shader declares.</summary>
public abstract record ShaderDeclaration
{
    public ShaderAbout About { get; init; } = ShaderAbout.Nothing;
}

public sealed record ShaderAttribute(string Name, ShaderType Type, uint Location) : ShaderDeclaration;
public sealed record ShaderField(string Name, ShaderType Type, uint Count, uint Offset, float[]? Defaults) : ShaderDeclaration;
public sealed record ShaderBlock(string Name, uint Slot, uint Size, ShaderField[] Fields) : ShaderDeclaration;
/// <summary>A texture at its slot, or the table's textures or samplers (Type Sampler) when Bindless: then Slot is 0.</summary>
public sealed record ShaderTexture(string Name, uint Slot, ShaderType Type, bool Bindless = false) : ShaderDeclaration;
/// <summary>A storage buffer at a storage slot (0 to 7), of a type's values or of a struct's when Type is Void; Stride and offsets under std430. Bindless is always false.</summary>
public sealed record ShaderBuffer(string Name, uint Slot, bool Writable, bool Bindless, ShaderType Type, uint Stride, string StructName, ShaderField[] Fields) : ShaderDeclaration;
public sealed record ShaderImage(string Name, uint Slot, ShaderType Type, ShaderImageFormat Format) : ShaderDeclaration;
/// <summary>What rays are followed through, at slot 0: a top level acceleration structure.</summary>
public sealed record ShaderRaytree(string Name, uint Slot) : ShaderDeclaration;
public sealed record ShaderParameter(string Name, ShaderType Type) : ShaderDeclaration;
/// <summary>A function the source has, whether a stage calls it or not. All of it, from its type to its closing brace, is SourceLength bytes from SourceOffset.</summary>
public sealed record ShaderFunction(string Name, ShaderType Returns, ShaderParameter[] Parameters, uint SourceOffset, uint SourceLength) : ShaderDeclaration;
/// <summary>How many threads a group of a compute, task or mesh stage is.</summary>
public readonly record struct ShaderGroup(uint X, uint Y, uint Z);
/// <summary>The most a mesh stage writes of each, and what it draws.</summary>
public sealed record ShaderMesh(uint Vertices, uint Primitives, ShaderTopology Topology);
/// <summary>One message: its byte offset, line and column from one, and what.</summary>
public sealed record ShaderProblem(uint Offset, uint Line, uint Column, string Message);
public sealed record ShaderToken(uint Kind, uint Offset, uint Length);

/// <summary>What a compile gave, copied out of the C core's module.</summary>
public sealed class CompiledShader
{
    public ShaderStatus Status { get; init; }
    public bool Ok => Status == ShaderStatus.Ok;
    /// <summary>By ShaderTarget number.</summary>
    public required ShaderOutput[] Outputs { get; init; }
    public required ShaderAttribute[] Attributes { get; init; }
    public required ShaderBlock[] Blocks { get; init; }
    public required ShaderTexture[] Textures { get; init; }
    public required ShaderBuffer[] Buffers { get; init; }
    public required ShaderImage[] Images { get; init; }
    public required ShaderRaytree[] Raytrees { get; init; }
    /// <summary>What a device has to have for the shader to be made.</summary>
    public ShaderFeatures Features { get; init; }
    public ShaderStages Stages { get; init; }
    /// <summary>By ShaderStage number; zero for a vertex or fragment stage.</summary>
    public required ShaderGroup[] Groups { get; init; }
    /// <summary>Null without a mesh stage.</summary>
    public ShaderMesh? Mesh { get; init; }
    /// <summary>Bytes of group-shared memory, and of what a task stage hands its mesh stage.</summary>
    public uint SharedBytes { get; init; }
    public uint PayloadBytes { get; init; }
    /// <summary>0x00010000, or 0x00010500 for a shader with anything newer than a vertex and a fragment stage.</summary>
    public uint SpirvVersion { get; init; }
    /// <summary>Which colours the fragment stage writes, a bit each: bit 0 for <c>target</c>, bit n for <c>targetn</c>,
    /// to <c>target7</c>. None for a shader compiled depth only.</summary>
    public uint Colours { get; init; }
    /// <summary>What is said of each stage, by ShaderStage number; empty for one the source has not.</summary>
    public ShaderAbout[] AboutStages { get; init; } = [];
    /// <summary>With <see cref="ShaderOptions.Describe"/>, every function whose first line could be read, in the order of the source, whether it compiled or not.</summary>
    public ShaderFunction[] Functions { get; init; } = [];
    /// <summary>Every message with its line and a caret under it; empty when there were none.</summary>
    public required string Log { get; init; }
    public required ShaderProblem[] Problems { get; init; }

    public ShaderOutput this[ShaderTarget target] => Outputs[(int)target];
    public bool Has(ShaderStage stage) => (Stages & (ShaderStages)(1u << (int)stage)) != 0;
}

public static unsafe class ShaderCompiler
{
    public const uint AbiVersion = 5;
    /// <summary>TokenText is <c>"Base colour"</c>, its quotes with it: a hint's argument.</summary>
    public const uint TokenIdentifier = 41, TokenNumber = 42, TokenEof = 58, TokenText = 59;

    public static uint NativeAbiVersion => fx_shader_abi_version();

    /// <summary>
    /// Compile <paramref name="source"/>. A source with mistakes gives a shader whose Status is
    /// CompileFailed and whose Log and Problems say why; only memory and arguments throw.
    /// </summary>
    public static CompiledShader Compile(string source, ShaderOptions? options = null) => Compile(Encoding.UTF8.GetBytes(source), options);

    public static CompiledShader Compile(ReadOnlySpan<byte> source, ShaderOptions? options = null)
    {
        options ??= new ShaderOptions();
        var o = new fx_shader_options
        {
            targets = (uint)options.Targets,
            uniform_set = options.UniformSet,
            texture_set = options.TextureSet,
            storage_set = options.StorageSet,
            bindless_set = options.BindlessSet,
            debug_names = options.DebugNames ? 1u : 0u,
            depth_only = options.DepthOnly ? 1u : 0u,
            describe = options.Describe ? 1u : 0u,
            library = options.Library ? 1u : 0u,
            dxil_cache = (void*)options.DxilCache,
        };
        byte[]? dxcDirectory = options.DxcDirectory == null ? null : Encoding.UTF8.GetBytes(options.DxcDirectory + "\0");
        var heap = new fx_shader_allocator { realloc_fn = &Heap };
        fx_shader_module* m;
        int status;
        fixed (byte* s = source)
        fixed (byte* folder = dxcDirectory)
        {
            o.dxc_directory = folder;
            status = fx_shader_compile(s, (nuint)source.Length, &o, &heap, &m);
        }
        if (m == null) throw new ShaderException((ShaderStatus)status, $"fx_shader_compile: {(ShaderStatus)status}");
        try
        {
            var outputs = new ShaderOutput[TargetCount];
            for (int target = 0; target < TargetCount; target++) outputs[target] = Output((&m->output0)[target]);
            var groups = new ShaderGroup[StageCount];
            for (int stage = 0; stage < StageCount; stage++)
                groups[stage] = new(m->groups[stage * GroupSize], m->groups[stage * GroupSize + 1], m->groups[stage * GroupSize + 2]);
            var aboutStages = new ShaderAbout[StageCount];
            for (int stage = 0; stage < StageCount; stage++)
                aboutStages[stage] = About((&m->about_stage0)[stage]);
            var stages = (ShaderStages)m->stages;
            return new CompiledShader
            {
                Status = (ShaderStatus)m->status,
                Outputs = outputs,
                Attributes = Map(m->attributes, m->attribute_count, a => new ShaderAttribute(Str(a.name), (ShaderType)a.type, a.location) { About = About(a.about) }),
                Blocks = Map(m->blocks, m->block_count, b => new ShaderBlock(Str(b.name), b.slot, b.size, Fields(b.fields, b.field_count)) { About = About(b.about) }),
                Textures = Map(m->textures, m->texture_count, t => new ShaderTexture(Str(t.name), t.slot, (ShaderType)t.type, t.bindless != 0) { About = About(t.about) }),
                Buffers = Map(m->buffers, m->buffer_count, b => new ShaderBuffer(Str(b.name), b.slot, b.writable != 0, b.bindless != 0,
                    (ShaderType)b.type, b.stride, Str(b.struct_name), Fields(b.fields, b.field_count)) { About = About(b.about) }),
                Images = Map(m->images, m->image_count, i => new ShaderImage(Str(i.name), i.slot, (ShaderType)i.type, (ShaderImageFormat)i.format) { About = About(i.about) }),
                Raytrees = Map(m->raytrees, m->raytree_count, r => new ShaderRaytree(Str(r.name), r.slot) { About = About(r.about) }),
                AboutStages = aboutStages,
                Functions = Map(m->functions, m->function_count, f => new ShaderFunction(Str(f.name), (ShaderType)f.returns,
                    Map(f.parameters, f.parameter_count, p => new ShaderParameter(Str(p.name), (ShaderType)p.type) { About = About(p.about) }),
                    f.source_offset, f.source_length) { About = About(f.about) }),
                Features = (ShaderFeatures)m->features,
                Stages = stages,
                Groups = groups,
                Mesh = stages.HasFlag(ShaderStages.Mesh) ? new ShaderMesh(m->mesh_vertices, m->mesh_primitives, (ShaderTopology)m->mesh_topology) : null,
                SharedBytes = m->shared_bytes,
                PayloadBytes = m->payload_bytes,
                SpirvVersion = m->spirv_version,
                Colours = m->colours,
                Log = Str(m->log),
                Problems = Map(m->problems, m->problem_count, p => new ShaderProblem(p.offset, p.line, p.column, Str(p.message))),
            };
        }
        finally
        {
            fx_shader_free(m);
        }
    }

    /// <summary>The tokens of <paramref name="source"/> (UTF-8), the last one TokenEof; offsets in bytes.</summary>
    public static ShaderToken[] Tokenize(ReadOnlySpan<byte> source)
    {
        var tokens = new fx_shader_token[source.Length / 4 + 16];
        while (true)
        {
            nuint count;
            uint error, at;
            int status;
            fixed (byte* s = source)
            fixed (fx_shader_token* t = tokens)
                status = fx_shader_tokenize(s, (nuint)source.Length, t, (nuint)tokens.Length, &count, &error, &at);
            if (status == 1)
                throw new ShaderException(ShaderStatus.CompileFailed, $"{(error == 1 ? "unexpected byte" : error == 2 ? "malformed number" : error == 3 ? "unterminated comment" : "unterminated text")} at {at}");
            if (status != 0) throw new ShaderException((ShaderStatus)status, "fx_shader_tokenize");
            if (count <= (nuint)tokens.Length) return tokens.AsSpan(0, (int)count).ToArray().Select(t => new ShaderToken(t.kind, t.offset, t.length)).ToArray();
            tokens = new fx_shader_token[(int)count];
        }
    }

    /// <summary>What a message calls a token kind: "a name", "`(`".</summary>
    public static string DescribeToken(uint kind) => Zstr(fx_shader_token_describe(kind));

    /// <summary>A type as the source (0), GLSL (1) or HLSL (2) spells it.</summary>
    public static string Spelling(ShaderType type, uint language) => Zstr(fx_shader_type_spelling((uint)type, language));

    static string Str(fx_shader_string s) => s.ptr == null ? "" : Encoding.UTF8.GetString(s.ptr, (int)s.len);
    static string Zstr(byte* z) => z == null ? "" : System.Runtime.InteropServices.Marshal.PtrToStringUTF8((nint)z) ?? "";

    static ShaderPlace Place(in fx_shader_place place) => new(place.offset, place.line, place.column);

    static ShaderHint[] Hints(in fx_shader_about about) => Map(about.hints, about.hint_count, h => new ShaderHint(Str(h.name),
        Map(h.arguments, h.argument_count, a => new ShaderHintArgument((ShaderArgumentKind)a.kind, Str(a.text), a.number, Place(a.place))), Place(h.place)));

    static ShaderAbout About(in fx_shader_about about) => about.place.line == 0 && about.hint_count == 0 ? ShaderAbout.Nothing
        : new ShaderAbout { Hints = Hints(about), Comment = Str(about.comment), Place = Place(about.place) };

    static T[] Map<TNative, T>(TNative* items, nuint count, Func<TNative, T> f) where TNative : unmanaged
    {
        if (count == 0) return [];
        var result = new T[(int)count];
        for (int i = 0; i < result.Length; i++) result[i] = f(items[i]);
        return result;
    }

    static ShaderField[] Fields(fx_shader_field* fields, nuint count) => Map(fields, count, f => new ShaderField(Str(f.name), (ShaderType)f.type, f.count, f.offset,
        f.default_count == 0 ? null : new ReadOnlySpan<float>(f.defaults, (int)f.default_count).ToArray()) { About = About(f.about) });

    static ShaderOutput Output(in fx_shader_output output)
    {
        var stages = new object?[StageCount];
        for (int stage = 0; stage < StageCount; stage++)
        {
            var (data, length) = output.Stage(stage);
            if (data == 0) continue;
            stages[stage] = output.kind switch
            {
                TextOutput => Encoding.UTF8.GetString((byte*)data, (int)length),
                WordsOutput => new ReadOnlySpan<uint>((void*)data, (int)length).ToArray(),
                _ => new ReadOnlySpan<byte>((void*)data, (int)length).ToArray(),
            };
        }
        return new ShaderOutput(stages);
    }
}
