// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Geometry.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

TEST_CASE("Matrix convention")
{
    SECTION("mat44 uses GLM column-major storage and column-vector multiplication")
    {
        mat44 matrix {glm::translate(mat44 {1.0f}, vec3 {2.0f, 3.0f, 4.0f})};
        glm::vec<4, float32_t, glm::defaultp> pos {10.0f, 20.0f, 30.0f, 1.0f};
        glm::vec<4, float32_t, glm::defaultp> transformed {matrix * pos};
        const float32_t* matrix_data {glm::value_ptr(matrix)};

        CHECK(matrix[3][0] == 2.0f);
        CHECK(matrix[3][1] == 3.0f);
        CHECK(matrix[3][2] == 4.0f);
        CHECK(matrix_data[12] == 2.0f);
        CHECK(matrix_data[13] == 3.0f);
        CHECK(matrix_data[14] == 4.0f);
        CHECK(transformed.x == 12.0f);
        CHECK(transformed.y == 23.0f);
        CHECK(transformed.z == 34.0f);
        CHECK(transformed.w == 1.0f);
    }
}

TEST_CASE("Direction constructors normalize full-width inputs")
{
    int32_t direction_count {GameSettings::MAP_DIR_COUNT};
    CHECK(hdir(direction_count).value() == 0);
    CHECK(hdir(direction_count + 1).value() == 1);
    CHECK(hdir(-1).value() == direction_count - 1);
    CHECK(hdir(-direction_count - 1).value() == direction_count - 1);
    CHECK(hdir(std::numeric_limits<int32_t>::min()).value() == (direction_count == 6 ? 4 : 0));
    CHECK(hdir(std::numeric_limits<int32_t>::max()).value() == (direction_count == 6 ? 1 : 7));

    CHECK(mdir(-1).angle() == 359);
    CHECK(mdir(360).angle() == 0);
    CHECK(mdir(721).angle() == 1);
    CHECK(mdir(std::numeric_limits<int16_t>::min()).angle() == 352);
    CHECK(mdir(std::numeric_limits<int16_t>::max()).angle() == 7);
    CHECK(mdir(std::numeric_limits<int32_t>::min()).angle() == 232);
    CHECK(mdir(std::numeric_limits<int32_t>::max()).angle() == 127);
}

TEST_CASE("Map coordinates use the configured component width")
{
    STATIC_REQUIRE(sizeof(mpos) == sizeof(mcoord_t) * 2);
    STATIC_REQUIRE(sizeof(msize) == sizeof(mcoord_t) * 2);
    STATIC_REQUIRE(GameSettings::MAX_MAP_SIZE <= std::numeric_limits<mcoord_t>::max());

    mcoord_t max_side {numeric_cast<mcoord_t>(GameSettings::MAX_MAP_SIZE)};
    mcoord_t last {numeric_cast<mcoord_t>(max_side - 1)};
    msize max_size {max_side, max_side};
    CHECK(max_size.from_raw_pos(GameSettings::MAX_MAP_SIZE - 1, GameSettings::MAX_MAP_SIZE - 1) == mpos {last, last});
    CHECK(max_size.clamp_pos(GameSettings::MAX_MAP_SIZE + 100, -5) == mpos {last, 0});
    CHECK_THROWS(max_size.from_raw_pos(GameSettings::MAX_MAP_SIZE, 0));

    if constexpr (sizeof(mcoord_t) == sizeof(int32_t)) {
        // Wide coordinates address cells past the 16-bit range
        msize wide_size {numeric_cast<mcoord_t>(70000), numeric_cast<mcoord_t>(70000)};
        CHECK(wide_size.from_raw_pos(69999, 65536) == mpos {numeric_cast<mcoord_t>(69999), numeric_cast<mcoord_t>(65536)});
        CHECK(strex("{}", wide_size.from_raw_pos(69999, 65536)).str() == "69999 65536");
    }
}

TEST_CASE("GeometryHelper")
{
    // GetDistance
    CHECK(GeometryHelper::GetDistance(0, 0, 0, 0) == 0);
    CHECK(GeometryHelper::GetDistance(0, 0, 1, 0) >= 0);
    CHECK(GeometryHelper::GetDistance(mpos {0, 0}, mpos {1, 1}) >= 0);
    CHECK(GeometryHelper::GetDistance(1, 2, 7, 9) == GeometryHelper::GetDistance(7, 9, 1, 2));

    // GetStepsCoords
    fpos32 zero_steps {GeometryHelper::GetStepsCoords({}, {})};
    CHECK(is_float_equal(zero_steps.x, 0.0f));
    CHECK(is_float_equal(zero_steps.y, 0.0f));

    // GetHexDir
    CHECK(GeometryHelper::GetHexDir(0, 0, 1, 0).value() <= 7);
    CHECK(GeometryHelper::GetHexDir(mpos {0, 0}, mpos {1, 0}).value() <= 7);
    CHECK(GeometryHelper::GetHexDir(0, 0, 1, 0, 10.0f).value() <= 7);
    CHECK(GeometryHelper::GetHexDir(mpos {0, 0}, mpos {1, 0}, 10.0f).value() <= 7);

    // GetDirAngle
    CHECK(GeometryHelper::GetDirAngle(0, 0, 1, 0) >= 0.0f);
    CHECK(GeometryHelper::GetDirAngle(mpos {0, 0}, mpos {1, 0}) >= 0.0f);

    // GetDirAngleDiff
    CHECK(GeometryHelper::GetDirAngleDiff(30.0f, 60.0f) == 30.0f);
    CHECK(GeometryHelper::GetDirAngleDiff(350.0f, 10.0f) == 20.0f);

    // GetDirAngleDiffSided
    CHECK(is_float_equal(GeometryHelper::GetDirAngleDiffSided(30.0f, 60.0f), 30.0f));
    CHECK(is_float_equal(GeometryHelper::GetDirAngleDiffSided(60.0f, 30.0f), -30.0f));

    // CheckDist
    CHECK(GeometryHelper::CheckDist(mpos {0, 0}, mpos {0, 0}, 0));
    CHECK_FALSE(GeometryHelper::CheckDist(mpos {0, 0}, mpos {10, 10}, 5));

    // MoveHexByDir
    mpos hex {5, 5};
    msize map_size {10, 10};
    bool moved {GeometryHelper::MoveHexByDir(hex, hdir::SouthEast, map_size)};
    CHECK(moved);
    CHECK(map_size.is_valid_pos(hex));

    // MoveHexByDirUnsafe
    ipos32 ihex {5, 5};
    GeometryHelper::MoveHexByDirUnsafe(ihex, hdir::SouthEast);
    CHECK(map_size.is_valid_pos(ihex));

    for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
        hdir hex_dir {hdir(dir_value)};
        mdir dir {hex_dir};
        mdir reverse_dir {dir.reverse()};

        CHECK(dir.hex() == hex_dir);
        CHECK(reverse_dir.reverse().hex() == hex_dir);

        ipos32 roundtrip_hex {5, 5};
        GeometryHelper::MoveHexByDirUnsafe(roundtrip_hex, dir);
        GeometryHelper::MoveHexByDirUnsafe(roundtrip_hex, reverse_dir);
        CHECK(roundtrip_hex == ipos32 {5, 5});
    }

    // MoveHexAroundAway
    constexpr ipos32 ihex3 {5, 5};
    ipos32 ihex4 {ihex3};
    ipos32 ihex5 {ihex3};
    ipos32 ihex6 {ihex3};
    ipos32 ihex7 {ihex3};
    ipos32 ihex8 {ihex3};
    ipos32 ihex9 {ihex3};
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex4, 0);
    CHECK(GeometryHelper::GetDistance(ihex3, ihex4) == 0);
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex5, 1);
    CHECK(GeometryHelper::GetDistance(ihex3, ihex5) == 1);
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex6, 6);
    CHECK(GeometryHelper::GetDistance(ihex3, ihex6) == 1);
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex7, GeometryHelper::HexesInRadius(1));
    CHECK(GeometryHelper::GetDistance(ihex3, ihex7) == 2);
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex8, GeometryHelper::HexesInRadius(2));
    CHECK(GeometryHelper::GetDistance(ihex3, ihex8) == 3);
    GeometryHelper::MoveHexAroundAwayUnsafe(ihex9, GeometryHelper::HexesInRadius(3));
    CHECK(GeometryHelper::GetDistance(ihex3, ihex9) == 4);

    // MoveHexAroundAway (safe)
    mpos safe_hex {5, 5};
    CHECK(GeometryHelper::MoveHexAroundAway(safe_hex, 1, map_size));
    CHECK(GeometryHelper::GetDistance(mpos {5, 5}, safe_hex) == 1);

    mpos border_hex {0, 0};
    mpos border_before {border_hex};
    CHECK_FALSE(GeometryHelper::MoveHexAroundAway(border_hex, 1, map_size));
    CHECK(border_hex == border_before);

    // ForEachMultihexLines
    vector<uint8_t> lines {2, 2, 4, 1};
    mpos start {5, 5};
    int32_t count {0};
    GeometryHelper::ForEachMultihexLines(lines, start, map_size, [&](mpos pos) {
        CHECK(map_size.is_valid_pos(pos));
        count++;
    });

    CHECK(count == 3);

    // ForEachMultihexLines edge cases
    vector<uint8_t> invalid_and_odd {9, 5, 2};
    int32_t skipped_count {0};
    GeometryHelper::ForEachMultihexLines(invalid_and_odd, start, map_size, [&](mpos) { skipped_count++; });
    CHECK(skipped_count == 4);

    uint8_t south_east_dir {numeric_cast<uint8_t>(hdir::SouthEast.value())};
    uint8_t north_west_dir {numeric_cast<uint8_t>(mdir(hdir::SouthEast).reverse().hex().value())};
    vector<uint8_t> reverse_path {south_east_dir, 1, north_west_dir, 1};
    int32_t reverse_count {0};
    GeometryHelper::ForEachMultihexLines(reverse_path, start, map_size, [&](mpos pos) {
        CHECK(pos != start);
        reverse_count++;
    });

    CHECK(reverse_count == 1);

    // HexesInRadius
    CHECK(GeometryHelper::HexesInRadius(0) == 1);
    CHECK(GeometryHelper::HexesInRadius(1) == 1 + GameSettings::MAP_DIR_COUNT);
    CHECK(GeometryHelper::HexesInRadius(2) == 1 + GameSettings::MAP_DIR_COUNT * 3);
}

TEST_CASE("GetAxialHexes includes the whole drag rectangle in either direction")
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        vector<mpos> row {{10, 10}, {11, 10}, {12, 9}, {13, 9}, {14, 8}};
        CHECK(GeometryHelper::GetAxialHexes(row.front(), row.back(), {100, 100}) == row);
        std::ranges::reverse(row);
        CHECK(GeometryHelper::GetAxialHexes(row.front(), row.back(), {100, 100}) == row);
    }

    // Filter all map cells by projected position, independently of axial inversion and row parity
    constexpr msize map_size {5, 4};
    vector<mpos> cells {};

    for (int32_t x {0}; x < map_size.width; x++) {
        for (int32_t y {0}; y < map_size.height; y++) {
            cells.emplace_back(map_size.from_raw_pos(x, y));
        }
    }

    for (mpos from : cells) {
        for (mpos to : cells) {
            CAPTURE(from, to);
            ipos32 a {GeometryHelper::GetHexPos(from)};
            ipos32 b {GeometryHelper::GetHexPos(to)};
            vector<mpos> expected {};

            for (mpos hex : cells) {
                ipos32 pos {GeometryHelper::GetHexPos(hex)};

                if (pos.x >= std::min(a.x, b.x) && pos.x <= std::max(a.x, b.x) && pos.y >= std::min(a.y, b.y) && pos.y <= std::max(a.y, b.y)) {
                    expected.emplace_back(hex);
                }
            }

            auto selected {GeometryHelper::GetAxialHexes(from, to, map_size)};
            REQUIRE_FALSE(selected.empty());
            CHECK(selected.front() == from);
            CHECK(selected.back() == to);
            CHECK(std::ranges::is_permutation(selected, expected));
        }
    }
}

TEST_CASE("IntersectCircleLine tests the open disk against a finite path")
{
    for (bool reverse : {false, true}) {
        int32_t x1 {reverse ? 110 : 10};
        int32_t x2 {reverse ? 10 : 110};
        CHECK(GeometryHelper::IntersectCircleLine(60, 39, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(60, 40, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(60, 41, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(60, 260, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(60, 10, 0, x1, 10, x2, 10));
        CHECK(GeometryHelper::IntersectCircleLine(139, 10, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(140, 10, 30, x1, 10, x2, 10));
        CHECK_FALSE(GeometryHelper::IntersectCircleLine(141, 10, 30, x1, 10, x2, 10));
    }

    CHECK(GeometryHelper::IntersectCircleLine(13, 14, 6, 10, 10, 10, 10));
    CHECK_FALSE(GeometryHelper::IntersectCircleLine(13, 14, 5, 10, 10, 10, 10));
    CHECK_FALSE(GeometryHelper::IntersectCircleLine(13, 14, 4, 10, 10, 10, 10));

    // On wide maps the squared products may exceed 64 bits or differ by less than one float64 unit
    CHECK_FALSE(GeometryHelper::IntersectCircleLine(2000000, 3000000, 3000000, 0, 0, 4000000, 0));
    CHECK(GeometryHelper::IntersectCircleLine(0, 2560001, 2560001, 1600, 0, 4000, 3));
    CHECK(GeometryHelper::IntersectCircleLine(0, 2560001, 2560001, 4000, 3, 1600, 0));
}

TEST_CASE("GetLineDirAngle far out on a large map")
{
    // A short vector between pixel positions millions away from the origin keeps the angle it has near the origin,
    // also where the projected Y exceeds the range in which float32 holds every integer
    random_generator rnd {5112029};

    for (int32_t round {0}; round < 2000; round++) {
        int32_t x1 {rnd.next_between(-40, 40)};
        int32_t y1 {rnd.next_between(-40, 40)};
        int32_t x2 {x1 + rnd.next_between(-30, 30)};
        int32_t y2 {y1 + rnd.next_between(-30, 30)};

        if (x1 == x2 && y1 == y2) {
            continue;
        }

        constexpr int32_t shift_x {4000001};
        constexpr int32_t shift_y {9000001};

        INFO("round " << round);
        CHECK(GeometryHelper::GetLineDirAngle(x1 + shift_x, y1 + shift_y, x2 + shift_x, y2 + shift_y) == GeometryHelper::GetLineDirAngle(x1, y1, x2, y2));
    }
}

TEST_CASE("GetHexPos and GetHexPosCoord")
{
    constexpr int32_t w {GameSettings::MAP_HEX_WIDTH};
    constexpr int32_t half_w {w / 2};
    constexpr int32_t h {GameSettings::MAP_HEX_LINE_HEIGHT};
    constexpr int32_t hex_h {GameSettings::MAP_HEX_HEIGHT};

    SECTION("GetHexPos origin")
    {
        ipos32 pos {GeometryHelper::GetHexPos(ipos32 {0, 0})};
        CHECK(pos.x == 0);
        CHECK(pos.y == 0);
    }

    SECTION("GetHexPos mpos overload matches ipos32 overload")
    {
        for (int16_t rx {0}; rx < 10; rx++) {
            for (int16_t ry {0}; ry < 10; ry++) {
                CHECK(GeometryHelper::GetHexPos(mpos {rx, ry}) == GeometryHelper::GetHexPos(ipos32 {rx, ry}));
            }
        }
    }

    SECTION("GetHexPosCoord far out on a large map resolves pixels like near the origin")
    {
        // Pixels millions away from the origin resolve to the same cell, relative to its centre, as the same pixels
        // around a cell near the origin; an even column shift keeps the hex lattice aligned
        if constexpr (sizeof(mcoord_t) < sizeof(int32_t)) {
            SKIP("Map coordinates are 16-bit in this build");
        }
        else {
            ipos32 near_hex {2, 2};
            const ipos32 far_hexes[] {{100000, 120000}, {127000, 3000}, {64000, 127998}};

            for (ipos32 far_hex : far_hexes) {
                ipos32 near_center {GeometryHelper::GetHexPos(near_hex)};
                ipos32 far_center {GeometryHelper::GetHexPos(far_hex)};

                for (int32_t dy {-hex_h}; dy <= hex_h; dy++) {
                    for (int32_t dx {-w}; dx <= w; dx++) {
                        ipos32 near_offset {};
                        ipos32 far_offset {};
                        ipos32 near_result {GeometryHelper::GetHexPosCoord(ipos32 {near_center.x + dx, near_center.y + dy}, &near_offset)};
                        ipos32 far_result {GeometryHelper::GetHexPosCoord(ipos32 {far_center.x + dx, far_center.y + dy}, &far_offset)};

                        INFO("far " << far_hex.x << "," << far_hex.y << " pixel offset " << dx << "," << dy);
                        REQUIRE(far_result.x - far_hex.x == near_result.x - near_hex.x);
                        REQUIRE(far_result.y - far_hex.y == near_result.y - near_hex.y);
                        REQUIRE(far_offset == near_offset);
                    }
                }
            }
        }
    }

    SECTION("GetHexPosCoord at hex center returns exact hex")
    {
        for (int32_t rx {-5}; rx <= 5; rx++) {
            for (int32_t ry {-5}; ry <= 5; ry++) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                ipos32 offset {};
                ipos32 result {GeometryHelper::GetHexPosCoord(center, &offset)};
                INFO("rx=" << rx << " ry=" << ry << " center=" << center.x << "," << center.y);
                CHECK(result.x == rx);
                CHECK(result.y == ry);
                CHECK(offset.x == 0);
                CHECK(offset.y == 0);
            }
        }
    }

    SECTION("GetHexPosCoord roundtrip with small offsets")
    {
        for (int32_t rx {-3}; rx <= 3; rx++) {
            for (int32_t ry {-3}; ry <= 3; ry++) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};

                // Small offsets within hex interior
                for (int32_t dx {-2}; dx <= 2; dx++) {
                    for (int32_t dy {-2}; dy <= 2; dy++) {
                        ipos32 offset {};
                        ipos32 result {GeometryHelper::GetHexPosCoord({center.x + dx, center.y + dy}, &offset)};
                        INFO("rx=" << rx << " ry=" << ry << " dx=" << dx << " dy=" << dy);
                        CHECK(result.x == rx);
                        CHECK(result.y == ry);
                        CHECK(offset.x == dx);
                        CHECK(offset.y == dy);
                    }
                }
            }
        }
    }

    SECTION("GetHexPosCoord covers every pixel in grid area")
    {
        // For a block of hexes, verify that every pixel resolves to a valid hex
        // and the offset is within hex bounds
        constexpr int32_t test_range {4};

        for (int32_t rx {-test_range}; rx <= test_range; rx++) {
            for (int32_t ry {-test_range}; ry <= test_range; ry++) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};

                // Scan full hex bounding box area
                for (int32_t px {center.x - half_w}; px <= center.x + half_w; px++) {
                    for (int32_t py {center.y - hex_h / 2}; py <= center.y + hex_h / 2; py++) {
                        ipos32 offset {};
                        ipos32 result {GeometryHelper::GetHexPosCoord({px, py}, &offset)};

                        // Verify the result is self-consistent: center + offset == input pixel
                        ipos32 result_center {GeometryHelper::GetHexPos(result)};
                        INFO("px=" << px << " py=" << py << " result=" << result.x << "," << result.y);
                        CHECK(result_center.x + offset.x == px);
                        CHECK(result_center.y + offset.y == py);

                        // Offset must be within hex bounds
                        CHECK(std::abs(offset.x) <= half_w);
                        CHECK(std::abs(offset.y) <= hex_h / 2);
                    }
                }
            }
        }
    }

    SECTION("GetHexPosCoord hex boundary continuity")
    {
        // Adjacent pixels should resolve to the same or neighboring hexes
        constexpr int32_t scan_min {-100};
        constexpr int32_t scan_max {100};

        for (int32_t px {scan_min}; px < scan_max; px++) {
            for (int32_t py {scan_min}; py < scan_max; py++) {
                ipos32 hex_here {GeometryHelper::GetHexPosCoord({px, py})};
                ipos32 hex_right {GeometryHelper::GetHexPosCoord({px + 1, py})};
                ipos32 hex_down {GeometryHelper::GetHexPosCoord({px, py + 1})};

                // Moving one pixel should change hex by at most 1
                int32_t dist_right {GeometryHelper::GetDistance(hex_here, hex_right)};
                int32_t dist_down {GeometryHelper::GetDistance(hex_here, hex_down)};
                INFO("px=" << px << " py=" << py);
                CHECK(dist_right <= 1);
                CHECK(dist_down <= 1);
            }
        }
    }

    SECTION("GetHexPosCoord without hex_offset (nullptr)")
    {
        ipos32 center {GeometryHelper::GetHexPos(ipos32 {3, 4})};
        ipos32 result {GeometryHelper::GetHexPosCoord(center, nullptr)};
        CHECK(result.x == 3);
        CHECK(result.y == 4);

        // Also via default argument
        ipos32 result2 {GeometryHelper::GetHexPosCoord(center)};
        CHECK(result2.x == 3);
        CHECK(result2.y == 4);
    }

    SECTION("GetHexPosCoord negative coordinates")
    {
        for (int32_t rx {-10}; rx <= 0; rx++) {
            for (int32_t ry {-10}; ry <= 0; ry++) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                ipos32 result {GeometryHelper::GetHexPosCoord(center)};
                INFO("rx=" << rx << " ry=" << ry);
                CHECK(result.x == rx);
                CHECK(result.y == ry);
            }
        }
    }

    SECTION("GetHexPosCoord large coordinates")
    {
        const int32_t coords[] {-100, -50, 0, 50, 100};

        for (int32_t rx : coords) {
            for (int32_t ry : coords) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                ipos32 offset {};
                ipos32 result {GeometryHelper::GetHexPosCoord(center, &offset)};
                INFO("rx=" << rx << " ry=" << ry);
                CHECK(result.x == rx);
                CHECK(result.y == ry);
                CHECK(offset.x == 0);
                CHECK(offset.y == 0);
            }
        }
    }

    SECTION("GetHexOffset consistency")
    {
        for (int32_t ax {0}; ax < 5; ax++) {
            for (int32_t ay {0}; ay < 5; ay++) {
                for (int32_t bx {0}; bx < 5; bx++) {
                    for (int32_t by {0}; by < 5; by++) {
                        ipos32 from_raw {ax, ay};
                        ipos32 to_raw {bx, by};
                        ipos32 pixel_from {GeometryHelper::GetHexPos(from_raw)};
                        ipos32 pixel_to {GeometryHelper::GetHexPos(to_raw)};
                        ipos32 hex_offset {GeometryHelper::GetHexOffset(from_raw, to_raw)};
                        CHECK(hex_offset.x == pixel_to.x - pixel_from.x);
                        CHECK(hex_offset.y == pixel_to.y - pixel_from.y);
                    }
                }
            }
        }
    }

    SECTION("GetHexOffset view-origin shift is a uniform pixel translation")
    {
        // MapView translates cached light primitives on scroll instead of rebuilding the fans
        ipos32 shifts[] {ipos32 {1, 0}, ipos32 {-1, 0}, ipos32 {0, 2}, ipos32 {0, -2}, ipos32 {1, 2}, ipos32 {-1, -2}, ipos32 {2, 0}, ipos32 {-3, 4}};
        ipos32 origins[] {ipos32 {0, 0}, ipos32 {1, 0}, ipos32 {0, 1}, ipos32 {7, 9}, ipos32 {-2, 3}};

        for (ipos32 origin : origins) {
            for (ipos32 shift : shifts) {
                ipos32 new_origin {origin + shift};
                ipos32 expected {GeometryHelper::GetHexOffset(new_origin, origin)};

                // The light TexUV anchor is GetHexOffset({0, 0}, origin), which MapView shifts by the negated delta
                ipos32 anchor_delta {GeometryHelper::GetHexOffset(ipos32 {0, 0}, new_origin) - GeometryHelper::GetHexOffset(ipos32 {0, 0}, origin)};
                CHECK(anchor_delta.x == -expected.x);
                CHECK(anchor_delta.y == -expected.y);

                for (int32_t hx {-3}; hx < 8; hx++) {
                    for (int32_t hy {-3}; hy < 8; hy++) {
                        ipos32 hex {hx, hy};
                        ipos32 delta {GeometryHelper::GetHexOffset(new_origin, hex) - GeometryHelper::GetHexOffset(origin, hex)};
                        CHECK(delta.x == expected.x);
                        CHECK(delta.y == expected.y);
                    }
                }
            }
        }
    }

    SECTION("GetHexOffset mpos overload matches ipos32 overload")
    {
        for (int16_t ax {0}; ax < 5; ax++) {
            for (int16_t ay {0}; ay < 5; ay++) {
                for (int16_t bx {0}; bx < 5; bx++) {
                    for (int16_t by {0}; by < 5; by++) {
                        CHECK(GeometryHelper::GetHexOffset(mpos {ax, ay}, mpos {bx, by}) == GeometryHelper::GetHexOffset(ipos32 {ax, ay}, ipos32 {bx, by}));
                    }
                }
            }
        }
    }

    SECTION("GetHexAxialCoord roundtrip")
    {
        for (int32_t rx {-5}; rx <= 5; rx++) {
            for (int32_t ry {-5}; ry <= 5; ry++) {
                ipos32 axial {GeometryHelper::GetHexAxialCoord(ipos32 {rx, ry})};
                ipos32 pixel {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                INFO("rx=" << rx << " ry=" << ry);
                CHECK(axial.x == pixel.x / half_w);
                CHECK(axial.y == pixel.y / h);
            }
        }
    }

    SECTION("GetHexAxialCoord mpos overload matches ipos32 overload")
    {
        for (int16_t rx {0}; rx < 10; rx++) {
            for (int16_t ry {0}; ry < 10; ry++) {
                CHECK(GeometryHelper::GetHexAxialCoord(mpos {rx, ry}) == GeometryHelper::GetHexAxialCoord(ipos32 {rx, ry}));
            }
        }
    }

    SECTION("GetHexPosCoord at hex vertices resolves correctly")
    {
        // Test points at hex vertices - should resolve to valid hexes
        for (int32_t rx {-3}; rx <= 3; rx++) {
            for (int32_t ry {-3}; ry <= 3; ry++) {
                ipos32 center {GeometryHelper::GetHexPos(ipos32 {rx, ry})};

                if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
                    // Pointy-top hex vertices
                    const ipos32 vertices[] {
                        {center.x, center.y - hex_h / 2}, // top
                        {center.x + half_w, center.y - hex_h / 4}, // upper-right
                        {center.x + half_w, center.y + hex_h / 4}, // lower-right
                        {center.x, center.y + hex_h / 2}, // bottom
                        {center.x - half_w, center.y + hex_h / 4}, // lower-left
                        {center.x - half_w, center.y - hex_h / 4}, // upper-left
                    };

                    for (const auto& v : vertices) {
                        ipos32 offset {};
                        ipos32 result {GeometryHelper::GetHexPosCoord(v, &offset)};
                        ipos32 result_center {GeometryHelper::GetHexPos(result)};
                        INFO("rx=" << rx << " ry=" << ry << " vertex=" << v.x << "," << v.y);
                        CHECK(result_center.x + offset.x == v.x);
                        CHECK(result_center.y + offset.y == v.y);
                    }
                }
            }
        }
    }
}

TEST_CASE("Map camera world projection")
{
    const int32_t coords[] {-50, -5, 0, 1, 7, 50};

    SECTION("ProjectWorldToMap of GetHexWorldPos reproduces GetHexPos at ground level")
    {
        for (int32_t rx : coords) {
            for (int32_t ry : coords) {
                ipos32 legacy {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                vec3 world {GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, ipos32 {})};
                vec3 projected {GeometryHelper::ProjectWorldToMap(world)};
                INFO("rx=" << rx << " ry=" << ry);
                CHECK(is_float_equal(projected.x, numeric_cast<float32_t>(legacy.x)));
                CHECK(is_float_equal(projected.y, numeric_cast<float32_t>(legacy.y)));
            }
        }
    }

    SECTION("mpos overload matches ipos32 overload")
    {
        for (int16_t rx {0}; rx < 10; rx++) {
            for (int16_t ry {0}; ry < 10; ry++) {
                vec3 from_mpos {GeometryHelper::GetHexWorldPos(mpos {rx, ry}, ipos32 {})};
                vec3 from_ipos {GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, ipos32 {})};
                CHECK(is_float_equal(from_mpos.x, from_ipos.x));
                CHECK(is_float_equal(from_mpos.y, from_ipos.y));
                CHECK(is_float_equal(from_mpos.z, from_ipos.z));
            }
        }
    }

    SECTION("Elevation raises the sprite on screen and brings it nearer the camera")
    {
        vec3 ground {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {3, 3}, ipos32 {}, 0.0f))};
        vec3 raised {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {3, 3}, ipos32 {}, 100.0f))};
        // Higher elevation appears higher on screen (smaller Y in the Y-down map convention)
        CHECK(raised.y < ground.y);
        // Higher elevation is nearer the camera (larger depth), so it draws on top
        CHECK(raised.z > ground.z);
        // X is unaffected by elevation
        CHECK(is_float_equal(raised.x, ground.x));
    }

    SECTION("Hex offset moves the projected world position along the ground plane")
    {
        ipos32 offset {17, 23};
        vec3 base {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {3, 3}, ipos32 {}, 0.0f))};
        vec3 moved {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {3, 3}, offset, 0.0f))};
        float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
        float32_t expected_depth_delta {numeric_cast<float32_t>(offset.y) * std::cos(angle_rad) / std::sin(angle_rad)};

        CHECK(is_float_equal(moved.x, base.x + numeric_cast<float32_t>(offset.x)));
        CHECK(is_float_equal(moved.y, base.y + numeric_cast<float32_t>(offset.y)));
        CHECK(is_float_equal(moved.z, base.z + expected_depth_delta));
    }

    SECTION("ProjectMapYToGroundDepth matches projected horizontal ground")
    {
        const ipos32 offsets[] {{0, 0}, {17, 23}, {-11, 7}};
        const float32_t elevations[] {0.0f, 12.0f, 100.0f};

        for (int32_t rx : coords) {
            for (int32_t ry : coords) {
                for (ipos32 offset : offsets) {
                    for (float32_t elevation : elevations) {
                        vec3 projected {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, offset, elevation))};
                        float32_t ground_depth {GeometryHelper::ProjectMapYToGroundDepth(projected.y, elevation)};
                        INFO("rx=" << rx << " ry=" << ry << " ox=" << offset.x << " oy=" << offset.y << " elevation=" << elevation);
                        CHECK(is_float_equal(ground_depth, projected.z));
                    }
                }
            }
        }
    }

    SECTION("ProjectMapYToVerticalDepth matches projected standing plane")
    {
        const ipos32 offsets[] {{0, 0}, {17, 23}, {-11, 7}};
        const float32_t elevations[] {0.0f, 12.0f, 100.0f};
        const float32_t screen_offsets_y[] {-150.0f, -32.0f, 0.0f, 12.0f};
        float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
        float32_t cos_a {std::cos(angle_rad)};

        for (int32_t rx : coords) {
            for (int32_t ry : coords) {
                for (ipos32 offset : offsets) {
                    for (float32_t elevation : elevations) {
                        vec3 anchor_world {GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, offset, elevation)};
                        vec3 anchor_proj {GeometryHelper::ProjectWorldToMap(anchor_world)};

                        for (float32_t screen_offset_y : screen_offsets_y) {
                            vec3 world {anchor_world.x, anchor_world.y - screen_offset_y / cos_a, anchor_world.z};
                            vec3 projected {GeometryHelper::ProjectWorldToMap(world)};
                            float32_t vertical_depth {GeometryHelper::ProjectMapYToVerticalDepth(projected.y, anchor_proj.y, anchor_proj.z)};
                            INFO("rx=" << rx << " ry=" << ry << " ox=" << offset.x << " oy=" << offset.y << " elevation=" << elevation << " sy=" << screen_offset_y);
                            CHECK(is_float_equal(projected.y, anchor_proj.y + screen_offset_y));
                            CHECK(is_float_equal(vertical_depth, projected.z));
                        }
                    }
                }
            }
        }
    }

    SECTION("Southward hexes are nearer the camera than northward hexes (painter order)")
    {
        vec3 north {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {0, 0}, ipos32 {}))};
        vec3 south {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {0, 10}, ipos32 {}))};
        // Larger hex.y maps further down-screen and nearer the camera, matching the legacy painter's order
        CHECK(south.y > north.y);
        CHECK(south.z > north.z);
    }

    SECTION("MakeMapCameraView reproduces ProjectWorldToMap and GetHexPos (scroll 0, zoom 1)")
    {
        mat44 view {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, 0.0f, fpos32 {0.0f, 0.0f}, 1.0f)};

        for (int32_t rx : coords) {
            for (int32_t ry : coords) {
                vec3 world {GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, ipos32 {})};
                vec3 ref {GeometryHelper::ProjectWorldToMap(world)};
                ipos32 legacy {GeometryHelper::GetHexPos(ipos32 {rx, ry})};
                glm::vec4 clip {view * glm::vec4 {world.x, world.y, world.z, 1.0f}};
                INFO("rx=" << rx << " ry=" << ry);
                // The matrix agrees with the reference projection (and so with legacy GetHexPos) pixel-for-pixel
                CHECK(is_float_equal(clip.x, ref.x));
                CHECK(is_float_equal(clip.y, ref.y));
                CHECK(is_float_equal(clip.z, ref.z));
                CHECK(is_float_equal(clip.x, numeric_cast<float32_t>(legacy.x)));
                CHECK(is_float_equal(clip.y, numeric_cast<float32_t>(legacy.y)));
            }
        }
    }

    SECTION("MakeMapCameraView folds in scroll (translate) then zoom (scale); depth unchanged")
    {
        fpos32 scroll {123.0f, -45.0f};
        float32_t zoom {1.5f};
        mat44 view {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, 0.0f, scroll, zoom)};
        vec3 world {GeometryHelper::GetHexWorldPos(ipos32 {7, 3}, ipos32 {})};
        vec3 ref {GeometryHelper::ProjectWorldToMap(world)};
        glm::vec4 clip {view * glm::vec4 {world.x, world.y, world.z, 1.0f}};
        // Matches MapView::MapPosToScreenPos: screen = (mapPixel - scroll) * zoom; depth is independent
        CHECK(is_float_equal(clip.x, (ref.x - scroll.x) * zoom));
        CHECK(is_float_equal(clip.y, (ref.y - scroll.y) * zoom));
        CHECK(is_float_equal(clip.z, ref.z));
    }

    SECTION("MakeMapAnchoredProj moves the local origin to the requested map anchor")
    {
        mat44 anchored {GeometryHelper::MakeMapAnchoredProj(mat44 {1.0f}, mat44 {1.0f}, fpos32 {12.0f, 34.0f}, 56.0f)};
        glm::vec4 origin {anchored * glm::vec4 {0.0f, 0.0f, 0.0f, 1.0f}};

        CHECK(is_float_equal(origin.x, 12.0f));
        CHECK(is_float_equal(origin.y, 34.0f));
        CHECK(is_float_equal(origin.z, 56.0f));
    }

    SECTION("MakeMapCameraView yaw leaves the vertical (up) axis projection invariant")
    {
        // Yaw rotates the world about the vertical, so a point on the up axis projects to the same screen point
        // and depth at any yaw (walls/models stay vertical on screen while the ground orbits beneath the camera)
        glm::vec4 up {0.0f, 100.0f, 0.0f, 1.0f};
        mat44 view0 {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, 0.0f, fpos32 {0.0f, 0.0f}, 1.0f)};
        glm::vec4 ref {view0 * up};

        for (float32_t yaw : {30.0f, 90.0f, 137.0f, 270.0f}) {
            mat44 view {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, yaw, fpos32 {0.0f, 0.0f}, 1.0f)};
            glm::vec4 p {view * up};
            INFO("yaw=" << yaw);
            CHECK(is_float_equal(p.x, ref.x));
            CHECK(is_float_equal(p.y, ref.y));
            CHECK(is_float_equal(p.z, ref.z));
        }
    }

    SECTION("MakeMapCameraView yaw 90 deg maps the +X ground axis onto the -Z ground axis")
    {
        // Orbiting 90 deg about the vertical sends the +X ground direction to -Z, so projecting +X at yaw 90
        // equals projecting -Z at yaw 0 — i.e. the camera really rotated around the scene
        mat44 view0 {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, 0.0f, fpos32 {0.0f, 0.0f}, 1.0f)};
        mat44 view90 {GeometryHelper::MakeMapCameraView(GameSettings::MAP_CAMERA_ANGLE, 90.0f, fpos32 {0.0f, 0.0f}, 1.0f)};
        glm::vec4 a {view90 * glm::vec4 {50.0f, 0.0f, 0.0f, 1.0f}};
        glm::vec4 b {view0 * glm::vec4 {0.0f, 0.0f, -50.0f, 1.0f}};
        CHECK(is_float_equal(a.x, b.x));
        CHECK(is_float_equal(a.y, b.y));
        CHECK(is_float_equal(a.z, b.z));
    }
}

TEST_CASE("GetHexMapDepth")
{
    float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
    float32_t cot_a {std::cos(angle_rad) / std::sin(angle_rad)};

    SECTION("Matches the absolute projection less the origin row near the map origin")
    {
        for (int32_t rx {0}; rx < 12; rx++) {
            for (int32_t ry {0}; ry < 12; ry++) {
                for (float32_t elevation : {-300.0f, 0.0f, 450.0f}) {
                    ipos32 offset {rx - 6, ry * 2 - 11};
                    int32_t origin_y {GeometryHelper::GetHexPos(ipos32 {3, 4}).y};
                    float32_t absolute {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(ipos32 {rx, ry}, offset, elevation)).z};
                    float32_t relative {GeometryHelper::GetHexMapDepth(ipos32 {rx, ry}, offset, elevation, origin_y)};

                    INFO("rx=" << rx << " ry=" << ry << " elevation=" << elevation);
                    CHECK(relative == Catch::Approx(absolute - numeric_cast<float32_t>(origin_y) * cot_a).margin(0.01));
                }
            }
        }
    }

    SECTION("Far out on a large map keeps the depths of the same view near the origin")
    {
        // The depth of a hex relative to its view's top row is the same anywhere on the map, so far views keep the
        // sub-unit layer bias that absolute depths of millions would round away; an even shift keeps hex columns aligned
        if constexpr (sizeof(mcoord_t) < sizeof(int32_t)) {
            SKIP("Map coordinates are 16-bit in this build");
        }
        else {
            ipos32 near_view {10, 10};
            ipos32 far_view {110000, 120000};
            int32_t near_origin {GeometryHelper::GetHexPos(near_view).y};
            int32_t far_origin {GeometryHelper::GetHexPos(far_view).y};

            for (int32_t dx {0}; dx < 30; dx++) {
                for (int32_t dy {0}; dy < 30; dy++) {
                    ipos32 offset {dx - 15, dy - 15};
                    float32_t elevation {numeric_cast<float32_t>(dx * 13 - dy * 7)};
                    float32_t near_depth {GeometryHelper::GetHexMapDepth(ipos32 {near_view.x + dx, near_view.y + dy}, offset, elevation, near_origin)};
                    float32_t far_depth {GeometryHelper::GetHexMapDepth(ipos32 {far_view.x + dx, far_view.y + dy}, offset, elevation, far_origin)};

                    INFO("dx=" << dx << " dy=" << dy);
                    CHECK(far_depth == near_depth);
                }
            }
        }
    }
}

TEST_CASE("GetHexScreenRow")
{
    SECTION("MatchesTheRowOfGetHexPos")
    {
        for (mpos hex : {mpos {0, 0}, mpos {1, 0}, mpos {113, 108}, mpos {115, 107}, mpos {566, 931}, mpos {572, 928}}) {
            CHECK(GeometryHelper::GetHexScreenRow(hex) * GameSettings::MAP_HEX_LINE_HEIGHT == GeometryHelper::GetHexPos(hex).y);
        }
    }

    SECTION("EqualRowMeansEqualGroundDepth")
    {
        // Hexes related by +2X/-1Y (square geometry: +1X/-1Y) share the screen row, so their ground view depth is equal — this is
        // the equivalence class the standing-sprite painter order has to keep together
        mpos base {113, 108};
        mpos shifted {GameSettings::HEXAGONAL_GEOMETRY ? mpos {115, 107} : mpos {114, 107}};

        CHECK(GeometryHelper::GetHexScreenRow(base) == GeometryHelper::GetHexScreenRow(shifted));

        float32_t base_depth {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(base, ipos32 {}, 0.0f)).z};
        float32_t shifted_depth {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(shifted, ipos32 {}, 0.0f)).z};

        CHECK(base_depth == shifted_depth);
    }

    SECTION("RowOrderFollowsGroundDepthOrder")
    {
        // The hex-row order does not: (hy-1, hx+4) is nearer than (hy, hx) yet sorts earlier by hex row
        mpos far_hex {113, 108};
        mpos near_hex {117, 107};

        REQUIRE(GeometryHelper::GetHexScreenRow(near_hex) > GeometryHelper::GetHexScreenRow(far_hex));
        CHECK(near_hex.y < far_hex.y);

        float32_t far_depth {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(far_hex, ipos32 {}, 0.0f)).z};
        float32_t near_depth {GeometryHelper::ProjectWorldToMap(GeometryHelper::GetHexWorldPos(near_hex, ipos32 {}, 0.0f)).z};

        CHECK(near_depth > far_depth);
    }
}

TEST_CASE("NormalizeHexOffset")
{
    constexpr msize MAP_SIZE {200, 200};
    constexpr mpos START_HEX {100, 100};

    // An offset of one whole hex step: normalization must move the logical hex by exactly that step
    auto offset_to_neighbour {[](mpos from_hex, mpos to_hex) -> ipos16 {
        ipos32 delta {GeometryHelper::GetHexPos(to_hex) - GeometryHelper::GetHexPos(from_hex)};
        return {numeric_cast<int16_t>(delta.x), numeric_cast<int16_t>(delta.y)};
    }};

    mpos neighbour_hex {START_HEX};
    REQUIRE(GeometryHelper::MoveHexByDir(neighbour_hex, mdir(hdir::East), MAP_SIZE));
    REQUIRE(neighbour_hex != START_HEX);

    SECTION("Crossing into a neighbour normalizes when every hex is movable")
    {
        mpos hex {START_HEX};
        ipos16 hex_offset {offset_to_neighbour(START_HEX, neighbour_hex)};

        REQUIRE(GeometryHelper::NormalizeHexOffset(hex, hex_offset, MAP_SIZE, [](mpos) { return true; }));
        CHECK(hex == neighbour_hex);
        CHECK(hex_offset == ipos16 {});
    }

    SECTION("A blocked target hex leaves the position untouched")
    {
        mpos hex {START_HEX};
        ipos16 hex_offset {offset_to_neighbour(START_HEX, neighbour_hex)};
        ipos16 original_offset {hex_offset};

        // This is the production defect: the rounding lands on a hex the critter could never walk
        // onto, and adopting it makes the server's move reconciliation fail for good
        auto reject_neighbour {[neighbour_hex](mpos check_hex) { return check_hex != neighbour_hex; }};

        CHECK_FALSE(GeometryHelper::NormalizeHexOffset(hex, hex_offset, MAP_SIZE, reject_neighbour));
        CHECK(hex == START_HEX);
        CHECK(hex_offset == original_offset);
    }

    SECTION("A sub-hex offset that stays inside the current hex ignores passability")
    {
        mpos hex {START_HEX};
        ipos16 hex_offset {1, 1};

        // The predicate is consulted only when the hex actually changes, so a critter already
        // standing on a blocked hex can still renormalize its own offset
        REQUIRE(GeometryHelper::NormalizeHexOffset(hex, hex_offset, MAP_SIZE, [](mpos) { return false; }));
        CHECK(hex == START_HEX);
        CHECK(hex_offset == ipos16 {1, 1});
    }

    SECTION("The predicate-free overload keeps normalizing regardless of passability")
    {
        mpos hex {START_HEX};
        ipos16 hex_offset {offset_to_neighbour(START_HEX, neighbour_hex)};

        REQUIRE(GeometryHelper::NormalizeHexOffset(hex, hex_offset, MAP_SIZE));
        CHECK(hex == neighbour_hex);
    }

    SECTION("Positions outside the map are refused before the predicate runs")
    {
        mpos hex {0, 0};
        ipos16 hex_offset {-32000, -32000};
        bool predicate_called {false};

        CHECK_FALSE(GeometryHelper::NormalizeHexOffset(hex, hex_offset, MAP_SIZE, [&predicate_called](mpos) {
            predicate_called = true;
            return true;
        }));
        CHECK_FALSE(predicate_called);
        CHECK(hex == mpos {0, 0});
    }
}

// Whoever is told the place has to name the same hex for it, wherever in its hex the critter stands
TEST_CASE("ClampHexOffset")
{
    constexpr msize map_size {200, 200};
    // Hexes are laid out differently in even and odd columns
    mpos hex {GENERATE(mpos {100, 100}, mpos {101, 100}, mpos {100, 101}, mpos {101, 101})};
    CAPTURE(hex);

    auto lies_in_hex {[&](ipos32 offset) {
        mpos drawn_hex {hex};
        ipos16 drawn_offset {numeric_cast<int16_t>(offset.x), numeric_cast<int16_t>(offset.y)};
        return GeometryHelper::NormalizeHexOffset(drawn_hex, drawn_offset, map_size) && drawn_hex == hex;
    }};

    int32_t moved_inside {};
    int32_t left_outside {};
    int32_t cut_too_deep {};

    for (int32_t y {-GameSettings::MAP_HEX_HEIGHT}; y <= GameSettings::MAP_HEX_HEIGHT; y++) {
        for (int32_t x {-GameSettings::MAP_HEX_WIDTH}; x <= GameSettings::MAP_HEX_WIDTH; x++) {
            ipos32 offset {x, y};
            ipos32 inner {ipos32(GeometryHelper::ClampHexOffset(hex, offset))};

            if (!lies_in_hex(inner)) {
                left_outside++;
            }
            if (lies_in_hex(offset)) {
                moved_inside += inner != offset ? 1 : 0;
            }
            // A place just outside is brought no further than its edge, a few pixels away
            else if (std::abs(x) <= GameSettings::MAP_HEX_WIDTH / 2 && std::abs(y) <= GameSettings::MAP_HEX_HEIGHT / 2 && std::abs(x - inner.x) + std::abs(y - inner.y) > GameSettings::MAP_HEX_WIDTH / 3) {
                cut_too_deep++;
            }
        }
    }

    CHECK(moved_inside == 0);
    CHECK(left_outside == 0);
    CHECK(cut_too_deep == 0);
    CHECK(GeometryHelper::ClampHexOffset(hex, ipos32 {}) == ipos16 {});
    CHECK(lies_in_hex(ipos32(GeometryHelper::ClampHexOffset(hex, ipos32 {1000000, -1000000}))));
}

TEST_CASE("FindNearestHexes")
{
    constexpr mpos A {10, 10};
    constexpr mpos B {10, 12};
    constexpr mpos C {10, 20};
    constexpr mpos D {10, 14};

    SECTION("Separate sets give the closest pair")
    {
        vector<mpos> from {A, B};
        vector<mpos> to {C, D};

        pair<mpos, mpos> nearest {GeometryHelper::FindNearestHexes(from, to)};

        CHECK(nearest.first == B);
        CHECK(nearest.second == D);
        CHECK(GeometryHelper::GetDistance(nearest.first, nearest.second) == 2);
    }

    SECTION("A shared hex gives a zero distance pair of that hex")
    {
        vector<mpos> from {A, B};
        vector<mpos> to {C, B};

        pair<mpos, mpos> nearest {GeometryHelper::FindNearestHexes(from, to)};

        CHECK(nearest.first == B);
        CHECK(nearest.second == B);
    }

    SECTION("Equal distances keep the first pair in traversal order")
    {
        vector<mpos> first {A, D};
        vector<mpos> middle {B};

        REQUIRE(GeometryHelper::GetDistance(first[0], middle[0]) == GeometryHelper::GetDistance(first[1], middle[0]));

        pair<mpos, mpos> from_first {GeometryHelper::FindNearestHexes(first, middle)};
        pair<mpos, mpos> to_first {GeometryHelper::FindNearestHexes(middle, first)};

        CHECK(from_first.first == A);
        CHECK(from_first.second == B);
        CHECK(to_first.first == B);
        CHECK(to_first.second == A);
    }

    SECTION("Empty sets are refused")
    {
        vector<mpos> empty {};
        vector<mpos> filled {A};

        CHECK_THROWS(GeometryHelper::FindNearestHexes(empty, filled));
        CHECK_THROWS(GeometryHelper::FindNearestHexes(filled, empty));
    }
}

TEST_CASE("GetBodyContactHex")
{
    constexpr msize MAP_SIZE {64, 64};
    constexpr mpos CENTER {30, 30};

    auto step_to {[&](mpos hex, hdir dir, int32_t count) -> mpos {
        for (int32_t i {0}; i < count; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), MAP_SIZE));
        }

        return hex;
    }};

    SECTION("A zero radius body touches only through its center")
    {
        mpos target {step_to(CENTER, hdir::East, 3)};

        CHECK(GeometryHelper::GetBodyContactHex(CENTER, 0, target) == CENTER);
    }

    SECTION("The contact hex lies on the body edge toward the target")
    {
        mpos target {step_to(CENTER, hdir::East, 5)};
        REQUIRE(GeometryHelper::GetDistance(CENTER, target) == 5);

        mpos contact {GeometryHelper::GetBodyContactHex(CENTER, 2, target)};

        CHECK(GeometryHelper::GetDistance(CENTER, contact) == 2);
        CHECK(GeometryHelper::GetDistance(contact, target) == 3);
    }

    SECTION("A target inside the body is its own contact hex")
    {
        mpos target {step_to(CENTER, hdir::SouthEast, 1)};

        CHECK(GeometryHelper::GetBodyContactHex(CENTER, 2, target) == target);
        CHECK(GeometryHelper::GetBodyContactHex(CENTER, 2, CENTER) == CENTER);
    }

    SECTION("A negative radius behaves like a zero radius")
    {
        mpos target {step_to(CENTER, hdir::East, 3)};

        CHECK(GeometryHelper::GetBodyContactHex(CENTER, -1, target) == CENTER);
    }

    SECTION("The walk stays inside a small map for every pair of its hexes")
    {
        constexpr msize SMALL_MAP {20, 10};

        for (int32_t radius {0}; radius <= 3; radius++) {
            for (int32_t cy {0}; cy < SMALL_MAP.height; cy++) {
                for (int32_t cx {0}; cx < SMALL_MAP.width; cx++) {
                    mpos center {numeric_cast<mcoord_t>(cx), numeric_cast<mcoord_t>(cy)};

                    for (int32_t ty {0}; ty < SMALL_MAP.height; ty++) {
                        for (int32_t tx {0}; tx < SMALL_MAP.width; tx++) {
                            mpos target {numeric_cast<mcoord_t>(tx), numeric_cast<mcoord_t>(ty)};
                            int32_t dist {GeometryHelper::GetDistance(center, target)};
                            mpos contact {GeometryHelper::GetBodyContactHex(center, radius, target)};

                            REQUIRE(SMALL_MAP.is_valid_pos(contact));
                            REQUIRE(contact.x >= std::min(center.x, target.x));
                            REQUIRE(contact.x <= std::max(center.x, target.x));
                            REQUIRE(contact.y >= std::min(center.y, target.y));
                            REQUIRE(contact.y <= std::max(center.y, target.y));
                            REQUIRE(GeometryHelper::GetDistance(center, contact) == std::min(radius, dist));
                            REQUIRE(GeometryHelper::GetDistance(contact, target) == std::max(0, dist - radius));
                        }
                    }
                }
            }
        }
    }

    SECTION("A target straight along an edge row keeps the contact on that row")
    {
        constexpr msize SMALL_MAP {20, 10};

        // Bottom row, even column: the sector tie must not step off the map
        CHECK(GeometryHelper::GetBodyContactHex(mpos {0, 9}, 1, mpos {2, 9}) == mpos {1, 9});
        CHECK(GeometryHelper::GetBodyContactHex(mpos {2, 9}, 1, mpos {0, 9}) == mpos {1, 9});

        // Top row and the last column
        CHECK(GeometryHelper::GetBodyContactHex(mpos {0, 0}, 1, mpos {2, 0}) == mpos {1, 0});
        CHECK(GeometryHelper::GetBodyContactHex(mpos {19, 9}, 1, mpos {17, 9}) == mpos {18, 9});
        CHECK(SMALL_MAP.is_valid_pos(GeometryHelper::GetBodyContactHex(mpos {19, 0}, 2, mpos {15, 0})));
    }

    SECTION("Every target in a neighbourhood is approached by exactly the body radius")
    {
        // Centers of both column parities, because the hex grid is staggered
        for (mpos center : {CENTER, mpos {31, 31}}) {
            for (int32_t radius {0}; radius <= 3; radius++) {
                for (int32_t dy {-12}; dy <= 12; dy++) {
                    for (int32_t dx {-12}; dx <= 12; dx++) {
                        mpos target {numeric_cast<mcoord_t>(center.x + dx), numeric_cast<mcoord_t>(center.y + dy)};
                        int32_t dist {GeometryHelper::GetDistance(center, target)};

                        mpos contact {GeometryHelper::GetBodyContactHex(center, radius, target)};

                        CHECK(GeometryHelper::GetDistance(center, contact) == std::min(radius, dist));
                        CHECK(GeometryHelper::GetDistance(contact, target) == std::max(0, dist - radius));
                    }
                }
            }
        }
    }
}

FO_END_NAMESPACE
