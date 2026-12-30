// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "MapSprite.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

static auto AddTestSprite(MapSpriteList& list, DrawOrderType draw_order, mpos hex, int8_t sub_layer) -> ptr<MapSprite>
{
    return list.AddSprite(draw_order, hex, ipos32 {}, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, sub_layer);
}

TEST_CASE("MapSpriteListClearDetachesRetainedHolders")
{
    MapSpriteList list {};
    bool valid {false};
    nptr<MapSprite> chain_root {};
    auto sprite {list.AddSprite(DrawOrderType::Item, mpos {100, 100}, ipos32 {}, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &valid, 0)};
    chain_root = sprite;
    sprite->CreateExtraChain(chain_root.get_pp());
    REQUIRE(valid);
    REQUIRE(chain_root);

    list.Clear();
    CHECK_FALSE(valid);
    CHECK_FALSE(chain_root);
    CHECK_FALSE(list.HasActiveSprites());
    CHECK(list.GetDrawOrderRange(DrawOrderType::Item, DrawOrderType::Item).first == 0);
    CHECK(list.GetDrawOrderRange(DrawOrderType::Item, DrawOrderType::Item).second == 0);

    list.Clear();
    auto replacement {AddTestSprite(list, DrawOrderType::Item, mpos {100, 100}, 0)};
    CHECK(replacement->IsValid());
    list.SortIfNeeded();
    CHECK(list.GetActiveSprites().size() == 1);
    list.Clear();
}

TEST_CASE("MapSpriteListDrawOrder")
{
    constexpr mpos WALL_CELL {100, 100};
    constexpr mpos NEARER_ROW {100, 101};
    constexpr int8_t WALL_SUB_LAYER {-1};
    constexpr int8_t SCENERY_SUB_LAYER {0};
    constexpr int8_t MARKER_SUB_LAYER {1};

    SECTION("LowerSubLayerDrawsFirstOnOneHex")
    {
        // A merged wall run draws its sprite again on every mesh cell, and a vent hung on such a cell has to paint
        // over that copy whichever of the two sprites the view happened to create first
        for (bool wall_created_first : {false, true}) {
            MapSpriteList list {};
            ptr<MapSprite> created_first {AddTestSprite(list, DrawOrderType::Item, WALL_CELL, wall_created_first ? WALL_SUB_LAYER : SCENERY_SUB_LAYER)};
            ptr<MapSprite> created_second {AddTestSprite(list, DrawOrderType::Item, WALL_CELL, wall_created_first ? SCENERY_SUB_LAYER : WALL_SUB_LAYER)};
            ptr<MapSprite> wall {wall_created_first ? created_first : created_second};
            ptr<MapSprite> vent {wall_created_first ? created_second : created_first};

            list.SortIfNeeded();
            const_span<unique_ptr<MapSprite>> sprites {list.GetActiveSprites()};

            REQUIRE(sprites.size() == 2);

            ptr<const MapSprite> drawn_first {sprites[0]};
            ptr<const MapSprite> drawn_second {sprites[1]};

            CHECK(drawn_first == ptr<const MapSprite>(wall));
            CHECK(drawn_second == ptr<const MapSprite>(vent));
        }
    }

    SECTION("EqualSubLayerKeepsCreationOrder")
    {
        MapSpriteList list {};
        ptr<MapSprite> first {AddTestSprite(list, DrawOrderType::Item, WALL_CELL, WALL_SUB_LAYER)};
        ptr<MapSprite> second {AddTestSprite(list, DrawOrderType::Item, WALL_CELL, WALL_SUB_LAYER)};

        list.SortIfNeeded();
        const_span<unique_ptr<MapSprite>> sprites {list.GetActiveSprites()};

        REQUIRE(sprites.size() == 2);

        ptr<const MapSprite> drawn_first {sprites[0]};
        ptr<const MapSprite> drawn_second {sprites[1]};

        CHECK(drawn_first == ptr<const MapSprite>(first));
        CHECK(drawn_second == ptr<const MapSprite>(second));
    }

    SECTION("LowerSubLayerDrawsFirstInOneScreenRow")
    {
        // Hex 102:99 shares the screen row of 100:100 and stands further left: a wall slice there used to draw after
        // an item on 100:100 and cut off whatever of the item reached sideways over it
        constexpr mpos ROW_NEIGHBOUR {102, 99};
        uint64_t wall_on_neighbour {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, ROW_NEIGHBOUR, WALL_SUB_LAYER)};
        uint64_t item_here {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, WALL_CELL, SCENERY_SUB_LAYER)};
        uint64_t item_on_neighbour {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, ROW_NEIGHBOUR, SCENERY_SUB_LAYER)};

        CHECK(GeometryHelper::GetHexScreenRow(ROW_NEIGHBOUR) == GeometryHelper::GetHexScreenRow(WALL_CELL));
        CHECK(wall_on_neighbour < item_here);
        CHECK(item_here < item_on_neighbour);
    }

    SECTION("CritterStandsInFrontOfEveryItemOfItsRow")
    {
        // A critter on an item's row stands at the item's front edge or beside it, so a wide item anchored on the larger X
        // (screen left) must not draw later and paint over the critter's body while its feet stand in front of the item
        constexpr mpos ROW_NEIGHBOUR {102, 99};

        CHECK(GeometryHelper::GetHexScreenRow(ROW_NEIGHBOUR) == GeometryHelper::GetHexScreenRow(WALL_CELL));

        for (mpos critter_hex : {WALL_CELL, ROW_NEIGHBOUR}) {
            uint64_t critter {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, critter_hex, SCENERY_SUB_LAYER)};

            for (mpos item_hex : {WALL_CELL, ROW_NEIGHBOUR}) {
                uint64_t lowest_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, item_hex, std::numeric_limits<int8_t>::min())};
                uint64_t highest_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, item_hex, std::numeric_limits<int8_t>::max())};
                uint64_t particles {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Particles, item_hex, SCENERY_SUB_LAYER)};

                CHECK(lowest_item < critter);
                CHECK(highest_item < critter);
                CHECK(critter < particles);
            }
        }

        // Critters of one row keep their sideways order among themselves
        uint64_t critter_here {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, WALL_CELL, SCENERY_SUB_LAYER)};
        uint64_t critter_on_neighbour {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, ROW_NEIGHBOUR, SCENERY_SUB_LAYER)};

        CHECK(critter_here < critter_on_neighbour);
    }

    SECTION("SubLayerNeverOutranksTheRow")
    {
        // Anything on a nearer row still paints over the farther one, whatever sub-layers the two carry
        uint64_t highest_here {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, WALL_CELL, std::numeric_limits<int8_t>::max())};
        uint64_t lowest_nearer {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, NEARER_ROW, std::numeric_limits<int8_t>::min())};

        CHECK(highest_here < lowest_nearer);
    }

    SECTION("FarthestCoordinatesKeepTheirFieldsApart")
    {
        // The widest X the key holds still orders below the sub-layer and the row, at either coordinate width
        mcoord_t far_x {sizeof(mcoord_t) == sizeof(int32_t) ? numeric_cast<mcoord_t>((1 << 22) - 1) : std::numeric_limits<mcoord_t>::max()};
        mcoord_t row_step {numeric_cast<mcoord_t>(GameSettings::HEXAGONAL_GEOMETRY ? 2 : 1)};
        mpos far_hex {far_x, 0};
        mpos same_row_hex {numeric_cast<mcoord_t>(far_x - row_step), 1};
        mpos nearer_row_hex {far_x, 1};
        REQUIRE(GeometryHelper::GetHexScreenRow(same_row_hex) == GeometryHelper::GetHexScreenRow(far_hex));
        REQUIRE(GeometryHelper::GetHexScreenRow(nearer_row_hex) == GeometryHelper::GetHexScreenRow(far_hex) + 1);

        uint64_t far_wall {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, far_hex, WALL_SUB_LAYER)};
        uint64_t same_row_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, same_row_hex, SCENERY_SUB_LAYER)};
        uint64_t far_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, far_hex, SCENERY_SUB_LAYER)};
        uint64_t far_critter {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, far_hex, std::numeric_limits<int8_t>::max())};
        uint64_t nearer_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, nearer_row_hex, std::numeric_limits<int8_t>::min())};

        CHECK(far_wall < same_row_item);
        CHECK(same_row_item < far_item);
        CHECK(far_critter < nearer_item);
    }

    SECTION("SubLayerAppliesToFlatLayersWithoutLeavingThem")
    {
        uint64_t flat_low {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemAfterLight, WALL_CELL, std::numeric_limits<int8_t>::min())};
        uint64_t flat_high {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemAfterLight, WALL_CELL, std::numeric_limits<int8_t>::max())};
        uint64_t standing {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, mpos {0, 0}, std::numeric_limits<int8_t>::min())};

        CHECK(flat_low < flat_high);
        CHECK(flat_high < standing);
    }

    SECTION("FlatSubLayerOutranksTheRow")
    {
        // A flat ground sprite has no depth: the paint layer decides, so a higher sub-layer covers a lower one on any row
        for (DrawOrderType layer : {DrawOrderType::FlatItemPreLight, DrawOrderType::FlatItemAfterLight}) {
            uint64_t decal_nearer {MapSpriteList::MakeDrawOrderPos(layer, NEARER_ROW, SCENERY_SUB_LAYER)};
            uint64_t marker_farther {MapSpriteList::MakeDrawOrderPos(layer, WALL_CELL, MARKER_SUB_LAYER)};
            uint64_t under_everything {MapSpriteList::MakeDrawOrderPos(layer, mpos {0, 1000}, std::numeric_limits<int8_t>::min())};
            uint64_t decal_farther {MapSpriteList::MakeDrawOrderPos(layer, WALL_CELL, SCENERY_SUB_LAYER)};

            CHECK(decal_nearer < marker_farther);
            CHECK(decal_farther < marker_farther);
            CHECK(under_everything < decal_farther);
            CHECK(decal_farther < decal_nearer);
        }
    }

    SECTION("FlatLayerKeepsRowThenXWithinOneSubLayer")
    {
        uint64_t same_row {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemPreLight, WALL_CELL, SCENERY_SUB_LAYER)};
        uint64_t same_row_right {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemPreLight, mpos {101, 100}, SCENERY_SUB_LAYER)};
        uint64_t nearer {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemPreLight, NEARER_ROW, SCENERY_SUB_LAYER)};

        CHECK(same_row < same_row_right);
        CHECK(same_row_right < nearer);
    }

    SECTION("OpenDoorStaysBehindItsSameRowFrame")
    {
        // The hamlet doorway has its flap at 192:157 and its right frame at 193:157. Both share screen row 253;
        // the flap must paint before the frame even though its hex X is lower and its sprite may be created later
        constexpr mpos DOOR_HEX {192, 157};
        constexpr mpos FRAME_HEX {193, 157};
        REQUIRE(GeometryHelper::GetHexScreenRow(DOOR_HEX) == GeometryHelper::GetHexScreenRow(FRAME_HEX));

        uint64_t flap {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, DOOR_HEX, -2)};
        uint64_t frame {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, FRAME_HEX, WALL_SUB_LAYER)};
        CHECK(flap < frame);
    }

    SECTION("GroundBandStaysBelowTheStandingSpritesOfItsRowAndAboveFartherRows")
    {
        constexpr mpos FARTHER_ROW {100, 99};

        for (DrawOrderType ground : {DrawOrderType::GroundCritter, DrawOrderType::GroundItem}) {
            CAPTURE(ground);
            uint64_t band {MapSpriteList::MakeDrawOrderPos(ground, WALL_CELL, std::numeric_limits<int8_t>::max())};
            uint64_t far_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, FARTHER_ROW, std::numeric_limits<int8_t>::max())};
            uint64_t far_critter {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, FARTHER_ROW, std::numeric_limits<int8_t>::max())};
            uint64_t far_particles {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Particles, FARTHER_ROW, std::numeric_limits<int8_t>::max())};
            uint64_t same_hex_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, WALL_CELL, std::numeric_limits<int8_t>::min())};
            uint64_t same_hex_critter {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, WALL_CELL, std::numeric_limits<int8_t>::min())};
            uint64_t near_item {MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, NEARER_ROW, std::numeric_limits<int8_t>::min())};
            uint64_t flat_decal {MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemAfterLight, NEARER_ROW, std::numeric_limits<int8_t>::max())};

            CHECK(far_item < band);
            CHECK(far_critter < band);
            CHECK(far_particles < band);
            CHECK(band < same_hex_item);
            CHECK(band < same_hex_critter);
            CHECK(band < near_item);
            CHECK(flat_decal < band);
        }
    }

    SECTION("LootLiesOverTheCorpseOfItsRow")
    {
        // Loot dropped beside a body paints over it whatever sub-layers the two carry, while a nearer row still wins
        uint64_t corpse {MapSpriteList::MakeDrawOrderPos(DrawOrderType::GroundCritter, WALL_CELL, std::numeric_limits<int8_t>::max())};
        uint64_t loot {MapSpriteList::MakeDrawOrderPos(DrawOrderType::GroundItem, WALL_CELL, std::numeric_limits<int8_t>::min())};
        uint64_t nearer_corpse {MapSpriteList::MakeDrawOrderPos(DrawOrderType::GroundCritter, NEARER_ROW, std::numeric_limits<int8_t>::min())};

        CHECK(corpse < loot);
        CHECK(loot < nearer_corpse);
    }
}

TEST_CASE("MapSpriteListOrderAfterChanges")
{
    constexpr int32_t INITIAL_COUNT {400};
    constexpr int32_t MAP_SIDE {200};
    constexpr array<DrawOrderType, 5> DRAW_ORDERS {DrawOrderType::Tile, DrawOrderType::FlatItemAfterLight, DrawOrderType::Item, DrawOrderType::Critter, DrawOrderType::Roof};

    struct ExpectedSprite
    {
        ptr<MapSprite> Sprite;
        uint64_t OrderPos {};
        int32_t Created {};
    };

    MapSpriteList list {};
    vector<ExpectedSprite> expected {};
    random_generator rnd {5112029};
    int32_t created {0};

    auto add_sprite {[&]() {
        DrawOrderType draw_order {DRAW_ORDERS[rnd.next_below(numeric_cast<uint32_t>(DRAW_ORDERS.size()))]};
        mpos hex {numeric_cast<mcoord_t>(rnd.next_between(0, MAP_SIDE - 1)), numeric_cast<mcoord_t>(rnd.next_between(0, MAP_SIDE - 1))};
        int8_t sub_layer {numeric_cast<int8_t>(rnd.next_between(0, 2))};
        expected.emplace_back(ExpectedSprite {.Sprite = AddTestSprite(list, draw_order, hex, sub_layer), .OrderPos = MapSpriteList::MakeDrawOrderPos(draw_order, hex, sub_layer), .Created = created++});
    }};

    auto remove_sprite {[&]() {
        size_t index {rnd.next_below(numeric_cast<uint32_t>(expected.size()))};
        expected[index].Sprite->Invalidate();
        expected.erase(expected.begin() + numeric_cast<ptrdiff_t>(index));
    }};

    auto check_order {[&]() {
        list.SortIfNeeded();
        std::ranges::sort(expected, [](const ExpectedSprite& left, const ExpectedSprite& right) { return std::tie(left.OrderPos, left.Created) < std::tie(right.OrderPos, right.Created); });

        const_span<unique_ptr<MapSprite>> sprites {list.GetActiveSprites()};
        REQUIRE(sprites.size() == expected.size());
        size_t misplaced {0};

        for (size_t i {0}; i < sprites.size(); i++) {
            ptr<const MapSprite> drawn {sprites[i]};
            ptr<const MapSprite> wanted {expected[i].Sprite};

            if (drawn != wanted || drawn->GetSortValue() != numeric_cast<uint32_t>(i)) {
                misplaced++;
            }
        }

        CHECK(misplaced == 0);
    }};

    for (int32_t i {0}; i < INITIAL_COUNT; i++) {
        add_sprite();
    }

    check_order();

    SECTION("FewReplacedSpritesReturnToTheirPlaces")
    {
        for (int32_t round {0}; round < 60; round++) {
            for (int32_t i {rnd.next_between(0, 12)}; i > 0; i--) {
                remove_sprite();
            }
            for (int32_t i {rnd.next_between(0, 12)}; i > 0; i--) {
                add_sprite();
            }

            check_order();
        }
    }

    SECTION("SpriteReplacedTwiceBeforeOneSort")
    {
        for (int32_t round {0}; round < 20; round++) {
            for (int32_t i {0}; i < 6; i++) {
                add_sprite();
                size_t added {expected.size() - 1};
                expected[added].Sprite->Invalidate();
                expected.erase(expected.begin() + numeric_cast<ptrdiff_t>(added));
                remove_sprite();
                add_sprite();
            }

            check_order();
        }
    }

    SECTION("ManyReplacedSprites")
    {
        for (int32_t i {0}; i < INITIAL_COUNT / 2; i++) {
            remove_sprite();
            add_sprite();
        }

        check_order();
    }

    SECTION("SortedByAnotherHexOfABodyStrip")
    {
        constexpr mpos BODY_HEX {150, 20};
        constexpr mpos SORT_HEX {40, 160};
        auto strip {AddTestSprite(list, DrawOrderType::Item, BODY_HEX, 0)};
        list.SortIfNeeded();
        strip->SetBodyStrip(-8, 8, SORT_HEX);
        expected.emplace_back(ExpectedSprite {.Sprite = strip, .OrderPos = MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, SORT_HEX, 0), .Created = created++});

        check_order();
    }

    SECTION("OnlyRemovedSprites")
    {
        while (expected.size() > 1) {
            remove_sprite();
            check_order();
        }
    }

    list.Clear();
    CHECK_FALSE(list.HasActiveSprites());
}

TEST_CASE("MapSpriteGroundBand")
{
    constexpr mpos CORPSE_HEX {100, 100};
    constexpr mpos FARTHER_ROW {100, 99};
    constexpr mpos NEARER_ROW {100, 101};
    constexpr int32_t LINE {GameSettings::MAP_HEX_LINE_HEIGHT};
    constexpr int32_t HALF_HEX {GameSettings::MAP_HEX_HEIGHT / 2};

    SECTION("BandsTakeTheRowsOfTheirShiftAndKeepTheOriginHex")
    {
        MapSpriteList list {};
        ipos32 field_offset {100, 40};
        auto farther {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto origin {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto nearer {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        farther->SetGroundBand(-1, -1, 1, -1);
        origin->SetGroundBand(0, -1, 1, 0);
        nearer->SetGroundBand(1, -1, 1, 1);

        // The outer bands are open, the middle one is one row ending at the lower edge of its hexes
        REQUIRE(origin->GetClipY().has_value());
        CHECK(origin->GetClipY()->first == HALF_HEX - LINE);
        CHECK(origin->GetClipY()->second == HALF_HEX);
        CHECK(farther->GetClipY()->first == std::numeric_limits<int32_t>::min());
        CHECK(farther->GetClipY()->second == HALF_HEX - LINE);
        CHECK(nearer->GetClipY()->first == HALF_HEX);
        CHECK(nearer->GetClipY()->second == std::numeric_limits<int32_t>::max());

        // The map range starts at the hex center, as the horizontal one does
        REQUIRE(origin->GetClipMapY().has_value());
        CHECK(origin->GetClipMapY()->first == 23 + HALF_HEX - LINE);
        CHECK(origin->GetClipMapY()->second == 23 + HALF_HEX);
        CHECK(farther->GetClipMapY()->first == std::numeric_limits<int32_t>::min());
        CHECK(nearer->GetClipMapY()->second == std::numeric_limits<int32_t>::max());

        CHECK(origin->IsClipYOrigin());
        CHECK_FALSE(farther->IsClipYOrigin());
        CHECK_FALSE(nearer->IsClipYOrigin());

        for (ptr<MapSprite> band : {farther, origin, nearer}) {
            CHECK(band->GetHex() == CORPSE_HEX);
            CHECK_FALSE(band->GetClipX().has_value());
        }

        // Each band sorts with the standing sprites of its own row
        auto far_wall {list.AddSprite(DrawOrderType::Item, FARTHER_ROW, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto wall {list.AddSprite(DrawOrderType::Item, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto near_critter {list.AddSprite(DrawOrderType::Critter, NEARER_ROW, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        list.SortIfNeeded();

        CHECK(farther->GetSortValue() < far_wall->GetSortValue());
        CHECK(far_wall->GetSortValue() < origin->GetSortValue());
        CHECK(origin->GetSortValue() < wall->GetSortValue());
        CHECK(wall->GetSortValue() < nearer->GetSortValue());
        CHECK(nearer->GetSortValue() < near_critter->GetSortValue());
    }

    SECTION("RaisedBandKeepsItsRowsAndSortsBeforeTheStandingSpritesOfTheGivenRow")
    {
        MapSpriteList list {};
        ipos32 field_offset {100, 40};
        auto far_critter {list.AddSprite(DrawOrderType::Critter, FARTHER_ROW, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto wall {list.AddSprite(DrawOrderType::Item, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto raised {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        raised->SetGroundBand(-2, -2, 1, 0);
        list.SortIfNeeded();

        CHECK(far_critter->GetSortValue() < raised->GetSortValue());
        CHECK(raised->GetSortValue() < wall->GetSortValue());
        CHECK(raised->GetClipY()->second == HALF_HEX - LINE * 2);
        CHECK_THROWS_AS(raised->SetGroundBand(-2, -2, 1, 1), VerificationException);
        CHECK_THROWS_AS(raised->SetGroundBand(1, -2, 1, 0), VerificationException);
    }

    SECTION("ElevationRaisesTheRange")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto band {list.AddSprite(DrawOrderType::GroundItem, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        band->SetGroundBand(0, -1, 1, 0);
        int32_t ground_top {band->GetClipMapY()->first};
        band->SetElevation(20);
        int32_t raised {iround<int32_t>(std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * 20.0f)};

        CHECK(band->GetClipMapY()->first == ground_top - raised);
        CHECK(band->GetClipY()->first == HALF_HEX - LINE);
    }

    SECTION("SpriteWithoutPictureIsOneWholeBand")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto origin {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto shifts {origin->GetGroundBandShifts(msize {200, 200})};
        CHECK(shifts.first == 0);
        CHECK(shifts.second == 0);

        origin->SetGroundBand(0, 0, 0, 0);
        CHECK(origin->GetClipY()->first == std::numeric_limits<int32_t>::min());
        CHECK(origin->GetClipY()->second == std::numeric_limits<int32_t>::max());
        CHECK(origin->IsClipYOrigin());
    }

    SECTION("OnlyGroundDrawOrdersInsideTheMapTakeABand")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto item {list.AddSprite(DrawOrderType::Item, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto flat {list.AddSprite(DrawOrderType::FlatCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto top {list.AddSprite(DrawOrderType::GroundCritter, mpos {0, 0}, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto band {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

        CHECK_THROWS_AS(item->SetGroundBand(0, -1, 1, 0), VerificationException);
        CHECK_THROWS_AS(flat->SetGroundBand(0, -1, 1, 0), VerificationException);
        CHECK_THROWS_AS(top->SetGroundBand(-1, -1, 0, -1), VerificationException);
        CHECK_THROWS_AS(band->SetGroundBand(2, -1, 1, 2), VerificationException);
        CHECK_FALSE(item->GetClipY().has_value());
        CHECK_FALSE(band->GetClipY().has_value());
    }

    SECTION("PoolReuseClearsTheBand")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto band {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        band->SetGroundBand(1, -1, 1, 1);
        band->Invalidate();
        auto replacement {list.AddSprite(DrawOrderType::GroundCritter, CORPSE_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

        // Invalidate pushes this object onto the same LIFO pool AddSprite reads
        REQUIRE(replacement == band);
        CHECK_FALSE(replacement->GetClipY().has_value());
        CHECK(replacement->IsClipYOrigin());
    }
}

TEST_CASE("MapSpriteBodyStrip")
{
    constexpr mpos BODY_HEX {100, 100};
    constexpr mpos FARTHER_ROW {100, 99};
    constexpr mpos NEARER_ROW {100, 101};
    constexpr int32_t OPEN_LEFT {std::numeric_limits<int32_t>::min()};
    constexpr int32_t OPEN_RIGHT {std::numeric_limits<int32_t>::max()};

    SECTION("StripFollowsTheSpriteRootAndSortsWithTheRowOfItsColumnHex")
    {
        MapSpriteList list {};
        ipos32 field_offset {100, 40};
        ipos32 body_offset {6, -3};
        auto origin {list.AddSprite(DrawOrderType::Critter, BODY_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, &body_offset, nullptr, nullptr, nullptr, nullptr, 0)};
        auto nearer {list.AddSprite(DrawOrderType::Critter, BODY_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, &body_offset, nullptr, nullptr, nullptr, nullptr, 0)};
        origin->SetBodyStrip(OPEN_LEFT, 16, BODY_HEX);
        nearer->SetBodyStrip(16, OPEN_RIGHT, NEARER_ROW);

        // The range starts at the sprite root, which a walking body carries between hexes
        REQUIRE(nearer->GetClipMapX().has_value());
        CHECK(nearer->GetClipMapX()->first == 112 + 6 + 16);
        CHECK(nearer->GetClipMapX()->second == OPEN_RIGHT);
        body_offset.x = -10;
        CHECK(nearer->GetClipMapX()->first == 112 - 10 + 16);
        CHECK(origin->GetClipMapX()->first == OPEN_LEFT);
        CHECK(origin->GetClipMapX()->second == 112 - 10 + 16);

        CHECK(origin->IsBodyStrip());
        CHECK(nearer->IsBodyStrip());
        CHECK(origin->IsClipXOrigin());
        CHECK_FALSE(nearer->IsClipXOrigin());
        CHECK(nearer->GetHex() == BODY_HEX);
        CHECK_FALSE(nearer->GetClipY().has_value());

        auto far_wall {list.AddSprite(DrawOrderType::Item, FARTHER_ROW, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto near_wall {list.AddSprite(DrawOrderType::Item, NEARER_ROW, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        list.SortIfNeeded();

        CHECK(far_wall->GetSortValue() < origin->GetSortValue());
        CHECK(origin->GetSortValue() < near_wall->GetSortValue());
        CHECK(near_wall->GetSortValue() < nearer->GetSortValue());
    }

    SECTION("PlainColumnRangeEndsTheStripAndKeepsTheHexCenter")
    {
        // Item footprint strips belong to their hexes and do not follow the sprite offset
        MapSpriteList list {};
        ipos32 field_offset {100, 40};
        ipos32 item_offset {6, -3};
        auto strip {list.AddSprite(DrawOrderType::Item, BODY_HEX, ipos32 {12, -17}, &field_offset, nullptr, nullptr, &item_offset, nullptr, nullptr, nullptr, nullptr, 0)};
        strip->SetBodyStrip(-8, 8, BODY_HEX);
        strip->SetClipX(-8, 8);

        CHECK_FALSE(strip->IsBodyStrip());
        CHECK(strip->GetClipMapX()->first == 112 - 8);
    }

    SECTION("OnlyStandingDrawOrdersWithAColumnRangeTakeAStrip")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto flat {list.AddSprite(DrawOrderType::FlatCritter, BODY_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto band {list.AddSprite(DrawOrderType::GroundCritter, BODY_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto body {list.AddSprite(DrawOrderType::Critter, BODY_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

        CHECK_THROWS_AS(flat->SetBodyStrip(OPEN_LEFT, 0, BODY_HEX), VerificationException);
        CHECK_THROWS_AS(band->SetBodyStrip(OPEN_LEFT, 0, BODY_HEX), VerificationException);
        CHECK_THROWS_AS(body->SetBodyStrip(8, 8, BODY_HEX), VerificationException);
        CHECK_FALSE(flat->GetClipX().has_value());
        CHECK_FALSE(band->GetClipX().has_value());
        CHECK_FALSE(body->GetClipX().has_value());
        CHECK_FALSE(body->IsBodyStrip());
    }

    SECTION("PoolReuseClearsTheStrip")
    {
        MapSpriteList list {};
        ipos32 field_offset {};
        auto strip {list.AddSprite(DrawOrderType::Critter, BODY_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        strip->SetBodyStrip(16, OPEN_RIGHT, NEARER_ROW);
        strip->Invalidate();
        auto replacement {list.AddSprite(DrawOrderType::Critter, BODY_HEX, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

        // Invalidate pushes this object onto the same LIFO pool AddSprite reads
        REQUIRE(replacement == strip);
        CHECK_FALSE(replacement->IsBodyStrip());
        CHECK_FALSE(replacement->GetClipX().has_value());
        CHECK(replacement->IsClipXOrigin());
    }
}

TEST_CASE("MapSpriteDepthOffsetKeepsTheScreenAnchor")
{
    MapSpriteList list {};
    ipos32 field_offset {1000, 500};
    ipos32 sprite_offset {5, -8};
    ipos32 root_offset {2, 3};
    auto sprite {list.AddSprite(DrawOrderType::Particles, mpos {100, 100}, ipos32 {12, -17}, &field_offset, nullptr, nullptr, &sprite_offset, &root_offset, nullptr, nullptr, nullptr, 0)};
    sprite->SetElevation(18);

    CHECK(sprite->GetDepthOffset() == 0.0f);
    ipos32 draw_root {sprite->GetDrawRootPos()};
    vec3 anchor_world {GeometryHelper::GetHexWorldPos(ipos32 {100, 100}, ipos32 {15, -28}, 18.0f)};
    vec3 anchor_projection {GeometryHelper::ProjectWorldToMap(anchor_world)};
    float32_t angle {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};

    // Moving along the camera ray changes physical depth while leaving the screen point fixed.
    // This world-space reference does not use the sprite's projection or depth-offset implementation
    for (float32_t delta : {12.5f, -9.25f, 0.0f}) {
        vec3 world_point {anchor_world + vec3 {0.0f, std::sin(angle) * delta, std::cos(angle) * delta}};
        vec3 expected {GeometryHelper::ProjectWorldToMap(world_point)};
        sprite->SetDepthOffset(delta);
        vec3 actual {sprite->GetMapRootProjection()};

        CHECK(is_float_equal(actual.x, expected.x));
        CHECK(is_float_equal(actual.y, expected.y));
        CHECK(is_float_equal(actual.z, expected.z));
        CHECK(is_float_equal(actual.x, anchor_projection.x));
        CHECK(is_float_equal(actual.y, anchor_projection.y));
        CHECK(sprite->GetDrawRootPos() == draw_root);
    }
}

TEST_CASE("MapSpriteDepthOffsetResetsWhenThePoolReusesASprite")
{
    MapSpriteList list {};
    auto sprite {AddTestSprite(list, DrawOrderType::Particles, mpos {100, 100}, 0)};
    sprite->SetDepthOffset(73.5f);
    sprite->Invalidate();
    auto replacement {AddTestSprite(list, DrawOrderType::Particles, mpos {100, 100}, 0)};

    // Invalidate pushes this object onto the same LIFO pool AddSprite reads
    REQUIRE(replacement == sprite);
    CHECK(replacement->GetDepthOffset() == 0.0f);

    MapSpriteHolder holder {};
    CHECK(holder.DepthOffset == 0.0f);
}

TEST_CASE("MapSpriteClipX")
{
    MapSpriteList list {};
    ipos32 field_offset {100, 40};
    auto sprite {list.AddSprite(DrawOrderType::Item, mpos {100, 100}, ipos32 {12, -17}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

    CHECK_FALSE(sprite->GetClipX().has_value());
    CHECK_FALSE(sprite->GetClipMapX().has_value());

    sprite->SetClipX(-8, 8);
    REQUIRE(sprite->GetClipX().has_value());
    CHECK(sprite->GetClipX()->first == -8);
    CHECK(sprite->GetClipX()->second == 8);

    // The map range starts at the hex center, not at the sprite offset
    REQUIRE(sprite->GetClipMapX().has_value());
    CHECK(sprite->GetClipMapX()->first == 112 - 8);
    CHECK(sprite->GetClipMapX()->second == 112 + 8);

    sprite->SetClipX(std::numeric_limits<int32_t>::min(), 0);
    REQUIRE(sprite->GetClipMapX().has_value());
    CHECK(sprite->GetClipMapX()->first == std::numeric_limits<int32_t>::min());
    CHECK(sprite->GetClipMapX()->second == 112);

    sprite->SetClipX(0, std::numeric_limits<int32_t>::max());
    REQUIRE(sprite->GetClipMapX().has_value());
    CHECK(sprite->GetClipMapX()->first == 112);
    CHECK(sprite->GetClipMapX()->second == std::numeric_limits<int32_t>::max());

    sprite->SetClipX(-8, 8, mpos {101, 100}, mpos {99, 99});
    CHECK(sprite->GetStripLightLeftHex() == mpos {101, 100});
    CHECK(sprite->GetStripLightRightHex() == mpos {99, 99});
    sprite->ResetClipX();
    CHECK_FALSE(sprite->GetClipX().has_value());
    CHECK_FALSE(sprite->GetStripLightLeftHex());
    CHECK_FALSE(sprite->GetStripLightRightHex());

    sprite->SetClipX(-8, 8, mpos {101, 100}, mpos {99, 99});
    sprite->Invalidate();

    auto replacement {list.AddSprite(DrawOrderType::Item, mpos {100, 100}, ipos32 {}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

    // Invalidate pushes this object onto the same LIFO pool AddSprite reads
    REQUIRE(replacement == sprite);
    CHECK_FALSE(replacement->GetClipX().has_value());
    CHECK_FALSE(replacement->GetStripLightLeftHex());
    CHECK_FALSE(replacement->GetStripLightRightHex());

    replacement->SetClipX(-8, 8);
    replacement->Invalidate();
    CHECK_FALSE(replacement->GetClipX().has_value());
}

FO_END_NAMESPACE
