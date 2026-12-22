// FOnline Engine
// SPDX-License-Identifier: MIT

#include "SpriteResource.h"

#include "FileSystem.h"

FO_BEGIN_NAMESPACE

static auto ReadSpriteResourceDirections(const_span<uint8_t> data, optional<int32_t> selected_direction) -> SpriteResourceData;
static void ReadSpriteDirection(FileReader& reader, uint8_t direction_index, bool keep_pixels, SpriteResourceDirectionData& direction, SpriteDirInfo& direction_info);
static auto ReadSpriteFrameMesh(FileReader& reader, isize32 size) -> optional<SpriteMeshData>;

static auto AddSpriteStorageBound(size_t& size, size_t count, size_t element_size, size_t limit) -> bool;
static auto HasSpriteStorageBytes(const_span<uint8_t> data, size_t cursor, uint64_t size) -> bool;
static auto ReadSpriteStorageUInt16(const_span<uint8_t> data, size_t& cursor) -> uint16_t;
static auto ReadSpriteStorageUInt32(const_span<uint8_t> data, size_t& cursor) -> uint32_t;

auto EstimateSpriteResourceStorage(const_span<uint8_t> data, size_t limit) -> optional<size_t>
{
    size_t metadata = sizeof(SpriteResourceData);

    if (metadata > limit) {
        return std::nullopt;
    }

    if (data.size() >= 3 && data[0] == SPRITE_RESOURCE_MAGIC && data[1] == SPRITE_RESOURCE_VERSION) {
        uint8_t direction_count = data[2];

        if (!AddSpriteStorageBound(metadata, direction_count, sizeof(SpriteResourceDirectionData) + sizeof(SpriteDirInfo), limit)) {
            return std::nullopt;
        }

        size_t cursor = 3;

        // The effect path precedes the directions; the final payload bound already charges its characters
        bool effect_complete = HasSpriteStorageBytes(data, cursor, sizeof(uint16_t));

        if (effect_complete) {
            uint16_t effect_length = ReadSpriteStorageUInt16(data, cursor);
            effect_complete = HasSpriteStorageBytes(data, cursor, effect_length);
            cursor += effect_complete ? effect_length : 0;
        }

        for (uint8_t direction_index = 0; effect_complete && direction_index < direction_count; direction_index++) {
            if (!HasSpriteStorageBytes(data, cursor, sizeof(uint16_t) + sizeof(uint32_t))) {
                break;
            }

            uint16_t frame_count = ReadSpriteStorageUInt16(data, cursor);
            uint32_t total_duration = ReadSpriteStorageUInt32(data, cursor);

            if (frame_count == 0 || total_duration < frame_count) {
                break;
            }

            // Declared frame arrays are charged before their records, since the decoder resizes them first
            if (!AddSpriteStorageBound(metadata, frame_count, sizeof(SpriteResourceFrameData) + sizeof(SpriteFrameInfo), limit)) {
                return std::nullopt;
            }

            uint64_t duration_sum = 0;
            bool records_complete = true;

            for (uint16_t frame_index = 0; frame_index < frame_count; frame_index++) {
                if (!HasSpriteStorageBytes(data, cursor, sizeof(uint32_t) + sizeof(int32_t) * 2 + sizeof(int16_t) * 2 + sizeof(uint8_t))) {
                    records_complete = false;
                    break;
                }

                uint32_t duration = ReadSpriteStorageUInt32(data, cursor);
                duration_sum += duration;
                cursor += sizeof(int32_t) * 2 + sizeof(int16_t) * 2;
                uint8_t shared = data[cursor];
                cursor += sizeof(uint8_t);

                if (duration == 0 || shared > 1) {
                    records_complete = false;
                    break;
                }

                if (shared != 0) {
                    if (!HasSpriteStorageBytes(data, cursor, sizeof(uint16_t))) {
                        records_complete = false;
                        break;
                    }

                    uint16_t shared_index = ReadSpriteStorageUInt16(data, cursor);

                    if (shared_index >= frame_index) {
                        records_complete = false;
                        break;
                    }

                    continue;
                }

                if (!HasSpriteStorageBytes(data, cursor, sizeof(uint16_t) * 2)) {
                    records_complete = false;
                    break;
                }

                uint16_t width = ReadSpriteStorageUInt16(data, cursor);
                uint16_t height = ReadSpriteStorageUInt16(data, cursor);

                if (width == 0 || height == 0) {
                    records_complete = false;
                    break;
                }

                uint64_t pixel_bytes = numeric_cast<uint64_t>(width) * height * sizeof(ucolor);

                if (!HasSpriteStorageBytes(data, cursor, pixel_bytes)) {
                    records_complete = false;
                    break;
                }

                cursor += numeric_cast<size_t>(pixel_bytes);

                if (!HasSpriteStorageBytes(data, cursor, sizeof(uint8_t))) {
                    records_complete = false;
                    break;
                }

                uint8_t mesh_kind = data[cursor];
                cursor += sizeof(uint8_t);

                if (mesh_kind == static_cast<uint8_t>(SpriteMeshKind::Quad) || mesh_kind == static_cast<uint8_t>(SpriteMeshKind::Empty)) {
                    continue;
                }

                if (mesh_kind != static_cast<uint8_t>(SpriteMeshKind::Mesh)) {
                    records_complete = false;
                    break;
                }

                if (!HasSpriteStorageBytes(data, cursor, sizeof(uint16_t) + sizeof(uint32_t))) {
                    records_complete = false;
                    break;
                }

                uint16_t vertex_count = ReadSpriteStorageUInt16(data, cursor);
                uint32_t index_count = ReadSpriteStorageUInt32(data, cursor);

                if (vertex_count < 3 || index_count < 3 || index_count % 3 != 0 || index_count > numeric_cast<uint32_t>(vertex_count) * 6u) {
                    records_complete = false;
                    break;
                }

                uint64_t mesh_payload = sizeof(uint16_t) * 2 + sizeof(int32_t) * 2 + numeric_cast<uint64_t>(vertex_count) * sizeof(uint16_t) * 2 + numeric_cast<uint64_t>(index_count) * sizeof(uint16_t);

                if (!HasSpriteStorageBytes(data, cursor, mesh_payload)) {
                    records_complete = false;
                    break;
                }

                cursor += numeric_cast<size_t>(mesh_payload);
            }

            if (!records_complete || duration_sum != total_duration) {
                break;
            }
        }
    }

    // RGBA and indices expand 1:1; uint16 mesh coordinates expand at most 2:1 into ipos32
    if (metadata > limit || data.size() > (limit - metadata) / 2) {
        return std::nullopt;
    }

    return metadata + data.size() * 2;
}

auto MeasureSpriteResourceStorage(const SpriteResourceData& resource, size_t limit) -> optional<size_t>
{
    size_t size = 0;
    auto add = [&](size_t count, size_t element_size) {
        if (count > (limit - size) / element_size) {
            return false;
        }

        size += count * element_size;
        return true;
    };

    if (!add(1, sizeof(SpriteResourceData)) || !add(resource.Effect.capacity(), sizeof(char)) || !add(resource.Directions.capacity(), sizeof(SpriteResourceDirectionData))) {
        return std::nullopt;
    }

#if FO_ENABLE_3D
    if (resource.Animation.Model.has_value()) {
        return std::nullopt;
    }
#endif

    if (resource.Animation.Sprite.has_value()) {
        const auto& info = *resource.Animation.Sprite;

        if (!add(info.Directions.capacity(), sizeof(SpriteDirInfo))) {
            return std::nullopt;
        }

        for (const auto& direction : info.Directions) {
            if (!add(direction.Frames.capacity(), sizeof(SpriteFrameInfo))) {
                return std::nullopt;
            }
        }
    }

    for (const auto& direction : resource.Directions) {
        if (!add(direction.Frames.capacity(), sizeof(SpriteResourceFrameData))) {
            return std::nullopt;
        }

        for (const auto& frame : direction.Frames) {
            if (!add(frame.Pixels.capacity(), sizeof(ucolor))) {
                return std::nullopt;
            }

            if (frame.Mesh.has_value() && (!add(frame.Mesh->Vertices.capacity(), sizeof(ipos32)) || !add(frame.Mesh->Indices.capacity(), sizeof(uint16_t)))) {
                return std::nullopt;
            }

            if (frame.HitMask.has_value() && !add(frame.HitMask->Pixels.capacity() / 8, sizeof(uint8_t))) {
                return std::nullopt;
            }
        }
    }

    return size;
}

auto ReadSpriteResource(const_span<uint8_t> data) -> SpriteResourceData
{
    FO_TRACE_ZONE(Render);

    return ReadSpriteResourceDirections(data, std::nullopt);
}

auto ReadSpriteResourceDirection(const_span<uint8_t> data, int32_t direction) -> SpriteResourceData
{
    FO_TRACE_ZONE(Render);

    return ReadSpriteResourceDirections(data, direction);
}

auto ExtractSpriteResourceFrameImage(SpriteResourceFrameData frame) -> SpriteResourceImageData
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(!frame.SharedFrameIndex.has_value(), "Cannot extract image pixels from a shared sprite frame", frame.SharedFrameIndex.value_or(0));

    if (!frame.Mesh.has_value() || frame.Mesh->Indices.empty()) {
        return SpriteResourceImageData {.Size = frame.Size, .Pixels = std::move(frame.Pixels), .HitMask = std::move(frame.HitMask)};
    }

    const SpriteMeshData& mesh {*frame.Mesh};
    SpriteResourceImageData image {};
    image.Size = mesh.SourceSize;
    uint64_t logical_pixel_count {numeric_cast<uint64_t>(image.Size.width) * numeric_cast<uint64_t>(image.Size.height)};
    image.Pixels.resize(numeric_cast<size_t>(logical_pixel_count));

    int32_t source_begin_x {std::max(mesh.SourceOffset.x, 0)};
    int32_t source_begin_y {std::max(mesh.SourceOffset.y, 0)};
    int32_t frame_begin_x {std::max(-mesh.SourceOffset.x, 0)};
    int32_t frame_begin_y {std::max(-mesh.SourceOffset.y, 0)};
    int32_t copy_width {std::min(frame.Size.width - frame_begin_x, image.Size.width - source_begin_x)};
    int32_t copy_height {std::min(frame.Size.height - frame_begin_y, image.Size.height - source_begin_y)};
    FO_VERIFY_AND_THROW(copy_width > 0 && copy_height > 0, "Cropped sprite frame does not contain logical source pixels", frame.Size, mesh.SourceOffset, mesh.SourceSize);

    for (int32_t y {0}; y < copy_height; y++) {
        size_t frame_offset {numeric_cast<size_t>(numeric_cast<int64_t>(frame_begin_y + y) * numeric_cast<int64_t>(frame.Size.width) + numeric_cast<int64_t>(frame_begin_x))};
        size_t image_offset {numeric_cast<size_t>(numeric_cast<int64_t>(source_begin_y + y) * numeric_cast<int64_t>(image.Size.width) + numeric_cast<int64_t>(source_begin_x))};
        memory::copy(image.Pixels.data() + image_offset, frame.Pixels.data() + frame_offset, numeric_cast<size_t>(numeric_cast<int64_t>(copy_width) * numeric_cast<int64_t>(sizeof(ucolor))));
    }

    return image;
}

static auto ReadSpriteResourceDirections(const_span<uint8_t> data, optional<int32_t> selected_direction) -> SpriteResourceData
{
    FileReader reader {data};
    uint8_t magic {reader.ReadUInt8()};
    FO_VERIFY_AND_THROW(magic == SPRITE_RESOURCE_MAGIC, "Sprite resource header magic is invalid", magic, SPRITE_RESOURCE_MAGIC);
    uint8_t version {reader.ReadUInt8()};
    FO_VERIFY_AND_THROW(version == SPRITE_RESOURCE_VERSION, "Sprite resource version is unsupported", version, SPRITE_RESOURCE_VERSION);
    uint8_t count {reader.ReadUInt8()};
    FO_VERIFY_AND_THROW(count > 0, "Sprite resource contains no directions");
    FO_VERIFY_AND_THROW(!selected_direction.has_value() || (*selected_direction >= 0 && *selected_direction < numeric_cast<int32_t>(count)), "Sprite resource direction is out of range", selected_direction.value_or(0), count);

    SpriteResourceData result {};

    size_t effect_length {numeric_cast<size_t>(reader.ReadLEUInt16())};
    FO_VERIFY_AND_THROW(effect_length <= reader.GetSize() - reader.GetCurPos(), "Sprite resource effect path is truncated", effect_length);
    result.Effect.resize(effect_length);
    reader.ReadObjectArray(span<char> {result.Effect.data(), effect_length});

    result.Animation.Sprite.emplace();
    auto& info {*result.Animation.Sprite};
    size_t result_count {selected_direction.has_value() ? size_t {1} : numeric_cast<size_t>(count)};
    result.Directions.resize(result_count);
    info.Directions.resize(result_count);

    for (uint8_t direction_index {0}; direction_index < count; direction_index++) {
        bool keep {!selected_direction.has_value() || numeric_cast<int32_t>(direction_index) == *selected_direction};

        // Skipped directions are still validated, but their pixels are neither copied nor kept
        if (keep) {
            size_t result_index {selected_direction.has_value() ? size_t {0} : numeric_cast<size_t>(direction_index)};
            ReadSpriteDirection(reader, direction_index, true, result.Directions[result_index], info.Directions[result_index]);
        }
        else {
            SpriteResourceDirectionData skipped_direction {};
            SpriteDirInfo skipped_info {};
            ReadSpriteDirection(reader, direction_index, false, skipped_direction, skipped_info);
        }
    }

    uint8_t footer {reader.ReadUInt8()};
    FO_VERIFY_AND_THROW(footer == SPRITE_RESOURCE_MAGIC, "Sprite resource footer magic is invalid", footer, SPRITE_RESOURCE_MAGIC);
    FO_VERIFY_AND_THROW(reader.GetCurPos() == reader.GetSize(), "Sprite resource contains trailing data", reader.GetCurPos(), reader.GetSize());

    return result;
}

static void ReadSpriteDirection(FileReader& reader, uint8_t direction_index, bool keep_pixels, SpriteResourceDirectionData& direction, SpriteDirInfo& direction_info)
{
    uint16_t frames {reader.ReadLEUInt16()};
    uint32_t total {reader.ReadLEUInt32()};
    FO_VERIFY_AND_THROW(frames > 0 && total >= frames, "Sprite sequence requires positive frames and durations", direction_index, frames, total);
    direction.Frames.resize(frames);
    direction_info.Frames.resize(frames);

    for (uint16_t frame_index {0}; frame_index < frames; frame_index++) {
        auto& frame {direction.Frames[frame_index]};
        auto& frame_info {direction_info.Frames[frame_index]};
        frame.Duration = std::chrono::milliseconds {reader.ReadLEUInt32()};
        FO_VERIFY_AND_THROW(frame.Duration > timespan::zero, "Sprite frame duration must be positive", direction_index, frame_index);
        frame.Offset = {reader.ReadLEInt32(), reader.ReadLEInt32()};
        frame.NextOffset = {numeric_cast<int32_t>(reader.ReadLEInt16()), numeric_cast<int32_t>(reader.ReadLEInt16())};
        uint8_t shared {reader.ReadUInt8()};
        FO_VERIFY_AND_THROW(shared <= 1, "Sprite frame reference flag is invalid", direction_index, frame_index, shared);

        if (shared != 0) {
            uint16_t index {reader.ReadLEUInt16()};
            FO_VERIFY_AND_THROW(index < frame_index, "Sprite frame reference points outside previously decoded frames", direction_index, frame_index, index);
            frame.SharedFrameIndex = numeric_cast<int32_t>(index);
            frame.Size = direction.Frames[index].Size;
        }
        else {
            frame.Size = {numeric_cast<int32_t>(reader.ReadLEUInt16()), numeric_cast<int32_t>(reader.ReadLEUInt16())};
            FO_VERIFY_AND_THROW(frame.Size.width > 0 && frame.Size.height > 0, "Sprite frame dimensions must be positive", direction_index, frame_index, frame.Size);
            uint64_t pixels {numeric_cast<uint64_t>(frame.Size.width) * numeric_cast<uint64_t>(frame.Size.height)};
            FO_VERIFY_AND_THROW(pixels * sizeof(ucolor) <= reader.GetSize() - reader.GetCurPos(), "Sprite frame pixel data is truncated", frame.Size);

            if (keep_pixels) {
                frame.Pixels.resize(numeric_cast<size_t>(pixels));
                reader.ReadObjectArray(span<ucolor> {frame.Pixels});
            }
            else {
                reader.GoForward(numeric_cast<size_t>(pixels * sizeof(ucolor)));
            }

            frame.Mesh = ReadSpriteFrameMesh(reader, frame.Size);
        }

        frame_info = SpriteFrameInfo {.SharedFrameIndex = frame.SharedFrameIndex, .Offset = frame.Offset, .Size = frame.Size, .NextOffset = frame.NextOffset, .Duration = frame.Duration};
    }

    FO_VERIFY_AND_THROW(GetSpriteDirDuration(direction_info) == timespan {std::chrono::milliseconds {total}}, "Sprite sequence duration differs from its frame durations", direction_index, total);
}

static auto ReadSpriteFrameMesh(FileReader& reader, isize32 size) -> optional<SpriteMeshData>
{
    uint8_t raw_kind {reader.ReadUInt8()};

    if (raw_kind == static_cast<uint8_t>(SpriteMeshKind::Quad)) {
        return std::nullopt;
    }
    if (raw_kind == static_cast<uint8_t>(SpriteMeshKind::Empty)) {
        return SpriteMeshData {};
    }

    FO_VERIFY_AND_THROW(raw_kind == static_cast<uint8_t>(SpriteMeshKind::Mesh), "Sprite mesh kind is invalid", raw_kind);

    int32_t vertex_count {numeric_cast<int32_t>(reader.ReadLEUInt16())};
    int64_t serialized_index_count {numeric_cast<int64_t>(reader.ReadLEUInt32())};
    FO_VERIFY_AND_THROW(vertex_count >= 3, "Sprite mesh must contain at least three vertices", vertex_count);
    FO_VERIFY_AND_THROW(serialized_index_count >= 3 && serialized_index_count % 3 == 0, "Sprite mesh index count must contain complete triangles", serialized_index_count);
    FO_VERIFY_AND_THROW(serialized_index_count <= numeric_cast<int64_t>(vertex_count) * int64_t {6}, "Sprite mesh contains implausibly many indices", vertex_count, serialized_index_count);
    int32_t index_count {numeric_cast<int32_t>(serialized_index_count)};

    constexpr int64_t mesh_header_size {numeric_cast<int64_t>(sizeof(uint16_t) * 2 + sizeof(int32_t) * 2)};
    constexpr int64_t vertex_size {numeric_cast<int64_t>(sizeof(uint16_t) * 2)};
    constexpr int64_t index_size {numeric_cast<int64_t>(sizeof(uint16_t))};
    size_t payload_size {numeric_cast<size_t>(mesh_header_size + numeric_cast<int64_t>(vertex_count) * vertex_size + numeric_cast<int64_t>(index_count) * index_size)};
    size_t remaining_size {reader.GetSize() - reader.GetCurPos()};
    FO_VERIFY_AND_THROW(payload_size <= remaining_size, "Sprite mesh payload is truncated", payload_size, remaining_size, vertex_count, index_count);

    SpriteMeshData mesh {};
    mesh.SourceSize.width = numeric_cast<int32_t>(reader.ReadLEUInt16());
    mesh.SourceSize.height = numeric_cast<int32_t>(reader.ReadLEUInt16());
    mesh.SourceOffset.x = reader.ReadLEInt32();
    mesh.SourceOffset.y = reader.ReadLEInt32();
    FO_VERIFY_AND_THROW(mesh.SourceSize.width > 0 && mesh.SourceSize.height > 0, "Sprite mesh logical source dimensions must be positive", mesh.SourceSize);

    int64_t source_end_x {numeric_cast<int64_t>(mesh.SourceOffset.x) + numeric_cast<int64_t>(size.width)};
    int64_t source_end_y {numeric_cast<int64_t>(mesh.SourceOffset.y) + numeric_cast<int64_t>(size.height)};
    FO_VERIFY_AND_THROW(mesh.SourceOffset.x < mesh.SourceSize.width && source_end_x > 0 && mesh.SourceOffset.y < mesh.SourceSize.height && source_end_y > 0, "Sprite mesh cropped frame does not intersect its logical source", mesh.SourceOffset, mesh.SourceSize, size);
    mesh.Vertices.reserve(numeric_cast<size_t>(vertex_count));

    ipos32 minimum_vertex {size.width, size.height};
    ipos32 maximum_vertex {};

    for (int32_t i {0}; i < vertex_count; i++) {
        int32_t x {numeric_cast<int32_t>(reader.ReadLEUInt16())};
        int32_t y {numeric_cast<int32_t>(reader.ReadLEUInt16())};
        FO_VERIFY_AND_THROW(x <= size.width && y <= size.height, "Sprite mesh vertex is outside the sprite frame", i, x, y, size);
        mesh.Vertices.emplace_back(x, y);
        minimum_vertex.x = std::min(minimum_vertex.x, x);
        minimum_vertex.y = std::min(minimum_vertex.y, y);
        maximum_vertex.x = std::max(maximum_vertex.x, x);
        maximum_vertex.y = std::max(maximum_vertex.y, y);
    }

    ipos32 expected_minimum_vertex {};
    ipos32 expected_maximum_vertex {size.width, size.height};
    FO_VERIFY_AND_THROW(minimum_vertex == expected_minimum_vertex && maximum_vertex == expected_maximum_vertex, "Sprite mesh vertices must occupy the complete cropped frame bounds", minimum_vertex, maximum_vertex, size);

    mesh.Indices.resize(numeric_cast<size_t>(index_count));

    for (int32_t i {0}; i < index_count; i++) {
        uint16_t index {reader.ReadLEUInt16()};
        FO_VERIFY_AND_THROW(numeric_cast<int32_t>(index) < vertex_count, "Sprite mesh index is outside the vertex array", i, index, vertex_count);
        mesh.Indices[numeric_cast<size_t>(i)] = index;
    }

    int64_t winding {0};

    for (size_t i {0}; i < mesh.Indices.size(); i += 3) {
        ipos32 a {mesh.Vertices[numeric_cast<size_t>(mesh.Indices[i])]};
        ipos32 b {mesh.Vertices[numeric_cast<size_t>(mesh.Indices[i + 1])]};
        ipos32 c {mesh.Vertices[numeric_cast<size_t>(mesh.Indices[i + 2])]};
        int64_t ab_x {numeric_cast<int64_t>(b.x) - numeric_cast<int64_t>(a.x)};
        int64_t ab_y {numeric_cast<int64_t>(b.y) - numeric_cast<int64_t>(a.y)};
        int64_t ac_x {numeric_cast<int64_t>(c.x) - numeric_cast<int64_t>(a.x)};
        int64_t ac_y {numeric_cast<int64_t>(c.y) - numeric_cast<int64_t>(a.y)};
        int64_t twice_area {ab_x * ac_y - ab_y * ac_x};
        FO_VERIFY_AND_THROW(twice_area != 0, "Sprite mesh contains a degenerate triangle", i / 3, a, b, c);

        if (winding == 0) {
            winding = twice_area;
        }
        else {
            FO_VERIFY_AND_THROW((winding > 0) == (twice_area > 0), "Sprite mesh triangles have inconsistent winding", i / 3, winding, twice_area);
        }
    }

    return optional<SpriteMeshData> {std::move(mesh)};
}

static auto AddSpriteStorageBound(size_t& size, size_t count, size_t element_size, size_t limit) -> bool
{
    if (size > limit || element_size == 0 || count > (limit - size) / element_size) {
        return false;
    }

    size += count * element_size;
    return true;
}

static auto HasSpriteStorageBytes(const_span<uint8_t> data, size_t cursor, uint64_t size) -> bool
{
    return cursor <= data.size() && size <= data.size() - cursor;
}

static auto ReadSpriteStorageUInt16(const_span<uint8_t> data, size_t& cursor) -> uint16_t
{
    uint16_t value = numeric_cast<uint16_t>(numeric_cast<uint32_t>(data[cursor]) | (numeric_cast<uint32_t>(data[cursor + 1]) << 8));
    cursor += sizeof(uint16_t);
    return value;
}

static auto ReadSpriteStorageUInt32(const_span<uint8_t> data, size_t& cursor) -> uint32_t
{
    uint32_t value = 0;

    for (size_t byte_index = 0; byte_index < sizeof(uint32_t); byte_index++) {
        value |= numeric_cast<uint32_t>(data[cursor + byte_index]) << (byte_index * 8);
    }

    cursor += sizeof(uint32_t);
    return value;
}

auto MakeSpriteHitMask(const_span<ucolor> pixels, int32_t threshold) -> SpriteHitMask
{
    FO_TRACE_ZONE(Render);

    SpriteHitMask mask {.Threshold = threshold, .Pixels = vector<bool>(pixels.size())};

    for (size_t i {0}; i < pixels.size(); i++) {
        mask.Pixels[i] = numeric_cast<int32_t>(pixels[i].comp.a) > threshold;
    }

    return mask;
}

void BuildSpriteHitMasks(SpriteResourceData& resource, int32_t threshold)
{
    FO_TRACE_ZONE(Render);

    for (auto& direction : resource.Directions) {
        for (auto& frame : direction.Frames) {
            if (!frame.SharedFrameIndex.has_value()) {
                frame.HitMask = MakeSpriteHitMask(frame.Pixels, threshold);
            }
        }
    }
}

FO_END_NAMESPACE
