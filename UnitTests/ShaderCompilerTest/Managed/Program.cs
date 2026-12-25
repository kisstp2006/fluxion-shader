// SPDX-License-Identifier: MIT OR Apache-2.0
// The C# binding: the sprite shader to every target and to one, a mistake,
// the tokens, a compute shader of the corpus and one that follows rays to the
// targets that say them,
// DXIL too when DXC is beside the library, and that DXIL kept in a cache and
// read back from it. Run with `zig build test-managed`.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Fluxion.ShaderCompiler;

static unsafe class Program
{
    static int checks;

    static void Check(bool condition, string what)
    {
        checks++;
        if (!condition) throw new Exception("check failed: " + what);
    }

    const string Sprites = """
        attribute vec2 corner : 0;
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
        """;

    static int Main()
    {
        Check(ShaderCompiler.NativeAbiVersion == ShaderCompiler.AbiVersion, "abi version");

        var all = ShaderCompiler.Compile(Sprites);
        Check(all.Ok && all.Log == "" && all.Problems.Length == 0, "the sprite shader compiles");
        Check(all[ShaderTarget.Glsl330].VertexText!.Contains("#version 330 core"), "glsl header");
        Check(all[ShaderTarget.Glsl330].VertexText!.Contains("gl_Position = (projection * vec4(world, 0.0, 1.0));"), "glsl position");
        Check(all[ShaderTarget.GlslEs300].FragmentText!.Contains("#version 300 es"), "glsl es header");
        Check(all[ShaderTarget.Hlsl50].VertexText!.Contains("cbuffer Frame : register(b0)"), "hlsl cbuffer");
        Check(all[ShaderTarget.SpirvVulkan].FragmentWords![0] == 0x07230203u, "spir-v magic");
        Check(all.Attributes.Length == 3 && all.Attributes[1].Name == "placement" && all.Attributes[2].Location == 2, "attributes");
        Check(all.Blocks.Length == 1 && all.Blocks[0].Size == 80 && all.Blocks[0].Fields[1].Offset == 64, "block layout");
        Check(all.Blocks[0].Fields[1].Defaults is [0.5f] && all.Blocks[0].Fields[0].Defaults == null, "field defaults");
        Check(all.Textures is [{ Name: "atlas", Slot: 0, Type: ShaderType.Texture2D }], "textures");

        var spirv = ShaderCompiler.Compile(Sprites, new ShaderOptions { Targets = ShaderTargets.SpirvVulkan, TextureSet = 3 });
        Check(spirv[ShaderTarget.Glsl330].VertexText == null && spirv[ShaderTarget.SpirvVulkan].VertexWords!.Length > 5, "one target");
        Check(spirv[ShaderTarget.SpirvVulkan].VertexWords!.SequenceEqual(all[ShaderTarget.SpirvVulkan].VertexWords!) == false, "texture set changes the words");

        var wrong = ShaderCompiler.Compile("vertex {\n    position = vec4(nothing);\n}\nfragment { target = vec4(1.0); }\n");
        Check(wrong.Status == ShaderStatus.CompileFailed && wrong.Log.StartsWith("2:21: "), "a mistake is logged");
        Check(wrong.Problems is [{ Line: 2, Column: 21 }, ..] && wrong.Problems[0].Message.Contains("nothing"), "a mistake is a problem");
        Check(wrong.Outputs.All(o => o.VertexText == null && o.VertexWords == null), "a mistake writes nothing");

        Compute();
        Rays();
        Colours();
        Described();
        EveryMistake();

        var tokens = ShaderCompiler.Tokenize(Encoding.UTF8.GetBytes("float x = 1.5;"));
        Check(tokens.Length == 6 && tokens[1] == new ShaderToken(ShaderCompiler.TokenIdentifier, 6, 1) && tokens[5].Kind == ShaderCompiler.TokenEof, "tokens");
        Check(ShaderCompiler.DescribeToken(ShaderCompiler.TokenIdentifier) == "a name", "token described");
        Check(ShaderCompiler.Spelling(ShaderType.Vec3, 2) == "float3", "type spelling");
        try
        {
            ShaderCompiler.Tokenize("a $"u8);
            Check(false, "a stray byte throws");
        }
        catch (ShaderException e)
        {
            Check(e.Status == ShaderStatus.CompileFailed && e.Message.EndsWith(" 2"), "a stray byte throws");
        }

        Console.WriteLine($"fluxion-shader C# tests passed ({checks} checks)");
        return 0;
    }

    static string Corpus(string name)
    {
        using var stream = typeof(Program).Assembly.GetManifestResourceStream(name)!;
        return new StreamReader(stream).ReadToEnd();
    }

    static readonly bool dxc = File.Exists(Path.Combine(AppContext.BaseDirectory, "dxcompiler.dll"));

    static void Described()
    {
        const string source = """
            // SPDX-License-Identifier: MIT OR Apache-2.0
            // Where the vertex is.
            attribute vec2 corner;

            /* How it is
             * looked at. */
            [[group("Camera"), order(-2)]]
            uniform Frame {
                // How rough it is, 0 to 1.
                [[range(0, 1.5), name("Rough \"ness\"")]] [[hidden]]
                float roughness = 0.5; // not of the next
                vec4 tint;
            }

            // The colour under it: é.
            [[srgb, default(white)]] texture2d picture;

            // Not this one.

            [[node]] vec4 shade([[name("Where")]] vec2 at, float much) { return sample(picture, at) * much; }

            [[draws(true)]]
            vertex { position = vec4(corner, 0.0, 1.0); }
            fragment { target = shade(vec2(0.0), roughness) + tint; }
            """;
        var quiet = ShaderCompiler.Compile(source);
        Check(quiet.Ok && quiet.Functions.Length == 0 && quiet.Blocks[0].Fields[0].About is { Comment: "", Place.Line: 0, Hints.Length: 3 }, "hints without describe");
        Check(quiet.Attributes[0] == new ShaderAttribute("corner", ShaderType.Vec2, 0), "a record without anything said of it equals one made by hand");

        var told = ShaderCompiler.Compile(source, new ShaderOptions { Describe = true });
        Check(told.Ok, told.Log);
        Check(told.Attributes[0].About is { Comment: "Where the vertex is.", Place: { Line: 3, Column: 16 } }, "the comment and the place of an attribute");
        var frame = told.Blocks[0];
        Check(frame.About.Comment == "How it is\nlooked at." && frame.About.Hint("order")!.Arguments[0] is { Kind: ShaderArgumentKind.Number, Number: -2f, Text: "-2" }, "a block");
        var roughness = frame.Fields[0].About;
        Check(roughness.Comment == "How rough it is, 0 to 1." && roughness.Hints.Select(h => h.Name).SequenceEqual(["range", "name", "hidden"]), "a field");
        Check(roughness.Hint("name")!.Arguments[0] is { Kind: ShaderArgumentKind.Text, Text: "Rough \"ness\"" } && roughness.Hint("range")!.Arguments[1].Number == 1.5f, "what a hint is told");
        Check(roughness.Hint("range")!.Place is { Line: 10, Column: 7 }, "where a hint is");
        Check(frame.Fields[1].About.Comment == "", "a comment beside a field is not the next one's");
        Check(told.Textures[0].About is { Comment: "The colour under it: é." } picture && picture.Hint("default")!.Arguments[0] is { Kind: ShaderArgumentKind.Word, Text: "white" }, "a picture");
        Check(told.AboutStages[(int)ShaderStage.Vertex] is { Place.Line: 23 } vertex && vertex.Hint("draws")!.Arguments[0].Text == "true", "a stage");
        Check(told.Functions is [{ Name: "shade", Returns: ShaderType.Vec4, About: { Comment: "", Hints: [{ Name: "node" }] } } shade]
            && shade.Parameters is [{ Name: "at", Type: ShaderType.Vec2, About.Hints: [{ Name: "name" }] }, { Name: "much", Type: ShaderType.Float, About.Hints: [] }], "a function");
        string body = Encoding.UTF8.GetString(Encoding.UTF8.GetBytes(source), (int)told.Functions[0].SourceOffset, (int)told.Functions[0].SourceLength);
        Check(body.StartsWith("vec4 shade(") && body.EndsWith("* much; }"), "a function's own text");

        var library = ShaderCompiler.Compile("texture2d picture;\nfloat half_of(float x) { return x * 0.5; }\n", new ShaderOptions { Library = true, Describe = true });
        Check(library.Ok && library.Functions.Length == 1 && library.Textures.Length == 1 && library.Stages == ShaderStages.None, "a library has no stage");
        Check(ShaderCompiler.Tokenize("a \"b c\""u8) is [_, { Kind: ShaderCompiler.TokenText, Length: 5 }, _], "a text is one token");
    }

    static void EveryMistake()
    {
        var half = ShaderCompiler.Compile("// Half of it.\nfloat half_of(float x) { return x * 0.5; }\nvec4 broken(vec2) { return vec4(1.0); }\nvertex { position = ; }\n", new ShaderOptions { Describe = true });
        Check(!half.Ok && half.Problems.Length == 2 && half.Functions is [{ Name: "half_of", About.Comment: "Half of it." }], "the functions of a source that does not compile");
        var wrong = ShaderCompiler.Compile("vertex {\n    position = vec4(1.0)\n    float a = ;\n    float b = a + missing;\n}\nfragment { target = $; }\n", new ShaderOptions { Describe = true });
        Check(wrong.Status == ShaderStatus.CompileFailed && wrong.Problems.Select(p => p.Line).Order().SequenceEqual([3u, 3u, 4u, 6u]), "every mistake is said: " + wrong.Log);
    }

    static void Colours()
    {
        const string source = "vertex { position = vec4(0.0); }\nfragment { target = vec4(0.0); target3 = vec4(3.0); target7 = vec4(7.0); }\n";
        var given = ShaderCompiler.Compile(source, new ShaderOptions { Targets = ShaderTargets.All | ShaderTargets.Hlsl66 | (dxc ? ShaderTargets.Dxil : ShaderTargets.None) });
        Check(given.Ok && given.Colours == (1u << 0 | 1u << 3 | 1u << 7), "the colours a fragment stage gives");
        Check(given[ShaderTarget.GlslEs300].FragmentText!.Contains("layout(location = 7) out vec4 fluxion_target7;"), "glsl es eighth colour");
        if (dxc) Check(given[ShaderTarget.Dxil].Bytes(ShaderStage.Fragment) is [(byte)'D', (byte)'X', (byte)'B', (byte)'C', ..], "dxil of eight colours");
    }

    static void Rays()
    {
        string rays = Corpus("rays.fxs");
        var followed = ShaderCompiler.Compile(rays, new ShaderOptions { Targets = ShaderTargets.Modern | (dxc ? ShaderTargets.Dxil : ShaderTargets.None) });
        Check(followed.Ok && followed.Features == ShaderFeatures.Rays, "a shader that follows rays says so");
        Check(followed.Raytrees is [{ Name: "world", Slot: 0 }], "its raytree");
        Check(followed[ShaderTarget.Hlsl66].Text(ShaderStage.Compute)!.Contains("RaytracingAccelerationStructure world : register(t0, space2);"), "hlsl 6.6 raytree");
        if (dxc) Check(followed[ShaderTarget.Dxil].Bytes(ShaderStage.Compute) is [(byte)'D', (byte)'X', (byte)'B', (byte)'C', ..], "dxil of a ray");

        var old = ShaderCompiler.Compile(rays, new ShaderOptions { Targets = ShaderTargets.Hlsl50 });
        Check(old.Status == ShaderStatus.CompileFailed && old.Log.Contains("the hlsl_50 target cannot say a ray query"), "hlsl 5.0 refuses it");
        Check(ShaderCompiler.Spelling(ShaderType.Raytree, 0) == "raytree" && ShaderCompiler.Spelling(ShaderType.RayQuery, 0) == "ray_query", "ray types");
    }

    static void Compute()
    {
        string particles = Corpus("particles.fxs");
        var targets = ShaderTargets.Modern | ShaderTargets.Hlsl50 | (dxc ? ShaderTargets.Dxil : ShaderTargets.None);
        var compute = ShaderCompiler.Compile(particles, new ShaderOptions { Targets = targets });
        Check(compute.Ok && compute.Stages == ShaderStages.Compute && compute.Has(ShaderStage.Compute), "a compute shader compiles");
        Check(compute.Groups[(int)ShaderStage.Compute] == new ShaderGroup(64, 1, 1) && compute.Mesh == null, "its group");
        Check(compute.Features == ShaderFeatures.None && compute.Raytrees.Length == 0, "and no rays");
        Check(compute.SpirvVersion == 0x00010500u && compute[ShaderTarget.SpirvVulkan].Words(ShaderStage.Compute)![1] == 0x00010500u, "spir-v 1.5");
        Check(compute[ShaderTarget.SpirvVulkan].VertexWords == null, "no vertex stage");
        Check(compute[ShaderTarget.Hlsl66].Text(ShaderStage.Compute)!.Contains("[numthreads(64, 1, 1)]"), "hlsl 6.6 group");
        Check(compute.Buffers is [{ Name: "particles", Writable: true, Type: ShaderType.Void, StructName: "Particle", Stride: 48 }, { Name: "forces", Slot: 1, Writable: false, Type: ShaderType.Vec4, Stride: 16 }], "buffers");
        Check(compute.Buffers[0].Fields is [_, { Offset: 16 }, { Offset: 32 }, { Name: "seed", Type: ShaderType.Uint, Offset: 36 }], "struct fields");
        if (dxc) Check(compute[ShaderTarget.Dxil].Bytes(ShaderStage.Compute) is [(byte)'D', (byte)'X', (byte)'B', (byte)'C', ..], "dxil container");
        if (dxc) DxilKept(particles, compute[ShaderTarget.Dxil].Bytes(ShaderStage.Compute)!);

        var glsl = ShaderCompiler.Compile(particles);
        Check(glsl.Status == ShaderStatus.CompileFailed && glsl.Log.Contains("the glsl_330 target cannot say a compute stage"), "glsl refuses it");
    }

    /// <summary>The compute stage's DXIL through a cache of one entry: stored the first time, read back the second.</summary>
    static void DxilKept(string particles, byte[] plain)
    {
        var cache = (nint*)NativeMemory.AllocZeroed(4, (nuint)sizeof(nint));
        cache[1] = (nint)(delegate* unmanaged[Cdecl]<void*, byte*, void**, nuint*, byte>)&EntryLoad;
        cache[3] = (nint)(delegate* unmanaged[Cdecl]<void*, byte*, void*, nuint, void>)&EntryStore;
        var options = new ShaderOptions { Targets = ShaderTargets.Dxil, DxilCache = (nint)cache };
        var first = ShaderCompiler.Compile(particles, options)[ShaderTarget.Dxil].Bytes(ShaderStage.Compute)!;
        Check(entryStores == 1 && entryHits == 0 && first.SequenceEqual(plain), "dxil stored once, as compiled");
        var again = ShaderCompiler.Compile(particles, options)[ShaderTarget.Dxil].Bytes(ShaderStage.Compute)!;
        Check(entryStores == 1 && entryHits == 1 && again.SequenceEqual(plain), "dxil read back from the cache");
        NativeMemory.Free(entryBytes);
        NativeMemory.Free(cache);
    }

    static readonly byte[] entryKey = new byte[32];
    static byte* entryBytes;
    static nuint entrySize;
    static int entryHits, entryStores;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static byte EntryLoad(void* context, byte* key, void** bytes, nuint* size)
    {
        if (entryBytes == null || !new ReadOnlySpan<byte>(key, 32).SequenceEqual(entryKey)) return 0;
        entryHits++;
        *bytes = entryBytes;
        *size = entrySize;
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void EntryStore(void* context, byte* key, void* bytes, nuint size)
    {
        NativeMemory.Free(entryBytes);
        entryBytes = (byte*)NativeMemory.Alloc(size);
        new ReadOnlySpan<byte>(bytes, (int)size).CopyTo(new Span<byte>(entryBytes, (int)size));
        new ReadOnlySpan<byte>(key, 32).CopyTo(entryKey);
        entrySize = size;
        entryStores++;
    }
}
