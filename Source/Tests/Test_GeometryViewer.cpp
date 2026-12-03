// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "GeometryViewer.h"
#include "ImageRecipe.h"
#include "ItemFootprint.h"
#include "SpriteGeometryOverlay.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_MapperHelpers.h"

FO_BEGIN_NAMESPACE

using namespace MapperTests;

namespace GeometryViewerTests
{
    // A headless mapper engine with an ImGui context, the services a standalone host gives the viewer
    class ViewerHarness final
    {
    public:
        ViewerHarness() :
            _settings {MakeMapperTestSettings()},
            _mapper {safe_alloc::make_refcounted<MapperEngine>(&_settings, MakeMapperTestResources(), &GetApp()->MainWindow)}
        {
            _mapper->InitIface();

            REQUIRE(ImGui::GetCurrentContext() == nullptr);
            ImGuiExt::Init();

            ImGuiIO& io {ImGui::GetIO()};
            io.DisplaySize = ImVec2 {1280.0f, 720.0f};
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

            _viewer = safe_alloc::make_unique<GeometryViewer>(_mapper.as_ptr(), &_mapper->SprMngr, &_mapper->ResMngr);
            _viewer->SetVisible(true);
            _viewer->SetFillViewport(true);
        }

        ViewerHarness(const ViewerHarness&) = delete;
        ViewerHarness(ViewerHarness&&) noexcept = delete;
        auto operator=(const ViewerHarness&) = delete;
        auto operator=(ViewerHarness&&) noexcept = delete;

        ~ViewerHarness()
        {
            safe_call([this] { _viewer.reset(); });
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
            safe_call([this] { _mapper->Shutdown(); });
        }

        [[nodiscard]] auto Viewer() -> GeometryViewer& { return *_viewer; }
        [[nodiscard]] auto Mapper() -> MapperEngine& { return *_mapper; }

        [[nodiscard]] auto Picture(string_view path) -> hstring { return _mapper->Hashes.to_hashed_string(path); }

        void Frame(int32_t count = 1)
        {
            for (int32_t frame {0}; frame < count; frame++) {
                ImGui::NewFrame();
                ImGui::LogToBuffer(12);

                REQUIRE_NOTHROW(_viewer->Draw());

                ImGui::LogFinish();
                ImGui::Render();
            }
        }

    private:
        ViewerSettingsGuard _guard {};
        GlobalSettings _settings;
        refcount_ptr<MapperEngine> _mapper;
        unique_nptr<GeometryViewer> _viewer {};
    };

    auto SamePoints(const vector<PrimitivePoint>& points_a, const vector<PrimitivePoint>& points_b) -> bool
    {
        return std::ranges::equal(points_a, points_b, [](const PrimitivePoint& a, const PrimitivePoint& b) { return a.PointPos == b.PointPos && a.PointColor == b.PointColor; });
    }

    auto SameOverlay(const SpriteGeometryOverlayData& left, const SpriteGeometryOverlayData& right) -> bool
    {
        return SamePoints(left.Lines, right.Lines) && SamePoints(left.Triangles, right.Triangles) && left.Labels == right.Labels;
    }

    auto SameAngle(const SpriteGeometryAngle& left, const SpriteGeometryAngle& right) -> bool
    {
        return left.Angle == right.Angle && left.GroundShift == right.GroundShift && left.ScreenShift == right.ScreenShift && left.MultihexLines == right.MultihexLines && left.StripCuts == right.StripCuts && left.StripHexes == right.StripHexes;
    }

    auto CountColor(const vector<PrimitivePoint>& points, ucolor color) -> size_t
    {
        return numeric_cast<size_t>(std::ranges::count_if(points, [color](const PrimitivePoint& point) { return point.PointColor == color; }));
    }

    auto FindRow(const vector<pair<string, string>>& rows, string_view label) -> string
    {
        for (const auto& [row_label, row_value] : rows) {
            if (row_label == label) {
                return row_value;
            }
        }

        return "<missing>";
    }
}

using namespace GeometryViewerTests;

TEST_CASE("GeometryViewerListsThePicturesAndPrototypesWithGeometry")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    // Six pictures carry geometry, and nine prototypes of the fixture use one of them
    vector<string_view> expected_pictures {BakerTests::ANGLE_SPRITE_PATH, BENT_SPRITE_PATH, OVERSIZED_SPRITE_PATH, YAWED_SPRITE_PATH, BakerTests::STRIP_SPRITE_PATH, BakerTests::WIDE_STRIP_SPRITE_PATH};
    std::ranges::sort(expected_pictures);

    REQUIRE(viewer.GetPictures().size() == expected_pictures.size());

    for (size_t i {0}; i < expected_pictures.size(); i++) {
        CHECK(viewer.GetPictures()[i].as_str() == expected_pictures[i]);
    }

    REQUIRE(viewer.GetProtos().size() == 9);
    CHECK(std::ranges::is_sorted(viewer.GetProtos(), [](hstring left, hstring right) { return left.as_str() < right.as_str(); }));

    for (hstring proto_id : viewer.GetProtos()) {
        auto proto {harness.Mapper().GetProtoItem(proto_id)};
        REQUIRE(proto);
        CHECK(harness.Mapper().GetSpriteGeometry(proto->GetPicMap()));
    }

    // A tile of the plain picture has no geometry and a prototype without a picture is not listed
    CHECK(std::ranges::find(viewer.GetProtos(), harness.Picture(TILE_A)) == viewer.GetProtos().end());

    SECTION("TheFilterNarrowsBothListsAndMatchesThePictureOfAPrototype")
    {
        CHECK(viewer.GetFilteredPictures() == viewer.GetPictures());
        CHECK(viewer.GetFilteredProtos() == viewer.GetProtos());

        viewer.SetFilter("strips_wide");

        REQUIRE(viewer.GetFilteredPictures().size() == 1);
        CHECK(viewer.GetFilteredPictures().front().as_str() == BakerTests::WIDE_STRIP_SPRITE_PATH);
        CHECK(viewer.GetFilteredProtos().empty());

        // The four bench prototypes share one picture that the filter names
        viewer.SetFilter(" GFX/STRIPS.fofrm ");

        CHECK(viewer.GetFilteredPictures().size() == 1);
        CHECK(viewer.GetFilteredProtos().size() == 4);

        viewer.SetFilter("MapperGeometryOversized");

        CHECK(viewer.GetFilteredPictures().empty());
        REQUIRE(viewer.GetFilteredProtos().size() == 1);
        CHECK(viewer.GetFilteredProtos().front().as_str() == GEOMETRY_OVERSIZED);

        viewer.SetFilter("");

        CHECK(viewer.GetFilteredPictures() == viewer.GetPictures());
    }
}

TEST_CASE("GeometryViewerDrawsAFrameOnBothTabs")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    CHECK(viewer.IsVisible());

    SECTION("WithoutASelection")
    {
        for (GeometryViewerTab tab : {GeometryViewerTab::Pictures, GeometryViewerTab::Prototypes}) {
            viewer.SetTab(tab);
            harness.Frame(3);

            // The tab that was asked for is the one ImGui drew
            CHECK(viewer.GetTab() == tab);
        }

        CHECK(viewer.GetSelectedPicture().as_str().empty());
    }

    SECTION("WithAPictureAndEveryLayerOn")
    {
        viewer.SetLayers(0x0F);
        viewer.SetGridVisible(true);
        viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));

        ImGuiIO& io {ImGui::GetIO()};

        for (GeometryViewerTab tab : {GeometryViewerTab::Pictures, GeometryViewerTab::Prototypes}) {
            viewer.SetTab(tab);
            harness.Frame(3);

            CHECK(viewer.GetTab() == tab);
            CHECK(io.MetricsRenderVertices > 0);
        }

        // Every angle of the picture draws, and so does the view with the layers off
        for (size_t angle {0}; angle < viewer.GetResolvedGeometry()->Angles.size(); angle++) {
            viewer.SelectAngle(angle);
            harness.Frame();
        }

        viewer.SetLayers(0);
        viewer.SetGridVisible(false);
        harness.Frame(2);
    }

    SECTION("WithAPrototypeOfEveryKind")
    {
        viewer.SetLayers(0x0F);

        for (string_view proto_name : {GEOMETRY_A, GEOMETRY_B, GEOMETRY_TILE, GEOMETRY_BENCH, GEOMETRY_BENCH_TILE, GEOMETRY_BENCH_FLAT, GEOMETRY_BENCH_OVERRIDE, GEOMETRY_OVERSIZED, GEOMETRY_YAWED}) {
            INFO(proto_name);
            viewer.Select(harness.Picture(proto_name), mdir {0});
            harness.Frame(2);

            CHECK(viewer.GetTab() == GeometryViewerTab::Prototypes);
            CHECK(viewer.GetSelectedProto().as_str() == proto_name);
        }
    }

    SECTION("WithATryOnThatRecomputesEveryAngle")
    {
        viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({96.0f, 28.0f, 30.0f, 20.0f});
        harness.Frame(3);

        CHECK(viewer.GetTryOnError().empty());

        // An invalid input is a message in the panel and not an exception in the frame
        viewer.SetTryOnBox({96.0f, 28.0f, 0.0f, 0.0f});
        harness.Frame(2);

        CHECK_FALSE(viewer.GetTryOnError().empty());
    }
}

TEST_CASE("GeometryViewerSelectsByPictureAndByPrototype")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper.GetSpriteGeometry(bench_pic)};
    auto bench_proto {mapper.GetProtoItem(harness.Picture(GEOMETRY_BENCH))};
    auto flat_proto {mapper.GetProtoItem(harness.Picture(GEOMETRY_BENCH_FLAT))};
    REQUIRE(bench_geometry);
    REQUIRE(bench_proto);
    REQUIRE(flat_proto);
    REQUIRE(bench_geometry->Angles.size() == 2);

    uint8_t layers {0x0F};
    viewer.SetLayers(layers);

    SECTION("ByPicture")
    {
        viewer.Select(bench_pic);
        harness.Frame(2);

        CHECK(viewer.GetTab() == GeometryViewerTab::Pictures);
        CHECK(viewer.GetSelectedPicture() == bench_pic);
        CHECK_FALSE(viewer.GetSelectedProto());
        CHECK(viewer.GetAngleIndex() == 0);
        CHECK(viewer.GetBakedGeometry() == bench_geometry);
        REQUIRE(viewer.GetResolvedGeometry());

        // Without a try-on the view shows the baked angles exactly
        REQUIRE(viewer.GetResolvedGeometry()->Angles.size() == bench_geometry->Angles.size());

        for (size_t i {0}; i < bench_geometry->Angles.size(); i++) {
            CHECK(SameAngle(viewer.GetResolvedGeometry()->Angles[i], bench_geometry->Angles[i]));
        }

        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildPicture(mapper, bench_pic, 0, std::nullopt, std::nullopt, layers)));
        CHECK(FindRow(viewer.GetInfoRows(), "Angles") == "0, 60");
        CHECK(FindRow(viewer.GetInfoRows(), "Effective angle") == "0");

        // A picture has no prototype rules
        CHECK(FindRow(viewer.GetInfoRows(), "Offset") == "<missing>");
        CHECK(FindRow(viewer.GetInfoRows(), "Strips") == "<missing>");

        viewer.SelectAngle(1);

        CHECK(viewer.GetAngleIndex() == 1);
        CHECK(viewer.GetSelectedDir() == mdir {60});
        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildPicture(mapper, bench_pic, 1, std::nullopt, std::nullopt, layers)));
        CHECK(FindRow(viewer.GetInfoRows(), "Effective angle") == "60");
    }

    SECTION("ByPrototypeAndDirection")
    {
        viewer.Select(harness.Picture(GEOMETRY_BENCH), mdir {70});
        harness.Frame(2);

        CHECK(viewer.GetTab() == GeometryViewerTab::Prototypes);
        CHECK(viewer.GetSelectedProto().as_str() == GEOMETRY_BENCH);
        CHECK(viewer.GetSelectedPicture() == bench_pic);

        // The nearest authored angle to a direction of 70 degrees is 60
        CHECK(viewer.GetAngleIndex() == 1);
        CHECK(viewer.GetSelectedDir() == mdir {70});
        CHECK(FindRow(viewer.GetInfoRows(), "Set angle") == "70");
        CHECK(FindRow(viewer.GetInfoRows(), "Effective angle") == "60");
        CHECK(FindRow(viewer.GetInfoRows(), "Strips") == "Cut into 2 strips");
        CHECK(FindRow(viewer.GetInfoRows(), "Offset") == "0, 0");

        // What the game draws for the prototype is what the viewer shows
        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildProto(mapper, *bench_proto, mdir {70}, layers)));
        CHECK(viewer.GetInfoRows() == SpriteGeometryOverlay::GetProtoInfoRows(mapper, *bench_proto, mdir {70}));

        auto sprite {mapper.ResMngr.LoadSprite(bench_pic, AtlasType::IfaceSprites, mdir {60})};
        REQUIRE(sprite);
        CHECK(viewer.GetWarnings() == SpriteGeometryOverlay::GetProtoWarnings(mapper, *bench_proto, mdir {70}, sprite.get()));

        // Stepping the angle keeps the prototype and turns it to the angle
        viewer.StepAngle(1);

        CHECK(viewer.GetSelectedProto().as_str() == GEOMETRY_BENCH);
        CHECK(viewer.GetAngleIndex() == 0);
        CHECK(viewer.GetSelectedDir() == mdir {0});
        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildProto(mapper, *bench_proto, mdir {0}, layers)));
    }

    SECTION("AFlatPrototypeIsNotCutIntoStrips")
    {
        viewer.Select(harness.Picture(GEOMETRY_BENCH_FLAT), mdir {0});

        CHECK(FindRow(viewer.GetInfoRows(), "Strips") == "Whole (flattened)");
        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildProto(mapper, *flat_proto, mdir {0}, layers)));
        CHECK(viewer.GetOverlay().Labels.size() == SpriteGeometryOverlay::BuildProto(mapper, *flat_proto, mdir {0}, static_cast<uint8_t>(SpriteGeometryLayer::Footprint)).Labels.size());
    }

    SECTION("TheAngleStepsWrapAroundTheAvailableAngles")
    {
        viewer.Select(bench_pic);

        viewer.StepAngle(1);
        CHECK(viewer.GetAngleIndex() == 1);

        viewer.StepAngle(1);
        CHECK(viewer.GetAngleIndex() == 0);

        viewer.StepAngle(-1);
        CHECK(viewer.GetAngleIndex() == 1);

        viewer.StepAngle(-3);
        CHECK(viewer.GetAngleIndex() == 0);
    }

    SECTION("ASelectionThatIsNotListedIsADefect")
    {
        CHECK_THROWS(viewer.Select(harness.Picture("gfx/missing.fofrm")));
        CHECK_THROWS(viewer.Select(harness.Picture(TILE_A), mdir {0}));
        CHECK_THROWS(viewer.Select(harness.Picture("MissingProto"), mdir {0}));
        CHECK_THROWS(viewer.SelectAngle(0));
    }

    SECTION("TheLayersRebuildTheOverlayWithoutRecomputingAnything")
    {
        viewer.Select(bench_pic);

        auto before {viewer.GetOverlay()};
        viewer.SetLayers(static_cast<uint8_t>(SpriteGeometryLayer::Box));

        CHECK(viewer.GetLayers() == static_cast<uint8_t>(SpriteGeometryLayer::Box));
        CHECK(viewer.GetOverlay().Lines.size() < before.Lines.size());
        CHECK(viewer.GetOverlay().Labels.empty());
        CHECK(viewer.GetTryOnRecomputeCount() == 0);
    }
}

TEST_CASE("GeometryViewerTryOnRecomputesAndResets")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    hstring wide_pic {harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper.GetSpriteGeometry(bench_pic)};
    auto wide_geometry {mapper.GetSpriteGeometry(wide_pic)};
    REQUIRE(bench_geometry);
    REQUIRE(wide_geometry);

    viewer.SetLayers(0x0F);
    viewer.Select(bench_pic);

    SECTION("TheTryOnStartsFromTheBakedValues")
    {
        CHECK_FALSE(viewer.IsTryOnEnabled());
        CHECK(viewer.GetTryOnBox().Width == bench_geometry->Box.Width);
        CHECK(viewer.GetTryOnBox().Depth == bench_geometry->Box.Depth);
        CHECK(viewer.GetTryOnBox().Height == bench_geometry->Box.Height);
        CHECK(viewer.GetTryOnCoverage() == bench_geometry->FootprintCoverage);
        CHECK(viewer.GetTryOnError().empty());
        CHECK(viewer.GetAngleDiffs().empty());
        CHECK(viewer.GetTryOnRecomputeCount() == 0);

        // The baked box recomputes to the baked angles, so a try-on that changes nothing differs in nothing
        viewer.SetTryOnEnabled(true);

        CHECK(viewer.GetTryOnRecomputeCount() == 1);
        REQUIRE(viewer.GetAngleDiffs().size() == bench_geometry->Angles.size());

        for (const GeometryViewerAngleDiff& diff : viewer.GetAngleDiffs()) {
            CHECK(diff.Added.empty());
            CHECK(diff.Removed.empty());
            CHECK(diff.BakedStrips == diff.ResolvedStrips);
        }

        CHECK(viewer.GetDiffOverlay().Lines.empty());
    }

    SECTION("ADifferentBoxIsRecomputedAndDiffersFromTheBakedOne")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        REQUIRE(viewer.GetResolvedGeometry());
        CHECK(viewer.GetResolvedGeometry()->Box.Width == wide_geometry->Box.Width);
        CHECK(viewer.GetBakedGeometry() == bench_geometry);

        // The two-hex bench under the three-hex box claims what the three-hex bench claims
        REQUIRE(viewer.GetResolvedGeometry()->Angles.size() == bench_geometry->Angles.size());
        CHECK(SameAngle(viewer.GetResolvedGeometry()->Angles[0], SpriteGeometryHelper::ComputeAngle(wide_geometry->Box, 0, bench_geometry->FootprintCoverage)));
        CHECK_FALSE(SameAngle(viewer.GetResolvedGeometry()->Angles[0], bench_geometry->Angles[0]));

        // The diff lists the hexes the wider box adds, relative to the main hex, per angle
        REQUIRE(viewer.GetAngleDiffs().size() == bench_geometry->Angles.size());
        const GeometryViewerAngleDiff& diff {viewer.GetAngleDiffs()[0]};

        CHECK(diff.Angle == 0);
        CHECK(diff.Added.size() == 1);
        CHECK(diff.Removed.empty());
        CHECK(diff.BakedStrips == 2);
        CHECK(diff.ResolvedStrips == 3);

        vector<ipos32> baked_hexes {SpriteGeometryHelper::GetWalkOrder(bench_geometry->Angles[0].MultihexLines, SpriteGeometryOverlay::VirtualHex)};
        vector<ipos32> wide_hexes {SpriteGeometryHelper::GetWalkOrder(viewer.GetResolvedGeometry()->Angles[0].MultihexLines, SpriteGeometryOverlay::VirtualHex)};

        REQUIRE(wide_hexes.size() == baked_hexes.size() + 1);
        // The diff holds offsets from the main hex
        ipos32 added_hex {SpriteGeometryOverlay::VirtualHex.x + diff.Added.front().x, SpriteGeometryOverlay::VirtualHex.y + diff.Added.front().y};

        CHECK(std::ranges::find(baked_hexes, added_hex) == baked_hexes.end());
        CHECK(std::ranges::find(wide_hexes, added_hex) != wide_hexes.end());

        // The overlay draws the try-on, the diff marks only what changed, in its own colours
        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildPicture(mapper, bench_pic, 0, wide_geometry->Box, std::nullopt, 0x0F)));
        CHECK(CountColor(viewer.GetDiffOverlay().Lines, GeometryViewer::AddedHexColor) > 0);
        CHECK(CountColor(viewer.GetDiffOverlay().Lines, GeometryViewer::RemovedHexColor) == 0);

        // A narrower box takes hexes away
        SpriteGeometryBox narrow {bench_geometry->Box};
        narrow.Width = bench_geometry->Box.Width * 0.4f;
        viewer.SetTryOnBox(narrow);

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.GetAngleDiffs()[0].Removed.size() == 1);
        CHECK(viewer.GetAngleDiffs()[0].Added.empty());
        CHECK(CountColor(viewer.GetDiffOverlay().Lines, GeometryViewer::RemovedHexColor) > 0);
    }

    SECTION("TheCoverageThresholdMovesTheClaimedHexes")
    {
        viewer.Select(wide_pic);
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnCoverage(95);

        REQUIRE(viewer.GetTryOnError().empty());
        REQUIRE(viewer.GetAngleDiffs().size() == 1);
        CHECK_FALSE(viewer.GetAngleDiffs()[0].Removed.empty());
        CHECK(viewer.GetResolvedGeometry()->FootprintCoverage == 95);
    }

    SECTION("TheResultIsCachedUntilAnInputChanges")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        int32_t count {viewer.GetTryOnRecomputeCount()};

        harness.Frame(5);
        viewer.SetLayers(0x01);
        viewer.SelectAngle(1);
        viewer.SetZoom(2.0f);
        viewer.SetTryOnBox(wide_geometry->Box);
        viewer.SetTryOnCoverage(wide_geometry->FootprintCoverage);
        harness.Frame(2);

        // Neither frames, layers, angles nor the same values recompute the angles
        CHECK(viewer.GetTryOnRecomputeCount() == count);

        viewer.SetTryOnCoverage(40);

        CHECK(viewer.GetTryOnRecomputeCount() == count + 1);

        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 0.0f});

        CHECK(viewer.GetTryOnRecomputeCount() == count + 2);
    }

    SECTION("TheBoxLineIsWrittenAsTheFofrmParserReadsIt")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 40.0f});

        CHECK(viewer.GetBoxLine() == "Box = 96 28 20 40");

        viewer.SetTryOnBox({96.5f, 28.25f, 20.0f, 0.0f});

        CHECK(viewer.GetBoxLine() == "Box = 96.5 28.25 20");

        // A value with more digits than the format keeps is rounded, and the try-on follows the line
        viewer.SetTryOnBox({96.123456f, 28.0f, 20.0f, 0.0f});

        CHECK(viewer.GetBoxLine() == "Box = 96.1235 28 20");
        CHECK(viewer.GetTryOnBox().Width == 96.1235f);

        // Pasting the line back bakes what the viewer showed
        ImGui::NewFrame();
        viewer.CopyBoxLine();
        CHECK(string {ImGui::GetClipboardText()} == "Box = 96.1235 28 20");
        ImGui::EndFrame();
    }

    SECTION("TheYawIsWrappedLikeTheBakerDoes")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, -30.0f});

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.GetResolvedGeometry()->Box.Yaw == 330.0f);
        CHECK(viewer.GetBoxLine() == "Box = 96 28 20 330");

        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 360.0f});

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.GetResolvedGeometry()->Box.Yaw == 0.0f);
        CHECK(viewer.GetBoxLine() == "Box = 96 28 20");
    }

    SECTION("AnInvalidInputShowsAMessageAndKeepsTheBakedView")
    {
        constexpr float32_t nan {std::numeric_limits<float32_t>::quiet_NaN()};
        constexpr float32_t inf {std::numeric_limits<float32_t>::infinity()};

        viewer.SetTryOnEnabled(true);

        for (SpriteGeometryBox box : {SpriteGeometryBox {96.0f, 28.0f, 0.0f, 0.0f}, SpriteGeometryBox {0.0f, 28.0f, 20.0f, 0.0f}, SpriteGeometryBox {96.0f, -1.0f, 20.0f, 0.0f}, SpriteGeometryBox {inf, 28.0f, 20.0f, 0.0f}, SpriteGeometryBox {96.0f, 28.0f, 20.0f, nan}}) {
            CAPTURE(box.Width, box.Depth, box.Height, box.Yaw);
            REQUIRE_NOTHROW(viewer.SetTryOnBox(box));
            harness.Frame();

            CHECK_FALSE(viewer.GetTryOnError().empty());
            CHECK(viewer.GetBoxLine().empty());
            CHECK(viewer.GetAngleDiffs().empty());
            REQUIRE(viewer.GetResolvedGeometry());
            CHECK(SameAngle(viewer.GetResolvedGeometry()->Angles[0], bench_geometry->Angles[0]));
        }

        viewer.SetTryOnBox({96.0f, 28.0f, 0.0f, 0.0f});
        CHECK(viewer.GetTryOnError().contains("height"));

        REQUIRE_NOTHROW(viewer.SetTryOnCoverage(0));
        CHECK_FALSE(viewer.GetTryOnError().empty());

        REQUIRE_NOTHROW(viewer.SetTryOnCoverage(101));
        CHECK_FALSE(viewer.GetTryOnError().empty());

        // A box too large to recompute at interactive speed is refused with its own message
        REQUIRE_NOTHROW(viewer.SetTryOnBox({100000.0f, 28.0f, 20.0f, 0.0f}));
        CHECK_FALSE(viewer.GetTryOnError().empty());

        // Valid inputs clear the message again
        viewer.SetTryOnCoverage(bench_geometry->FootprintCoverage);
        viewer.SetTryOnBox(wide_geometry->Box);

        CHECK(viewer.GetTryOnError().empty());
        CHECK_FALSE(viewer.GetBoxLine().empty());
        CHECK_FALSE(viewer.GetAngleDiffs().empty());
    }

    SECTION("ResetReturnsTheBakedValues")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);
        viewer.SetTryOnCoverage(30);
        REQUIRE_FALSE(viewer.GetAngleDiffs().empty());

        viewer.ResetTryOn();

        CHECK(viewer.GetTryOnBox().Width == bench_geometry->Box.Width);
        CHECK(viewer.GetTryOnBox().Depth == bench_geometry->Box.Depth);
        CHECK(viewer.GetTryOnBox().Height == bench_geometry->Box.Height);
        CHECK(viewer.GetTryOnBox().Yaw == bench_geometry->Box.Yaw);
        CHECK(viewer.GetTryOnCoverage() == bench_geometry->FootprintCoverage);
        CHECK(viewer.GetTryOnError().empty());

        REQUIRE(viewer.GetResolvedGeometry());
        REQUIRE(viewer.GetResolvedGeometry()->Angles.size() == bench_geometry->Angles.size());

        for (size_t i {0}; i < bench_geometry->Angles.size(); i++) {
            CHECK(SameAngle(viewer.GetResolvedGeometry()->Angles[i], bench_geometry->Angles[i]));
        }

        for (const GeometryViewerAngleDiff& diff : viewer.GetAngleDiffs()) {
            CHECK(diff.Added.empty());
            CHECK(diff.Removed.empty());
        }

        CHECK(SameOverlay(viewer.GetOverlay(), SpriteGeometryOverlay::BuildPicture(mapper, bench_pic, 0, std::nullopt, std::nullopt, 0x0F)));
    }

    SECTION("DisablingTheTryOnShowsTheBakedViewAndSelectingAnotherPictureStartsFromItsBakedValues")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);
        viewer.SetTryOnEnabled(false);

        CHECK(SameAngle(viewer.GetResolvedGeometry()->Angles[0], bench_geometry->Angles[0]));
        CHECK(viewer.GetAngleDiffs().empty());

        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({10.0f, 10.0f, 10.0f, 0.0f});
        viewer.Select(wide_pic);

        CHECK(viewer.GetTryOnBox().Width == wide_geometry->Box.Width);
        CHECK(viewer.GetTryOnCoverage() == wide_geometry->FootprintCoverage);
        CHECK(viewer.GetTryOnError().empty());
    }

    SECTION("APrototypeKeepsItsRulesUnderATryOn")
    {
        auto flat_proto {mapper.GetProtoItem(harness.Picture(GEOMETRY_BENCH_FLAT))};
        REQUIRE(flat_proto);

        viewer.Select(harness.Picture(GEOMETRY_BENCH_FLAT), mdir {0});
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        // The flat prototype stays whole, so the three-strip box adds no strip labels
        CHECK(FindRow(viewer.GetInfoRows(), "Strips") == "Whole (flattened)");
        CHECK(viewer.GetOverlay().Labels.size() == SpriteGeometryOverlay::BuildPicture(mapper, bench_pic, 0, wide_geometry->Box, std::nullopt, static_cast<uint8_t>(SpriteGeometryLayer::Footprint)).Labels.size());
    }
}

TEST_CASE("GeometryViewerShowsTheCoverageOfAClickedHex")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    auto bench_geometry {harness.Mapper().GetSpriteGeometry(bench_pic)};
    REQUIRE(bench_geometry);

    viewer.Select(bench_pic);
    CHECK_FALSE(viewer.GetInspectedHex().has_value());

    SECTION("TheMainHexIsInsideTheFootprint")
    {
        // The local origin is the centre of the main hex
        viewer.InspectHexAt(ipos32 {0, 0});

        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetInspectedHex()->Offset == ipos32 {});
        CHECK(viewer.GetInspectedHex()->IsFootprint);
        CHECK(viewer.GetInspectedHex()->IsBakedFootprint);
        CHECK(viewer.GetInspectedHex()->Coverage > 0.5f);
    }

    SECTION("TheClickedHexIsFoundByItsProjectedCell")
    {
        // Angle 0 of the bench spans the main hex and its east neighbour
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        vector<ipos32> hexes {SpriteGeometryHelper::GetWalkOrder(bench_geometry->Angles[0].MultihexLines, origin)};
        REQUIRE(hexes.size() == 2);

        ipos32 east_offset {GeometryHelper::GetHexOffset(origin, hexes[1])};
        viewer.InspectHexAt(east_offset);

        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetInspectedHex()->Offset == ipos32 {hexes[1].x - origin.x, hexes[1].y - origin.y});
        CHECK(viewer.GetInspectedHex()->IsFootprint);
        CHECK(viewer.GetInspectedHex()->Coverage == SpriteGeometryOverlay::GetHexCoverage(bench_geometry->Box, bench_geometry->Angles[0], origin, hexes[1]));

        // The west neighbour is outside the footprint of this angle
        ipos32 west {origin};
        GeometryHelper::MoveHexByDirUnsafe(west, hdir::West);
        viewer.InspectHexAt(GeometryHelper::GetHexOffset(origin, west));

        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK_FALSE(viewer.GetInspectedHex()->IsFootprint);
        CHECK(viewer.GetInspectedHex()->Coverage == 0.0f);

        // Outside the drawn grid nothing is inspected
        viewer.InspectHexAt(ipos32 {5000, 5000});

        CHECK_FALSE(viewer.GetInspectedHex().has_value());
    }

    SECTION("TheTryOnFootprintIsComparedWithTheBakedOne")
    {
        hstring wide_pic {harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH)};
        auto wide_geometry {harness.Mapper().GetSpriteGeometry(wide_pic)};
        REQUIRE(wide_geometry);

        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);
        REQUIRE(viewer.GetAngleDiffs()[0].Added.size() == 1);

        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        ipos32 added {origin.x + viewer.GetAngleDiffs()[0].Added.front().x, origin.y + viewer.GetAngleDiffs()[0].Added.front().y};
        viewer.InspectHexAt(GeometryHelper::GetHexOffset(origin, added));

        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetInspectedHex()->IsFootprint);
        CHECK_FALSE(viewer.GetInspectedHex()->IsBakedFootprint);
    }

    SECTION("TheInspectionFollowsTheAngleAndIsClearedBySelecting")
    {
        viewer.InspectHexAt(ipos32 {0, 0});
        REQUIRE(viewer.GetInspectedHex().has_value());

        viewer.SelectAngle(1);
        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetInspectedHex()->Offset == ipos32 {});

        viewer.Select(harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH));
        CHECK_FALSE(viewer.GetInspectedHex().has_value());
    }
}

TEST_CASE("GeometryViewerAnswersItsControls")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    viewer.Select(bench_pic);
    viewer.SetLayers(static_cast<uint8_t>(SpriteGeometryLayer::Box));
    viewer.SetGridVisible(true);
    harness.Frame(2);

    SECTION("TheLayerChecksTogglePerLayer")
    {
        for (auto [label, layer] : {pair<string_view, SpriteGeometryLayer> {"Footprint", SpriteGeometryLayer::Footprint}, {"Strips", SpriteGeometryLayer::Strips}, {"Exploded strips", SpriteGeometryLayer::ExplodedStrips}}) {
            INFO(label);
            REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"View"}, label));
            harness.Frame();

            CHECK(SpriteGeometryOverlay::IsLayerEnabled(viewer.GetLayers(), layer));
        }

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"View"}, "Box"));
        harness.Frame();

        CHECK_FALSE(SpriteGeometryOverlay::IsLayerEnabled(viewer.GetLayers(), SpriteGeometryLayer::Box));

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"View"}, "Grid"));
        harness.Frame();

        CHECK_FALSE(viewer.IsGridVisible());
    }

    SECTION("TheAngleButtonsStepTheAngle")
    {
        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"View"}, "60"));
        harness.Frame();

        CHECK(viewer.GetAngleIndex() == 1);

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"View"}, "0"));
        harness.Frame();

        CHECK(viewer.GetAngleIndex() == 0);
    }

    SECTION("TheTryOnControlsEditAndResetTheBox")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({96.0f, 28.0f, 30.0f, 0.0f});
        harness.Frame(2);

        REQUIRE_FALSE(viewer.GetAngleDiffs().empty());
        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"Panel"}, "Reset to baked"));
        harness.Frame();

        CHECK(viewer.GetTryOnBox().Width == viewer.GetBakedGeometry()->Box.Width);

        // The try-on stays on, and the baked box differs from itself in nothing
        for (const GeometryViewerAngleDiff& diff : viewer.GetAngleDiffs()) {
            CHECK(diff.Added.empty());
            CHECK(diff.Removed.empty());
        }

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"Panel"}, "Copy Box line"));
        harness.Frame();

        CHECK(string {ImGui::GetClipboardText()} == viewer.GetBoxLine());
        CHECK(viewer.GetBoxLine().starts_with("Box = "));
    }
}

TEST_CASE("GeometryViewerUsesTheEffectiveFootprintOfAPrototype")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    hstring wide_pic {harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper.GetSpriteGeometry(bench_pic)};
    auto wide_geometry {mapper.GetSpriteGeometry(wide_pic)};
    auto override_proto {mapper.GetProtoItem(harness.Picture(GEOMETRY_BENCH_OVERRIDE))};
    REQUIRE(bench_geometry);
    REQUIRE(wide_geometry);
    REQUIRE(override_proto);
    REQUIRE_FALSE(override_proto->GetMultihexLines().empty());

    viewer.SetLayers(0x0F);

    SECTION("AnOverrideThatTheBoxCannotChangeShowsNoDifference")
    {
        viewer.Select(harness.Picture(GEOMETRY_BENCH_OVERRIDE), mdir {0});
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);
        harness.Frame(2);

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.IsFootprintOverridden());
        CHECK(FindRow(viewer.GetInfoRows(), "Footprint source") == "MultihexLines override");

        // The recomputed angles differ, yet the game claims the override hexes either way
        CHECK_FALSE(SameAngle(viewer.GetResolvedGeometry()->Angles[0], bench_geometry->Angles[0]));
        REQUIRE(viewer.GetAngleDiffs().size() == bench_geometry->Angles.size());

        for (const GeometryViewerAngleDiff& diff : viewer.GetAngleDiffs()) {
            CHECK(diff.Added.empty());
            CHECK(diff.Removed.empty());
        }

        CHECK(viewer.GetDiffOverlay().Lines.empty());

        // The counts and the clicked hex follow the override, the footprint of the game
        vector<ipos32> override_hexes {SpriteGeometryHelper::GetWalkOrder(override_proto->GetMultihexLines(), SpriteGeometryOverlay::VirtualHex)};
        REQUIRE(override_hexes.size() == 2);
        REQUIRE(viewer.GetAngleHexCounts().size() == bench_geometry->Angles.size());
        CHECK(viewer.GetAngleHexCounts()[0] == 2);

        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        viewer.InspectHexAt(GeometryHelper::GetHexOffset(origin, override_hexes[1]));

        REQUIRE(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetInspectedHex()->IsFootprint);
        CHECK(viewer.GetInspectedHex()->IsBakedFootprint);
    }

    SECTION("ThePicturesTabKeepsThePictureLevelDifference")
    {
        viewer.Select(bench_pic);
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        CHECK_FALSE(viewer.IsFootprintOverridden());
        CHECK(viewer.GetAngleDiffs()[0].Added.size() == 1);

        // The same picture through the ordinary prototype shows the same difference
        viewer.Select(harness.Picture(GEOMETRY_BENCH), mdir {0});
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        CHECK_FALSE(viewer.IsFootprintOverridden());
        CHECK(viewer.GetAngleDiffs()[0].Added.size() == 1);
    }

    SECTION("TheAngleHexCountsAreCountedWhenTheAnglesAreResolved")
    {
        viewer.Select(bench_pic);

        REQUIRE(viewer.GetAngleHexCounts().size() == bench_geometry->Angles.size());

        for (size_t i {0}; i < bench_geometry->Angles.size(); i++) {
            CHECK(viewer.GetAngleHexCounts()[i] == SpriteGeometryHelper::GetWalkOrder(bench_geometry->Angles[i].MultihexLines, SpriteGeometryOverlay::VirtualHex).size());
        }

        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);

        REQUIRE(viewer.GetAngleHexCounts().size() == bench_geometry->Angles.size());
        CHECK(viewer.GetAngleHexCounts()[0] == 3);

        // Frames only read the counts
        vector<size_t> counts {viewer.GetAngleHexCounts()};
        int32_t recomputes {viewer.GetTryOnRecomputeCount()};
        harness.Frame(3);

        CHECK(viewer.GetAngleHexCounts() == counts);
        CHECK(viewer.GetTryOnRecomputeCount() == recomputes);
    }
}

TEST_CASE("GeometryViewerBoxLineIsReadBackByTheFofrmParser")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
    viewer.SetTryOnEnabled(true);

    for (SpriteGeometryBox box : {SpriteGeometryBox {96.0f, 28.0f, 20.0f, 0.0f}, SpriteGeometryBox {96.123456f, 28.25f, 20.5f, 40.0f}, SpriteGeometryBox {64.0f, 28.0f, 20.0f, -30.0f}, SpriteGeometryBox {64.0f, 28.0f, 20.0f, 360.0f}, SpriteGeometryBox {0.5f, 0.0625f, 3.0f, 725.0f}}) {
        CAPTURE(box.Width, box.Depth, box.Height, box.Yaw);
        viewer.SetTryOnBox(box);
        REQUIRE(viewer.GetTryOnError().empty());

        string line {viewer.GetBoxLine()};
        REQUIRE(line.starts_with("Box = "));

        ImageRecipe recipe {ParseImageRecipe("gfx/bench.fofrm", line + "\n[Angle 30]\nFrame = a.tga\n")};
        REQUIRE(recipe.Box.has_value());

        // The parser normalizes the yaw the way the try-on did, so the two boxes are the same
        const SpriteGeometryBox& shown {viewer.GetResolvedGeometry()->Box};

        CHECK(recipe.Box->Width == shown.Width);
        CHECK(recipe.Box->Depth == shown.Depth);
        CHECK(recipe.Box->Height == shown.Height);
        CHECK(recipe.Box->Yaw == shown.Yaw);
    }
}

TEST_CASE("GeometryViewerCopyKeepsTheClipboardWhileTheInputIsInvalid")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
    viewer.SetTryOnEnabled(true);
    harness.Frame(2);

    ImGui::SetClipboardText("sentinel");

    SECTION("TheApiDoesNotWriteAnEmptyLine")
    {
        viewer.SetTryOnBox({96.0f, 28.0f, 0.0f, 0.0f});
        REQUIRE_FALSE(viewer.GetTryOnError().empty());

        viewer.CopyBoxLine();

        CHECK(string {ImGui::GetClipboardText()} == "sentinel");

        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 0.0f});
        viewer.CopyBoxLine();

        CHECK(string {ImGui::GetClipboardText()} == "Box = 96 28 20");
    }

    SECTION("TheButtonIsDisabledWhileTheInputIsInvalid")
    {
        viewer.SetTryOnBox({96.0f, 28.0f, 0.0f, 0.0f});
        harness.Frame(2);

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"Panel"}, "Copy Box line"));
        harness.Frame(2);

        CHECK(string {ImGui::GetClipboardText()} == "sentinel");
    }
}

TEST_CASE("GeometryViewerKeepsItsViewAndLastSelectionInTheSettingsStore")
{
    ViewerSettingsGuard guard {};

    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    mapper->InitIface();

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    hstring bench_proto {mapper->Hashes.to_hashed_string(GEOMETRY_BENCH)};
    hstring wide_pic {mapper->Hashes.to_hashed_string(BakerTests::WIDE_STRIP_SPRITE_PATH)};

    SECTION("APrototypeSelectionComesBack")
    {
        {
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};
            viewer.SetLayers(static_cast<uint8_t>(SpriteGeometryLayer::Box) | static_cast<uint8_t>(SpriteGeometryLayer::Strips));
            viewer.SetGridVisible(false);
            viewer.Select(bench_proto, mdir {70});

            // A selection fits the view, and the zoom set by hand after it is what the store keeps
            viewer.SetZoom(2.5f);

            ImGui::NewFrame();
            viewer.SetVisible(true);
            viewer.Draw();
            ImGui::Render();

            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK(restored.GetSelectedProto() == bench_proto);
        CHECK(restored.GetSelectedDir() == mdir {70});
        CHECK(restored.GetTab() == GeometryViewerTab::Prototypes);
        CHECK(restored.GetAngleIndex() == 1);
        CHECK(restored.GetLayers() == (static_cast<uint8_t>(SpriteGeometryLayer::Box) | static_cast<uint8_t>(SpriteGeometryLayer::Strips)));
        CHECK_FALSE(restored.IsGridVisible());
        CHECK(restored.GetZoom() == 2.5f);

        // The restored view is centred for that zoom, so the picture is not lost off to a side
        irect32 bounds {restored.GetShownBounds()};
        ipos32 top_left {restored.ToView(ipos32 {bounds.x, bounds.y})};
        ipos32 bottom_right {restored.ToView(ipos32 {bounds.x + bounds.width, bounds.y + bounds.height})};

        CHECK(std::abs((top_left.x + bottom_right.x) / 2 - GeometryViewer::ViewSize.width / 2) <= 2);
        CHECK(std::abs((top_left.y + bottom_right.y) / 2 - GeometryViewer::ViewSize.height / 2) <= 2);
    }

    SECTION("APictureSelectionComesBack")
    {
        {
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};
            viewer.Select(wide_pic);
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK(restored.GetSelectedPicture() == wide_pic);
        CHECK_FALSE(restored.GetSelectedProto());
        CHECK(restored.GetTab() == GeometryViewerTab::Pictures);
    }

    SECTION("ASelectionThatNoLongerExistsIsDropped")
    {
        {
            SettingsStorage store {"GeometryViewer"};
            store.SetString("SelectedPicture", "gfx/removed.fofrm");
            store.SetString("SelectedProto", "RemovedProto");
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK_FALSE(restored.GetSelectedPicture());
        CHECK_FALSE(restored.GetSelectedProto());
        CHECK_FALSE(restored.GetResolvedGeometry());
    }

    SECTION("TheDefaultsApplyWithoutAStore")
    {
        GeometryViewer fresh {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK(fresh.GetTab() == GeometryViewerTab::Pictures);
        CHECK(fresh.GetZoom() == 1.0f);
        CHECK(fresh.IsGridVisible());
        CHECK(SpriteGeometryOverlay::IsLayerEnabled(fresh.GetLayers(), SpriteGeometryLayer::Footprint));
        CHECK_FALSE(fresh.IsVisible());
    }
}

TEST_CASE("GeometryViewerFitsTheSelectedGeometryToTheView")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    constexpr int32_t margin {16};

    // The shown geometry is inside the view with a margin, centred, and as large as the zoom limits allow
    auto check_fitted {[&](string_view label) {
        INFO(label);

        irect32 bounds {viewer.GetShownBounds()};
        ipos32 top_left {viewer.ToView(ipos32 {bounds.x, bounds.y})};
        ipos32 bottom_right {viewer.ToView(ipos32 {bounds.x + bounds.width, bounds.y + bounds.height})};

        CHECK(top_left.x >= margin);
        CHECK(top_left.y >= margin);
        CHECK(bottom_right.x <= GeometryViewer::ViewSize.width - margin);
        CHECK(bottom_right.y <= GeometryViewer::ViewSize.height - margin);

        CHECK(std::abs((top_left.x + bottom_right.x) / 2 - GeometryViewer::ViewSize.width / 2) <= 2);
        CHECK(std::abs((top_left.y + bottom_right.y) / 2 - GeometryViewer::ViewSize.height / 2) <= 2);

        bool fills_width {(bottom_right.x - top_left.x) * 10 >= (GeometryViewer::ViewSize.width - margin * 2) * 8};
        bool fills_height {(bottom_right.y - top_left.y) * 10 >= (GeometryViewer::ViewSize.height - margin * 2) * 8};

        CHECK((fills_width || fills_height || viewer.GetZoom() == GeometryViewer::MaxZoom));
        CHECK(viewer.GetZoom() >= GeometryViewer::MinZoom);
        CHECK(viewer.GetZoom() <= GeometryViewer::MaxZoom);
    }};

    SECTION("EveryPictureAndPrototypeIsFittedOnSelection")
    {
        vector<hstring> pictures {viewer.GetPictures()};
        vector<hstring> protos {viewer.GetProtos()};

        for (hstring picture : pictures) {
            viewer.Select(picture);
            check_fitted(picture.as_str());
        }

        for (hstring proto : protos) {
            viewer.Select(proto, mdir {0});
            check_fitted(proto.as_str());
        }
    }

    SECTION("ABiggerPictureGetsASmallerZoom")
    {
        float32_t min_zoom {GeometryViewer::MaxZoom};
        float32_t max_zoom {GeometryViewer::MinZoom};

        for (hstring picture : vector<hstring> {viewer.GetPictures()}) {
            viewer.Select(picture);
            min_zoom = std::min(min_zoom, viewer.GetZoom());
            max_zoom = std::max(max_zoom, viewer.GetZoom());
        }

        // The fixture pictures differ in size, so a fit that ignored the geometry would give one zoom for all
        CHECK(min_zoom < max_zoom);
    }

    SECTION("AManualZoomStaysUntilTheNextSelection")
    {
        hstring picture {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};

        viewer.Select(picture);

        float32_t fitted_zoom {viewer.GetZoom()};
        fpos32 fitted_pan {viewer.GetPan()};
        float32_t manual_zoom {fitted_zoom > 2.0f ? 1.0f : 4.0f};

        viewer.SetZoom(manual_zoom);
        harness.Frame(2);
        viewer.StepAngle(1);
        viewer.SetLayers(0x0F);
        harness.Frame(2);

        CHECK(viewer.GetZoom() == manual_zoom);

        // The reset fits the shown angle again
        viewer.StepAngle(-1);
        viewer.ResetView();

        CHECK(viewer.GetZoom() == fitted_zoom);
        CHECK(viewer.GetPan().x == fitted_pan.x);
        CHECK(viewer.GetPan().y == fitted_pan.y);

        viewer.SetZoom(manual_zoom);
        viewer.Select(harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH));
        check_fitted("the next selection");
    }

    SECTION("AResetNeedsASelection")
    {
        CHECK_THROWS(viewer.ResetView());
    }
}

TEST_CASE("GeometryViewerNamesTheDirectoryOfTheListOnce")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    auto names = [&](std::initializer_list<string_view> list) {
        vector<hstring> result {};

        for (string_view name : list) {
            result.emplace_back(mapper.Hashes.to_hashed_string(name));
        }

        return result;
    };

    SECTION("TheCommonDirectoryIsWholeDirectoriesOnly")
    {
        CHECK(GeometryViewer::GetCommonDirectory(names({})).empty());
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/b/c.fofrm", "a/b/d/e.fofrm"})) == "a/b/");
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/b/c.fofrm", "a/x/d.fofrm"})) == "a/");

        // Two names that begin alike share no directory beyond the last slash they both have
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/bc.fofrm", "a/bd.fofrm"})) == "a/");
        CHECK(GeometryViewer::GetCommonDirectory(names({"ab/c.fofrm", "ad/c.fofrm"})).empty());
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/b", "a/b/c"})) == "a/");

        // One name has its own directory, a name without a slash has none
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/b/c.fofrm"})) == "a/b/");
        CHECK(GeometryViewer::GetCommonDirectory(names({"MapperGeometryA"})).empty());
        CHECK(GeometryViewer::GetCommonDirectory(names({"a/b.fofrm", "c"})).empty());
    }

    SECTION("TheListsFollowTheFilter")
    {
        CHECK(viewer.GetPicturesDirectory() == "gfx/");

        // Prototype names carry no directory
        CHECK(viewer.GetProtosDirectory().empty());

        viewer.SetFilter("strips");

        CHECK(viewer.GetPicturesDirectory() == "gfx/");

        viewer.SetFilter("nothing matches this");

        CHECK(viewer.GetFilteredPictures().empty());
        CHECK(viewer.GetPicturesDirectory().empty());
    }

    SECTION("AFrameDrawsTheRelativeNamesOnBothTabs")
    {
        for (GeometryViewerTab tab : {GeometryViewerTab::Pictures, GeometryViewerTab::Prototypes}) {
            viewer.SetTab(tab);

            string text {};

            for (int32_t frame {0}; frame < 3; frame++) {
                ImGui::NewFrame();
                ImGui::LogToBuffer(12);
                viewer.Draw();
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
                ImGui::Render();
            }

            INFO(text);

            if (tab == GeometryViewerTab::Pictures) {
                // The directory is a header line once, and each name below it starts after it
                CHECK(text.find("gfx/") != string::npos);
                CHECK(text.find("strips.fofrm") != string::npos);
                CHECK(text.find("gfx/strips.fofrm") == string::npos);
            }
            else {
                CHECK(text.find(GEOMETRY_BENCH) != string::npos);
            }
        }
    }
}

TEST_CASE("GeometryViewerKeepsTheWidthOfItsList")
{
    ViewerSettingsGuard guard {};

    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    mapper->InitIface();

    SECTION("TheWidthIsKeptWithinItsLimits")
    {
        GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};
        float32_t default_width {viewer.GetListWidth()};

        CHECK(default_width == 260.0f);

        viewer.SetListWidth(333.0f);
        CHECK(viewer.GetListWidth() == 333.0f);

        viewer.SetListWidth(5.0f);
        CHECK(viewer.GetListWidth() == 160.0f);

        viewer.SetListWidth(5000.0f);
        CHECK(viewer.GetListWidth() == 720.0f);
    }

    SECTION("TheWidthComesBackFromTheSettings")
    {
        {
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};
            viewer.SetListWidth(410.0f);
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK(restored.GetListWidth() == 410.0f);
    }

    SECTION("ASavedWidthOutsideTheLimitsIsClamped")
    {
        {
            SettingsStorage store {"GeometryViewer"};
            store.SetFloat("ListWidth", 99999.0);
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};

        CHECK(restored.GetListWidth() == 720.0f);
    }
}

TEST_CASE("GeometryViewerShowsAPrototypeWithAPictureOfItsOwn")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    // The picture of three angles with one strip each, shown with prototypes made for the two-strip bench picture
    hstring angle_pic {harness.Picture(BakerTests::ANGLE_SPRITE_PATH)};
    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    auto angle_geometry {mapper.GetSpriteGeometry(angle_pic)};
    REQUIRE(angle_geometry);
    REQUIRE(angle_geometry->Angles.size() == 3);
    viewer.SetLayers(0x0F);

    // The footprint of the picture alone, to tell what the prototype rules change
    viewer.Select(angle_pic);
    vector<size_t> picture_hex_counts {viewer.GetAngleHexCounts()};
    REQUIRE(picture_hex_counts.size() == 3);

    SECTION("TheMultihexLinesOverrideOfThePrototypeApplies")
    {
        hstring override_proto {harness.Picture(GEOMETRY_BENCH_OVERRIDE)};

        viewer.Select(angle_pic, override_proto, mdir {90});
        harness.Frame(2);

        CHECK(viewer.GetTab() == GeometryViewerTab::Prototypes);
        CHECK(viewer.GetSelectedPicture() == angle_pic);
        CHECK(viewer.GetSelectedProto() == override_proto);
        CHECK(viewer.GetSelectedDir() == mdir {90});
        CHECK(viewer.GetAngleIndex() == 1);
        CHECK(viewer.GetBakedGeometry() == angle_geometry);
        CHECK(viewer.IsFootprintOverridden());
        CHECK(FindRow(viewer.GetInfoRows(), "Footprint source") == "MultihexLines override");

        // The override claims two hexes at every angle, where the picture claims one at its first angle
        REQUIRE(viewer.GetAngleHexCounts().size() == 3);

        for (size_t count : viewer.GetAngleHexCounts()) {
            CHECK(count == 2);
        }

        CHECK(viewer.GetAngleHexCounts() != picture_hex_counts);
    }

    SECTION("TheStripRuleOfThePrototypeApplies")
    {
        hstring flat_proto {harness.Picture(GEOMETRY_BENCH_FLAT)};

        viewer.Select(angle_pic, flat_proto, mdir {30});
        harness.Frame(2);

        CHECK(viewer.GetSelectedPicture() == angle_pic);
        CHECK(viewer.GetSelectedProto() == flat_proto);
        CHECK(viewer.GetTab() == GeometryViewerTab::Prototypes);
        CHECK_FALSE(viewer.IsFootprintOverridden());
        CHECK(FindRow(viewer.GetInfoRows(), "Strips") == "Whole (flattened)");
        CHECK(FindRow(viewer.GetInfoRows(), "Footprint source") == "Box");

        // The picture and the strip rule come from different sides, and the overlay follows both
        auto flat_item {mapper.GetProtoItem(flat_proto)};
        REQUIRE(flat_item);
        CHECK(flat_item->GetPicMap() == bench_pic);
        CHECK(viewer.GetSelectedPicture() != flat_item->GetPicMap());
    }

    SECTION("ThePrototypeOwnPictureIsWhatTheShortFormSelects")
    {
        hstring override_proto {harness.Picture(GEOMETRY_BENCH_OVERRIDE)};
        auto proto {mapper.GetProtoItem(override_proto)};
        REQUIRE(proto);

        viewer.Select(override_proto, mdir {0});
        CHECK(viewer.GetSelectedPicture() == proto->GetPicMap());

        viewer.Select(proto->GetPicMap(), override_proto, mdir {0});
        CHECK(viewer.GetSelectedPicture() == proto->GetPicMap());
    }

    SECTION("AnUnknownPrototypeOrAPictureWithoutGeometryIsRejected")
    {
        CHECK_THROWS(viewer.Select(angle_pic, mapper.Hashes.to_hashed_string("NoSuchPrototype"), mdir {0}));
        CHECK_THROWS(viewer.Select(mapper.Hashes.to_hashed_string("gfx/no_geometry.fofrm"), harness.Picture(GEOMETRY_BENCH), mdir {0}));
    }
}

FO_END_NAMESPACE
