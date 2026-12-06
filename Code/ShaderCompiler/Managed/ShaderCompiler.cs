// SPDX-License-Identifier: BSL-1.0
using System.Text;
using static Fluxion.ShaderCompiler.Native;

namespace Fluxion.ShaderCompiler;

/// <summary>The outputs, by number: fx_shader_target.</summary>
public enum ShaderTarget : uint { Glsl330 = 0, GlslEs300 = 1, Hlsl50 = 2, SpirvVulkan = 3 }

/// <summary>Which targets a compile writes, as bits.</summary>
[Flags]
public enum ShaderTargets : uint { None = 0, Glsl330 = 1, GlslEs300 = 2, Hlsl50 = 4, SpirvVulkan = 8, All = 0xF }

/// <summary>Every type the language has: fx_shader_type.</summary>
public enum ShaderType : uint
{
    Void, Bool, Int, Float, Vec2, Vec3, Vec4, Mat2, Mat3, Mat4, Uint, IVec2, IVec3, IVec4, UVec2, UVec3, UVec4,
    Texture2D, Texture2DShadow, Texture3D, Texture2DArray, TextureCube,
}

public enum ShaderStatus { Ok = 0, CompileFailed = 1, OutOfMemory = 2, InvalidArgument = 3 }

public sealed class ShaderException(ShaderStatus status, string message) : Exception(message)
{
    public ShaderStatus Status { get; } = status;
}

/// <summary>What a compile is asked for. The defaults: every target, sets 0 and 1, no names, a colour.</summary>
public sealed record ShaderOptions
{
    public ShaderTargets Targets { get; init; } = ShaderTargets.All;
    public uint UniformSet { get; init; } = 0;
    public uint TextureSet { get; init; } = 1;
    public bool DebugNames { get; init; }
    public bool DepthOnly { get; init; }
}

/// <summary>One target's two stages: text for GLSL and HLSL, words for SPIR-V; neither when not written.</summary>
public sealed record ShaderOutput(string? VertexText, string? FragmentText, uint[]? VertexWords, uint[]? FragmentWords);

public sealed record ShaderAttribute(string Name, ShaderType Type, uint Location);
public sealed record ShaderField(string Name, ShaderType Type, uint Count, uint Offset, float[]? Defaults);
public sealed record ShaderBlock(string Name, uint Slot, uint Size, ShaderField[] Fields);
public sealed record ShaderTexture(string Name, uint Slot, ShaderType Type);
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
    /// <summary>Every message with its line and a caret under it; empty when there were none.</summary>
    public required string Log { get; init; }
    public required ShaderProblem[] Problems { get; init; }

    public ShaderOutput this[ShaderTarget target] => Outputs[(int)target];
}

public static unsafe class ShaderCompiler
{
    public const uint AbiVersion = 1;
    public const uint TokenIdentifier = 41, TokenNumber = 42, TokenEof = 58;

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
            debug_names = options.DebugNames ? 1u : 0u,
            depth_only = options.DepthOnly ? 1u : 0u,
        };
        var heap = new fx_shader_allocator { realloc_fn = &Heap };
        fx_shader_module* m;
        int status;
        fixed (byte* s = source) status = fx_shader_compile(s, (nuint)source.Length, &o, &heap, &m);
        if (m == null) throw new ShaderException((ShaderStatus)status, $"fx_shader_compile: {(ShaderStatus)status}");
        try
        {
            return new CompiledShader
            {
                Status = (ShaderStatus)m->status,
                Outputs = [Output(m->output0), Output(m->output1), Output(m->output2), Output(m->output3)],
                Attributes = Map(m->attributes, m->attribute_count, a => new ShaderAttribute(Str(a.name), (ShaderType)a.type, a.location)),
                Blocks = Map(m->blocks, m->block_count, b => new ShaderBlock(Str(b.name), b.slot, b.size, Map(b.fields, b.field_count, f =>
                    new ShaderField(Str(f.name), (ShaderType)f.type, f.count, f.offset, f.default_count == 0 ? null : new ReadOnlySpan<float>(f.defaults, (int)f.default_count).ToArray())))),
                Textures = Map(m->textures, m->texture_count, t => new ShaderTexture(Str(t.name), t.slot, (ShaderType)t.type)),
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
                throw new ShaderException(ShaderStatus.CompileFailed, $"{(error == 1 ? "unexpected byte" : error == 2 ? "malformed number" : "unterminated comment")} at {at}");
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

    static T[] Map<TNative, T>(TNative* items, nuint count, Func<TNative, T> f) where TNative : unmanaged
    {
        var result = new T[(int)count];
        for (int i = 0; i < result.Length; i++) result[i] = f(items[i]);
        return result;
    }

    static ShaderOutput Output(fx_shader_output o) => o.kind switch
    {
        1 => new(Encoding.UTF8.GetString((byte*)o.vertex, (int)o.vertex_length), Encoding.UTF8.GetString((byte*)o.fragment, (int)o.fragment_length), null, null),
        2 => new(null, null, new ReadOnlySpan<uint>(o.vertex, (int)o.vertex_length).ToArray(), new ReadOnlySpan<uint>(o.fragment, (int)o.fragment_length).ToArray()),
        _ => new(null, null, null, null),
    };
}
