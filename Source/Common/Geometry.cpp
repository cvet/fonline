// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Geometry.h"

FO_BEGIN_NAMESPACE

mdir::mdir(int32_t angle) noexcept
{
    int32_t mod {angle % 360};
    _value = static_cast<int16_t>(mod < 0 ? mod + 360 : mod);
}

mdir::mdir(hdir dir) noexcept
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        _value = static_cast<int16_t>(dir.value() * 60 + 30);
    }
    else {
        _value = static_cast<int16_t>(dir.value() * 45 + 45);
    }

    int32_t mod {_value % 360};
    _value = static_cast<int16_t>(mod < 0 ? mod + 360 : mod);
}

auto mdir::hex() const noexcept -> hdir
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        return hdir(_value / 60);
    }
    else {
        constexpr int32_t step {360 / GameSettings::MAP_DIR_COUNT};
        constexpr int32_t half_step {step / 2};
        int32_t shifted_angle {_value + 360 - half_step};
        return hdir(shifted_angle / step);
    }
}

auto mdir::incHex() const noexcept -> mdir
{
    constexpr int32_t step {360 / GameSettings::MAP_DIR_COUNT};
    return mdir(static_cast<int16_t>(_value + step));
}

auto mdir::decHex() const noexcept -> mdir
{
    constexpr int32_t step {360 / GameSettings::MAP_DIR_COUNT};
    return mdir(static_cast<int16_t>(_value - step));
}

auto mdir::rotateHex(int32_t steps) const noexcept -> mdir
{
    constexpr int32_t step {360 / GameSettings::MAP_DIR_COUNT};
    return mdir(static_cast<int16_t>(_value + steps * step));
}

auto mdir::reverse() const noexcept -> mdir
{
    return mdir(static_cast<int16_t>(_value + 180));
}

auto GeometryHelper::GetDistance(int32_t x1, int32_t y1, int32_t x2, int32_t y2) -> int32_t
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        int32_t dx {x1 > x2 ? x1 - x2 : x2 - x1};

        if ((x1 % 2) == 0) {
            if (y2 <= y1) {
                int32_t rx {y1 - y2 - dx / 2};

                return dx + (rx > 0 ? rx : 0);
            }

            int32_t rx {y2 - y1 - (dx + 1) / 2};

            return dx + (rx > 0 ? rx : 0);
        }

        if (y2 >= y1) {
            int32_t rx {y2 - y1 - dx / 2};

            return dx + (rx > 0 ? rx : 0);
        }

        int32_t rx {y1 - y2 - (dx + 1) / 2};

        return dx + (rx > 0 ? rx : 0);
    }
    else {
        int32_t dx {std::abs(x2 - x1)};
        int32_t dy {std::abs(y2 - y1)};

        return std::max(dx, dy);
    }
}

auto GeometryHelper::GetDistance(mpos hex1, mpos hex2) -> int32_t
{
    return GetDistance(hex1.x, hex1.y, hex2.x, hex2.y);
}

auto GeometryHelper::GetDistance(ipos32 hex1, ipos32 hex2) -> int32_t
{
    return GetDistance(hex1.x, hex1.y, hex2.x, hex2.y);
}

auto GeometryHelper::GetDistanceToHexes(mpos hex, const_span<mpos> hexes) -> int32_t
{
    FO_VERIFY_AND_THROW(!hexes.empty(), "Distance target hex set is empty", hex);

    int32_t min_dist {GetDistance(hex, hexes.front())};

    for (mpos target_hex : hexes.subspan(1)) {
        min_dist = std::min(min_dist, GetDistance(hex, target_hex));
    }

    return min_dist;
}

auto GeometryHelper::FindNearestHexes(const_span<mpos> from, const_span<mpos> to) -> pair<mpos, mpos>
{
    FO_VERIFY_AND_THROW(!from.empty() && !to.empty(), "Nearest hex sets must not be empty", from.size(), to.size());

    pair<mpos, mpos> nearest {from.front(), to.front()};
    int32_t min_dist {GetDistance(nearest.first, nearest.second)};

    for (mpos from_hex : from) {
        for (mpos to_hex : to) {
            int32_t dist {GetDistance(from_hex, to_hex)};

            if (dist < min_dist) {
                min_dist = dist;
                nearest = {from_hex, to_hex};
            }
        }
    }

    return nearest;
}

auto GeometryHelper::GetBodyContactHex(mpos center, int32_t radius, mpos target) -> mpos
{
    // Every step shortens the distance by one and stays in the raw box of the current hex and the target, so the walk never leaves the map
    int32_t steps {std::max(0, std::min(radius, GetDistance(center, target)))};
    ipos32 raw_hex {center.x, center.y};

    for (int32_t i {0}; i < steps; i++) {
        int32_t dist {GetDistance(raw_hex.x, raw_hex.y, target.x, target.y)};
        int32_t min_x {std::min(raw_hex.x, numeric_cast<int32_t>(target.x))};
        int32_t max_x {std::max(raw_hex.x, numeric_cast<int32_t>(target.x))};
        int32_t min_y {std::min(raw_hex.y, numeric_cast<int32_t>(target.y))};
        int32_t max_y {std::max(raw_hex.y, numeric_cast<int32_t>(target.y))};

        // The sector direction goes first, then the other directions in index order
        hdir preferred_dir {GetHexDir(raw_hex.x, raw_hex.y, target.x, target.y)};
        bool moved {false};

        for (int32_t dir_index {-1}; dir_index < GameSettings::MAP_DIR_COUNT && !moved; dir_index++) {
            hdir dir {dir_index < 0 ? preferred_dir : hdir(dir_index)};
            ipos32 next_hex {raw_hex};
            MoveHexByDirUnsafe(next_hex, mdir(dir));

            if (next_hex.x >= min_x && next_hex.x <= max_x && next_hex.y >= min_y && next_hex.y <= max_y && GetDistance(next_hex.x, next_hex.y, target.x, target.y) == dist - 1) {
                raw_hex = next_hex;
                moved = true;
            }
        }

        FO_VERIFY_AND_THROW(moved, "Body contact walk has no step toward the target", center, target);
    }

    return mpos {numeric_cast<mcoord_t>(raw_hex.x), numeric_cast<mcoord_t>(raw_hex.y)};
}

auto GeometryHelper::GetHexDir(int32_t x1, int32_t y1, int32_t x2, int32_t y2) -> hdir
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        float32_t hx {numeric_cast<float32_t>(x1)};
        float32_t hy {numeric_cast<float32_t>(y1)};
        float32_t tx {numeric_cast<float32_t>(x2)};
        float32_t ty {numeric_cast<float32_t>(y2)};
        float32_t nx {3 * (tx - hx)};
        float32_t ny {(ty - hy) * SQRT3_X2_FLOAT - (numeric_cast<float32_t>(std::abs(x2 % 2)) - numeric_cast<float32_t>(std::abs(x1 % 2))) * SQRT3_FLOAT};
        float32_t dir {180.0f + RAD_TO_DEG_FLOAT * std::atan2(ny, nx)};

        if (dir >= 60.0f && dir < 120.0f) {
            return hdir::NorthWest;
        }
        if (dir >= 120.0f && dir < 180.0f) {
            return hdir::West;
        }
        if (dir >= 180.0f && dir < 240.0f) {
            return hdir::SouthWest;
        }
        if (dir >= 240.0f && dir < 300.0f) {
            return hdir::SouthEast;
        }
        if (dir >= 300.0f) {
            return hdir::East;
        }

        return hdir::NorthEast;
    }
#if FO_GEOMETRY == 2
    else {
        const auto dir {180.0f + RAD_TO_DEG_FLOAT * std::atan2(numeric_cast<float32_t>(x2 - x1), numeric_cast<float32_t>(y2 - y1))};

        if (dir >= 22.5f && dir < 67.5f) {
            return hdir::North;
        }
        if (dir >= 67.5f && dir < 112.5f) {
            return hdir::NorthEast;
        }
        if (dir >= 112.5f && dir < 157.5f) {
            return hdir::East;
        }
        if (dir >= 157.5f && dir < 202.5f) {
            return hdir::SouthEast;
        }
        if (dir >= 202.5f && dir < 247.5f) {
            return hdir::South;
        }
        if (dir >= 247.5f && dir < 292.5f) {
            return hdir::SouthWest;
        }
        if (dir >= 292.5f && dir < 337.5f) {
            return hdir::West;
        }

        return hdir::NorthWest;
    }
#endif
}

auto GeometryHelper::GetHexDir(int32_t x1, int32_t y1, int32_t x2, int32_t y2, float32_t offset) -> hdir
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        float32_t hx {numeric_cast<float32_t>(x1)};
        float32_t hy {numeric_cast<float32_t>(y1)};
        float32_t tx {numeric_cast<float32_t>(x2)};
        float32_t ty {numeric_cast<float32_t>(y2)};
        float32_t nx {3 * (tx - hx)};
        float32_t ny {(ty - hy) * SQRT3_X2_FLOAT - (numeric_cast<float32_t>(std::abs(x2 % 2)) - numeric_cast<float32_t>(std::abs(x1 % 2))) * SQRT3_FLOAT};
        float32_t dir {180.0f + RAD_TO_DEG_FLOAT * std::atan2(ny, nx) + offset};

        if (dir < 0.0f) {
            dir = 360.0f - std::fmod(-dir, 360.0f);
        }
        else if (dir >= 360.0f) {
            dir = std::fmod(dir, 360.0f);
        }

        if (dir >= 60.0f && dir < 120.0f) {
            return hdir::NorthWest;
        }
        if (dir >= 120.0f && dir < 180.0f) {
            return hdir::West;
        }
        if (dir >= 180.0f && dir < 240.0f) {
            return hdir::SouthWest;
        }
        if (dir >= 240.0f && dir < 300.0f) {
            return hdir::SouthEast;
        }
        if (dir >= 300.0f) {
            return hdir::East;
        }

        return hdir::NorthEast;
    }
#if FO_GEOMETRY == 2
    else {
        auto dir {180.0f + RAD_TO_DEG_FLOAT * std::atan2(numeric_cast<float32_t>(x2 - x1), numeric_cast<float32_t>(y2 - y1)) + offset};

        if (dir < 0.0f) {
            dir = 360.0f - std::fmod(-dir, 360.0f);
        }
        else if (dir >= 360.0f) {
            dir = std::fmod(dir, 360.0f);
        }

        if (dir >= 22.5f && dir < 67.5f) {
            return hdir::North;
        }
        if (dir >= 67.5f && dir < 112.5f) {
            return hdir::NorthEast;
        }
        if (dir >= 112.5f && dir < 157.5f) {
            return hdir::East;
        }
        if (dir >= 157.5f && dir < 202.5f) {
            return hdir::SouthEast;
        }
        if (dir >= 202.5f && dir < 247.5f) {
            return hdir::South;
        }
        if (dir >= 247.5f && dir < 292.5f) {
            return hdir::SouthWest;
        }
        if (dir >= 292.5f && dir < 337.5f) {
            return hdir::West;
        }

        return hdir::NorthWest;
    }
#endif
}

auto GeometryHelper::GetHexDir(mpos from_hex, mpos to_hex) -> hdir
{
    return GetHexDir(from_hex.x, from_hex.y, to_hex.x, to_hex.y);
}

auto GeometryHelper::GetHexDir(mpos from_hex, mpos to_hex, float32_t offset) -> hdir
{
    return GetHexDir(from_hex.x, from_hex.y, to_hex.x, to_hex.y, offset);
}

auto GeometryHelper::GetDirAngle(int32_t x1, int32_t y1, int32_t x2, int32_t y2) -> float32_t
{
    float32_t hx {numeric_cast<float32_t>(x1)};
    float32_t hy {numeric_cast<float32_t>(y1)};
    float32_t tx {numeric_cast<float32_t>(x2)};
    float32_t ty {numeric_cast<float32_t>(y2)};

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        float32_t nx {3 * (tx - hx)};
        float32_t ny {(ty - hy) * SQRT3_X2_FLOAT - (numeric_cast<float32_t>(std::abs(x2 % 2)) - numeric_cast<float32_t>(std::abs(x1 % 2))) * SQRT3_FLOAT};

        float32_t r = 180.0f + RAD_TO_DEG_FLOAT * std::atan2(ny, nx);
        FO_VERIFY_AND_THROW(r >= 0.0f, "Hex direction angle calculation produced a negative raw angle", x1, y1, x2, y2, r);
        FO_VERIFY_AND_THROW(r <= 360.0f, "Hex direction angle calculation produced a value above 360 degrees before normalization", x1, y1, x2, y2, r);

        r = -r + 60.0f;

        if (r < 0.0f) {
            r += 360.0f;
        }
        if (r >= 360.0f) {
            r -= 360.0f;
        }

        FO_VERIFY_AND_THROW(r >= 0.0f, "Normalized hex direction angle calculation produced a negative value", x1, y1, x2, y2, r);
        FO_VERIFY_AND_THROW(r < 360.0f, "Computed hex direction angle is outside the normalized degree range", x1, y1, x2, y2, r);

        return r;
    }
    else {
        if (x1 == x2 && y1 == y2) {
            return 240.0f;
        }

        float32_t dx = tx - hx;
        float32_t dy = ty - hy;
        float32_t width = numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH);
        float32_t line_height = numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT);
        float32_t map_x = (dy - dx) * width * 0.5f;
        float32_t map_y = (dy + dx) * line_height * GetYProj();
        float32_t r = 90.0f + RAD_TO_DEG_FLOAT * std::atan2(map_y, map_x);

        if (r < 0.0f) {
            r += 360.0f;
        }
        if (r >= 360.0f) {
            r -= 360.0f;
        }

        FO_VERIFY_AND_THROW(r >= 0.0f, "Normalized direction angle calculation produced a negative value", x1, y1, x2, y2, r);
        FO_VERIFY_AND_THROW(r < 360.0f, "Computed direction angle is outside the normalized degree range", x1, y1, x2, y2, r);

        return r;
    }
}

auto GeometryHelper::GetDirAngle(mpos from_hex, mpos to_hex) -> float32_t
{
    return GetDirAngle(from_hex.x, from_hex.y, to_hex.x, to_hex.y);
}

auto GeometryHelper::GetDirAngleDiff(float32_t a1, float32_t a2) -> float32_t
{
    float32_t r {180.0f - std::abs(std::abs(a1 - a2) - 180.0f)};
    FO_VERIFY_AND_THROW(r >= 0.0f, "Unsigned direction angle difference calculation produced a negative value", a1, a2, r);
    FO_VERIFY_AND_THROW(r <= 180.0f, "Unsigned direction angle difference exceeded 180 degrees", a1, a2, r);

    return r;
}

auto GeometryHelper::GetDirAngleDiffSided(float32_t a1, float32_t a2) -> float32_t
{
    float32_t a1_r {a1 * DEG_TO_RAD_FLOAT};
    float32_t a2_r {a2 * DEG_TO_RAD_FLOAT};
    float32_t r {std::atan2(std::sin(a2_r - a1_r), std::cos(a2_r - a1_r)) * RAD_TO_DEG_FLOAT};
    FO_VERIFY_AND_THROW(r >= -180.0f, "Signed direction angle difference is below -180 degrees", a1, a2, r);
    FO_VERIFY_AND_THROW(r <= 180.0f, "Signed direction angle difference exceeded 180 degrees", a1, a2, r);

    return r;
}

auto GeometryHelper::CheckDist(mpos hex1, mpos hex2, int32_t dist) -> bool
{
    return GetDistance(hex1.x, hex1.y, hex2.x, hex2.y) <= dist;
}

auto GeometryHelper::HexesInRadius(int32_t radius) noexcept -> int32_t
{
    int32_t count {radius % 2 != 0 ? radius * (radius / 2 + 1) : radius * radius / 2 + radius / 2};
    return 1 + GameSettings::MAP_DIR_COUNT * count;
}

auto GeometryHelper::MoveHexByDir(mpos& hex, mdir dir, msize map_size) -> bool
{
    ipos32 raw_pos {ipos32 {hex.x, hex.y}};
    MoveHexByDirUnsafe(raw_pos, dir);

    if (map_size.is_valid_pos(raw_pos)) {
        hex = map_size.from_raw_pos(raw_pos);
        return true;
    }

    return false;
}

void GeometryHelper::MoveHexByDirUnsafe(ipos32& hex, mdir dir) noexcept
{
    hdir hex_dir {dir.hex()};

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        if (hex_dir == hdir::NorthEast) {
            hex.x--;

            if ((hex.x % 2) == 0) {
                hex.y--;
            }
        }
        else if (hex_dir == hdir::East) {
            hex.x--;

            if ((hex.x % 2) != 0) {
                hex.y++;
            }
        }
        else if (hex_dir == hdir::SouthEast) {
            hex.y++;
        }
        else if (hex_dir == hdir::SouthWest) {
            hex.x++;

            if ((hex.x % 2) != 0) {
                hex.y++;
            }
        }
        else if (hex_dir == hdir::West) {
            hex.x++;

            if ((hex.x % 2) == 0) {
                hex.y--;
            }
        }
        else if (hex_dir == hdir::NorthWest) {
            hex.y--;
        }
    }
#if FO_GEOMETRY == 2
    else {
        if (hex_dir == hdir::NorthEast) {
            hex.x--;
        }
        else if (hex_dir == hdir::East) {
            hex.x--;
            hex.y++;
        }
        else if (hex_dir == hdir::SouthEast) {
            hex.y++;
        }
        else if (hex_dir == hdir::South) {
            hex.x++;
            hex.y++;
        }
        else if (hex_dir == hdir::SouthWest) {
            hex.x++;
        }
        else if (hex_dir == hdir::West) {
            hex.x++;
            hex.y--;
        }
        else if (hex_dir == hdir::NorthWest) {
            hex.y--;
        }
        else if (hex_dir == hdir::North) {
            hex.x--;
            hex.y--;
        }
    }
#endif
}

auto GeometryHelper::MoveHexAroundAway(mpos& hex, int32_t index, msize map_size) -> bool
{
    ipos32 raw_hex {hex.x, hex.y};
    MoveHexAroundAwayUnsafe(raw_hex, index);

    if (map_size.is_valid_pos(raw_hex)) {
        hex = map_size.from_raw_pos(raw_hex);
        return true;
    }
    else {
        return false;
    }
}

void GeometryHelper::MoveHexAroundAwayUnsafe(ipos32& hex, int32_t index)
{
    if (index <= 0) {
        return;
    }

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        // Hex grid: ring R has 6R cells; HexesInRadius(R) = 1 + 3R(R+1).
        // R = smallest integer with 3R(R+1) >= index
        float64_t fi {static_cast<float64_t>(index)};
        int32_t round {static_cast<int32_t>(std::ceil((std::sqrt(12.0 * fi + 9.0) - 3.0) / 6.0 - 1e-9))};

        if (round < 1) {
            round = 1;
        }

        while (round > 1 && 3 * (round - 1) * round >= index) {
            round--;
        }
        while (3 * round * (round + 1) < index) {
            round++;
        }

        int32_t r {index - (1 + 3 * (round - 1) * round)}; // [0, 6*round - 1]

        // Six sides of length `round` walked SE, SW, W, NW, NE, E in doubled-axial deltas; the ranges
        // below overlap at the corners by design, where both side formulas agree
        int32_t dax {};
        int32_t day {};

        if (r <= round) {
            dax = round + r;
            day = -round + r;
        }
        else if (r <= 2 * round) {
            dax = 3 * round - r;
            day = r - round;
        }
        else if (r <= 3 * round) {
            dax = 5 * round - 2 * r;
            day = round;
        }
        else if (r <= 4 * round) {
            dax = 2 * round - r;
            day = 4 * round - r;
        }
        else if (r <= 5 * round) {
            dax = r - 6 * round;
            day = 4 * round - r;
        }
        else {
            dax = 2 * r - 11 * round;
            day = -round;
        }

        // Hex directions always give an even (day - dax), so dx stays integer; dy then follows hex.x
        // parity through the same row-shift rule as GetHexPos
        int32_t dx {(day - dax) / 2};
        int32_t cx_parity {hex.x & 1};
        int32_t shift {dx + cx_parity};
        int32_t adj {(shift < 0 ? shift - 1 : shift) / 2}; // floor(shift / 2)
        int32_t dy {day - adj};

        hex = ipos32 {hex.x + dx, hex.y + dy};
    }
    else {
        // Square grid: ring R has 8R cells; HexesInRadius(R) = 1 + 4R(R+1).
        // R = smallest integer with 4R(R+1) >= index
        float64_t fi {static_cast<float64_t>(index)};
        int32_t round {static_cast<int32_t>(std::ceil((std::sqrt(1.0 + fi) - 1.0) / 2.0 - 1e-9))};

        if (round < 1) {
            round = 1;
        }

        while (round > 1 && 4 * (round - 1) * round >= index) {
            round--;
        }
        while (4 * round * (round + 1) < index) {
            round++;
        }

        int32_t r {index - (1 + 4 * (round - 1) * round)}; // [0, 8*round - 1]

        // 4 sides of length 2R, walked SE, SW, NW, NE (raw-coord directions).
        // Square geometry has no parity quirk: raw coords ARE the lattice
        int32_t drx {};
        int32_t dry {};

        if (r <= 2 * round) {
            drx = -round;
            dry = -round + r;
        }
        else if (r <= 4 * round) {
            drx = r - 3 * round;
            dry = round;
        }
        else if (r <= 6 * round) {
            drx = round;
            dry = 5 * round - r;
        }
        else {
            drx = 7 * round - r;
            dry = -round;
        }

        hex = ipos32 {hex.x + drx, hex.y + dry};
    }
}

auto GeometryHelper::GetYProj() -> float32_t
{
    return 1.0f / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT);
}

auto GeometryHelper::GetLineDirAngle(int32_t x1, int32_t y1, int32_t x2, int32_t y2) -> float32_t
{
    // The difference is taken in integers first, so far map positions keep the angle of a short vector
    float32_t dx {numeric_cast<float32_t>(checked_sub(x2, x1))};
    float32_t dy {numeric_cast<float32_t>(checked_sub(y2, y1)) * GetYProj()};

    float32_t angle {90.0f + RAD_TO_DEG_FLOAT * std::atan2(dy, dx)};

    if (angle < 0.0f) {
        angle += 360.0f;
    }
    if (angle >= 360.0f) {
        angle -= 360.0f;
    }

    FO_VERIFY_AND_THROW(angle >= 0.0f, "Angle is negative");
    FO_VERIFY_AND_THROW(angle < 360.0f, "Computed direction angle is outside the normalized degree range", angle, x1, y1, x2, y2);

    return angle;
}

auto GeometryHelper::GetHexPos(mpos hex) -> ipos32
{
    return GetHexPos(ipos32(hex));
}

// Pixel positions of every admitted map cell leave half of the int32 range for offsets added on top
static_assert(int64_t {GameSettings::MAX_MAP_SIZE} * std::max(GameSettings::MAP_HEX_WIDTH, GameSettings::MAP_HEX_HEIGHT * 2) * 2 <= std::numeric_limits<int32_t>::max(), "FO_MAP_MAX_SIZE exceeds the int32 pixel range for this hex size");

auto GeometryHelper::GetHexPos(ipos32 raw_hex) -> ipos32
{
    constexpr int32_t w {GameSettings::MAP_HEX_WIDTH};
    constexpr int32_t h {GameSettings::MAP_HEX_LINE_HEIGHT};

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        int32_t hx {(raw_hex.x < 0 ? raw_hex.x - 1 : raw_hex.x) / 2};
        int32_t x {raw_hex.y * (w / 2) - raw_hex.x * w + w / 2 * hx};
        int32_t y {raw_hex.y * h + h * hx};

        return {x, y};
    }
    else {
        int32_t x {(raw_hex.y - raw_hex.x) * w / 2};
        int32_t y {(raw_hex.y + raw_hex.x) * h};

        return {x, y};
    }
}

auto GeometryHelper::GetHexScreenRow(mpos hex) noexcept -> int32_t
{
    // Row index of GetHexPos().y in MAP_HEX_LINE_HEIGHT units: hexes sharing it project to the same
    // screen row and therefore the same ground view depth (+2X/-1Y walks along one such row)
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        return hex.y + hex.x / 2;
    }
    else {
        return hex.y + hex.x;
    }
}

auto GeometryHelper::GetHexWorldPos(mpos hex, ipos32 hex_offset, float32_t elevation) -> vec3
{
    return GetHexWorldPos(ipos32(hex), hex_offset, elevation);
}

auto GeometryHelper::GetHexWorldPos(ipos32 raw_hex, ipos32 hex_offset, float32_t elevation) -> vec3
{
    // Anchoring the ground point at z = legacy_y / sin(angle) is what makes ProjectWorldToMap reproduce
    // the legacy GetHexPos position at elevation 0
    ipos32 hex_pos {GetHexPos(raw_hex)};
    float32_t sin_a {std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    // Hex offsets are authored in legacy map-screen pixels. Treat them as movement along the ground plane:
    // +X stays +X, while +screenY is the camera-foreshortened projection of +worldZ
    vec3 world_pos {numeric_cast<float32_t>(hex_pos.x), elevation, numeric_cast<float32_t>(hex_pos.y) / sin_a};
    world_pos.x += numeric_cast<float32_t>(hex_offset.x);
    world_pos.z += numeric_cast<float32_t>(hex_offset.y) / sin_a;
    return world_pos;
}

auto GeometryHelper::ProjectWorldToMap(vec3 world_pos) -> vec3
{
    // Reference projection without scroll or zoom, returning map pixels in .x/.y and view depth in .z
    // (larger == nearer)
    float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
    float32_t sin_a {std::sin(angle_rad)};
    float32_t cos_a {std::cos(angle_rad)};

    float32_t screen_x {world_pos.x};
    float32_t screen_y {sin_a * world_pos.z - cos_a * world_pos.y};
    float32_t depth {cos_a * world_pos.z + sin_a * world_pos.y};

    return vec3 {screen_x, screen_y, depth};
}

// The view depth of ProjectWorldToMap(GetHexWorldPos(...)) less that of map pixel row origin_y at elevation zero; the row
// difference is taken in integers, so the depth stays exact however far out on the map the hex lies
auto GeometryHelper::GetHexMapDepth(ipos32 raw_hex, ipos32 hex_offset, float32_t elevation, int32_t origin_y) -> float32_t
{
    ipos32 hex_pos {GetHexPos(raw_hex)};
    float64_t rows {numeric_cast<float64_t>(checked_sub(checked_add(hex_pos.y, hex_offset.y), origin_y))};
    float64_t angle_rad {numeric_cast<float64_t>(GameSettings::MAP_CAMERA_ANGLE) * DEG_TO_RAD_FLOAT64};
    float64_t sin_a {std::sin(angle_rad)};
    float64_t cos_a {std::cos(angle_rad)};

    return numeric_cast<float32_t>(rows * cos_a / sin_a + sin_a * numeric_cast<float64_t>(elevation));
}

auto GeometryHelper::ProjectMapYToGroundDepth(float32_t map_y, float32_t elevation) -> float32_t
{
    float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
    float32_t sin_a {std::sin(angle_rad)};
    float32_t cos_a {std::cos(angle_rad)};

    // Inverse of ProjectWorldToMap on a ground plane, where screen_y = sin(a) * world_z - cos(a) *
    // elevation and depth = cos(a) * world_z + sin(a) * elevation
    return map_y * cos_a / sin_a + elevation / sin_a;
}

auto GeometryHelper::ProjectMapYToVerticalDepth(float32_t map_y, float32_t anchor_map_y, float32_t anchor_depth) -> float32_t
{
    float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
    float32_t sin_a {std::sin(angle_rad)};
    float32_t cos_a {std::cos(angle_rad)};

    // Inverse of ProjectWorldToMap on a vertical plane at the anchor's ground Z, where a height delta
    // moves screen_y by -cos(a) and depth by sin(a)
    return anchor_depth - (map_y - anchor_map_y) * sin_a / cos_a;
}

auto GeometryHelper::MakeMapCameraView(float32_t camera_angle_deg, float32_t yaw_deg, fpos32 scroll_offset, float32_t zoom) -> mat44
{
    // The GPU form of ProjectWorldToMap with scroll, zoom, and yaw folded in; yaw == 0 reproduces the fixed
    // isometric view
    float32_t angle_rad {camera_angle_deg * DEG_TO_RAD_FLOAT};
    float32_t sin_a {std::sin(angle_rad)};
    float32_t cos_a {std::cos(angle_rad)};

    // Rigid tilt about X (map Y is down): screen_y = sin*z - cos*y, depth = cos*z + sin*y; screen_x = x
    mat44 tilt {1.0f};
    tilt[1][1] = -cos_a;
    tilt[2][1] = sin_a;
    tilt[1][2] = sin_a;
    tilt[2][2] = cos_a;

    // Yaw about the world up axis (Y), applied before the tilt so the ground orbits under the fixed-elevation
    // camera. The vertical axis is invariant under yaw, so walls/models stay vertical on screen
    mat44 yaw_mat {glm::rotate(mat44 {1.0f}, yaw_deg * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f})};

    mat44 scroll_zoom {glm::scale(mat44 {1.0f}, vec3 {zoom, zoom, 1.0f}) * //
        glm::translate(mat44 {1.0f}, vec3 {-scroll_offset.x, -scroll_offset.y, 0.0f})};

    return scroll_zoom * tilt * yaw_mat;
}

auto GeometryHelper::MakeMapAnchoredProj(const mat44& base_proj, const mat44& map_ortho, fpos32 anchor_pos, float32_t anchor_depth) -> mat44
{
    // Shift `base_proj` in clip space so its local origin lands at the map-space anchor encoded by
    // `map_ortho`. This keeps direct-draw models and in-scene particle systems on the same root/depth formula
    glm::vec4 origin_clip {base_proj * glm::vec4 {0.0f, 0.0f, 0.0f, 1.0f}};
    glm::vec4 anchor_clip {map_ortho * glm::vec4 {anchor_pos.x, anchor_pos.y, anchor_depth, 1.0f}};
    vec3 clip_offset {vec3 {anchor_clip.x / anchor_clip.w - origin_clip.x / origin_clip.w, //
        anchor_clip.y / anchor_clip.w - origin_clip.y / origin_clip.w, //
        anchor_clip.z / anchor_clip.w - origin_clip.z / origin_clip.w}};

    return glm::translate(mat44 {1.0f}, clip_offset) * base_proj;
}

auto GeometryHelper::GetHexAxialCoord(mpos hex) -> ipos32
{
    return GetHexAxialCoord(ipos32(hex));
}

auto GeometryHelper::GetHexAxialCoord(ipos32 raw_hex) -> ipos32
{
    constexpr int32_t w {GameSettings::MAP_HEX_WIDTH};
    constexpr int32_t h {GameSettings::MAP_HEX_LINE_HEIGHT};
    ipos32 hex_pos {GetHexPos(raw_hex)};
    FO_VERIFY_AND_THROW(hex_pos.x % (w / 2) == 0, "Raw hex position X is not aligned to the axial coordinate grid", raw_hex, hex_pos, w / 2);
    FO_VERIFY_AND_THROW(hex_pos.y % h == 0, "Raw hex position Y is not aligned to the axial coordinate grid", raw_hex, hex_pos, h);

    return {hex_pos.x / (w / 2), hex_pos.y / h};
}

auto GeometryHelper::GetHexPosCoord(ipos32 pos, nptr<ipos32> hex_offset) -> ipos32
{
    constexpr int32_t w {GameSettings::MAP_HEX_WIDTH};
    constexpr int32_t half_w {w / 2};
    constexpr int32_t h {GameSettings::MAP_HEX_LINE_HEIGHT};

    // Lattice coordinates stay exact in integers: rounding their double form loses boundary ties far out
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        // Hex centers form a lattice with v1 = (half_w, h) along ry and v2 = (w, 0) along -rx, so a
        // pixel is a * v1 + b * v2 with a = py / h and b = (px - a * half_w) / w
        int64_t px {numeric_cast<int64_t>(pos.x)};
        int64_t py {numeric_cast<int64_t>(pos.y)};
        int64_t h64 {numeric_cast<int64_t>(h)};
        int64_t w64 {numeric_cast<int64_t>(w)};
        int64_t half_w64 {numeric_cast<int64_t>(half_w)};
        int64_t denominator {h64 * w64};

        // Round halves away from zero like iround
        auto round_div {[](int64_t value, int64_t divisor) -> int64_t { return value >= 0 ? (value + divisor / 2) / divisor : (value - divisor / 2) / divisor; }};

        int64_t ra {round_div(py, h64)};
        int64_t b_numerator {px * h64 - py * half_w64};
        int64_t rb {round_div(b_numerator, denominator)};
        int64_t c_numerator {-(py * w64 + b_numerator)};
        int64_t rc {round_div(c_numerator, denominator)};

        if (ra + rb + rc != 0) {
            int64_t da {std::abs(py * w64 - ra * denominator)};
            int64_t db {std::abs(b_numerator - rb * denominator)};
            int64_t dc {std::abs(c_numerator - rc * denominator)};

            if (da > db && da > dc) {
                ra = -(rb + rc);
            }
            else if (db > dc) {
                rb = -(ra + rc);
            }
            else {
                rc = -(ra + rb);
            }
        }

        // Hex center from lattice coordinates
        int64_t dx {px - (ra * half_w64 + rb * w64)};
        int64_t dy {py - ra * h64};

        // Inside test by the three symmetric edge constraints of a pointy-top hex: |dx| <= half_w and
        // |dx * hq ± dy * half_w| <= limit
        constexpr int64_t hq {GameSettings::MAP_HEX_HEIGHT / 4};
        constexpr int64_t limit {2 * half_w * hq};

        auto is_inside_hex {[](int64_t lx, int64_t ly) -> bool { return std::abs(lx) <= half_w && std::abs(lx * hq - ly * half_w) <= limit && std::abs(lx * hq + ly * half_w) <= limit; }};

        if (!is_inside_hex(dx, dy)) {
            // Check 6 neighbors in lattice space: (±1,0), (0,±1), (+1,-1), (-1,+1)
            static constexpr ipos32 neighbor_offsets[] {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, -1}, {-1, 1}};

            for (const auto& off : neighbor_offsets) {
                int64_t na {ra + off.x};
                int64_t nb {rb + off.y};
                int64_t ndx {px - (na * half_w64 + nb * w64)};
                int64_t ndy {py - na * h64};

                if (is_inside_hex(ndx, ndy)) {
                    ra = na;
                    rb = nb;
                    dx = ndx;
                    dy = ndy;
                    break;
                }
            }
        }

        // Convert lattice (a, b) back to engine hex coordinates (rx, ry)
        // From: a = ry + floor(rx/2), b = -rx
        int32_t rx {numeric_cast<int32_t>(-rb)};
        int32_t ry {numeric_cast<int32_t>(ra - (rx < 0 ? rx - 1 : rx) / 2)};
        ipos32 raw_hex {rx, ry};

        if (hex_offset) {
            *hex_offset = {numeric_cast<int32_t>(dx), numeric_cast<int32_t>(dy)};
        }

        return raw_hex;
    }
    else {
        // Diamond cell (rx, ry) centers on ((ry - rx) * half_w, (ry + rx) * h), so ry = (px * h + py * half_w) / (2 * half_w * h) and rx
        // likewise with -px; integer division rounds an edge pixel's halves away from zero, like iround, anywhere on the map
        int64_t px {numeric_cast<int64_t>(pos.x)};
        int64_t py {numeric_cast<int64_t>(pos.y)};
        int64_t h64 {numeric_cast<int64_t>(h)};
        int64_t half_w64 {numeric_cast<int64_t>(half_w)};
        int64_t den {2 * half_w64 * h64};
        auto round_div {[den](int64_t num) -> int64_t { return num >= 0 ? (2 * num + den) / (2 * den) : -((-2 * num + den) / (2 * den)); }};

        int32_t ry {numeric_cast<int32_t>(round_div(px * h64 + py * half_w64))};
        int32_t rx {numeric_cast<int32_t>(round_div(-px * h64 + py * half_w64))};
        ipos32 raw_hex {rx, ry};

        if (hex_offset) {
            int32_t base_x {(ry - rx) * half_w};
            int32_t base_y {(ry + rx) * h};
            *hex_offset = {pos.x - base_x, pos.y - base_y};
        }

        return raw_hex;
    }
}

auto GeometryHelper::GetHexOffset(mpos from_hex, mpos to_hex) -> ipos32
{
    return GetHexOffset(ipos32(from_hex), ipos32(to_hex));
}

auto GeometryHelper::NormalizeHexOffset(mpos& hex, ipos16& hex_offset, msize map_size) -> bool
{
    return NormalizeHexOffset(hex, hex_offset, map_size, {});
}

auto GeometryHelper::NormalizeHexOffset(mpos& hex, ipos16& hex_offset, msize map_size, const function<bool(mpos)>& is_movable) -> bool
{
    ipos32 world_pos {GetHexPos(hex) + ipos32(hex_offset)};
    ipos32 normalized_offset {};
    ipos32 normalized_raw_hex {GetHexPosCoord(world_pos, &normalized_offset)};

    if (!map_size.is_valid_pos(normalized_raw_hex)) {
        return false;
    }

    mpos normalized_hex {map_size.from_raw_pos(normalized_raw_hex)};

    // Rounding a pixel position back to a hex can land on one its owner could never walk to, and a hex the
    // other side refuses to path to never reconciles, so keeping the accumulated offset is the safer error
    if (is_movable && normalized_hex != hex && !is_movable(normalized_hex)) {
        return false;
    }

    // Narrow before touching the out params: numeric_cast throws, and a throw between the two writes
    // would leave the caller with a new hex still carrying the old offset
    ipos16 normalized_hex_offset {numeric_cast<int16_t>(normalized_offset.x), numeric_cast<int16_t>(normalized_offset.y)};

    hex = normalized_hex;
    hex_offset = normalized_hex_offset;
    return true;
}

auto GeometryHelper::GetHexOffset(ipos32 from_raw_hex, ipos32 to_raw_hex) -> ipos32
{
    constexpr int32_t w {GameSettings::MAP_HEX_WIDTH};
    constexpr int32_t h {GameSettings::MAP_HEX_LINE_HEIGHT};

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        int32_t dx {to_raw_hex.x - from_raw_hex.x};
        int32_t dy {to_raw_hex.y - from_raw_hex.y};
        int32_t dx2 {((from_raw_hex.x % 2) != 0 ? (dx > 0 ? dx + 1 : dx) : (dx < 0 ? dx - 1 : dx)) / 2};
        int32_t x {dy * (w / 2) - dx * w + w / 2 * dx2};
        int32_t y {dy * h + h * dx2};

        return {x, y};
    }
    else {
        int32_t dx {to_raw_hex.x - from_raw_hex.x};
        int32_t dy {to_raw_hex.y - from_raw_hex.y};
        int32_t x {(dy - dx) * w / 2};
        int32_t y {(dy + dx) * h};

        return {x, y};
    }
}

auto GeometryHelper::GetAxialHexes(mpos from_hex, mpos to_hex, msize map_size) -> vector<mpos>
{
    FO_TRACE_ZONE(Map);

    vector<mpos> hexes {};

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        auto [x, y] {GetHexOffset(from_hex, to_hex)};
        x = -x;

        int32_t dx {x / GameSettings::MAP_HEX_WIDTH};
        int32_t dy {y / GameSettings::MAP_HEX_LINE_HEIGHT};
        int32_t adx {std::abs(dx)};
        int32_t ady {std::abs(dy)};

        int32_t hx {};
        int32_t hy {};

        for (int32_t j {1}; j <= ady; j++) {
            if (dy >= 0) {
                hx = from_hex.x + j / 2 + ((j % 2) != 0 ? 1 : 0);
                hy = from_hex.y + (j - (hx - from_hex.x - ((from_hex.x % 2) != 0 ? 1 : 0)) / 2);
            }
            else {
                hx = from_hex.x - j / 2 - ((j % 2) != 0 ? 1 : 0);
                hy = from_hex.y - (j - (from_hex.x - hx - ((from_hex.x % 2) != 0 ? 0 : 1)) / 2);
            }

            for (int32_t i {0}; i <= adx; i++) {
                if (map_size.is_valid_pos(hx, hy)) {
                    hexes.emplace_back(map_size.from_raw_pos(hx, hy));
                }

                if (dx >= 0) {
                    if ((hx % 2) != 0) {
                        hy--;
                    }

                    hx++;
                }
                else {
                    hx--;

                    if ((hx % 2) != 0) {
                        hy++;
                    }
                }
            }
        }
    }
    else {
        auto [rw, rh] {GetHexOffset(from_hex, to_hex)};

        if (rw == 0) {
            rw = 1;
        }
        if (rh == 0) {
            rh = 1;
        }

        int32_t hw {std::abs(rw / (GameSettings::MAP_HEX_WIDTH / 2)) + ((rw % (GameSettings::MAP_HEX_WIDTH / 2)) != 0 ? 1 : 0) + (std::abs(rw) >= GameSettings::MAP_HEX_WIDTH / 2 ? 1 : 0)}; // Hexes width
        int32_t hh {std::abs(rh / GameSettings::MAP_HEX_LINE_HEIGHT) + ((rh % GameSettings::MAP_HEX_LINE_HEIGHT) != 0 ? 1 : 0) + (std::abs(rh) >= GameSettings::MAP_HEX_LINE_HEIGHT ? 1 : 0)}; // Hexes height
        int32_t shx {numeric_cast<int32_t>(from_hex.x)};
        int32_t shy {numeric_cast<int32_t>(from_hex.y)};

        for (int32_t i {0}; i < hh; i++) {
            int32_t hx {shx};
            int32_t hy {shy};

            if (rh > 0) {
                if (rw > 0) {
                    if ((i % 2) != 0) {
                        shx++;
                    }
                    else {
                        shy++;
                    }
                }
                else {
                    if ((i % 2) != 0) {
                        shy++;
                    }
                    else {
                        shx++;
                    }
                }
            }
            else {
                if (rw > 0) {
                    if ((i % 2) != 0) {
                        shy--;
                    }
                    else {
                        shx--;
                    }
                }
                else {
                    if ((i % 2) != 0) {
                        shx--;
                    }
                    else {
                        shy--;
                    }
                }
            }

            for (int32_t j {(i % 2) != 0 ? 1 : 0}; j < hw; j += 2) {
                if (map_size.is_valid_pos(hx, hy)) {
                    hexes.emplace_back(map_size.from_raw_pos(hx, hy));
                }

                if (rw > 0) {
                    hx--;
                    hy++;
                }
                else {
                    hx++;
                    hy--;
                }
            }
        }
    }

    return hexes;
}

void GeometryHelper::ForEachMultihexLines(const_span<uint8_t> dir_line, mpos hex, msize map_size, const function<void(mpos)>& callback)
{
    ipos32 step_raw_hex {ipos32 {hex.x, hex.y}};

    for (size_t i {0}; i < dir_line.size() / 2; i++) {
        hdir dir {hdir(dir_line[i * 2])};
        auto steps {dir_line[i * 2 + 1]};

        for (uint8_t j {0}; j < steps; j++) {
            MoveHexByDirUnsafe(step_raw_hex, dir);

            if (map_size.is_valid_pos(step_raw_hex)) {
                mpos step_hex {map_size.from_raw_pos(step_raw_hex)};

                if (step_hex != hex) {
                    callback(step_hex);
                }
            }
        }
    }
}

auto GeometryHelper::IntersectCircleLine(int32_t cx, int32_t cy, int32_t radius, int32_t x1, int32_t y1, int32_t x2, int32_t y2) noexcept -> bool
{
    int32_t x01 {x1 - cx};
    int32_t y01 {y1 - cy};
    int32_t x02 {x2 - cx};
    int32_t y02 {y2 - cy};
    int32_t dx {x02 - x01};
    int32_t dy {y02 - y01};
    int32_t a {dx * dx + dy * dy};
    int32_t b {2 * (x01 * dx + y01 * dy)};
    int32_t c {x01 * x01 + y01 * y01 - radius * radius};

    if (-b < 0) {
        return c < 0;
    }
    if (-b < 2 * a) {
        return 4 * a * c - b * b < 0;
    }

    return a + b + c < 0;
}

auto GeometryHelper::GetStepsCoords(ipos32 from_pos, ipos32 to_pos) noexcept -> fpos32
{
    if (from_pos == to_pos) {
        return {};
    }

    float32_t dx {numeric_cast<float32_t>(std::abs(to_pos.x - from_pos.x))};
    float32_t dy {numeric_cast<float32_t>(std::abs(to_pos.y - from_pos.y))};

    float32_t sx {1.0f};
    float32_t sy {1.0f};

    if (dx < dy) {
        sx = dx / dy;
    }
    else {
        sy = dy / dx;
    }

    if (to_pos.x < from_pos.x) {
        sx = -sx;
    }
    if (to_pos.y < from_pos.y) {
        sy = -sy;
    }

    return {sx, sy};
}

auto GeometryHelper::ChangeStepsCoords(fpos32 pos, float32_t deq) noexcept -> fpos32
{
    float32_t rad {deq * DEG_TO_RAD_FLOAT};
    float32_t x {pos.x * std::cos(rad) - pos.y * std::sin(rad)};
    float32_t y {pos.x * std::sin(rad) + pos.y * std::cos(rad)};

    return {x, y};
}

FO_END_NAMESPACE
