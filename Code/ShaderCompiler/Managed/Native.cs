// SPDX-License-Identifier: MIT OR Apache-2.0
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Fluxion.ShaderCompiler;

/// <summary>Code/ShaderCompiler/fluxion_shader.h, one for one.</summary>
internal static unsafe partial class Native
{
    private const string Lib = "fluxion_shader";
    internal const int TargetCount = 6, StageCount = 5, GroupSize = 3;
    internal const uint TextOutput = 1, WordsOutput = 2;

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_allocator
    {
        internal delegate* unmanaged[Cdecl]<void*, void*, nuint, nuint, void*> realloc_fn;
        internal void* context;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_options
    {
        internal uint targets, uniform_set, texture_set, debug_names, depth_only, storage_set, bindless_set, describe, library;
        internal byte* dxc_directory;
        internal void* dxil_cache;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_string
    {
        internal byte* ptr;
        internal nuint len;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_output
    {
        internal uint kind;
        internal void* vertex;
        internal nuint vertex_length;
        internal void* fragment;
        internal nuint fragment_length;
        internal void* compute;
        internal nuint compute_length;
        internal void* task;
        internal nuint task_length;
        internal void* mesh;
        internal nuint mesh_length;

        /// <summary>A stage's writing, by fx_shader_stage number; null for one it did not write.</summary>
        internal readonly (nint Data, nuint Length) Stage(int stage) => stage switch
        {
            0 => ((nint)vertex, vertex_length),
            1 => ((nint)fragment, fragment_length),
            2 => ((nint)compute, compute_length),
            3 => ((nint)task, task_length),
            _ => ((nint)mesh, mesh_length),
        };
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_place
    {
        internal uint offset, line, column;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_hint_argument
    {
        internal uint kind;
        internal float number;
        internal fx_shader_string text;
        internal fx_shader_place place;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_hint
    {
        internal fx_shader_string name;
        internal fx_shader_hint_argument* arguments;
        internal nuint argument_count;
        internal fx_shader_place place;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_about
    {
        internal fx_shader_hint* hints;
        internal nuint hint_count;
        internal fx_shader_string comment;
        internal fx_shader_place place;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_attribute
    {
        internal fx_shader_string name;
        internal uint type, location;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_field
    {
        internal fx_shader_string name;
        internal uint type, count, offset, default_count;
        internal float* defaults;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_block
    {
        internal fx_shader_string name;
        internal uint slot, size;
        internal fx_shader_field* fields;
        internal nuint field_count;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_texture
    {
        internal fx_shader_string name;
        internal uint slot, type, bindless;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_buffer
    {
        internal fx_shader_string name;
        internal uint slot, writable, bindless, type, stride;
        internal fx_shader_string struct_name;
        internal fx_shader_field* fields;
        internal nuint field_count;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_image
    {
        internal fx_shader_string name;
        internal uint slot, type, format;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_raytree
    {
        internal fx_shader_string name;
        internal uint slot;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_parameter
    {
        internal fx_shader_string name;
        internal uint type;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_function
    {
        internal fx_shader_string name;
        internal uint returns;
        internal fx_shader_parameter* parameters;
        internal nuint parameter_count;
        internal uint source_offset, source_length;
        internal fx_shader_about about;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_problem
    {
        internal uint offset, line, column;
        internal fx_shader_string message;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_module
    {
        internal uint status;
        internal fx_shader_output output0, output1, output2, output3, output4, output5;
        internal fx_shader_attribute* attributes;
        internal nuint attribute_count;
        internal fx_shader_block* blocks;
        internal nuint block_count;
        internal fx_shader_texture* textures;
        internal nuint texture_count;
        internal fx_shader_string log;
        internal fx_shader_problem* problems;
        internal nuint problem_count;
        internal uint stages;
        internal fixed uint groups[StageCount * GroupSize];
        internal uint mesh_vertices, mesh_primitives, mesh_topology, shared_bytes, payload_bytes, spirv_version;
        internal fx_shader_buffer* buffers;
        internal nuint buffer_count;
        internal fx_shader_image* images;
        internal nuint image_count;
        internal uint features;
        internal fx_shader_raytree* raytrees;
        internal nuint raytree_count;
        internal uint colours;
        internal fx_shader_about about_stage0, about_stage1, about_stage2, about_stage3, about_stage4;
        internal fx_shader_function* functions;
        internal nuint function_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_token
    {
        internal uint kind, offset, length;
    }

    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial uint fx_shader_abi_version();
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial fx_shader_options fx_shader_default_options();
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial int fx_shader_compile(byte* source, nuint length, fx_shader_options* options, fx_shader_allocator* allocator, fx_shader_module** module);
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial void fx_shader_free(fx_shader_module* module);
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial int fx_shader_tokenize(byte* source, nuint length, fx_shader_token* tokens, nuint capacity, nuint* count, uint* error, uint* errorOffset);
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial byte* fx_shader_token_describe(uint kind);
    [LibraryImport(Lib)][UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl)])] internal static partial byte* fx_shader_type_spelling(uint type, uint language);

    /// <summary>The allocator every call hands the core: the native heap, aligned to 16.</summary>
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    internal static void* Heap(void* context, void* ptr, nuint oldSize, nuint newSize)
    {
        if (newSize == 0)
        {
            NativeMemory.AlignedFree(ptr);
            return null;
        }
        return ptr == null ? NativeMemory.AlignedAlloc(newSize, 16) : NativeMemory.AlignedRealloc(ptr, newSize, 16);
    }
}
