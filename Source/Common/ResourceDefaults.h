// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// Extensions of the resource formats the bakers and loaders select by name, in the lowercase form get_file_extension returns
namespace ResourceExtensions
{
    // Source images and the loaders that read them
    inline constexpr string_view Png {"png"};
    inline constexpr string_view Tga {"tga"};
    inline constexpr string_view Fofrm {"fofrm"};
#if FO_IMAGE_FRM
    inline constexpr string_view Frm {"frm"};
    inline constexpr string_view Fr0 {"fr0"};
#endif
#if FO_IMAGE_RIX
    inline constexpr string_view Rix {"rix"};
#endif
#if FO_IMAGE_ART
    inline constexpr string_view Art {"art"};
#endif
#if FO_IMAGE_SPR
    inline constexpr string_view Spr {"spr"};
#endif
#if FO_IMAGE_ZAR
    inline constexpr string_view Zar {"zar"};
#endif
#if FO_IMAGE_TIL
    inline constexpr string_view Til {"til"};
#endif
#if FO_IMAGE_MOS
    inline constexpr string_view Mos {"mos"};
#endif
#if FO_IMAGE_BAM
    inline constexpr string_view Bam {"bam"};
#endif

    // Audio and models
    inline constexpr string_view Wav {"wav"};
    inline constexpr string_view Ogg {"ogg"};
#if FO_AUDIO_ACM
    inline constexpr string_view Acm {"acm"};
#endif
#if FO_ENABLE_3D
    inline constexpr string_view Fo3d {"fo3d"};
    inline constexpr string_view Fbx {"fbx"};
    inline constexpr string_view Dae {"dae"};
    inline constexpr string_view Obj {"obj"};
#endif

    // Particles and effects
    inline constexpr string_view Fofx {"fofx"};
#if FO_SPARK_PARTICLES
    inline constexpr string_view Spark {"spark"};
    inline constexpr string_view Spk {"spk"};
#endif
#if FO_EFFEKSEER_PARTICLES
    inline constexpr string_view Efk {"efk"};
    inline constexpr string_view Efkproj {"efkproj"};
#endif

    // Scripts, managed projects and data
    inline constexpr string_view Fos {"fos"};
    inline constexpr string_view Cs {"cs"};
    inline constexpr string_view Foinfo {"foinfo"};
    inline constexpr string_view Fotxt {"fotxt"};
#if FO_MANAGED_SCRIPTING
    inline constexpr string_view Csproj {"csproj"};
    inline constexpr string_view Dll {"dll"};
#endif
#if FO_DATABASE_JSON
    inline constexpr string_view Json {"json"};
#endif

    // Baked outputs, one per engine role
    inline constexpr string_view Fores {"fores"};
#if FO_ANGELSCRIPT_SCRIPTING
    inline constexpr string_view FosBinServer {"fos-bin-server"};
    inline constexpr string_view FosBinClient {"fos-bin-client"};
    inline constexpr string_view FosBinMapper {"fos-bin-mapper"};
#endif
    inline constexpr string_view FoproBinServer {"fopro-bin-server"};
    inline constexpr string_view FoproBinClient {"fopro-bin-client"};
    inline constexpr string_view FoproBinMapper {"fopro-bin-mapper"};
    inline constexpr string_view FometaServer {"fometa-server"};
    inline constexpr string_view FometaClient {"fometa-client"};
    inline constexpr string_view FometaMapper {"fometa-mapper"};
    inline constexpr string_view FomainServer {"fomain-server"};
    inline constexpr string_view FomainClient {"fomain-client"};
    inline constexpr string_view FomapBinServer {"fomap-bin-server"};
    inline constexpr string_view FomapBinClient {"fomap-bin-client"};
    inline constexpr string_view FotxtBin {"fotxt-bin"};

    // Baked output of one pack: the pack name, a dot and the extension
    auto MakePackOutputName(string_view pack_name, string_view extension) -> string;
}

// Leading part of the role-specific baked extensions, for bake targets that name one role or all of them
namespace ResourcePrefixes
{
#if FO_ANGELSCRIPT_SCRIPTING
    inline constexpr string_view Fos {"fos-"};
#endif
    inline constexpr string_view Fopro {"fopro-"};
    inline constexpr string_view Fometa {"fometa-"};
    inline constexpr string_view Fomain {"fomain-"};
    inline constexpr string_view Fomap {"fomap-"};
    inline constexpr string_view Fotxt {"fotxt-"};
}

// Dotted endings, for names that are tested as text and compound endings that one extension cannot express
namespace ResourceSuffixes
{
    inline constexpr string_view Fores {".fores"};
    inline constexpr string_view PatchFores {".patch.fores"};
#if FO_MANAGED_SCRIPTING
    inline constexpr string_view Dll {".dll"};
    inline constexpr string_view GenCs {".gen.cs"};
    inline constexpr string_view GenCsproj {".gen.csproj"};
    inline constexpr string_view GenSln {".gen.sln"};
    inline constexpr string_view Cmd {".cmd"};
    inline constexpr string_view Bat {".bat"};
#endif
}

namespace EffectDefaults
{
    inline constexpr string_view Sprite2D {"Effects/2D_Default.fofx"};
    inline constexpr string_view NoDepth2D {"Effects/2D_NoDepth.fofx"};
    inline constexpr string_view Primitive {"Effects/Primitive_Default.fofx"};
    inline constexpr string_view Light {"Effects/Primitive_Light.fofx"};
    inline constexpr string_view Fog {"Effects/Primitive_Fog.fofx"};
    inline constexpr string_view FlushRenderTarget {"Effects/Flush_RenderTarget.fofx"};
    inline constexpr string_view FlushPrimitive {"Effects/Flush_Primitive.fofx"};
    inline constexpr string_view FlushMap {"Effects/Flush_Map.fofx"};
    inline constexpr string_view FlushLight {"Effects/Flush_Light.fofx"};
    inline constexpr string_view FlushFog {"Effects/Flush_Fog.fofx"};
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
        Fog,
        FlushRenderTarget,
        FlushPrimitive,
        FlushMap,
        FlushLight,
        FlushFog,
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
