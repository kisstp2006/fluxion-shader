// SPDX-License-Identifier: BSL-1.0
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Fluxion.ShaderCompiler;

/// <summary>Code/ShaderCompiler/fluxion_shader.h, one for one.</summary>
internal static unsafe partial class Native
{
    private const string Lib = "fluxion_shader";

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_allocator
    {
        internal delegate* unmanaged[Cdecl]<void*, void*, nuint, nuint, void*> realloc_fn;
        internal void* context;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_options
    {
        internal uint targets, uniform_set, texture_set, debug_names, depth_only;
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
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_attribute
    {
        internal fx_shader_string name;
        internal uint type, location;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_field
    {
        internal fx_shader_string name;
        internal uint type, count, offset, default_count;
        internal float* defaults;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_block
    {
        internal fx_shader_string name;
        internal uint slot, size;
        internal fx_shader_field* fields;
        internal nuint field_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_shader_texture
    {
        internal fx_shader_string name;
        internal uint slot, type;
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
        internal fx_shader_output output0, output1, output2, output3;
        internal fx_shader_attribute* attributes;
        internal nuint attribute_count;
        internal fx_shader_block* blocks;
        internal nuint block_count;
        internal fx_shader_texture* textures;
        internal nuint texture_count;
        internal fx_shader_string log;
        internal fx_shader_problem* problems;
        internal nuint problem_count;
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
