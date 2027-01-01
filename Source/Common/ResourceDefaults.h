// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// Extensions of the resource formats the bakers and loaders select by name, in the lowercase form get_file_extension returns
namespace ResourceExtensions
{
    // Source images and the loaders that read them
    inline constexpr string Png {"png"};
    inline constexpr string Tga {"tga"};
    inline constexpr string Fofrm {"fofrm"};
#if FO_IMAGE_FRM
    inline constexpr string Frm {"frm"};
    inline constexpr string Fr0 {"fr0"};
#endif
#if FO_IMAGE_RIX
    inline constexpr string Rix {"rix"};
#endif
#if FO_IMAGE_ART
    inline constexpr string Art {"art"};
#endif
#if FO_IMAGE_SPR
    inline constexpr string Spr {"spr"};
#endif
#if FO_IMAGE_ZAR
    inline constexpr string Zar {"zar"};
#endif
#if FO_IMAGE_TIL
    inline constexpr string Til {"til"};
#endif
#if FO_IMAGE_MOS
    inline constexpr string Mos {"mos"};
#endif
#if FO_IMAGE_BAM
    inline constexpr string Bam {"bam"};
#endif

    // Audio
    inline constexpr string Wav {"wav"};
    inline constexpr string Ogg {"ogg"};
#if FO_AUDIO_ACM
    inline constexpr string Acm {"acm"};
#endif

    // Every audio format the baker takes; a baked sound keeps its authored name, so the client finds sounds by these too
    inline constexpr auto AudioFormats {std::to_array<string_view>({
        Wav,
        Ogg,
#if FO_AUDIO_ACM
        Acm,
#endif
    })};

#if FO_ENABLE_3D
    // Models
    inline constexpr string Fo3d {"fo3d"};
    inline constexpr string Fbx {"fbx"};
    inline constexpr string Dae {"dae"};
    inline constexpr string Obj {"obj"};
#endif

    // Particles and effects
    inline constexpr string Fofx {"fofx"};
#if FO_SPARK_PARTICLES
    inline constexpr string Spark {"spark"};
    inline constexpr string Spk {"spk"};
#endif
#if FO_EFFEKSEER_PARTICLES
    inline constexpr string Efk {"efk"};
    inline constexpr string Efkproj {"efkproj"};
#endif

    // Scripts, managed projects and data
    inline constexpr string Fos {"fos"};
    inline constexpr string Cs {"cs"};
    inline constexpr string Foinfo {"foinfo"};
    inline constexpr string Fotxt {"fotxt"};
#if FO_MANAGED_SCRIPTING
    inline constexpr string Csproj {"csproj"};
    inline constexpr string Dll {"dll"};
#endif
#if FO_NATIVE_SCRIPTING
    inline constexpr string Cppm {"cppm"};
    inline constexpr string Ixx {"ixx"};
#endif
#if FO_DATABASE_JSON
    inline constexpr string Json {"json"};
#endif

    // Baked outputs, one per engine role
    inline constexpr string Fores {"fores"};
#if FO_ANGELSCRIPT_SCRIPTING
    inline constexpr string FosBinServer {"fos-bin-server"};
    inline constexpr string FosBinClient {"fos-bin-client"};
    inline constexpr string FosBinMapper {"fos-bin-mapper"};
#endif
    inline constexpr string FoproBinServer {"fopro-bin-server"};
    inline constexpr string FoproBinClient {"fopro-bin-client"};
    inline constexpr string FoproBinMapper {"fopro-bin-mapper"};
    inline constexpr string FometaServer {"fometa-server"};
    inline constexpr string FometaClient {"fometa-client"};
    inline constexpr string FometaMapper {"fometa-mapper"};
    inline constexpr string FomainServer {"fomain-server"};
    inline constexpr string FomainClient {"fomain-client"};
    inline constexpr string FomapBinServer {"fomap-bin-server"};
    inline constexpr string FomapBinClient {"fomap-bin-client"};
    inline constexpr string FotxtBin {"fotxt-bin"};
    inline constexpr string FotxtBinServer {"fotxt-bin-server"};

    // Baked output of one pack: the pack name, a dot and the extension
    auto MakePackOutputName(string_view pack_name, string_view extension) -> string;

#if FO_NATIVE_SCRIPTING
    // Source of a native script module, which declares metadata with the tags of the script backends
    auto IsNativeScriptModule(string_view path) -> bool;
#endif
}

// Leading part of the role-specific baked extensions, for bake targets that name one role or all of them
namespace ResourcePrefixes
{
#if FO_ANGELSCRIPT_SCRIPTING
    inline constexpr string Fos {"fos-"};
#endif
    inline constexpr string Fopro {"fopro-"};
    inline constexpr string Fometa {"fometa-"};
    inline constexpr string Fomain {"fomain-"};
    inline constexpr string Fomap {"fomap-"};
    inline constexpr string Fotxt {"fotxt-"};
}

// Dotted endings, for names that are tested as text and compound endings that one extension cannot express
namespace ResourceSuffixes
{
    inline constexpr string Fores {".fores"};
    inline constexpr string PatchFores {".patch.fores"};
#if FO_MANAGED_SCRIPTING
    inline constexpr string Dll {".dll"};
    inline constexpr string GenCs {".gen.cs"};
    inline constexpr string GenCsproj {".gen.csproj"};
    inline constexpr string GenSln {".gen.sln"};
    inline constexpr string Cmd {".cmd"};
    inline constexpr string Bat {".bat"};
#endif
}

namespace EffectDefaults
{
    inline constexpr string_view Sprite2D {"Effects/2D_Default.fofx"};
    inline constexpr string_view NoDepth2D {"Effects/2D_NoDepth.fofx"};
    inline constexpr string_view Primitive {"Effects/Primitive_Default.fofx"};
    inline constexpr string_view Light {"Effects/Primitive_Light.fofx"};
    inline constexpr string_view FlushRenderTarget {"Effects/Flush_RenderTarget.fofx"};
    inline constexpr string_view FlushPrimitive {"Effects/Flush_Primitive.fofx"};
    inline constexpr string_view FlushMap {"Effects/Flush_Map.fofx"};
    inline constexpr string_view FlushLight {"Effects/Flush_Light.fofx"};
    inline constexpr string_view SkinnedModel {"Effects/3D_Skinned.fofx"};
    inline constexpr string_view ModelShadowBlur {"Effects/ModelShadow_Blur.fofx"};

    inline constexpr string_view ViewAreaFog {"Effects/Primitive_ViewAreaFog.fofx"};
    inline constexpr string_view ParticleColorMul {"Effects/Particles_ColorMulAtlas.fofx"};
    inline constexpr string_view ParticleColorAdd {"Effects/Particles_ColorAddAtlas.fofx"};
    inline constexpr string_view ParticleColorSub {"Effects/Particles_ColorSubAtlas.fofx"};
    inline constexpr string_view ParticleDistortion {"Effects/Particles_DistortionAtlas.fofx"};
    inline constexpr string_view ParticleDistortionAdd {"Effects/Particles_DistortionAddAtlas.fofx"};

    inline constexpr auto Paths {std::to_array<string_view>({
        Sprite2D,
        NoDepth2D,
        Primitive,
        Light,
        FlushRenderTarget,
        FlushPrimitive,
        FlushMap,
        FlushLight,
        ViewAreaFog,
#if FO_ENABLE_3D
        SkinnedModel,
        ModelShadowBlur,
#endif
#if FO_EFFEKSEER_PARTICLES
        ParticleColorMul,
        ParticleColorAdd,
        ParticleColorSub,
#if FO_ENABLE_3D
        ParticleDistortion,
        ParticleDistortionAdd,
#endif
#endif
    })};
}

namespace FontDefaults
{
    // The engine's default font lives in the Embedded pack, so even a bare executable can draw its first texts
    inline constexpr string_view Default {"Fonts/FOnline-Regular.ttf"};
    // The size the font's pixel design is drawn for: its embedded bitmap strike renders exactly at it
    inline constexpr int32_t DefaultPixelSize {10};
}

FO_END_NAMESPACE
