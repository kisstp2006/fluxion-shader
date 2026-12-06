// SPDX-License-Identifier: BSL-1.0
// The C# binding: the sprite shader to every target and to one, a mistake,
// and the tokens. Run with `zig build test-managed`.
using System.Text;
using Fluxion.ShaderCompiler;

static class Program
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
}
