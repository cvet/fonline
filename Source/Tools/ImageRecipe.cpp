// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ImageRecipe.h"

#include "AnyData.h"
#include "ImageImport.h"
#include "ResourceDefaults.h"
#include "Settings.h"
#include "SpriteResource.h"

FO_BEGIN_NAMESPACE

static constexpr string_view ANGLE_SECTION_PREFIX {"DirAngle "};
static constexpr size_t MAX_ANGLE_SECTIONS {255};

static auto ReadAngleSection(string_view section, string_view fname) -> int16_t
{
    string_view digits {section.substr(ANGLE_SECTION_PREFIX.size())};
    bool canonical {!digits.empty() && digits.size() <= 3 && (digits.size() == 1 || digits.front() != '0') && std::all_of(digits.begin(), digits.end(), [](char ch) { return ch >= '0' && ch <= '9'; })};
    int32_t angle {};

    if (canonical) {
        auto parsed {std::from_chars(digits.data(), digits.data() + digits.size(), angle)};
        canonical = parsed.ec == std::errc {} && parsed.ptr == digits.data() + digits.size();
    }

    FO_VERIFY_AND_THROW(canonical && angle >= 0 && angle <= 359, "FOFRM DirAngle section requires a canonical angle from 0 to 359", fname, section);

    return numeric_cast<int16_t>(angle);
}

static auto ReadBox(string_view value, string_view fname) -> SpriteGeometryBox
{
    auto parsed_box {AnyData::ParseValue(string {value}, false, true, AnyData::ValueType::String)};
    const auto& tokens {parsed_box.AsArray()};
    FO_VERIFY_AND_THROW(tokens.Size() == 3 || tokens.Size() == 4, "FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw", fname, value);

    array<float32_t, 4> numbers {};

    for (size_t index {0}; index < tokens.Size(); index++) {
        strvex token {tokens[index].AsString()};
        bool numeric {token.is_number()};
        FO_VERIFY_AND_THROW(numeric, "FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw", fname, value);
        numbers[index] = token.to_float32();
    }

    // The box rules are shared with the viewer try-on, so both accept and fold the same values
    SpriteGeometryBox box {numbers[0], numbers[1], numbers[2], numbers[3]};
    bool valid {SpriteGeometryHelper::GetBoxError(box).empty()};
    FO_VERIFY_AND_THROW(valid, "FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw", fname, value);

    box.Yaw = SpriteGeometryHelper::NormalizeBoxYaw(box.Yaw);

    return box;
}

static auto ReadDensity(string_view value, string_view fname) -> int32_t
{
    int32_t density {};
    auto parsed {std::from_chars(value.data(), value.data() + value.size(), density)};
    bool valid {parsed.ec == std::errc {} && parsed.ptr == value.data() + value.size() && density >= 1 && density <= SPRITE_RESOURCE_MAX_DENSITY};
    FO_VERIFY_AND_THROW(valid, "FOFRM Density requires a supported whole number of pixels per map unit", fname, value, SPRITE_RESOURCE_MAX_DENSITY);

    return density;
}

auto ParseImageRecipe(string_view fname, string_view text) -> ImageRecipe
{
    ImageRecipe recipe {ConfigFile {string {text}}};
    recipe.References.emplace(string {}, vector<string> {});
    const ConfigFile& fofrm {recipe.Values};

    auto is_indexed_key {[](string_view key, string_view prefix) {
        if (!key.starts_with(prefix)) {
            return false;
        }

        string_view index {key.substr(prefix.size())};
        return !index.empty() && std::all_of(index.begin(), index.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
    }};

    string_view direction_prefix {FO_GEOMETRY == 1 ? "HexDir" : "SquareDir"};
    bool has_direction_sections {};

    for (const auto& [section, entries] : fofrm.GetOrderedSections()) {
        if (section.starts_with("Dir_") || section.starts_with("dir_") || section.starts_with("DIR_") || section.starts_with("Dir ")) {
            FO_TEMPORARY_COMPAT(FofrmLegacyDescriptor, "2026-12-31");
            throw ImageBakerException("Legacy FOFRM section; migrate direction zero to the unnamed section and use HexDir/SquareDir indexes", fname, section);
        }

        bool valid_section {section.empty()};

        for (int32_t dir {1}; !valid_section && dir < GameSettings::MAP_DIR_COUNT; dir++) {
            valid_section = section == strex("{} {}", direction_prefix, dir).str();
        }

        has_direction_sections = has_direction_sections || (valid_section && !section.empty());

        if (!valid_section && section.starts_with(ANGLE_SECTION_PREFIX)) {
            recipe.AngleSections.emplace_back(ReadAngleSection(section, fname), string {section});
            valid_section = true;
        }

        if (!valid_section) {
            throw ImageBakerException("FOFRM section requires HexDir/SquareDir or DirAngle and a supported nonzero index; direction zero is unnamed", fname, section);
        }

        for (const auto& [key, value] : *entries) {
            ignore_unused(value);

            if (key == "Alias") {
                FO_TEMPORARY_COMPAT(FofrmWholeCollectionSource, "2026-12-31");
                throw ImageBakerException("FOFRM Alias was replaced by Source", fname, section);
            }

            if (key == "Fps" && !section.empty()) {
                throw ImageBakerException("FOFRM Fps is allowed only in the unnamed section", fname, section);
            }

            if (key == "GeometryBox" && !section.empty()) {
                throw ImageBakerException("FOFRM GeometryBox is allowed only in the unnamed section", fname, section);
            }

            if (key == "Effect" && !section.empty()) {
                throw ImageBakerException("FOFRM Effect is allowed only in the unnamed section", fname, section);
            }

            if (key == "Density" && !section.empty()) {
                throw ImageBakerException("FOFRM Density is allowed only in the unnamed section", fname, section);
            }

            if (key == "Count" || key == "OffsetX" || key == "OffsetY" || key == "Frm" || key == "fps" || key == "count" || key == "offs_x" || key == "offs_y" || key == "effect" || key == "frm" || key == "alias" || key == "offsetX" || key == "offsetY" || is_indexed_key(key, "Frm_") || is_indexed_key(key, "frm_") || is_indexed_key(key, "next_x_") || is_indexed_key(key, "next_y_") || is_indexed_key(key, "nextX_") || is_indexed_key(key, "nextY_") || is_indexed_key(key, "NextX_") || is_indexed_key(key, "NextY_")) {
                FO_TEMPORARY_COMPAT(FofrmLegacyDescriptor, "2026-12-31");
                throw ImageBakerException("Legacy FOFRM key; migrate to Frame, Frames, Offset and FrameOffsets", fname, section, key);
            }

            if (key == "Move" || key == "FrameMoves") {
                FO_TEMPORARY_COMPAT(FofrmLegacyMotionKeys, "2026-12-31");
                throw ImageBakerException("FOFRM Move/FrameMoves were replaced by Motion/FrameMotions", fname, section, key);
            }

            if (key != "GeometryBox" && key != "Duration" && key != "FrameDurations" && key != "Resample" && key != "PixelUsage" && key != "ColorSpace" && key != "Flip" && key != "FrameFlips" && key != "Rotate" && key != "FrameRotations" && key != "Canvas" && key != "FrameCanvases" && key != "CanvasOffset" && key != "FrameCanvasOffsets" && key != "Motion" && key != "FrameMotions" && key != "InputDir" && key != "FrameInputDirs" && key != "FrameIndices" && key != "Crop" && key != "FrameCrops" && key != "Grid" && key != "Source" && key != "Effect" && key != "Density" && key != "Fps" && key != "Offset" && key != "FrameOffsets" && key != "Size" && key != "FrameSizes" && key != "Frame" && key != "Frames") {
                throw ImageBakerException("FOFRM key requires a supported PascalCase name", fname, section, key);
            }
        }
    }

    std::ranges::sort(recipe.AngleSections, [](const auto& left, const auto& right) { return left.first < right.first; });

    bool unique_angles {std::ranges::adjacent_find(recipe.AngleSections, [](const auto& left, const auto& right) { return left.first == right.first; }) == recipe.AngleSections.end()};
    FO_VERIFY_AND_THROW(unique_angles, "FOFRM DirAngle sections require unique angles", fname);

    bool has_box {fofrm.HasKey("", "GeometryBox")};
    bool has_angles {!recipe.AngleSections.empty()};

    if (has_box) {
        recipe.Box = ReadBox(fofrm.GetAsStr("", "GeometryBox"), fname);
    }

    FO_VERIFY_AND_THROW(!has_box || has_angles, "FOFRM GeometryBox requires at least one DirAngle section", fname);
    FO_VERIFY_AND_THROW(!has_angles || !has_direction_sections, "FOFRM DirAngle sections cannot be combined with direction sections", fname);
    FO_VERIFY_AND_THROW(!has_angles || !(fofrm.HasKey("", "Frame") || fofrm.HasKey("", "Frames") || fofrm.HasKey("", "Source")), "FOFRM DirAngle sections replace root frames and Source", fname);
    FO_VERIFY_AND_THROW(!has_angles || !(fofrm.HasKey("", "FrameDurations") || fofrm.HasKey("", "FrameIndices")), "FOFRM DirAngle sections do not accept root FrameDurations or FrameIndices", fname);
    FO_VERIFY_AND_THROW(!has_angles || has_box, "FOFRM DirAngle sections require GeometryBox", fname);
    FO_VERIFY_AND_THROW(recipe.AngleSections.size() <= MAX_ANGLE_SECTIONS, "FOFRM supports at most 255 DirAngle sections", fname, recipe.AngleSections.size());

    if (fofrm.HasKey("", "Effect")) {
        recipe.Effect = string {fofrm.GetAsStr("", "Effect")};
        string effect_ext {static_cast<string&&>(strex(recipe.Effect).get_file_extension())};
        FO_VERIFY_AND_THROW(effect_ext == ResourceExtensions::Fofx, "FOFRM Effect requires a .fofx effect resource path", fname, recipe.Effect);
        FO_VERIFY_AND_THROW(recipe.Effect.size() <= std::numeric_limits<uint16_t>::max(), "FOFRM Effect path exceeds the serialized length", fname, recipe.Effect.size());
    }

    if (fofrm.HasKey("", "Density")) {
        recipe.Density = ReadDensity(fofrm.GetAsStr("", "Density"), fname);
    }

    bool has_source {fofrm.HasKey("", "Source")};

    if (has_source) {
        recipe.Source = string {fofrm.GetAsStr("", "Source")};
        FO_VERIFY_AND_THROW(!recipe.Source.empty(), "FOFRM Source must be nonempty", fname);
    }

    for (const auto& [section, entries] : fofrm.GetOrderedSections()) {
        ignore_unused(entries);

        int32_t timeline_forms {(fofrm.HasKey(section, "Duration") ? 1 : 0) + (fofrm.HasKey(section, "FrameDurations") ? 1 : 0) + (fofrm.HasKey(section, "Fps") ? 1 : 0)};
        FO_VERIFY_AND_THROW(timeline_forms <= 1, "FOFRM Duration, FrameDurations and Fps are mutually exclusive in one section", fname, section);

        bool has_frame {fofrm.HasKey(section, "Frame")};
        bool has_frames {fofrm.HasKey(section, "Frames")};
        FO_VERIFY_AND_THROW(section.empty() || !fofrm.HasKey(section, "Source"), "FOFRM Source is allowed only in the unnamed section", fname, section);
        FO_VERIFY_AND_THROW(!has_source || !(has_frame || has_frames), "FOFRM Source and Frame/Frames are mutually exclusive", fname, section);
        FO_VERIFY_AND_THROW(!(has_frame && has_frames), "FOFRM Frame and Frames are mutually exclusive", fname, section);

        vector<string> references {};

        if (has_frame) {
            string_view reference {fofrm.GetAsStr(section, "Frame")};

            if (!reference.empty()) {
                references.emplace_back(reference);
            }
        }
        else if (has_frames) {
            auto parsed {AnyData::ParseValue(string {fofrm.GetAsStr(section, "Frames")}, false, true, AnyData::ValueType::String)};

            for (const auto& reference : parsed.AsArray()) {
                references.emplace_back(reference.AsString());
            }
        }

        FO_VERIFY_AND_THROW(!(has_frame || has_frames) || !references.empty(), "FOFRM Frame or Frames must be nonempty", fname, section);
        recipe.References.insert_or_assign(string {section}, std::move(references));
    }

    if (!has_source && !has_angles && recipe.References.size() > 1) {
        for (int32_t direction {1}; direction < GameSettings::MAP_DIR_COUNT; direction++) {
            string section {strex("{} {}", direction_prefix, direction).str()};
            FO_VERIFY_AND_THROW(fofrm.HasSection(section) && !recipe.References.at(section).empty(), "FOFRM composition requires a complete direction table", fname, section);
        }
    }

    return recipe;
}

FO_END_NAMESPACE
