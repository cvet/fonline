// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataSource.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "FileSystem.h"
#include "Geometry.h"
#include "ItemFootprint.h"
#include "MetadataRegistration.h"
#include "SpriteGeometry.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

static auto MoveRawHex(ipos32 raw_hex, int32_t dir) -> ipos32
{
    GeometryHelper::MoveHexByDirUnsafe(raw_hex, mdir(hdir(dir)));

    return raw_hex;
}

static auto ToMapHex(ipos32 raw_hex) -> mpos
{
    return mpos {numeric_cast<mcoord_t>(raw_hex.x), numeric_cast<mcoord_t>(raw_hex.y)};
}

static auto WalkMultihexLines(const_span<uint8_t> lines, mpos origin) -> unordered_set<mpos>
{
    msize map_size {200, 200};
    unordered_set<mpos> visited {};
    GeometryHelper::ForEachMultihexLines(lines, origin, map_size, [&visited](mpos hex) { visited.emplace(hex); });

    return visited;
}

// Raw hexes reached by the lines from the origin, the origin included
static auto WalkRawMultihexLines(const_span<uint8_t> lines, ipos32 origin) -> unordered_set<ipos32>
{
    unordered_set<ipos32> visited {origin};
    ipos32 raw_hex {origin};

    for (size_t i {0}; i + 1 < lines.size(); i += 2) {
        for (int32_t step {0}; step < numeric_cast<int32_t>(lines[i + 1]); step++) {
            raw_hex = MoveRawHex(raw_hex, numeric_cast<int32_t>(lines[i]));
            visited.emplace(raw_hex);
        }
    }

    return visited;
}

static auto MakeGeometryWithAngles(const vector<int16_t>& angles) -> SpriteGeometry
{
    SpriteGeometry geometry {};

    for (int16_t angle : angles) {
        geometry.Angles.push_back({.Angle = angle});
    }

    return geometry;
}

TEST_CASE("SpriteGeometryCell")
{
    float32_t w {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};

    SECTION("CellAreaMatchesLatticeDensity")
    {
        // A lattice cell holds one site, so its area equals the area spanned by two adjacent neighbour steps
        fpos32 east {SpriteGeometryHelper::GetHexGroundPos(MoveRawHex({0, 0}, 1))};
        fpos32 south_east {SpriteGeometryHelper::GetHexGroundPos(MoveRawHex({0, 0}, 2))};
        float32_t basis_area {std::abs(east.x * south_east.y - east.y * south_east.x)};
        CHECK(SpriteGeometryHelper::GetPolygonArea(SpriteGeometryHelper::GetCellPolygon()) == Catch::Approx(basis_area).epsilon(0.001));

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            CHECK(basis_area == Catch::Approx(std::sqrt(3.0f) / 2.0f * w * w).epsilon(0.001));
        }
    }

    SECTION("GroundPosOfOriginIsZeroAndEastIsOneHexStep")
    {
        fpos32 origin {SpriteGeometryHelper::GetHexGroundPos({0, 0})};
        CHECK(origin.x == 0.0f);
        CHECK(origin.y == 0.0f);

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            fpos32 east {SpriteGeometryHelper::GetHexGroundPos(MoveRawHex({0, 0}, 1))};
            CHECK(east.x == Catch::Approx(w));
            CHECK(east.y == Catch::Approx(0.0f).margin(0.001));
        }
    }

    SECTION("PolygonAreaIsUnsignedAndShiftInvariant")
    {
        vector<fpos32> square {{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 3.0f}, {0.0f, 3.0f}};
        vector<fpos32> reversed {{0.0f, 3.0f}, {4.0f, 3.0f}, {4.0f, 0.0f}, {0.0f, 0.0f}};
        vector<fpos32> shifted {{10.0f, 20.0f}, {14.0f, 20.0f}, {14.0f, 23.0f}, {10.0f, 23.0f}};
        CHECK(SpriteGeometryHelper::GetPolygonArea(square) == Catch::Approx(12.0f));
        CHECK(SpriteGeometryHelper::GetPolygonArea(reversed) == Catch::Approx(12.0f));
        CHECK(SpriteGeometryHelper::GetPolygonArea(shifted) == Catch::Approx(12.0f));
        CHECK(SpriteGeometryHelper::GetPolygonArea({}) == 0.0f);
    }

    SECTION("BoxBasePolygonIsRotatedClockwiseAndShifted")
    {
        SpriteGeometryBox box {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f};

        vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {100.0f, 50.0f})};
        REQUIRE(base.size() == 4);
        CHECK(base[0].x == Catch::Approx(90.0f));
        CHECK(base[0].y == Catch::Approx(45.0f));
        CHECK(base[2].x == Catch::Approx(110.0f));
        CHECK(base[2].y == Catch::Approx(55.0f));
        CHECK(SpriteGeometryHelper::GetPolygonArea(base) == Catch::Approx(200.0f));

        // Clockwise on screen: the width axis (+X) turns toward +Z
        vector<fpos32> rotated {SpriteGeometryHelper::GetBoxBasePolygon(box, 90, {})};
        REQUIRE(rotated.size() == 4);
        CHECK(rotated[0].x == Catch::Approx(5.0f).margin(0.001));
        CHECK(rotated[0].y == Catch::Approx(-10.0f).margin(0.001));
        CHECK(SpriteGeometryHelper::GetPolygonArea(rotated) == Catch::Approx(200.0f));
    }

    SECTION("FullyCoveredCellIsOne")
    {
        SpriteGeometryBox box {.Width = 200.0f, .Depth = 200.0f, .Height = 10.0f};
        vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {})};
        CHECK(SpriteGeometryHelper::GetCellCoverage(base, {0, 0}) == Catch::Approx(1.0f).epsilon(0.0001));
    }

    SECTION("DistantCellIsNotCovered")
    {
        SpriteGeometryBox box {.Width = 20.0f, .Depth = 20.0f, .Height = 10.0f};
        vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {})};
        CHECK(SpriteGeometryHelper::GetCellCoverage(base, {10, 10}) == 0.0f);
    }

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};
        ipos32 east_hex {MoveRawHex({0, 0}, 1)};

        SECTION("HalfOfEastNeighbourIsCovered")
        {
            SpriteGeometryBox box {.Width = 2.0f * w, .Depth = row_spacing, .Height = 10.0f};
            vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {})};
            float32_t coverage {SpriteGeometryHelper::GetCellCoverage(base, east_hex)};
            CHECK(coverage >= 0.40f);
            CHECK(coverage <= 0.50f);
        }

        SECTION("RotationTurnsTheBoxAwayFromEastNeighbour")
        {
            SpriteGeometryBox box {.Width = 200.0f, .Depth = 10.0f, .Height = 10.0f};
            CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {}), east_hex) > 0.25f);
            CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(box, 180, {}), east_hex) > 0.25f);
            CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(box, 90, {}), east_hex) == Catch::Approx(0.0f).margin(0.0001));
            CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(box, 270, {}), east_hex) == Catch::Approx(0.0f).margin(0.0001));
        }

        SECTION("ShiftMovesTheBoxOntoTheEastNeighbour")
        {
            SpriteGeometryBox box {.Width = w, .Depth = row_spacing, .Height = 10.0f};
            vector<fpos32> centered {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {})};
            vector<fpos32> shifted {SpriteGeometryHelper::GetBoxBasePolygon(box, 0, {w, 0.0f})};
            CHECK(SpriteGeometryHelper::GetCellCoverage(shifted, east_hex) > SpriteGeometryHelper::GetCellCoverage(centered, east_hex));
            CHECK(SpriteGeometryHelper::GetCellCoverage(shifted, {0, 0}) < SpriteGeometryHelper::GetCellCoverage(centered, {0, 0}));
        }
    }
}

TEST_CASE("SpriteGeometryEncodeMultihexLines")
{
    ipos32 origin {10, 10};

    SECTION("StraightRun")
    {
        ipos32 east {MoveRawHex(origin, 1)};
        ipos32 east_of_east {MoveRawHex(east, 1)};
        vector<ipos32> hexes {origin, east, east_of_east};
        vector<uint8_t> lines {SpriteGeometryHelper::EncodeMultihexLines(hexes, origin)};
        CHECK(lines == vector<uint8_t> {1, 2});
    }

    SECTION("RunLongerThanOnePairIsSplit")
    {
        vector<ipos32> hexes {origin};
        ipos32 cursor {origin};

        for (int32_t i {0}; i < 300; i++) {
            cursor = MoveRawHex(cursor, 1);
            hexes.emplace_back(cursor);
        }

        vector<uint8_t> lines {SpriteGeometryHelper::EncodeMultihexLines(hexes, origin)};
        CHECK(lines == vector<uint8_t> {1, 255, 1, 45});
    }

    SECTION("BranchesStayInsideTheSet")
    {
        ipos32 north_east {MoveRawHex(origin, 0)};
        ipos32 south_east {MoveRawHex(origin, 2)};
        vector<ipos32> hexes {origin, north_east, south_east};
        vector<uint8_t> lines {SpriteGeometryHelper::EncodeMultihexLines(hexes, origin)};
        unordered_set<mpos> visited {WalkMultihexLines(lines, ToMapHex(origin))};
        unordered_set<mpos> expected {ToMapHex(north_east), ToMapHex(south_east)};
        CHECK(visited == expected);
    }

    SECTION("TrailingReturnsAreDropped")
    {
        ipos32 east {MoveRawHex(origin, 1)};
        ipos32 east_north_east {MoveRawHex(east, 0)};
        vector<ipos32> hexes {origin, east, east_north_east};
        vector<uint8_t> lines {SpriteGeometryHelper::EncodeMultihexLines(hexes, origin)};
        CHECK(lines == vector<uint8_t> {1, 1, 0, 1});
    }

    SECTION("FilledAreaIsWalkedExactly")
    {
        vector<ipos32> hexes {origin};

        for (size_t i {0}; i < hexes.size(); i++) {
            for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
                ipos32 neighbour {MoveRawHex(hexes[i], dir)};

                if (GeometryHelper::GetDistance(origin, neighbour) <= 2 && std::ranges::find(hexes, neighbour) == hexes.end()) {
                    hexes.emplace_back(neighbour);
                }
            }
        }

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            CHECK(hexes.size() == 19);
        }

        vector<uint8_t> lines {SpriteGeometryHelper::EncodeMultihexLines(hexes, origin)};
        unordered_set<mpos> visited {WalkMultihexLines(lines, ToMapHex(origin))};
        unordered_set<mpos> expected {};

        for (const ipos32& hex : hexes) {
            if (hex != origin) {
                expected.emplace(ToMapHex(hex));
            }
        }

        CHECK(visited == expected);
        CHECK(lines.size() % 2 == 0);
    }

    SECTION("OriginOnlyIsEmpty")
    {
        vector<ipos32> hexes {origin};
        CHECK(SpriteGeometryHelper::EncodeMultihexLines(hexes, origin).empty());
    }

    SECTION("DisconnectedSetThrows")
    {
        ipos32 east_of_east {MoveRawHex(MoveRawHex(origin, 1), 1)};
        vector<ipos32> hexes {origin, east_of_east};
        CHECK_THROWS_AS(SpriteGeometryHelper::EncodeMultihexLines(hexes, origin), VerificationException);
        CHECK_THROWS_WITH(SpriteGeometryHelper::EncodeMultihexLines(hexes, origin), Catch::Matchers::ContainsSubstring("Multihex footprint is not connected"));
    }
}

TEST_CASE("SpriteGeometryComputeAngle")
{
    float32_t w {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};

    SECTION("SmallObjectStaysOnTheOrigin")
    {
        SpriteGeometryBox small_box {.Width = 8.0f, .Depth = 8.0f, .Height = 8.0f};
        SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(small_box, 0, 55)};
        CHECK(a.Angle == 0);
        CHECK(a.MultihexLines.empty());
        CHECK(a.GroundShift.x == 0.0f);
        CHECK(a.GroundShift.y == 0.0f);
        CHECK(a.ScreenShift == ipos32 {0, 0});
        CHECK(a.StripCuts.empty());
        CHECK(a.StripHexes == vector<int32_t> {0});
    }

    SECTION("InvalidInputThrows")
    {
        SpriteGeometryBox box {.Width = w, .Depth = w, .Height = 10.0f};
        SpriteGeometryBox flat_box {.Width = w, .Depth = 0.0f, .Height = 10.0f};
        CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(box, 0, 0), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(box, 0, 101), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(box, -1, 50), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(box, 360, 50), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(flat_box, 0, 50), VerificationException);
    }

    SECTION("LongBoxFootprintMatchesBruteForce")
    {
        // Reference claims every hex of a wide raw square at the chosen shift, far beyond any search bound
        constexpr int32_t reference_radius {60};
        constexpr int32_t coverage_percent {50};

        float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};
        SpriteGeometryBox long_box {.Width = 12.0f * w, .Depth = row_spacing, .Height = 20.0f};
        SpriteGeometryBox longer_box {.Width = 24.0f * w, .Depth = 2.0f * row_spacing, .Height = 20.0f};
        SpriteGeometryBox longest_box {.Width = 40.0f * w, .Depth = 2.0f * row_spacing, .Height = 20.0f};

        for (const SpriteGeometryBox& box : {long_box, longer_box, longest_box}) {
            for (int16_t angle : {int16_t {0}, int16_t {30}}) {
                SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(box, angle, coverage_percent)};
                vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, angle, a.GroundShift)};
                unordered_set<ipos32> expected {ipos32 {}};

                for (int32_t y {-reference_radius}; y <= reference_radius; y++) {
                    for (int32_t x {-reference_radius}; x <= reference_radius; x++) {
                        if (SpriteGeometryHelper::GetCellCoverage(base, {x, y}) >= numeric_cast<float32_t>(coverage_percent) / 100.0f) {
                            expected.emplace(ipos32 {x, y});
                        }
                    }
                }

                CHECK(expected.size() > 1);
                CHECK(WalkRawMultihexLines(a.MultihexLines, {}) == expected);
            }
        }
    }

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        int32_t half_width {GameSettings::MAP_HEX_WIDTH / 2};
        float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};
        SpriteGeometryBox bench {.Width = 2.0f * w, .Depth = row_spacing, .Height = 20.0f};

        SECTION("TwoHexBenchShiftsToTheEastEdge")
        {
            SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(bench, 0, 55)};
            CHECK(a.MultihexLines == vector<uint8_t> {1, 1});
            CHECK(a.GroundShift.x == Catch::Approx(w / 2.0f));
            CHECK(a.GroundShift.y == Catch::Approx(0.0f).margin(0.001));
            CHECK(a.ScreenShift == ipos32 {half_width, 0});
            CHECK(a.StripCuts == vector<int32_t> {half_width});
            CHECK(a.StripHexes == vector<int32_t> {0, 1});
        }

        SECTION("RotationBy60TurnsTheFootprintToSouthEast")
        {
            SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(bench, 60, 55)};
            CHECK(a.Angle == 60);
            CHECK(a.MultihexLines == vector<uint8_t> {2, 1});
            CHECK(a.GroundShift.x == Catch::Approx(w / 4.0f));
            CHECK(a.GroundShift.y == Catch::Approx(row_spacing / 2.0f));
            CHECK(a.ScreenShift == ipos32 {GameSettings::MAP_HEX_WIDTH / 4, GameSettings::MAP_HEX_LINE_HEIGHT / 2});
            CHECK(a.StripCuts == vector<int32_t> {0});
            CHECK(a.StripHexes == vector<int32_t> {0, 1});
        }

        SECTION("HalfTurnOfASymmetricBoxKeepsTheFootprint")
        {
            SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(bench, 180, 55)};
            CHECK(a.MultihexLines == vector<uint8_t> {1, 1});
            CHECK(a.StripCuts == vector<int32_t> {half_width});
            CHECK(a.StripHexes == vector<int32_t> {0, 1});
        }

        SECTION("HighThresholdLeavesOnlyTheOrigin")
        {
            SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(bench, 0, 95)};
            CHECK(a.MultihexLines.empty());
            CHECK(a.StripCuts.empty());
            CHECK(a.StripHexes == vector<int32_t> {0});
        }

        SECTION("StripsIndexTheFootprintWalkAtEveryAngle")
        {
            SpriteGeometryBox wide_box {.Width = 3.0f * w, .Depth = 2.0f * row_spacing, .Height = 40.0f};

            for (const SpriteGeometryBox& box : {bench, wide_box}) {
                for (int32_t angle {0}; angle < 360; angle += 15) {
                    SpriteGeometryAngle a {SpriteGeometryHelper::ComputeAngle(box, numeric_cast<int16_t>(angle), 50)};
                    int32_t hex_count {numeric_cast<int32_t>(WalkMultihexLines(a.MultihexLines, ToMapHex({100, 100})).size()) + 1};
                    CHECK(a.Angle == angle);
                    REQUIRE(a.StripHexes.size() == a.StripCuts.size() + 1);

                    for (size_t i {0}; i < a.StripHexes.size(); i++) {
                        CHECK(a.StripHexes[i] >= 0);
                        CHECK(a.StripHexes[i] < hex_count);

                        if (i != 0) {
                            CHECK(a.StripHexes[i] != a.StripHexes[i - 1]);
                            CHECK(a.StripCuts[i - 1] % half_width == 0);
                        }
                        if (i > 1) {
                            CHECK(a.StripCuts[i - 1] > a.StripCuts[i - 2]);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("SpriteGeometryBoxYaw")
{
    float32_t w {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    auto check_same_placement {[](const SpriteGeometryAngle& actual, const SpriteGeometryAngle& expected) {
        CHECK(actual.GroundShift.x == expected.GroundShift.x);
        CHECK(actual.GroundShift.y == expected.GroundShift.y);
        CHECK(actual.ScreenShift == expected.ScreenShift);
        CHECK(actual.MultihexLines == expected.MultihexLines);
        CHECK(actual.StripCuts == expected.StripCuts);
        CHECK(actual.StripHexes == expected.StripHexes);
    }};

    SECTION("DefaultYawKeepsTheBaseExactly")
    {
        SpriteGeometryBox box {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f};
        CHECK(box.Yaw == 0.0f);

        for (int16_t angle : {int16_t {0}, int16_t {30}, int16_t {90}, int16_t {211}, int16_t {359}}) {
            vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, angle, {3.0f, -2.0f})};
            vector<fpos32> same {SpriteGeometryHelper::GetBoxBasePolygon(SpriteGeometryBox {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f, .Yaw = 0.0f}, angle, {3.0f, -2.0f})};
            REQUIRE(base.size() == same.size());

            for (size_t i {0}; i < base.size(); i++) {
                CHECK(base[i].x == same[i].x);
                CHECK(base[i].y == same[i].y);
            }
        }
    }

    SECTION("YawAddsToTheAngleOfTheBasePolygon")
    {
        SpriteGeometryBox plain {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f};
        SpriteGeometryBox yawed {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f, .Yaw = 40.0f};

        for (int16_t angle : {int16_t {0}, int16_t {30}, int16_t {90}, int16_t {200}, int16_t {319}}) {
            vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(yawed, angle, {3.0f, -2.0f})};
            vector<fpos32> expected {SpriteGeometryHelper::GetBoxBasePolygon(plain, numeric_cast<int16_t>(angle + 40), {3.0f, -2.0f})};
            REQUIRE(base.size() == expected.size());

            for (size_t i {0}; i < base.size(); i++) {
                CHECK(base[i].x == expected[i].x);
                CHECK(base[i].y == expected[i].y);
            }
        }

        // A turn past a full circle lands on the same corners
        vector<fpos32> wrapped {SpriteGeometryHelper::GetBoxBasePolygon(yawed, 350, {})};
        vector<fpos32> turned {SpriteGeometryHelper::GetBoxBasePolygon(plain, 30, {})};
        REQUIRE(wrapped.size() == turned.size());

        for (size_t i {0}; i < wrapped.size(); i++) {
            CHECK(wrapped[i].x == Catch::Approx(turned[i].x).margin(0.001));
            CHECK(wrapped[i].y == Catch::Approx(turned[i].y).margin(0.001));
        }
    }

    SECTION("FractionalYawRotatesByExactlyThatManyDegrees")
    {
        SpriteGeometryBox yawed {.Width = 20.0f, .Depth = 10.0f, .Height = 5.0f, .Yaw = 22.5f};
        vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(yawed, 0, {})};
        REQUIRE(base.size() == 4);

        float32_t angle_rad {22.5f * DEG_TO_RAD_FLOAT};
        CHECK(base[0].x == Catch::Approx(-10.0f * std::cos(angle_rad) + 5.0f * std::sin(angle_rad)).margin(0.001));
        CHECK(base[0].y == Catch::Approx(-10.0f * std::sin(angle_rad) - 5.0f * std::cos(angle_rad)).margin(0.001));
        CHECK(SpriteGeometryHelper::GetPolygonArea(base) == Catch::Approx(200.0f));
    }

    SECTION("YawedBoxPlacesLikeTheUnyawedBoxAtTheSumAngle")
    {
        SpriteGeometryBox bench {.Width = 2.0f * w, .Depth = row_spacing, .Height = 20.0f};
        SpriteGeometryBox wide {.Width = 3.0f * w, .Depth = 2.0f * row_spacing, .Height = 40.0f};

        for (const SpriteGeometryBox& plain : {bench, wide}) {
            for (int32_t yaw : {15, 40, 60, 125}) {
                SpriteGeometryBox yawed {plain};
                yawed.Yaw = numeric_cast<float32_t>(yaw);

                for (int32_t angle {0}; angle + yaw < 360; angle += 30) {
                    CAPTURE(yaw, angle);
                    SpriteGeometryAngle actual {SpriteGeometryHelper::ComputeAngle(yawed, numeric_cast<int16_t>(angle), 50)};
                    SpriteGeometryAngle expected {SpriteGeometryHelper::ComputeAngle(plain, numeric_cast<int16_t>(angle + yaw), 50)};

                    CHECK(actual.Angle == angle);
                    check_same_placement(actual, expected);
                }
            }
        }
    }

    SECTION("YawOfAHalfTurnKeepsASymmetricBoxFootprint")
    {
        SpriteGeometryBox bench {.Width = 2.0f * w, .Depth = row_spacing, .Height = 20.0f};
        SpriteGeometryBox turned {.Width = 2.0f * w, .Depth = row_spacing, .Height = 20.0f, .Yaw = 180.0f};

        check_same_placement(SpriteGeometryHelper::ComputeAngle(turned, 0, 55), SpriteGeometryHelper::ComputeAngle(bench, 180, 55));
    }

    SECTION("YawMovesTheCoverageOfAHex")
    {
        // A long box along X reaches the east neighbour; a quarter turn of yaw takes it away, as a quarter turn of the angle does
        ipos32 east_hex {MoveRawHex(ipos32 {}, 1)};
        SpriteGeometryBox long_box {.Width = 200.0f, .Depth = 10.0f, .Height = 10.0f};
        SpriteGeometryBox yawed {.Width = 200.0f, .Depth = 10.0f, .Height = 10.0f, .Yaw = 90.0f};

        CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(long_box, 0, {}), east_hex) > 0.25f);
        CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(yawed, 0, {}), east_hex) == Catch::Approx(0.0f).margin(0.0001));
        CHECK(SpriteGeometryHelper::GetCellCoverage(SpriteGeometryHelper::GetBoxBasePolygon(yawed, 90, {}), east_hex) > 0.25f);
    }

    SECTION("InvalidYawThrows")
    {
        SpriteGeometryBox box {.Width = w, .Depth = w, .Height = 10.0f};

        for (float32_t yaw : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), -1.0f, 360.0f}) {
            CAPTURE(yaw);
            box.Yaw = yaw;
            CHECK_THROWS_AS(SpriteGeometryHelper::ComputeAngle(box, 0, 50), VerificationException);
        }
    }

    SECTION("NormalizeBoxYawFoldsIntoTheCanonicalRange")
    {
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(0.0f) == 0.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(-0.0f) == 0.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(44.0f) == 44.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(359.5f) == 359.5f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(360.0f) == 0.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(390.0f) == 30.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(-30.0f) == 330.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(-360.0f) == 0.0f);
        CHECK(SpriteGeometryHelper::NormalizeBoxYaw(-725.0f) == 355.0f);

        // A tiny negative yaw rounds to a full turn in float, which is not canonical
        float32_t tiny {SpriteGeometryHelper::NormalizeBoxYaw(-1.0e-9f)};
        CHECK(tiny >= 0.0f);
        CHECK(tiny < 360.0f);
    }

    SECTION("GetBoxErrorFollowsTheBakerBoxRules")
    {
        constexpr float32_t nan {std::numeric_limits<float32_t>::quiet_NaN()};
        constexpr float32_t inf {std::numeric_limits<float32_t>::infinity()};

        CHECK(SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 20.0f, 0.0f}).empty());
        CHECK(SpriteGeometryHelper::GetBoxError({0.5f, 0.5f, 0.5f, 725.0f}).empty());
        CHECK(SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 20.0f, -30.0f}).empty());

        // Sizes are positive and finite, as ReadBox requires of a fofrm GeometryBox
        for (float32_t bad : {0.0f, -1.0f, nan, inf, -inf}) {
            CAPTURE(bad);
            CHECK_FALSE(SpriteGeometryHelper::GetBoxError({bad, 28.0f, 20.0f, 0.0f}).empty());
            CHECK_FALSE(SpriteGeometryHelper::GetBoxError({64.0f, bad, 20.0f, 0.0f}).empty());
            CHECK_FALSE(SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, bad, 0.0f}).empty());
        }

        // Only a finite yaw can be folded into the canonical range
        CHECK_FALSE(SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 20.0f, nan}).empty());
        CHECK_FALSE(SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 20.0f, inf}).empty());
        CHECK(string {SpriteGeometryHelper::GetBoxError({0.0f, 28.0f, 20.0f, 0.0f})}.contains("width"));
        CHECK(string {SpriteGeometryHelper::GetBoxError({64.0f, 0.0f, 20.0f, 0.0f})}.contains("depth"));
        CHECK(string {SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 0.0f, 0.0f})}.contains("height"));
        CHECK(string {SpriteGeometryHelper::GetBoxError({64.0f, 28.0f, 20.0f, nan})}.contains("yaw"));
    }
}

TEST_CASE("SpriteGeometrySelectPlacement")
{
    SpriteGeometryBox box {.Width = 64.0f, .Depth = 28.0f, .Height = 20.0f};

    auto make_placement {[](float32_t iou, float32_t margin, float32_t shift_length) { return SpriteGeometryPlacement {.Shift = {shift_length, 0.0f}, .ShiftLength = shift_length, .Hexes = {ipos32 {}}, .Iou = iou, .Margin = margin}; }};

    SECTION("NoConnectedPlacementThrows")
    {
        CHECK_THROWS_AS(SpriteGeometryHelper::SelectPlacement(box, 30, {}), GenericException);
        CHECK_THROWS_WITH(SpriteGeometryHelper::SelectPlacement(box, 30, {}), Catch::Matchers::ContainsSubstring("Sprite geometry footprint is not connected at any placement"));
    }

    SECTION("NearBestValuesTieAgainstTheBestOnly")
    {
        // The first two tie by IoU and the last two too, yet the last one is clearly below the best;
        // a pairwise running comparison would end on the last one through the chain of ties
        vector<SpriteGeometryPlacement> placements {make_placement(0.50016f, 0.1f, 0.0f), make_placement(0.50008f, 0.5f, 0.0f), make_placement(0.50000f, 0.9f, 0.0f)};
        CHECK(SpriteGeometryHelper::SelectPlacement(box, 0, placements) == 1);
    }

    SECTION("ShorterShiftThenCandidateOrderBreakTheTie")
    {
        vector<SpriteGeometryPlacement> placements {make_placement(0.5f, 0.2f, 2.0f), make_placement(0.5f, 0.2f, 1.0f), make_placement(0.5f, 0.2f, 1.0005f)};
        CHECK(SpriteGeometryHelper::SelectPlacement(box, 0, placements) == 1);

        vector<SpriteGeometryPlacement> tied {make_placement(0.5f, 0.2f, 1.0005f), make_placement(0.5f, 0.2f, 1.0f)};
        CHECK(SpriteGeometryHelper::SelectPlacement(box, 0, tied) == 0);
    }
}

TEST_CASE("SpriteGeometryResolveAngleIndex")
{
    SpriteGeometry geometry {MakeGeometryWithAngles({30, 90, 150, 210, 270, 330})};

    SECTION("TieTakesTheSmallerAngle")
    {
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(0)) == 0);
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(60)) == 0);
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(180)) == 2);
    }

    SECTION("NearestWins")
    {
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(100)) == 1);
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(359)) == 5);
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(-30)) == 5);
        CHECK(SpriteGeometryHelper::ResolveAngleIndex(geometry, mdir(390)) == 0);
    }

    SECTION("SingleAngleAlwaysWins")
    {
        SpriteGeometry single {MakeGeometryWithAngles({120})};

        for (int32_t angle {0}; angle < 360; angle += 10) {
            CHECK(SpriteGeometryHelper::ResolveAngleIndex(single, mdir(angle)) == 0);
        }
    }

    SECTION("NoAnglesThrows")
    {
        SpriteGeometry empty {};
        CHECK_THROWS_AS(SpriteGeometryHelper::ResolveAngleIndex(empty, mdir(0)), VerificationException);
    }
}

namespace
{
    class FootprintTestEngine final : public EngineMetadata
    {
    public:
        explicit FootprintTestEngine(const FileSystem& resources) :
            EngineMetadata([this] { RegisterServerStubMetadata(this, nullptr); })
        {
            RegisterSpriteGeometry(resources);
        }
    };
}

static auto MakeFootprintIndex(const vector<pair<string, vector<pair<int16_t, vector<uint8_t>>>>>& sprites) -> FileSystem
{
    vector<SpriteGeometryFileEntry> entries {};

    for (const auto& [resource_path, angles] : sprites) {
        SpriteGeometryFileEntry entry {};
        entry.SourcePath = resource_path;
        entry.ResourcePath = resource_path;
        entry.Geometry.Box = {10.0f, 10.0f, 10.0f};
        entry.Geometry.FootprintCoverage = 50;

        for (const auto& [angle, lines] : angles) {
            SpriteGeometryAngle geometry_angle {};
            geometry_angle.Angle = angle;
            geometry_angle.MultihexLines = lines;
            geometry_angle.StripHexes = {0};
            entry.Geometry.Angles.emplace_back(std::move(geometry_angle));
        }

        entries.emplace_back(std::move(entry));
    }

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("FootprintGeometry")};
    source->AddFile(strex("{}/FootprintPack.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), SpriteGeometryHelper::WriteFile(entries));

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));

    return resources;
}

// Reference walk: the footprint registration order of Map::SetItem
static auto WalkReferenceFootprint(mpos origin, const_span<uint8_t> lines, const vector<mpos>& mesh, msize map_size) -> vector<mpos>
{
    vector<mpos> hexes {origin};

    auto add_unique {[&hexes](mpos hex) {
        if (std::ranges::find(hexes, hex) == hexes.end()) {
            hexes.emplace_back(hex);
        }
    }};

    GeometryHelper::ForEachMultihexLines(lines, origin, map_size, add_unique);

    for (auto mesh_hex : mesh) {
        if (mesh_hex != origin && map_size.is_valid_pos(mesh_hex)) {
            add_unique(mesh_hex);
            GeometryHelper::ForEachMultihexLines(lines, mesh_hex, map_size, add_unique);
        }
    }

    return hexes;
}

TEST_CASE("ItemFootprint")
{
    msize map_size {200, 200};
    mpos origin {10, 10};

    FileSystem resources {MakeFootprintIndex({{"gfx/crate.fofrm", {{0, {1, 1}}, {60, {2, 1}}}}})};
    FootprintTestEngine meta {resources};
    auto item_registrar {meta.GetPropertyRegistrar("Item")};
    REQUIRE(static_cast<bool>(item_registrar));

    auto make_proto {[&](string_view pic_map, const vector<uint8_t>& lines, const vector<mpos>& mesh) {
        auto proto {safe_alloc::make_refcounted<ProtoItem>(meta.Hashes.to_hashed_string("FootprintItem"), item_registrar)};
        proto->SetPicMap(meta.Hashes.to_hashed_string(pic_map));
        proto->SetMultihexLines(lines);
        proto->SetMultihexMesh(mesh);

        return proto;
    }};

    SECTION("GeometryLinesFollowDir")
    {
        auto proto_ptr {make_proto("gfx/crate.fofrm", {}, {})};
        auto& proto {*proto_ptr};

        CHECK(ItemFootprint::GetLines(meta, proto, mdir(0)) == vector<uint8_t> {1, 1});
        CHECK(ItemFootprint::GetLines(meta, proto, mdir(50)) == vector<uint8_t> {2, 1});

        auto angle {ItemFootprint::GetAngle(meta, proto.GetPicMap(), mdir(50))};
        REQUIRE(static_cast<bool>(angle));
        CHECK(angle->Angle == 60);

        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(0), map_size) == WalkReferenceFootprint(origin, vector<uint8_t> {1, 1}, {}, map_size));
        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(50), map_size) == WalkReferenceFootprint(origin, vector<uint8_t> {2, 1}, {}, map_size));
        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(0), map_size).size() == 2);
    }

    SECTION("PrototypeLinesOverrideGeometry")
    {
        auto proto_ptr {make_proto("gfx/crate.fofrm", {5, 1}, {})};
        auto& proto {*proto_ptr};

        CHECK(ItemFootprint::GetLines(meta, proto, mdir(0)) == vector<uint8_t> {5, 1});
        CHECK(ItemFootprint::GetLines(meta, proto, mdir(50)) == vector<uint8_t> {5, 1});
        CHECK(ItemFootprint::GetLines(meta, proto, mdir(200)) == vector<uint8_t> {5, 1});
        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(50), map_size) == WalkReferenceFootprint(origin, vector<uint8_t> {5, 1}, {}, map_size));
    }

    SECTION("LegacySpriteUsesItsLines")
    {
        auto legacy_ptr {make_proto("gfx/legacy.fofrm", {3, 2}, {})};
        auto& legacy {*legacy_ptr};
        auto bare_ptr {make_proto("gfx/legacy.fofrm", {}, {})};
        auto& bare {*bare_ptr};

        CHECK_FALSE(static_cast<bool>(ItemFootprint::GetAngle(meta, legacy.GetPicMap(), mdir(0))));
        CHECK(ItemFootprint::GetLines(meta, legacy, mdir(90)) == vector<uint8_t> {3, 2});
        CHECK(ItemFootprint::GetHexes(meta, legacy, origin, mdir(90), map_size) == WalkReferenceFootprint(origin, vector<uint8_t> {3, 2}, {}, map_size));
        CHECK(ItemFootprint::GetLines(meta, bare, mdir(90)).empty());
        CHECK(ItemFootprint::GetHexes(meta, bare, origin, mdir(90), map_size) == vector<mpos> {origin});
    }

    SECTION("HexesSkipOutsideMap")
    {
        vector<uint8_t> all_directions {0, 1, 1, 1, 2, 1, 3, 1, 4, 1, 5, 1};
        auto proto_ptr {make_proto("gfx/legacy.fofrm", all_directions, {})};
        auto& proto {*proto_ptr};
        mpos corner {0, 0};

        vector<mpos> hexes {};
        REQUIRE_NOTHROW(hexes = ItemFootprint::GetHexes(meta, proto, corner, mdir(0), map_size));

        CHECK(hexes == WalkReferenceFootprint(corner, all_directions, {}, map_size));
        CHECK(hexes.front() == corner);
        CHECK(hexes.size() > 1);
        CHECK(hexes.size() < 7);

        for (auto hex : hexes) {
            CHECK(map_size.is_valid_pos(hex));
        }
    }

    SECTION("MeshCellsAddLines")
    {
        vector<mpos> mesh {{12, 10}, {15, 13}};
        auto proto_ptr {make_proto("gfx/legacy.fofrm", {0, 1}, mesh)};
        auto& proto {*proto_ptr};
        auto expected {WalkReferenceFootprint(origin, vector<uint8_t> {0, 1}, mesh, map_size)};

        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(0), map_size) == expected);

        // Regression anchor for the Map::SetItem order: origin, its line, then each mesh cell followed by its line
        vector<mpos> literal_expected {{10, 10}, {9, 10}, {12, 10}, {11, 10}, {15, 13}, {14, 12}};
        CHECK(expected == literal_expected);
        CHECK(ItemFootprint::GetHexes(meta, proto, origin, mdir(0), map_size) == literal_expected);

        vector<pair<mpos, ItemFootprintSource>> visits {};
        ItemFootprint::ForEachHex(meta, proto, origin, mdir(0), map_size, [&visits](mpos hex, ItemFootprintSource source) { visits.emplace_back(hex, source); });

        REQUIRE(visits.size() == expected.size());
        CHECK(visits.front().second == ItemFootprintSource::Origin);

        for (size_t i {0}; i < visits.size(); i++) {
            CHECK(visits[i].first == expected[i]);
        }

        CHECK(visits[1].second == ItemFootprintSource::Lines);
        CHECK(visits[2].first == mesh[0]);
        CHECK(visits[2].second == ItemFootprintSource::Mesh);
        CHECK(visits[3].second == ItemFootprintSource::Lines);
    }

    SECTION("MeshSkipsOriginDuplicatesAndOutsideCells")
    {
        auto first_line_hex {ToMapHex(MoveRawHex(ipos32 {origin.x, origin.y}, 0))};
        vector<mpos> mesh {origin, first_line_hex, {250, 250}, {12, 10}, {12, 10}};
        auto proto_ptr {make_proto("gfx/legacy.fofrm", {0, 1}, mesh)};
        auto& proto {*proto_ptr};
        auto expected {WalkReferenceFootprint(origin, vector<uint8_t> {0, 1}, mesh, map_size)};

        auto hexes {ItemFootprint::GetHexes(meta, proto, origin, mdir(0), map_size)};
        CHECK(hexes == expected);

        unordered_set<mpos> unique_hexes {hexes.begin(), hexes.end()};
        CHECK(unique_hexes.size() == hexes.size());
        CHECK_FALSE(unique_hexes.contains(mpos {250, 250}));
    }
}

// Index of bench sprites whose angles are computed by the baker algorithm, so the strips are real
static auto MakeBenchStripIndex(const vector<SpriteGeometryFileEntry>& entries) -> FileSystem
{
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("StripGeometry")};
    source->AddFile(strex("{}/StripPack.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), SpriteGeometryHelper::WriteFile(entries));

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));

    return resources;
}

TEST_CASE("SpriteGeometryGetWalkOrder")
{
    vector<uint8_t> lines {1, 1, 2, 1, 1, 1};

    SECTION("OriginIsFirstAndRepeatedHexesAreSkipped")
    {
        ipos32 origin {7, 9};
        vector<ipos32> walk {SpriteGeometryHelper::GetWalkOrder(lines, origin)};
        ipos32 east {MoveRawHex(origin, 1)};
        ipos32 south_east {MoveRawHex(east, 2)};

        REQUIRE(walk.size() == 4);
        CHECK(walk[0] == origin);
        CHECK(walk[1] == east);
        CHECK(walk[2] == south_east);
        CHECK(walk[3] == MoveRawHex(south_east, 1));
        CHECK(SpriteGeometryHelper::GetWalkOrder({}, origin) == vector<ipos32> {origin});
        CHECK(SpriteGeometryHelper::GetWalkOrder(vector<uint8_t> {1, 1, 4, 1}, origin) == vector<ipos32> {origin, east});
    }
}

TEST_CASE("SpriteGeometryComputeStrips")
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        constexpr int32_t hex_width {GameSettings::MAP_HEX_WIDTH};

        SECTION("RadiusOneDiscSplitsAtTheHexCentreAndBetweenItsFrontHexes")
        {
            // Hex columns alternate their neighbour layout, so both parities must give the same strips
            for (ipos32 raw_origin : {ipos32 {10, 10}, ipos32 {11, 10}}) {
                CAPTURE(raw_origin.x, raw_origin.y);

                vector<ipos32> disc {};

                for (int32_t i {0}; i < GeometryHelper::HexesInRadius(1); i++) {
                    ipos32 raw_hex {raw_origin};
                    GeometryHelper::MoveHexAroundAwayUnsafe(raw_hex, i);
                    disc.emplace_back(raw_hex);
                }

                SpriteGeometryStrips strips {SpriteGeometryHelper::ComputeStrips(disc)};

                CHECK(strips.Cuts == vector<int32_t> {-hex_width, 0, hex_width});
                REQUIRE(strips.Hexes.size() == 4);
                CHECK(disc[numeric_cast<size_t>(strips.Hexes[0])] == MoveRawHex(raw_origin, 4));
                CHECK(disc[numeric_cast<size_t>(strips.Hexes[1])] == MoveRawHex(raw_origin, 3));
                CHECK(disc[numeric_cast<size_t>(strips.Hexes[2])] == MoveRawHex(raw_origin, 2));
                CHECK(disc[numeric_cast<size_t>(strips.Hexes[3])] == MoveRawHex(raw_origin, 1));
            }
        }

        SECTION("SingleHexIsOneStrip")
        {
            SpriteGeometryStrips strips {SpriteGeometryHelper::ComputeStrips(vector<ipos32> {ipos32 {3, 4}})};

            CHECK(strips.Cuts.empty());
            CHECK(strips.Hexes == vector<int32_t> {0});
        }

        SECTION("EmptyFootprintIsRefused")
        {
            CHECK_THROWS(SpriteGeometryHelper::ComputeStrips(vector<ipos32> {}));
        }
    }
}

TEST_CASE("ItemFootprintStrips")
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        constexpr int32_t half_width {GameSettings::MAP_HEX_WIDTH / 2};
        constexpr int32_t open_left {std::numeric_limits<int32_t>::min()};
        constexpr int32_t open_right {std::numeric_limits<int32_t>::max()};

        msize map_size {200, 200};
        mpos origin {10, 10};

        FileSystem resources {MakeBenchStripIndex({BakerTests::MakeStripSpriteGeometryEntry("gfx/bench.fofrm", 2.0f, {0, 60}), BakerTests::MakeStripSpriteGeometryEntry("gfx/long.fofrm", 3.0f, {0})})};
        FootprintTestEngine meta {resources};
        auto item_registrar {meta.GetPropertyRegistrar("Item")};
        REQUIRE(static_cast<bool>(item_registrar));

        hstring bench {meta.Hashes.to_hashed_string("gfx/bench.fofrm")};
        hstring long_bench {meta.Hashes.to_hashed_string("gfx/long.fofrm")};
        hstring legacy {meta.Hashes.to_hashed_string("gfx/legacy.fofrm")};
        ipos32 raw_origin {numeric_cast<int32_t>(origin.x), numeric_cast<int32_t>(origin.y)};
        mpos east {ToMapHex(MoveRawHex(raw_origin, 1))};
        mpos south_east {ToMapHex(MoveRawHex(raw_origin, 2))};

        SECTION("BenchAtAngleZeroSplitsAtTheHalfHexWidth")
        {
            vector<ItemStrip> strips {ItemFootprint::GetStrips(meta, bench, origin, mdir(0), map_size)};

            REQUIRE(strips.size() == 2);
            CHECK(strips[0].Hex == origin);
            CHECK(strips[0].Left == open_left);
            CHECK(strips[0].Right == half_width);
            CHECK(strips[1].Hex == east);
            CHECK(strips[1].Left == half_width);
            CHECK(strips[1].Right == open_right);
        }

        SECTION("BenchAtSixtyDegreesSplitsAtTheHexCentre")
        {
            vector<ItemStrip> strips {ItemFootprint::GetStrips(meta, bench, origin, mdir(60), map_size)};

            REQUIRE(strips.size() == 2);
            CHECK(strips[0].Hex == origin);
            CHECK(strips[0].Left == open_left);
            CHECK(strips[0].Right == 0);
            CHECK(strips[1].Hex == south_east);
            CHECK(strips[1].Left == 0);
            CHECK(strips[1].Right == open_right);
        }

        SECTION("StripHexOutsideTheMapBecomesTheOrigin")
        {
            mpos edge {0, 10};
            vector<ItemStrip> strips {ItemFootprint::GetStrips(meta, bench, edge, mdir(0), map_size)};

            REQUIRE(strips.size() == 2);
            CHECK(strips[0].Hex == edge);
            CHECK(strips[1].Hex == edge);
            CHECK(strips[1].Left == half_width);
            CHECK(strips[1].Right == open_right);
        }

        SECTION("FirstStripMayBeAnotherHexThanTheOrigin")
        {
            // A three-hex bench centred on the origin reaches a hex left of it, which fronts the leftmost column
            auto angle {ItemFootprint::GetAngle(meta, long_bench, mdir(0))};
            REQUIRE(static_cast<bool>(angle));
            REQUIRE(angle->StripHexes.size() >= 2);
            REQUIRE(angle->StripHexes.front() != 0);

            vector<ItemStrip> strips {ItemFootprint::GetStrips(meta, long_bench, origin, mdir(0), map_size)};
            REQUIRE(strips.size() == angle->StripHexes.size());
            CHECK(strips.front().Hex != origin);
            CHECK(strips.front().Left == open_left);
            CHECK(strips.back().Right == open_right);

            vector<ipos32> walk {SpriteGeometryHelper::GetWalkOrder(angle->MultihexLines, raw_origin)};

            for (size_t i {0}; i < strips.size(); i++) {
                CHECK(strips[i].Hex == ToMapHex(walk[numeric_cast<size_t>(angle->StripHexes[i])]));

                if (i + 1 < strips.size()) {
                    CHECK(strips[i].Right == strips[i + 1].Left);
                    CHECK(strips[i].Left < strips[i].Right);
                }
            }

            auto origin_strip {std::ranges::find_if(strips, [origin](const ItemStrip& strip) { return strip.Hex == origin; })};
            REQUIRE(origin_strip != strips.end());
            CHECK(origin_strip->Left < 0);
            CHECK(origin_strip->Right > 0);
        }

        SECTION("NoGeometryGivesNoStrips")
        {
            CHECK(ItemFootprint::GetStrips(meta, legacy, origin, mdir(0), map_size).empty());
        }

        SECTION("SingleStripAngleGivesNoStrips")
        {
            // A sprite whose angle claims only the origin hex has nothing to split
            FileSystem single_resources {MakeFootprintIndex({{"gfx/single.fofrm", {{0, {}}}}})};
            FootprintTestEngine single_meta {single_resources};

            CHECK(ItemFootprint::GetStrips(single_meta, single_meta.Hashes.to_hashed_string("gfx/single.fofrm"), origin, mdir(0), map_size).empty());
        }

        SECTION("OnlyStandingItemsAreCut")
        {
            auto proto {safe_alloc::make_refcounted<ProtoItem>(meta.Hashes.to_hashed_string("FootprintItem"), item_registrar)};
            proto->SetPicMap(bench);

            CHECK(ItemFootprint::IsCutIntoStrips(*proto));

            proto->SetIsTile(true);
            CHECK_FALSE(ItemFootprint::IsCutIntoStrips(*proto));

            proto->SetIsTile(false);
            proto->SetDrawFlatten(true);
            CHECK_FALSE(ItemFootprint::IsCutIntoStrips(*proto));

            proto->SetDrawFlatten(false);
            CHECK(ItemFootprint::IsCutIntoStrips(*proto));
        }

        SECTION("ItemMultihexLinesDoNotChangeTheStrips")
        {
            auto proto {safe_alloc::make_refcounted<ProtoItem>(meta.Hashes.to_hashed_string("FootprintItem"), item_registrar)};
            proto->SetPicMap(bench);

            vector<ItemStrip> without_override {ItemFootprint::GetStrips(meta, proto->GetPicMap(), origin, mdir(0), map_size)};
            proto->SetMultihexLines(vector<uint8_t> {5, 1});
            vector<ItemStrip> with_override {ItemFootprint::GetStrips(meta, proto->GetPicMap(), origin, mdir(0), map_size)};

            CHECK(ItemFootprint::GetLines(meta, *proto, mdir(0)) == vector<uint8_t> {5, 1});
            REQUIRE(with_override.size() == without_override.size());

            for (size_t i {0}; i < with_override.size(); i++) {
                CHECK(with_override[i].Hex == without_override[i].Hex);
                CHECK(with_override[i].Left == without_override[i].Left);
                CHECK(with_override[i].Right == without_override[i].Right);
            }
        }
    }
}

FO_END_NAMESPACE
