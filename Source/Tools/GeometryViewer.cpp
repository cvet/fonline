// FOnline Engine
// SPDX-License-Identifier: MIT

#include "GeometryViewer.h"

#include "Application.h"
#include "EntityProtos.h"
#include "ImGuiStuff.h"

FO_BEGIN_NAMESPACE

// Render target of the view; the main hex centre is pinned a little below its middle
static constexpr isize32 VIEW_SIZE {GeometryViewer::ViewSize};
static constexpr ipos32 VIEW_ANCHOR {VIEW_SIZE.width / 2, VIEW_SIZE.height * 3 / 5};
static constexpr float32_t DEFAULT_LIST_WIDTH {260.0f};
static constexpr float32_t MIN_LIST_WIDTH {160.0f};
static constexpr float32_t MAX_LIST_WIDTH {720.0f};
static constexpr float32_t SPLITTER_WIDTH {6.0f};
static constexpr float32_t INPUT_WIDTH {120.0f};
static constexpr float32_t MIN_ZOOM {GeometryViewer::MinZoom};
static constexpr float32_t MAX_ZOOM {GeometryViewer::MaxZoom};
static constexpr float32_t ZOOM_WHEEL_STEP {1.15f};

// Free space around the geometry that a fit leaves, in view pixels; it also holds the labels that hang over the edges
static constexpr float32_t FIT_MARGIN {48.0f};

// Held-LMB drag over the view steps through the authored angles; a press that moves less than the limit is a click
static constexpr float32_t ANGLE_DRAG_STEP {48.0f};
static constexpr float32_t CLICK_DRAG_LIMIT {4.0f};

static constexpr int32_t GRID_RADIUS {8};
static constexpr int32_t EXPLODED_STRIP_STEP {8};
static constexpr uint8_t LAYER_MASK {15};

// Recomputing every angle of a box grows with its area, so the try-on keeps to sizes that stay interactive
static constexpr float32_t MAX_TRY_ON_SIZE {512.0f};

// Box numbers are kept to four decimals, which is also what the Box line prints
static constexpr float32_t BOX_NUMBER_SCALE {10000.0f};
static constexpr float32_t DIFF_INSET {0.8f};

static constexpr ucolor GRID_COLOR {110, 110, 125, 110};
static constexpr ucolor LABEL_COLOR {255, 255, 255};
static constexpr ucolor LABEL_SHADOW_COLOR {0, 0, 0};
static constexpr ImVec4 ERROR_TEXT_COLOR {1.0f, 0.35f, 0.3f, 1.0f};
static constexpr ImVec4 WARNING_TEXT_COLOR {1.0f, 0.75f, 0.25f, 1.0f};
static constexpr ImVec4 ADDED_TEXT_COLOR {0.31f, 0.78f, 1.0f, 1.0f};
static constexpr ImVec4 REMOVED_TEXT_COLOR {1.0f, 0.27f, 0.78f, 1.0f};

static constexpr string_view SETTING_LAYOUT {"ImGuiLayout"};
static constexpr string_view SETTING_ZOOM {"Zoom"};
static constexpr string_view SETTING_LIST_WIDTH {"ListWidth"};
static constexpr string_view SETTING_LAYERS {"Layers"};
static constexpr string_view SETTING_GRID {"Grid"};
static constexpr string_view SETTING_TAB {"Tab"};
static constexpr string_view SETTING_PICTURE {"SelectedPicture"};
static constexpr string_view SETTING_PROTO {"SelectedProto"};
static constexpr string_view SETTING_DIR {"SelectedDir"};

template<size_t Size>
static auto InputBufferView(const array<char, Size>& buffer) -> string_view
{
    auto end {std::find(buffer.begin(), buffer.end(), char {0})};
    return {buffer.data(), numeric_cast<size_t>(std::distance(buffer.begin(), end))};
}

static auto ToImGuiColor(ucolor color) -> ImU32
{
    return IM_COL32(color.comp.r, color.comp.g, color.comp.b, color.comp.a);
}

static auto RoundBoxNumber(float32_t value) -> float32_t
{
    return std::isfinite(value) ? std::round(value * BOX_NUMBER_SCALE) / BOX_NUMBER_SCALE : value;
}

static auto FormatBoxNumber(float32_t value) -> string
{
    string text {strex("{:.4f}", numeric_cast<float64_t>(value)).str()};

    while (text.back() == '0') {
        text.pop_back();
    }

    if (text.back() == '.') {
        text.pop_back();
    }

    return text;
}

static auto IsPointInPolygon(ipos32 point, const vector<ipos32>& polygon) -> bool
{
    bool inside {false};
    size_t prev {polygon.size() - 1};

    for (size_t i {0}; i < polygon.size(); i++) {
        if ((polygon[i].y > point.y) != (polygon[prev].y > point.y)) {
            float32_t span_x {numeric_cast<float32_t>(polygon[prev].x - polygon[i].x)};
            float32_t span_y {numeric_cast<float32_t>(polygon[prev].y - polygon[i].y)};
            float32_t cross_x {span_x * numeric_cast<float32_t>(point.y - polygon[i].y) / span_y + numeric_cast<float32_t>(polygon[i].x)};

            if (numeric_cast<float32_t>(point.x) < cross_x) {
                inside = !inside;
            }
        }

        prev = i;
    }

    return inside;
}

// The prototype MultihexLines override replaces the footprint of the angle
static auto GetFootprintLines(nptr<const ProtoItem> proto, const SpriteGeometryAngle& angle) -> vector<uint8_t>
{
    if (proto && !proto->GetMultihexLines().empty()) {
        return proto->GetMultihexLines();
    }

    return angle.MultihexLines;
}

static auto GetFootprintHexes(nptr<const ProtoItem> proto, const SpriteGeometryAngle& angle) -> unordered_set<ipos32>
{
    vector<ipos32> hexes {SpriteGeometryHelper::GetWalkOrder(GetFootprintLines(proto, angle), SpriteGeometryOverlay::VirtualHex)};

    return unordered_set<ipos32> {hexes.begin(), hexes.end()};
}

static void AddLine(vector<PrimitivePoint>& lines, ipos32 from, ipos32 to, ucolor color)
{
    lines.emplace_back(PrimitivePoint {.PointPos = from, .PointColor = color});
    lines.emplace_back(PrimitivePoint {.PointPos = to, .PointColor = color});
}

static void AddOutline(vector<PrimitivePoint>& lines, const vector<ipos32>& outline, ipos32 offset, ucolor color)
{
    for (size_t i {0}; i < outline.size(); i++) {
        const ipos32& from {outline[i]};
        const ipos32& to {outline[(i + 1) % outline.size()]};

        AddLine(lines, ipos32 {from.x + offset.x, from.y + offset.y}, ipos32 {to.x + offset.x, to.y + offset.y}, color);
    }
}

auto GeometryViewer::GetCommonDirectory(const vector<hstring>& names) -> string
{
    if (names.empty()) {
        return {};
    }

    string_view first {names.front().as_str()};
    size_t common {first.size()};

    for (hstring name : names) {
        string_view current {name.as_str()};
        size_t limit {std::min(common, current.size())};
        size_t same {0};

        while (same < limit && first[same] == current[same]) {
            same++;
        }

        common = same;
    }

    // Only a whole directory is shared, never the start of a file name
    size_t slash {first.substr(0, common).rfind('/')};

    return slash == string_view::npos ? string {} : string {first.substr(0, slash + 1)};
}

GeometryViewer::GeometryViewer(ptr<BaseEngine> engine, ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr) :
    _engine {engine},
    _sprMngr {spr_mngr},
    _resMngr {res_mngr}
{
    BuildLists();
    BuildGrid();
    LoadSettings();
}

GeometryViewer::~GeometryViewer() = default;

auto GeometryViewer::GetResolvedGeometry() const noexcept -> nptr<const SpriteGeometry>
{
    if (!_resolved.has_value()) {
        return nullptr;
    }

    return make_nptr(&*_resolved);
}

auto GeometryViewer::GetBoxLine() const -> string
{
    if (!_resolved.has_value() || !_tryError.empty()) {
        return {};
    }

    const SpriteGeometryBox& box {_resolved->Box};
    string line {strex("Box = {} {} {}", FormatBoxNumber(box.Width), FormatBoxNumber(box.Depth), FormatBoxNumber(box.Height)).str()};

    // The parser reads the yaw as an optional fourth number
    if (box.Yaw != 0.0f) {
        line += " " + FormatBoxNumber(box.Yaw);
    }

    return line;
}

void GeometryViewer::LoadSettings()
{
    FO_TRACE_ZONE(Editor);

    _pendingImguiLayout = _settings.GetString(SETTING_LAYOUT);
    float32_t saved_zoom {std::clamp(numeric_cast<float32_t>(_settings.GetFloat(SETTING_ZOOM, numeric_cast<float64_t>(_zoom))), MIN_ZOOM, MAX_ZOOM)};

    _zoom = saved_zoom;
    _layers = numeric_cast<uint8_t>(_settings.GetInt(SETTING_LAYERS, numeric_cast<int64_t>(_layers)) & numeric_cast<int64_t>(LAYER_MASK));
    _drawGrid = _settings.GetBool(SETTING_GRID, _drawGrid);
    SetListWidth(numeric_cast<float32_t>(_settings.GetFloat(SETTING_LIST_WIDTH, numeric_cast<float64_t>(DEFAULT_LIST_WIDTH))));

    // The last selection is restored only while it still exists, because content may have changed since the last run
    string last_proto {_settings.GetString(SETTING_PROTO)};
    string last_picture {_settings.GetString(SETTING_PICTURE)};

    if (!last_proto.empty()) {
        auto proto_it {std::ranges::find_if(_protos, [&](hstring proto_id) { return proto_id.as_str() == last_proto; })};

        if (proto_it != _protos.end()) {
            Select(*proto_it, mdir {numeric_cast<int32_t>(_settings.GetInt(SETTING_DIR, 0))});
        }
    }
    else if (!last_picture.empty()) {
        auto picture_it {std::ranges::find_if(_pictures, [&](hstring picture) { return picture.as_str() == last_picture; })};

        if (picture_it != _pictures.end()) {
            Select(*picture_it);
        }
    }

    // The saved zoom is the last one set by hand, so it wins over the fit that the restored selection made
    if (_resolved.has_value()) {
        SetZoom(saved_zoom);
        CenterView(GetShownBounds());
    }

    // A tab can be browsed without selecting anything, so it is restored after the selection moved it
    _tab = _settings.GetInt(SETTING_TAB, 0) == 1 ? GeometryViewerTab::Prototypes : GeometryViewerTab::Pictures;
    _forceTab = true;
}

void GeometryViewer::SaveSettings()
{
    FO_TRACE_ZONE(Editor);

    if (auto ctx {make_nptr(ImGui::GetCurrentContext())}) {
        size_t ini_size {0};

        if (auto ini_data {make_nptr(ImGui::SaveIniSettingsToMemory(&ini_size))}) {
            _settings.SetString(SETTING_LAYOUT, string_view(ini_data.get(), ini_size));
        }
    }

    _settings.SetFloat(SETTING_ZOOM, numeric_cast<float64_t>(_zoom));
    _settings.SetFloat(SETTING_LIST_WIDTH, numeric_cast<float64_t>(_listWidth));
    _settings.SetInt(SETTING_LAYERS, numeric_cast<int64_t>(_layers));
    _settings.SetBool(SETTING_GRID, _drawGrid);
    _settings.SetInt(SETTING_TAB, _tab == GeometryViewerTab::Prototypes ? 1 : 0);
    _settings.SetString(SETTING_PICTURE, _proto ? string_view {} : _picture.as_str());
    _settings.SetString(SETTING_PROTO, _proto.as_str());
    _settings.SetInt(SETTING_DIR, numeric_cast<int64_t>(_dir));
}

void GeometryViewer::BuildLists()
{
    // The metadata enumerates the pictures by name already; the prototypes are ordered the same way
    for (const auto& [picture, geometry] : _engine->GetSpriteGeometries()) {
        _pictures.emplace_back(picture);
    }

    for (const auto& [proto_id, proto] : _engine->GetProtoItems()) {
        if (_engine->GetSpriteGeometry(proto->GetPicMap())) {
            _protos.emplace_back(proto_id);
        }
    }

    std::ranges::sort(_protos, [](hstring left, hstring right) { return left.as_str() < right.as_str(); });

    ApplyFilter();
}

void GeometryViewer::BuildGrid()
{
    ipos32 origin {SpriteGeometryOverlay::VirtualHex};
    vector<ipos32> hexes {origin};
    vector<int32_t> distances {0};
    unordered_set<ipos32> visited {origin};

    // Breadth-first walk from the main hex, so the grid is every hex within the radius
    for (size_t i {0}; i < hexes.size(); i++) {
        if (distances[i] == GRID_RADIUS) {
            continue;
        }

        int32_t next_distance {distances[i] + 1};

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            ipos32 neighbour {hexes[i]};
            GeometryHelper::MoveHexByDirUnsafe(neighbour, mdir(hdir(dir)));

            if (visited.emplace(neighbour).second) {
                hexes.emplace_back(neighbour);
                distances.emplace_back(next_distance);
            }
        }
    }

    _hexOutline = SpriteGeometryOverlay::GetHexOutline();

    for (const ipos32& hex : hexes) {
        _gridHexes.emplace_back(ipos32 {hex.x - origin.x, hex.y - origin.y});
        AddOutline(_gridLines, _hexOutline, GeometryHelper::GetHexOffset(origin, hex), hex == origin ? SpriteGeometryOverlay::MainHexColor : GRID_COLOR);
    }
}

void GeometryViewer::ApplyFilter()
{
    string filter {strex(_filter).trim().lower().str()};

    _filteredPictures.clear();
    _filteredProtos.clear();

    for (hstring picture : _pictures) {
        if (filter.empty() || strex(picture.as_str()).lower().str().find(filter) != string::npos) {
            _filteredPictures.emplace_back(picture);
        }
    }

    // A prototype is found by its own name and by the picture it shows
    for (hstring proto_id : _protos) {
        auto proto {_engine->GetProtoItem(proto_id)};
        FO_VERIFY_AND_THROW(proto, "Listed item prototype is unknown", proto_id);

        if (filter.empty() || strex(proto_id.as_str()).lower().str().find(filter) != string::npos || strex(proto->GetPicMap().as_str()).lower().str().find(filter) != string::npos) {
            _filteredProtos.emplace_back(proto_id);
        }
    }

    _picturesDirectory = GetCommonDirectory(_filteredPictures);
    _protosDirectory = GetCommonDirectory(_filteredProtos);
}

void GeometryViewer::SetListWidth(float32_t width) noexcept
{
    _listWidth = std::clamp(width, MIN_LIST_WIDTH, MAX_LIST_WIDTH);
}

void GeometryViewer::SetTab(GeometryViewerTab tab) noexcept
{
    _tab = tab;
    _forceTab = true;
}

void GeometryViewer::SetFilter(string_view filter)
{
    _filter = string {filter};

    // The text box shows what the filter holds
    _filterBuf.fill(char {0});
    std::copy_n(_filter.begin(), std::min(_filter.size(), _filterBuf.size() - 1), _filterBuf.begin());

    ApplyFilter();
}

void GeometryViewer::Select(hstring picture)
{
    auto baked {_engine->GetSpriteGeometry(picture)};
    FO_VERIFY_AND_THROW(baked, "Picture has no sprite geometry", picture);
    FO_VERIFY_AND_THROW(!baked->Angles.empty(), "Picture sprite geometry has no angles", picture);

    SelectPicture(picture, hstring {}, numeric_cast<int32_t>(baked->Angles.front().Angle));

    SetTab(GeometryViewerTab::Pictures);
}

void GeometryViewer::Select(hstring proto, mdir dir)
{
    auto proto_item {_engine->GetProtoItem(proto)};
    FO_VERIFY_AND_THROW(proto_item, "Item prototype is unknown", proto);

    Select(proto_item->GetPicMap(), proto, dir);
}

void GeometryViewer::Select(hstring picture, hstring proto, mdir dir)
{
    FO_VERIFY_AND_THROW(_engine->GetProtoItem(proto), "Item prototype is unknown", proto);

    auto baked {_engine->GetSpriteGeometry(picture)};
    FO_VERIFY_AND_THROW(baked, "Item prototype picture has no sprite geometry", proto, picture);
    FO_VERIFY_AND_THROW(!baked->Angles.empty(), "Picture sprite geometry has no angles", picture);

    SelectPicture(picture, proto, numeric_cast<int32_t>(dir.angle()));

    SetTab(GeometryViewerTab::Prototypes);
}

void GeometryViewer::SelectPicture(hstring picture, hstring proto, int32_t dir)
{
    _picture = picture;
    _proto = proto;
    _dir = dir;
    _baked = _engine->GetSpriteGeometry(picture);
    _inspectedHex.reset();
    _dragAccum = 0.0f;

    // The values typed for another picture do not carry over
    ResetTryOnValues();

    // The angle nearest to the direction is found in the baked angles, which the recompute keeps
    _angleIndex = SpriteGeometryHelper::ResolveAngleIndex(*_baked, mdir {_dir});

    RefreshResolved();
    ResetView();
}

void GeometryViewer::SelectAngle(size_t index)
{
    FO_VERIFY_AND_THROW(_resolved.has_value(), "No sprite geometry is selected");
    FO_VERIFY_AND_THROW(index < _resolved->Angles.size(), "Sprite geometry angle index is outside the picture angles", index, _resolved->Angles.size());

    _angleIndex = index;
    _dir = numeric_cast<int32_t>(_resolved->Angles[index].Angle);
    _dragAccum = 0.0f;

    RefreshAngle();
}

void GeometryViewer::StepAngle(int32_t step)
{
    FO_VERIFY_AND_THROW(_resolved.has_value(), "No sprite geometry is selected");

    int32_t count {numeric_cast<int32_t>(_resolved->Angles.size())};
    int32_t index {((numeric_cast<int32_t>(_angleIndex) + step) % count + count) % count};

    SelectAngle(numeric_cast<size_t>(index));
}

void GeometryViewer::SetLayers(uint8_t layers)
{
    _layers = numeric_cast<uint8_t>(layers & LAYER_MASK);

    if (_resolved.has_value()) {
        RefreshAngle();
    }
}

void GeometryViewer::SetZoom(float32_t zoom) noexcept
{
    _zoom = std::clamp(zoom, MIN_ZOOM, MAX_ZOOM);
}

void GeometryViewer::ResetView()
{
    FO_VERIFY_AND_THROW(_resolved.has_value(), "No sprite geometry is selected");

    irect32 bounds {GetShownBounds()};
    float32_t fit_width {(numeric_cast<float32_t>(VIEW_SIZE.width) - FIT_MARGIN * 2.0f) / numeric_cast<float32_t>(bounds.width)};
    float32_t fit_height {(numeric_cast<float32_t>(VIEW_SIZE.height) - FIT_MARGIN * 2.0f) / numeric_cast<float32_t>(bounds.height)};

    SetZoom(std::min(fit_width, fit_height));
    CenterView(bounds);
}

void GeometryViewer::CenterView(const irect32& bounds)
{
    float32_t center_x {numeric_cast<float32_t>(bounds.x) + numeric_cast<float32_t>(bounds.width) * 0.5f};
    float32_t center_y {numeric_cast<float32_t>(bounds.y) + numeric_cast<float32_t>(bounds.height) * 0.5f};

    // The pan that puts the middle of the geometry on the middle of the view
    _pan = fpos32 {numeric_cast<float32_t>(VIEW_SIZE.width) * 0.5f - numeric_cast<float32_t>(VIEW_ANCHOR.x) - center_x * _zoom, numeric_cast<float32_t>(VIEW_SIZE.height) * 0.5f - numeric_cast<float32_t>(VIEW_ANCHOR.y) - center_y * _zoom};
}

auto GeometryViewer::GetShownBounds() const -> irect32
{
    FO_VERIFY_AND_THROW(_resolved.has_value(), "No sprite geometry is selected");

    // The main hex is always part of what is shown, and the rest extends it
    int32_t min_x {std::numeric_limits<int32_t>::max()};
    int32_t min_y {std::numeric_limits<int32_t>::max()};
    int32_t max_x {std::numeric_limits<int32_t>::min()};
    int32_t max_y {std::numeric_limits<int32_t>::min()};

    auto extend {[&](ipos32 pos) {
        min_x = std::min(min_x, pos.x);
        min_y = std::min(min_y, pos.y);
        max_x = std::max(max_x, pos.x);
        max_y = std::max(max_y, pos.y);
    }};

    for (const ipos32& point : _hexOutline) {
        extend(point);
    }

    for (const PrimitivePoint& point : _overlay.Lines) {
        extend(point.PointPos);
    }

    for (const PrimitivePoint& point : _overlay.Triangles) {
        extend(point.PointPos);
    }

    if (_sprite) {
        irect32 rect {GetSpriteRect()};

        extend(ipos32 {rect.x, rect.y});
        extend(ipos32 {rect.x + rect.width, rect.y + rect.height});
    }

    return irect32 {min_x, min_y, std::max(max_x - min_x, 1), std::max(max_y - min_y, 1)};
}

auto GeometryViewer::GetSpriteRect() const -> irect32
{
    FO_VERIFY_AND_THROW(_sprite, "Sprite geometry has no sprite");

    isize32 sprite_size {_sprite->GetSize()};
    ipos32 sprite_offset {_sprite->GetOffset()};

    // The sprite stands where the game puts it: bottom middle on the main hex centre, shifted by the offset of the angle
    return irect32 {_spriteOffset.x + sprite_offset.x - sprite_size.width / 2, _spriteOffset.y + sprite_offset.y - sprite_size.height, sprite_size.width, sprite_size.height};
}

void GeometryViewer::SetTryOnEnabled(bool enabled)
{
    if (_tryOn == enabled) {
        return;
    }

    _tryOn = enabled;

    if (_resolved.has_value()) {
        RefreshResolved();
    }
}

void GeometryViewer::SetTryOnBox(const SpriteGeometryBox& box)
{
    SpriteGeometryBox rounded {RoundBoxNumber(box.Width), RoundBoxNumber(box.Depth), RoundBoxNumber(box.Height), RoundBoxNumber(box.Yaw)};

    // NaN never equals itself, so an invalid input is always taken and always reported
    if (rounded.Width == _tryBox.Width && rounded.Depth == _tryBox.Depth && rounded.Height == _tryBox.Height && rounded.Yaw == _tryBox.Yaw) {
        return;
    }

    _tryBox = rounded;

    if (_tryOn && _resolved.has_value()) {
        RefreshResolved();
    }
}

void GeometryViewer::SetTryOnCoverage(int32_t coverage)
{
    if (coverage == _tryCoverage) {
        return;
    }

    _tryCoverage = coverage;

    if (_tryOn && _resolved.has_value()) {
        RefreshResolved();
    }
}

void GeometryViewer::ResetTryOn()
{
    ResetTryOnValues();

    if (_resolved.has_value()) {
        RefreshResolved();
    }
}

void GeometryViewer::ResetTryOnValues()
{
    if (_baked) {
        _tryBox = _baked->Box;
        _tryCoverage = _baked->FootprintCoverage;
    }
}

auto GeometryViewer::IsFootprintOverridden() const -> bool
{
    auto proto {GetProto()};

    return proto && !proto->GetMultihexLines().empty();
}

void GeometryViewer::CopyBoxLine() const
{
    string line {GetBoxLine()};

    // An invalid input has no line, and the clipboard keeps what it held
    if (line.empty()) {
        return;
    }

    ImGui::SetClipboardText(line.c_str());
}

void GeometryViewer::InspectHexAt(ipos32 local_pos)
{
    _inspectedHex.reset();

    if (!_resolved.has_value()) {
        return;
    }

    // The grid holds the hexes that can be clicked; the cell polygon at a hex offset is its screen area
    ipos32 origin {SpriteGeometryOverlay::VirtualHex};

    for (const ipos32& grid_hex : _gridHexes) {
        ipos32 raw_hex {origin.x + grid_hex.x, origin.y + grid_hex.y};
        ipos32 offset {GeometryHelper::GetHexOffset(origin, raw_hex)};

        if (IsPointInPolygon(ipos32 {local_pos.x - offset.x, local_pos.y - offset.y}, _hexOutline)) {
            _inspectedHex = GeometryViewerHexInfo {.Offset = grid_hex};
            break;
        }
    }

    RefreshInspectedHex();
}

void GeometryViewer::RefreshResolved()
{
    FO_TRACE_ZONE(Editor);

    _tryError.clear();
    _resolved.reset();

    if (_tryOn) {
        optional<SpriteGeometryBox> box_override {_tryBox};
        optional<int32_t> coverage_override {_tryCoverage};

        _tryError = SpriteGeometryOverlay::GetOverrideError(box_override, coverage_override);

        if (_tryError.empty() && (_tryBox.Width > MAX_TRY_ON_SIZE || _tryBox.Depth > MAX_TRY_ON_SIZE || _tryBox.Height > MAX_TRY_ON_SIZE)) {
            _tryError = strex("Box size is limited to {} units in the viewer", iround<int32_t>(MAX_TRY_ON_SIZE)).str();
        }

        if (_tryError.empty()) {
            // The baker rejects a box whose footprint is not connected, and the viewer shows the same message
            try {
                _resolved = SpriteGeometryOverlay::ResolvePicture(*_engine, _picture, box_override, coverage_override);
                _recomputeCount++;
            }
            catch (const GenericException& ex) {
                _tryError = string {ex.message()};
            }
        }
    }

    // An absent or rejected try-on shows the baked angles
    if (!_resolved.has_value()) {
        _resolved = SpriteGeometryOverlay::ResolvePicture(*_engine, _picture, std::nullopt, std::nullopt);
    }

    // The game claims the effective footprint, so the counts follow the prototype override too
    auto proto {GetProto()};

    _angleHexCounts.clear();

    for (const SpriteGeometryAngle& angle : _resolved->Angles) {
        _angleHexCounts.emplace_back(SpriteGeometryHelper::GetWalkOrder(GetFootprintLines(proto, angle), SpriteGeometryOverlay::VirtualHex).size());
    }

    RefreshDiffs();
    RefreshAngle();
}

void GeometryViewer::RefreshDiffs()
{
    _diffs.clear();

    if (!_tryOn || !_tryError.empty()) {
        return;
    }

    FO_VERIFY_AND_THROW(_baked && _resolved.has_value(), "Sprite geometry diff has no geometry");
    FO_VERIFY_AND_THROW(_baked->Angles.size() == _resolved->Angles.size(), "Recomputed sprite geometry has another angle count", _baked->Angles.size(), _resolved->Angles.size());

    // Both sides are the effective footprint of a prototype, so an override that the box cannot change shows no difference
    auto proto {GetProto()};
    ipos32 origin {SpriteGeometryOverlay::VirtualHex};

    for (size_t i {0}; i < _baked->Angles.size(); i++) {
        const SpriteGeometryAngle& baked_angle {_baked->Angles[i]};
        const SpriteGeometryAngle& resolved_angle {_resolved->Angles[i]};
        vector<ipos32> baked_hexes {SpriteGeometryHelper::GetWalkOrder(GetFootprintLines(proto, baked_angle), origin)};
        vector<ipos32> resolved_hexes {SpriteGeometryHelper::GetWalkOrder(GetFootprintLines(proto, resolved_angle), origin)};
        unordered_set<ipos32> baked_set {baked_hexes.begin(), baked_hexes.end()};
        unordered_set<ipos32> resolved_set {resolved_hexes.begin(), resolved_hexes.end()};

        GeometryViewerAngleDiff diff {};
        diff.Angle = baked_angle.Angle;
        diff.BakedStrips = numeric_cast<int32_t>(baked_angle.StripHexes.size());
        diff.ResolvedStrips = numeric_cast<int32_t>(resolved_angle.StripHexes.size());

        for (const ipos32& hex : resolved_hexes) {
            if (!baked_set.contains(hex)) {
                diff.Added.emplace_back(ipos32 {hex.x - origin.x, hex.y - origin.y});
            }
        }

        for (const ipos32& hex : baked_hexes) {
            if (!resolved_set.contains(hex)) {
                diff.Removed.emplace_back(ipos32 {hex.x - origin.x, hex.y - origin.y});
            }
        }

        _diffs.emplace_back(std::move(diff));
    }
}

auto GeometryViewer::GetCurrentAngle() const -> const SpriteGeometryAngle&
{
    FO_VERIFY_AND_THROW(_resolved.has_value(), "No sprite geometry is selected");
    FO_VERIFY_AND_THROW(_angleIndex < _resolved->Angles.size(), "Sprite geometry angle index is outside the picture angles", _angleIndex, _resolved->Angles.size());

    return _resolved->Angles[_angleIndex];
}

auto GeometryViewer::GetProto() const -> nptr<const ProtoItem>
{
    if (!_proto) {
        return nullptr;
    }

    return _engine->GetProtoItem(_proto);
}

void GeometryViewer::RefreshAngle()
{
    const SpriteGeometryAngle& angle {GetCurrentAngle()};
    auto proto {GetProto()};
    bool is_override {proto && !proto->GetMultihexLines().empty()};

    // Only a standing item is cut into strips, a picture shows them as the baker made them
    bool is_cut_into_strips {!proto || ItemFootprint::IsCutIntoStrips(*proto)};
    mpos virtual_hex {numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualHex.x), numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualHex.y)};
    msize virtual_size {numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.width), numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.height)};

    _overlay = SpriteGeometryOverlay::BuildResolved(_picture, _resolved->Box, angle, GetFootprintLines(proto, angle), is_cut_into_strips, _layers);
    _strips = is_cut_into_strips ? ItemFootprint::GetAngleStrips(_picture, angle, virtual_hex, virtual_size) : vector<ItemStrip> {};

    _infoRows = SpriteGeometryOverlay::GetGeometryInfoRows(*_resolved, angle, mdir {_dir}, is_override);

    if (proto) {
        for (auto& row : SpriteGeometryOverlay::GetProtoRuleRows(*proto, angle)) {
            _infoRows.emplace_back(std::move(row));
        }
    }

    RefreshSprite();

    nptr<const Sprite> sprite {};

    if (_sprite) {
        sprite = make_nptr(_sprite.get());
    }

    _warnings = SpriteGeometryOverlay::GetAngleWarnings(_resolved->Box, angle, is_override, sprite, _spriteOffset, 0.0f);

    // The diff marks the hexes of the shown angle that the try-on adds or removes
    _diffOverlay = {};

    if (_angleIndex < _diffs.size()) {
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        size_t half {_hexOutline.size() / 2};

        auto add_hex {[&](ipos32 hex_offset, ucolor color, bool is_removed) {
            ipos32 offset {GeometryHelper::GetHexOffset(origin, ipos32 {origin.x + hex_offset.x, origin.y + hex_offset.y})};
            vector<ipos32> inset {};

            for (const ipos32& point : _hexOutline) {
                inset.emplace_back(ipos32 {iround<int32_t>(numeric_cast<float32_t>(point.x) * DIFF_INSET), iround<int32_t>(numeric_cast<float32_t>(point.y) * DIFF_INSET)});
            }

            AddOutline(_diffOverlay.Lines, _hexOutline, offset, color);
            AddOutline(_diffOverlay.Lines, inset, offset, color);

            // A hex that left the footprint is crossed out
            if (is_removed) {
                for (size_t i {0}; i < half; i++) {
                    AddLine(_diffOverlay.Lines, ipos32 {_hexOutline[i].x + offset.x, _hexOutline[i].y + offset.y}, ipos32 {_hexOutline[i + half].x + offset.x, _hexOutline[i + half].y + offset.y}, color);
                }
            }
        }};

        for (const ipos32& hex_offset : _diffs[_angleIndex].Added) {
            add_hex(hex_offset, AddedHexColor, false);
        }

        for (const ipos32& hex_offset : _diffs[_angleIndex].Removed) {
            add_hex(hex_offset, RemovedHexColor, true);
        }
    }

    RefreshInspectedHex();
}

void GeometryViewer::RefreshSprite()
{
    const SpriteGeometryAngle& angle {GetCurrentAngle()};

    // The sprite follows the picture and the angle only, so a try-on or a layer change keeps it
    if (_spritePicture != _picture || _spriteAngle != angle.Angle) {
        _sprite = _resMngr->LoadSprite(_picture, AtlasType::IfaceSprites, mdir {numeric_cast<int32_t>(angle.Angle)});

        if (_sprite) {
            _sprite->PlayDefault();
        }

        _spritePicture = _picture;
        _spriteAngle = angle.Angle;
    }

    // The sprite stands on the main hex centre shifted by the prototype Offset and the screen shift of the angle
    ipos32 proto_offset {};

    if (auto proto {GetProto()}) {
        ipos16 offset {proto->GetOffset()};
        proto_offset = ipos32 {numeric_cast<int32_t>(offset.x), numeric_cast<int32_t>(offset.y)};
    }

    _spriteOffset = ipos32 {proto_offset.x + angle.ScreenShift.x, proto_offset.y + angle.ScreenShift.y};
}

void GeometryViewer::RefreshInspectedHex()
{
    if (!_inspectedHex.has_value()) {
        return;
    }

    const SpriteGeometryAngle& angle {GetCurrentAngle()};
    ipos32 origin {SpriteGeometryOverlay::VirtualHex};
    ipos32 raw_hex {origin.x + _inspectedHex->Offset.x, origin.y + _inspectedHex->Offset.y};
    auto proto {GetProto()};

    _inspectedHex->Coverage = SpriteGeometryOverlay::GetHexCoverage(_resolved->Box, angle, origin, raw_hex);
    _inspectedHex->IsFootprint = GetFootprintHexes(proto, angle).contains(raw_hex);
    _inspectedHex->IsBakedFootprint = GetFootprintHexes(proto, _baked->Angles[_angleIndex]).contains(raw_hex);
}

auto GeometryViewer::ToView(ipos32 local_pos) const -> ipos32
{
    return ipos32 {VIEW_ANCHOR.x + iround<int32_t>(_pan.x) + iround<int32_t>(numeric_cast<float32_t>(local_pos.x) * _zoom), VIEW_ANCHOR.y + iround<int32_t>(_pan.y) + iround<int32_t>(numeric_cast<float32_t>(local_pos.y) * _zoom)};
}

auto GeometryViewer::ToLocal(fpos32 view_pos) const -> ipos32
{
    return ipos32 {iround<int32_t>((view_pos.x - numeric_cast<float32_t>(VIEW_ANCHOR.x) - _pan.x) / _zoom), iround<int32_t>((view_pos.y - numeric_cast<float32_t>(VIEW_ANCHOR.y) - _pan.y) / _zoom)};
}

void GeometryViewer::Draw()
{
    FO_TRACE_ZONE(Editor);

    if (!_pendingImguiLayout.empty()) {
        ImGui::LoadIniSettingsFromMemory(_pendingImguiLayout.c_str(), _pendingImguiLayout.size());
        ImGui::GetIO().WantSaveIniSettings = false;
        _pendingImguiLayout.clear();
    }

    if (!_visible) {
        return;
    }

    ImGuiWindowFlags window_flags {0};
    bool keep_open {true};

    if (_fillViewport) {
        auto viewport {make_ptr(ImGui::GetMainViewport())};
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        window_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;
    }
    else {
        ImGui::SetNextWindowSize({1180.0f, 680.0f}, ImGuiCond_FirstUseEver);
    }

    // A viewport-filling window has no close button, so it must not be handed a
    // visibility flag it could never turn back on
    if (!ImGui::Begin("Geometry Viewer", _fillViewport ? nullptr : &keep_open, window_flags)) {
        ImGui::End();
        return;
    }

    if (!_fillViewport) {
        _visible = keep_open;
    }

    if (ImGui::BeginChild("List", {_listWidth, 0.0f}, ImGuiChildFlags_Borders)) {
        DrawList();
    }

    ImGui::EndChild();

    // The splitter between the list and the view moves with the mouse and keeps its width in the settings
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::InvisibleButton("##ListSplitter", {SPLITTER_WIDTH, ImGui::GetContentRegionAvail().y});

    bool splitter_hot {ImGui::IsItemHovered() || ImGui::IsItemActive()};

    if (splitter_hot) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }

    if (ImGui::IsItemActive()) {
        SetListWidth(_listWidth + ImGui::GetIO().MouseDelta.x);
    }

    ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(splitter_hot ? ImGuiCol_SeparatorActive : ImGuiCol_Separator));

    ImGui::SameLine(0.0f, 0.0f);

    if (ImGui::BeginChild("View", {numeric_cast<float32_t>(VIEW_SIZE.width) + 16.0f, 0.0f}, ImGuiChildFlags_Borders)) {
        DrawView();
    }

    ImGui::EndChild();

    ImGui::SameLine();

    if (ImGui::BeginChild("Panel", {0.0f, 0.0f}, ImGuiChildFlags_Borders)) {
        DrawPanel();
    }

    ImGui::EndChild();

    ImGui::End();
}

void GeometryViewer::DrawList()
{
    FO_TRACE_ZONE(Editor);

    ImGui::SetNextItemWidth(-1.0f);

    if (ImGui::InputTextWithHint("##Filter", "Filter", _filterBuf.data(), _filterBuf.size())) {
        _filter = string {InputBufferView(_filterBuf)};
        ApplyFilter();
    }

    if (!ImGui::BeginTabBar("##GeometryTabs")) {
        return;
    }

    for (GeometryViewerTab tab : {GeometryViewerTab::Pictures, GeometryViewerTab::Prototypes}) {
        bool is_pictures {tab == GeometryViewerTab::Pictures};
        ImGuiTabItemFlags flags {_forceTab && _tab == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None};

        if (!ImGui::BeginTabItem(is_pictures ? "Pictures" : "Prototypes", nullptr, flags)) {
            continue;
        }

        // A requested tab shows from the frame after it was asked for, so the tab shown before it keeps its content
        // and does not take the request back
        if (!_forceTab || _tab == tab) {
            _tab = tab;
            _forceTab = false;
        }

        const vector<hstring>& entries {is_pictures ? _filteredPictures : _filteredProtos};
        const string& directory {is_pictures ? _picturesDirectory : _protosDirectory};

        // The directory every listed name shares is told once, and the names below are relative to it
        if (!directory.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", directory.c_str());
            ImGui::PopTextWrapPos();
        }

        if (ImGui::BeginChild("Entries", {0.0f, 0.0f}, ImGuiChildFlags_None)) {
            ImGuiListClipper clipper {};
            clipper.Begin(numeric_cast<int32_t>(entries.size()));

            while (clipper.Step()) {
                for (int32_t row {clipper.DisplayStart}; row < clipper.DisplayEnd; row++) {
                    hstring entry {entries[numeric_cast<size_t>(row)]};
                    string label {entry.as_str().substr(directory.size())};
                    bool selected {is_pictures ? (!_proto && entry == _picture) : entry == _proto};

                    if (ImGui::Selectable(label.c_str(), selected)) {
                        if (is_pictures) {
                            Select(entry);
                        }
                        else if (auto proto {_engine->GetProtoItem(entry)}) {
                            Select(entry, proto->GetDir());
                        }
                    }

                    // A picture shows its full path, and a prototype is told apart from its siblings by the picture it shows
                    if (ImGui::IsItemHovered()) {
                        if (is_pictures) {
                            string path {entry.as_str()};
                            ImGui::SetTooltip("%s", path.c_str());
                        }
                        else if (auto proto {_engine->GetProtoItem(entry)}) {
                            string picture {proto->GetPicMap().as_str()};
                            ImGui::SetTooltip("%s", picture.c_str());
                        }
                    }
                }
            }
        }

        ImGui::EndChild();
        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
}

void GeometryViewer::DrawView()
{
    FO_TRACE_ZONE(Editor);

    if (!_resolved.has_value()) {
        ImGui::TextUnformatted("Select a picture or an item prototype");
        return;
    }

    string title {_proto ? strex("{} ({})", _proto.as_str(), _picture.as_str()).str() : string {_picture.as_str()}};
    ImGui::TextUnformatted(title.c_str());

    DrawLayerToggles();
    DrawAngleButtons();

    ImGui::SetNextItemWidth(130.0f);

    if (float32_t zoom {_zoom}; ImGui::SliderFloat("Zoom", &zoom, MIN_ZOOM, MAX_ZOOM, "%.2fx")) {
        SetZoom(zoom);
    }

    ImGui::SameLine();

    if (ImGui::Button("Reset view")) {
        ResetView();
    }

    RenderView();

    ImVec2 image_min {ImGui::GetCursorScreenPos()};
    ImVec2 image_max {image_min.x + numeric_cast<float32_t>(VIEW_SIZE.width), image_min.y + numeric_cast<float32_t>(VIEW_SIZE.height)};
    auto draw_list {make_ptr(ImGui::GetWindowDrawList())};

    if (GetApp()->Render.IsRenderTargetFlipped()) {
        draw_list->AddImage(_renderTarget.get(), image_min, image_max, {0.0f, 1.0f}, {1.0f, 0.0f});
    }
    else {
        draw_list->AddImage(_renderTarget.get(), image_min, image_max, {0.0f, 0.0f}, {1.0f, 1.0f});
    }

    // The button over the image takes the mouse: the left button turns the item through its angles and clicks a hex,
    // the right button pans and the wheel zooms
    ImGui::InvisibleButton("ViewArea", {numeric_cast<float32_t>(VIEW_SIZE.width), numeric_cast<float32_t>(VIEW_SIZE.height)}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

    HandleViewInput(fpos32 {image_min.x, image_min.y});
    DrawViewLabels(fpos32 {image_min.x, image_min.y});

    if (_inspectedHex.has_value()) {
        const GeometryViewerHexInfo& hex {_inspectedHex.value()};
        string source {hex.IsFootprint ? (hex.IsBakedFootprint ? "in the footprint" : "added to the footprint") : (hex.IsBakedFootprint ? "removed from the footprint" : "outside the footprint")};

        ImGui::Text("Hex (%d, %d): coverage %.1f%%, %s", hex.Offset.x, hex.Offset.y, numeric_cast<float64_t>(hex.Coverage * 100.0f), source.c_str());
    }
    else {
        ImGui::TextUnformatted("Click a hex to see its coverage");
    }
}

void GeometryViewer::DrawLayerToggles()
{
    auto toggle {[&](const string& label, SpriteGeometryLayer layer) {
        bool enabled {SpriteGeometryOverlay::IsLayerEnabled(_layers, layer)};

        if (ImGui::Checkbox(label.c_str(), &enabled)) {
            SetLayers(SpriteGeometryOverlay::SetLayerEnabled(_layers, layer, enabled));
        }

        ImGui::SameLine();
    }};

    toggle("Box", SpriteGeometryLayer::Box);
    toggle("Footprint", SpriteGeometryLayer::Footprint);
    toggle("Strips", SpriteGeometryLayer::Strips);
    toggle("Exploded strips", SpriteGeometryLayer::ExplodedStrips);

    ImGui::Checkbox("Grid", &_drawGrid);
}

void GeometryViewer::DrawAngleButtons()
{
    ImGui::TextUnformatted("Angle");

    for (size_t i {0}; i < _resolved->Angles.size(); i++) {
        string label {strex("{}", _resolved->Angles[i].Angle).str()};
        bool is_current {i == _angleIndex};

        ImGui::SameLine();

        if (is_current) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }

        if (ImGui::Button(label.c_str())) {
            SelectAngle(i);
        }

        if (is_current) {
            ImGui::PopStyleColor();
        }
    }
}

void GeometryViewer::HandleViewInput(fpos32 image_min)
{
    ImGuiIO& io {ImGui::GetIO()};

    if (ImGui::IsItemActivated()) {
        _dragAccum = 0.0f;
        _dragMoved = false;
    }

    if (ImGui::IsItemActive()) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, CLICK_DRAG_LIMIT)) {
            _dragMoved = true;
            _dragAccum += io.MouseDelta.x;

            while (_dragAccum >= ANGLE_DRAG_STEP) {
                _dragAccum -= ANGLE_DRAG_STEP;
                StepAngle(1);
            }

            while (_dragAccum <= -ANGLE_DRAG_STEP) {
                _dragAccum += ANGLE_DRAG_STEP;
                StepAngle(-1);
            }
        }

        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
            _pan.x += io.MouseDelta.x;
            _pan.y += io.MouseDelta.y;
        }
    }

    // A press that did not drag picks the hex under the cursor
    if (ImGui::IsItemDeactivated() && !_dragMoved && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        InspectHexAt(ToLocal(fpos32 {io.MousePos.x - image_min.x, io.MousePos.y - image_min.y}));
    }

    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        SetZoom(_zoom * (io.MouseWheel > 0.0f ? ZOOM_WHEEL_STEP : 1.0f / ZOOM_WHEEL_STEP));
    }
}

void GeometryViewer::DrawViewLabels(fpos32 image_min)
{
    auto draw_list {make_ptr(ImGui::GetWindowDrawList())};
    ImVec2 clip_min {image_min.x, image_min.y};
    ImVec2 clip_max {image_min.x + numeric_cast<float32_t>(VIEW_SIZE.width), image_min.y + numeric_cast<float32_t>(VIEW_SIZE.height)};

    // Labels use ImGui text, which needs no bound game font
    draw_list->PushClipRect(clip_min, clip_max, true);

    for (const auto& [pos, text] : _overlay.Labels) {
        ipos32 view_pos {ToView(pos)};
        ImVec2 text_size {ImGui::CalcTextSize(text.c_str())};
        ImVec2 text_pos {image_min.x + numeric_cast<float32_t>(view_pos.x) - text_size.x * 0.5f, image_min.y + numeric_cast<float32_t>(view_pos.y) - text_size.y * 0.5f};

        draw_list->AddText({text_pos.x + 1.0f, text_pos.y + 1.0f}, ToImGuiColor(LABEL_SHADOW_COLOR), text.c_str());
        draw_list->AddText(text_pos, ToImGuiColor(LABEL_COLOR), text.c_str());
    }

    draw_list->PopClipRect();
}

void GeometryViewer::RenderView()
{
    FO_TRACE_ZONE(Editor);

    if (!_renderTarget) {
        // Nearest filtering, because ImGui presents the target scaled by the display's DPI scale
        _renderTarget = GetApp()->Render.CreateTexture(VIEW_SIZE, false, true);
    }

    auto prev_rt {GetApp()->Render.GetRenderTarget()};
    GetApp()->Render.SetRenderTarget(_renderTarget);
    auto rt_guard {scope_fail([&]() noexcept { GetApp()->Render.SetRenderTarget(prev_rt); })};
    GetApp()->Render.ClearRenderTarget(ucolor::clear, true);

    auto draw_primitives {[&](const vector<PrimitivePoint>& points, RenderPrimitiveType type) {
        if (points.empty()) {
            return;
        }

        vector<PrimitivePoint> view_points {};
        view_points.reserve(points.size());

        for (const PrimitivePoint& point : points) {
            view_points.emplace_back(PrimitivePoint {.PointPos = ToView(point.PointPos), .PointColor = point.PointColor});
        }

        _sprMngr->DrawPoints(view_points, type);
    }};

    if (_drawGrid) {
        draw_primitives(_gridLines, RenderPrimitiveType::LineList);
    }

    if (_sprite) {
        irect32 rect {GetSpriteRect()};
        ipos32 view_pos {ToView(ipos32 {rect.x, rect.y})};
        isize32 view_size {iround<int32_t>(numeric_cast<float32_t>(rect.width) * _zoom), iround<int32_t>(numeric_cast<float32_t>(rect.height) * _zoom)};

        _sprMngr->DrawSpriteSize(_sprite.get(), view_pos, view_size, true, false, Color::Neutral);
        _sprMngr->Flush();

        // Every strip gets a copy shifted right by its index, so the cuts show as gaps; the lines and the labels stay over them
        if (SpriteGeometryOverlay::IsLayerEnabled(_layers, SpriteGeometryLayer::ExplodedStrips)) {
            for (size_t i {0}; i < _strips.size(); i++) {
                int32_t left {_strips[i].Left == std::numeric_limits<int32_t>::min() ? rect.x : std::max(rect.x, _strips[i].Left)};
                int32_t right {_strips[i].Right == std::numeric_limits<int32_t>::max() ? rect.x + rect.width : std::min(rect.x + rect.width, _strips[i].Right)};

                if (right <= left) {
                    continue;
                }

                float32_t u0 {numeric_cast<float32_t>(left - rect.x) / numeric_cast<float32_t>(rect.width)};
                float32_t u1 {numeric_cast<float32_t>(right - rect.x) / numeric_cast<float32_t>(rect.width)};
                ipos32 strip_pos {ToView(ipos32 {left, rect.y})};
                fpos32 pos {numeric_cast<float32_t>(strip_pos.x + numeric_cast<int32_t>(i) * EXPLODED_STRIP_STEP), numeric_cast<float32_t>(strip_pos.y)};
                fsize32 size {numeric_cast<float32_t>(right - left) * _zoom, numeric_cast<float32_t>(rect.height) * _zoom};

                _sprMngr->DrawSpriteRegion(_sprite.get(), fpos32 {u0, 0.0f}, fpos32 {u1, 1.0f}, pos, size, Color::Neutral);
            }

            _sprMngr->Flush();
        }
    }

    draw_primitives(_overlay.Triangles, RenderPrimitiveType::TriangleList);
    draw_primitives(_overlay.Lines, RenderPrimitiveType::LineList);
    draw_primitives(_diffOverlay.Lines, RenderPrimitiveType::LineList);

    if (_inspectedHex.has_value()) {
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        ipos32 raw_hex {origin.x + _inspectedHex->Offset.x, origin.y + _inspectedHex->Offset.y};
        vector<PrimitivePoint> inspected_lines {};

        AddOutline(inspected_lines, _hexOutline, GeometryHelper::GetHexOffset(origin, raw_hex), InspectedHexColor);
        draw_primitives(inspected_lines, RenderPrimitiveType::LineList);
    }

    GetApp()->Render.SetRenderTarget(prev_rt);
}

void GeometryViewer::DrawPanel()
{
    FO_TRACE_ZONE(Editor);

    if (!_resolved.has_value()) {
        ImGui::TextUnformatted("Nothing is selected");
        return;
    }

    DrawInfo();
    DrawAngleList();
    DrawTryOn();
}

void GeometryViewer::DrawInfo()
{
    string picture {_picture.as_str()};
    ImGui::Text("Picture: %s", picture.c_str());

    if (_proto) {
        string proto {_proto.as_str()};
        ImGui::Text("Prototype: %s", proto.c_str());
    }

    if (ImGui::BeginTable("##InfoRows", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

        for (const auto& [name, value] : _infoRows) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(name.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", value.c_str());
        }

        ImGui::EndTable();
    }

    ImGui::Separator();

    if (_warnings.empty()) {
        ImGui::TextUnformatted("No warnings");
    }

    for (const string& warning : _warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, WARNING_TEXT_COLOR);
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::Separator();
}

void GeometryViewer::DrawAngleList()
{
    ImGui::TextUnformatted("Angles");

    for (size_t i {0}; i < _resolved->Angles.size(); i++) {
        const SpriteGeometryAngle& angle {_resolved->Angles[i]};
        size_t hex_count {i < _angleHexCounts.size() ? _angleHexCounts[i] : size_t {0}};
        string label {strex("{}: {} hexes, {} strips, shift {}, {}", angle.Angle, hex_count, angle.StripHexes.size(), angle.ScreenShift.x, angle.ScreenShift.y).str()};

        if (ImGui::Selectable(label.c_str(), i == _angleIndex)) {
            SelectAngle(i);
        }

        // A try-on shows next to each angle what it changed against the baked footprint
        if (i < _diffs.size() && (!_diffs[i].Added.empty() || !_diffs[i].Removed.empty())) {
            ImGui::SameLine();
            ImGui::TextColored(ADDED_TEXT_COLOR, "+%d", numeric_cast<int32_t>(_diffs[i].Added.size()));
            ImGui::SameLine();
            ImGui::TextColored(REMOVED_TEXT_COLOR, "-%d", numeric_cast<int32_t>(_diffs[i].Removed.size()));
        }
    }

    ImGui::Separator();
}

void GeometryViewer::DrawTryOn()
{
    if (!ImGui::CollapsingHeader("Try-on", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    bool enabled {_tryOn};

    if (ImGui::Checkbox("Enable try-on", &enabled)) {
        SetTryOnEnabled(enabled);
    }

    if (!_tryOn) {
        ImGui::TextWrapped("Recomputes every angle for another box and coverage threshold. Nothing is written to a file.");
        return;
    }

    SpriteGeometryBox box {_tryBox};
    bool box_changed {false};

    ImGui::SetNextItemWidth(INPUT_WIDTH);

    if (ImGui::InputFloat("Width", &box.Width, 1.0f, 8.0f, "%.4f")) {
        box_changed = true;
    }

    ImGui::SetNextItemWidth(INPUT_WIDTH);

    if (ImGui::InputFloat("Depth", &box.Depth, 1.0f, 8.0f, "%.4f")) {
        box_changed = true;
    }

    ImGui::SetNextItemWidth(INPUT_WIDTH);

    if (ImGui::InputFloat("Height", &box.Height, 1.0f, 8.0f, "%.4f")) {
        box_changed = true;
    }

    ImGui::SetNextItemWidth(INPUT_WIDTH);

    if (ImGui::InputFloat("Yaw", &box.Yaw, 1.0f, 15.0f, "%.4f")) {
        box_changed = true;
    }

    if (box_changed) {
        SetTryOnBox(box);
    }

    int32_t coverage {_tryCoverage};

    ImGui::SetNextItemWidth(INPUT_WIDTH);

    if (ImGui::InputInt("Coverage %", &coverage)) {
        SetTryOnCoverage(coverage);
    }

    if (ImGui::Button("Reset to baked")) {
        ResetTryOn();
    }

    ImGui::SameLine();

    // An invalid input has no Box line to copy
    ImGui::BeginDisabled(!_tryError.empty());

    if (ImGui::Button("Copy Box line")) {
        CopyBoxLine();
    }

    ImGui::EndDisabled();

    ImGui::TextWrapped("The coverage threshold is the global Baking.FootprintCoverage setting and is not part of the Box line.");

    if (IsFootprintOverridden()) {
        string note {FootprintOverrideNote};

        ImGui::PushStyleColor(ImGuiCol_Text, WARNING_TEXT_COLOR);
        ImGui::TextWrapped("%s", note.c_str());
        ImGui::PopStyleColor();
    }

    if (!_tryError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ERROR_TEXT_COLOR);
        ImGui::TextWrapped("%s", _tryError.c_str());
        ImGui::PopStyleColor();
        return;
    }

    string line {GetBoxLine()};
    ImGui::TextUnformatted(line.c_str());

    // The footprint that the box claims, against the baked one, by angle
    for (const GeometryViewerAngleDiff& diff : _diffs) {
        ImGui::Text("Angle %d: strips %d -> %d", numeric_cast<int32_t>(diff.Angle), diff.BakedStrips, diff.ResolvedStrips);

        for (const ipos32& hex : diff.Added) {
            ImGui::SameLine();
            ImGui::TextColored(ADDED_TEXT_COLOR, "+(%d, %d)", hex.x, hex.y);
        }

        for (const ipos32& hex : diff.Removed) {
            ImGui::SameLine();
            ImGui::TextColored(REMOVED_TEXT_COLOR, "-(%d, %d)", hex.x, hex.y);
        }
    }
}

FO_END_NAMESPACE
