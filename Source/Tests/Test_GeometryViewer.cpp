// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "GeometryViewer.h"
#include "ImageRecipe.h"
#include "ItemFootprint.h"
#include "SpriteGeometryOverlay.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_MapperHelpers.h"

#if FO_HAVE_AGENT_VIEWERS
#include "Test_AgentHostHelpers.h"
#endif

FO_BEGIN_NAMESPACE

using namespace MapperTests;

namespace GeometryViewerTests
{
    // The platform clipboard may hand back no text at all
    static auto ClipboardText() -> string
    {
        const char* text {ImGui::GetClipboardText()};

        return text != nullptr ? string {text} : string {};
    }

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

            _viewer = safe_alloc::make_unique<GeometryViewer>(_mapper, &_mapper->SprMngr, &_mapper->ResMngr, &_mapper->CritterFrames);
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

        CHECK(viewer.GetBoxLine() == "GeometryBox = 96 28 20 40");

        viewer.SetTryOnBox({96.5f, 28.25f, 20.0f, 0.0f});

        CHECK(viewer.GetBoxLine() == "GeometryBox = 96.5 28.25 20");

        // A value with more digits than the format keeps is rounded, and the try-on follows the line
        viewer.SetTryOnBox({96.123456f, 28.0f, 20.0f, 0.0f});

        CHECK(viewer.GetBoxLine() == "GeometryBox = 96.1235 28 20");
        CHECK(viewer.GetTryOnBox().Width == 96.1235f);

        // Pasting the line back bakes what the viewer showed
        ImGui::NewFrame();
        viewer.CopyBoxLine();
        CHECK(ClipboardText() == "GeometryBox = 96.1235 28 20");
        ImGui::EndFrame();
    }

    SECTION("TheYawIsWrappedLikeTheBakerDoes")
    {
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, -30.0f});

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.GetResolvedGeometry()->Box.Yaw == 330.0f);
        CHECK(viewer.GetBoxLine() == "GeometryBox = 96 28 20 330");

        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 360.0f});

        REQUIRE(viewer.GetTryOnError().empty());
        CHECK(viewer.GetResolvedGeometry()->Box.Yaw == 0.0f);
        CHECK(viewer.GetBoxLine() == "GeometryBox = 96 28 20");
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

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"Panel"}, "Copy GeometryBox line"));
        harness.Frame();

        CHECK(ClipboardText() == viewer.GetBoxLine());
        CHECK(viewer.GetBoxLine().starts_with("GeometryBox = "));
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
        CHECK(FindRow(viewer.GetInfoRows(), "Footprint source") == "Manual MultihexLines");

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
        REQUIRE(line.starts_with("GeometryBox = "));

        ImageRecipe recipe {ParseImageRecipe("gfx/bench.fofrm", line + "\n[DirAngle 30]\nFrame = a.tga\n")};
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

        CHECK(ClipboardText() == "sentinel");

        viewer.SetTryOnBox({96.0f, 28.0f, 20.0f, 0.0f});
        viewer.CopyBoxLine();

        CHECK(ClipboardText() == "GeometryBox = 96 28 20");
    }

    SECTION("TheButtonIsDisabledWhileTheInputIsInvalid")
    {
        viewer.SetTryOnBox({96.0f, 28.0f, 0.0f, 0.0f});
        harness.Frame(2);

        REQUIRE(ImGuiTestHarness::ActivateChildItem("Geometry Viewer", {"Panel"}, "Copy GeometryBox line"));
        harness.Frame(2);

        CHECK(ClipboardText() == "sentinel");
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
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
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

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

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
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
            viewer.Select(wide_pic);
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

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

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK_FALSE(restored.GetSelectedPicture());
        CHECK_FALSE(restored.GetSelectedProto());
        CHECK_FALSE(restored.GetResolvedGeometry());
    }

    SECTION("TheDefaultsApplyWithoutAStore")
    {
        GeometryViewer fresh {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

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
        GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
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
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
            viewer.SetListWidth(410.0f);
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK(restored.GetListWidth() == 410.0f);
    }

    SECTION("ASavedWidthOutsideTheLimitsIsClamped")
    {
        {
            SettingsStorage store {"GeometryViewer"};
            store.SetFloat("ListWidth", 99999.0);
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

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
        CHECK(FindRow(viewer.GetInfoRows(), "Footprint source") == "Manual MultihexLines");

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

namespace GeometryViewerTests
{
    auto ToMapHex(ipos32 raw_hex) -> mpos
    {
        return mpos {numeric_cast<mcoord_t>(raw_hex.x), numeric_cast<mcoord_t>(raw_hex.y)};
    }

    auto GetRawHex(ipos32 offset) -> ipos32
    {
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};

        return ipos32 {origin.x + offset.x, origin.y + offset.y};
    }

    auto GetOffsetRow(ipos32 offset) -> int32_t
    {
        return GeometryHelper::GetHexScreenRow(ToMapHex(GetRawHex(offset)));
    }

    // The centre of a hex given as an offset from the main hex, in local pixels
    auto GetHexCenter(ipos32 hex) -> ipos32
    {
        return GeometryHelper::GetHexOffset(SpriteGeometryOverlay::VirtualHex, GetRawHex(hex));
    }

    // Where the figure stands in local pixels: the centre of its hex plus its pixel offset
    auto GetFigureFoot(const GeometryViewer& viewer) -> ipos32
    {
        ipos32 center {GetHexCenter(viewer.GetFigureHex())};

        return ipos32 {center.x + viewer.GetFigureHexOffset().x, center.y + viewer.GetFigureHexOffset().y};
    }

    // What the client makes of a pixel offset past the border of a hex, as the reference for the viewer
    auto NormalizeLikeTheClient(ipos32 hex, ipos32 hex_offset) -> pair<ipos32, ipos32>
    {
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        msize map_size {numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.width), numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.height)};
        mpos map_hex {ToMapHex(GetRawHex(hex))};
        ipos16 offset {numeric_cast<int16_t>(hex_offset.x), numeric_cast<int16_t>(hex_offset.y)};

        REQUIRE(GeometryHelper::NormalizeHexOffset(map_hex, offset, map_size));

        ipos32 raw_hex {map_hex};

        return pair<ipos32, ipos32> {ipos32 {raw_hex.x - origin.x, raw_hex.y - origin.y}, ipos32 {offset}};
    }

    // The offsets of the grid around the main hex, as the viewer draws them
    auto GetGridOffsets() -> vector<ipos32>
    {
        vector<ipos32> offsets {};
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};

        for (int32_t y {-GeometryViewer::GridRadius}; y <= GeometryViewer::GridRadius; y++) {
            for (int32_t x {-GeometryViewer::GridRadius}; x <= GeometryViewer::GridRadius; x++) {
                if (GeometryHelper::GetDistance(origin, GetRawHex(ipos32 {x, y})) <= GeometryViewer::GridRadius) {
                    offsets.emplace_back(ipos32 {x, y});
                }
            }
        }

        return offsets;
    }

    // A grid hex whose screen row passes the test, for placing the figure behind or in front of an item
    auto FindGridOffset(const function<bool(int32_t)>& row_test) -> ipos32
    {
        for (const ipos32& offset : GetGridOffsets()) {
            if (row_test(GetOffsetRow(offset))) {
                return offset;
            }
        }

        FAIL("No grid hex has the wanted screen row");

        return ipos32 {};
    }

    // The grid hex nearest to the main hex whose screen row passes the test
    auto FindNearestGridOffset(const function<bool(int32_t)>& row_test) -> ipos32
    {
        optional<ipos32> nearest {};

        for (const ipos32& offset : GetGridOffsets()) {
            if (!row_test(GetOffsetRow(offset))) {
                continue;
            }

            if (!nearest.has_value() || GeometryHelper::GetDistance(SpriteGeometryOverlay::VirtualHex, GetRawHex(offset)) < GeometryHelper::GetDistance(SpriteGeometryOverlay::VirtualHex, GetRawHex(nearest.value()))) {
                nearest = offset;
            }
        }

        REQUIRE(nearest.has_value());

        return nearest.value();
    }

    // The top-left corner on the screen of the view image of the last frame, found as the one quad of the view size
    auto FindViewImageMin() -> ipos32
    {
        auto draw_data {make_nptr(ImGui::GetDrawData())};
        REQUIRE(draw_data);

        for (int32_t list_index {0}; list_index < draw_data->CmdLists.Size; list_index++) {
            auto draw_list {make_ptr(draw_data->CmdLists[list_index])};

            for (const ImDrawCmd& cmd : draw_list->CmdBuffer) {
                if (cmd.ElemCount != 6) {
                    continue;
                }

                ImVec2 min_pos {std::numeric_limits<float32_t>::max(), std::numeric_limits<float32_t>::max()};
                ImVec2 max_pos {std::numeric_limits<float32_t>::lowest(), std::numeric_limits<float32_t>::lowest()};

                for (uint32_t i {0}; i < cmd.ElemCount; i++) {
                    const ImDrawVert& vertex {draw_list->VtxBuffer[numeric_cast<int32_t>(draw_list->IdxBuffer[numeric_cast<int32_t>(cmd.IdxOffset + i)] + cmd.VtxOffset)]};

                    min_pos = ImVec2 {std::min(min_pos.x, vertex.pos.x), std::min(min_pos.y, vertex.pos.y)};
                    max_pos = ImVec2 {std::max(max_pos.x, vertex.pos.x), std::max(max_pos.y, vertex.pos.y)};
                }

                if (iround<int32_t>(max_pos.x - min_pos.x) == GeometryViewer::ViewSize.width && iround<int32_t>(max_pos.y - min_pos.y) == GeometryViewer::ViewSize.height) {
                    return ipos32 {iround<int32_t>(min_pos.x), iround<int32_t>(min_pos.y)};
                }
            }
        }

        FAIL("The frame has no view image");

        return ipos32 {};
    }

    // How many points of the area of the silhouette and a margin around it the viewer takes for the figure
    auto CountFigurePoints(const GeometryViewer& viewer) -> int32_t
    {
        ipos32 foot {GetFigureFoot(viewer)};
        int32_t count {0};

        for (int32_t dy {-76}; dy <= 4; dy++) {
            for (int32_t dx {-14}; dx <= 14; dx++) {
                if (viewer.IsFigureAt(ipos32 {foot.x + dx, foot.y + dy})) {
                    count++;
                }
            }
        }

        return count;
    }

    auto GetEntryKinds(const vector<GeometryViewerDrawEntry>& entries) -> vector<GeometryViewerDrawKind>
    {
        vector<GeometryViewerDrawKind> kinds {};

        for (const GeometryViewerDrawEntry& entry : entries) {
            kinds.emplace_back(entry.Kind);
        }

        return kinds;
    }

    auto GetStripRows(const vector<ItemStrip>& strips) -> vector<int32_t>
    {
        vector<int32_t> rows {};

        for (const ItemStrip& strip : strips) {
            rows.emplace_back(GeometryHelper::GetHexScreenRow(strip.Hex));
        }

        return rows;
    }

    auto GetCurrentStrips(GeometryViewer& viewer, hstring picture) -> vector<ItemStrip>
    {
        const SpriteGeometryAngle& angle {viewer.GetResolvedGeometry()->Angles[viewer.GetAngleIndex()]};
        mpos virtual_hex {ToMapHex(SpriteGeometryOverlay::VirtualHex)};
        msize virtual_size {numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.width), numeric_cast<mcoord_t>(SpriteGeometryOverlay::VirtualMapSize.height)};

        return ItemFootprint::GetAngleStrips(picture, angle, virtual_hex, virtual_size);
    }
}

TEST_CASE("GeometryViewerStandsAFigureOnTheGridAndMovesItByHexes")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    ipos32 origin {SpriteGeometryOverlay::VirtualHex};

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));

    SECTION("TheFigureIsHiddenUntilAskedForAndStandsInFrontOfTheItem")
    {
        CHECK_FALSE(viewer.IsFigureShown());
        CHECK_FALSE(viewer.HasFigureSprite());
        REQUIRE(std::ranges::find(viewer.GetCritterProtos(), harness.Picture(CRITTER_A)) != viewer.GetCritterProtos().end());
        CHECK(viewer.GetDrawOrder().size() == GetCurrentStrips(viewer, viewer.GetSelectedPicture()).size());

        viewer.SetFigureShown(true);

        CHECK(viewer.IsFigureShown());
        CHECK(viewer.GetFigureDir() == GeometryViewer::DefaultFigureDir);
        CHECK(GetOffsetRow(viewer.GetFigureHex()) > GetOffsetRow(ipos32 {}));
        CHECK(GeometryHelper::GetDistance(origin, GetRawHex(viewer.GetFigureHex())) == GeometryViewer::DefaultFigureDistance);
        CHECK_FALSE(viewer.IsFigureBlocked());

        // A critter without a model has no art, so the silhouette stands in
        viewer.SelectFigureProto(harness.Picture(CRITTER_A));

        CHECK(viewer.GetFigureProto() == harness.Picture(CRITTER_A));
        CHECK_FALSE(viewer.HasFigureSprite());

        CHECK_THROWS(viewer.SelectFigureProto(harness.Picture(GEOMETRY_BENCH)));
        CHECK(viewer.GetFigureProto() == harness.Picture(CRITTER_A));

        viewer.SelectFigureProto(hstring {});

        CHECK_FALSE(viewer.GetFigureProto());
    }

    SECTION("EveryDirectionMovesToTheNeighbourItNames")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(ipos32 {});

        // The names of the buttons follow the screen: dir 0 is north-east and the rest go clockwise
        constexpr array<pair<int32_t, int32_t>, 6> screen_signs {pair<int32_t, int32_t> {1, -1}, pair<int32_t, int32_t> {1, 0}, pair<int32_t, int32_t> {1, 1}, pair<int32_t, int32_t> {-1, 1}, pair<int32_t, int32_t> {-1, 0}, pair<int32_t, int32_t> {-1, -1}};

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            INFO(dir);

            ipos32 expected {origin};
            GeometryHelper::MoveHexByDirUnsafe(expected, mdir(hdir(dir)));

            viewer.SetFigureHex(ipos32 {});

            REQUIRE(viewer.MoveFigure(dir));
            CHECK(viewer.GetFigureHex() == ipos32 {expected.x - origin.x, expected.y - origin.y});

            ipos32 screen {GeometryHelper::GetHexOffset(origin, expected)};
            CHECK(((screen.x > 0) - (screen.x < 0)) == screen_signs[numeric_cast<size_t>(dir)].first);
            CHECK(((screen.y > 0) - (screen.y < 0)) == screen_signs[numeric_cast<size_t>(dir)].second);
        }

        // A direction wraps, and moving back along the opposite direction returns
        viewer.SetFigureHex(ipos32 {});

        REQUIRE(viewer.MoveFigure(1 + GameSettings::MAP_DIR_COUNT));
        REQUIRE(viewer.MoveFigure(4));
        CHECK(viewer.GetFigureHex() == ipos32 {});
    }

    SECTION("TheFigureStaysOnTheGrid")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(ipos32 {});

        int32_t steps {0};

        while (viewer.MoveFigure(1)) {
            steps++;

            REQUIRE(steps <= GeometryViewer::GridRadius);
        }

        CHECK(steps == GeometryViewer::GridRadius);

        ipos32 edge {viewer.GetFigureHex()};

        CHECK_FALSE(viewer.MoveFigure(1));
        CHECK(viewer.GetFigureHex() == edge);
        CHECK_THROWS(viewer.SetFigureHex(ipos32 {GeometryViewer::GridRadius + 1, GeometryViewer::GridRadius + 1}));
        CHECK(viewer.GetFigureHex() == edge);
    }

    SECTION("TheFacingWrapsAndTheResetStandsTheFigureInFront")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureDir(-1);

        CHECK(viewer.GetFigureDir() == GameSettings::MAP_DIR_COUNT - 1);

        viewer.SetFigureDir(GameSettings::MAP_DIR_COUNT);

        CHECK(viewer.GetFigureDir() == 0);

        viewer.SetFigureHex(ipos32 {});
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {5, 2}));
        viewer.ResetFigure();

        CHECK(viewer.GetFigureDir() == GeometryViewer::DefaultFigureDir);
        CHECK(GeometryHelper::GetDistance(origin, GetRawHex(viewer.GetFigureHex())) == GeometryViewer::DefaultFigureDistance);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("TheKeysMoveAndTurnTheFigureWhileTheViewHasTheFocus")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(ipos32 {});
        harness.Frame(2);

        ImGuiIO& io {ImGui::GetIO()};
        ipos32 expected {origin};
        GeometryHelper::MoveHexByDirUnsafe(expected, mdir(hdir(1)));

        // D is the east neighbour; Shift turns the figure to that side instead of moving it
        io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddKeyEvent(ImGuiKey_D, true);
        harness.Frame();
        io.AddKeyEvent(ImGuiKey_D, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        harness.Frame();

        CHECK(viewer.GetFigureDir() == 1);
        CHECK(viewer.GetFigureHex() == ipos32 {});

        io.AddKeyEvent(ImGuiKey_D, true);
        harness.Frame();
        io.AddKeyEvent(ImGuiKey_D, false);
        harness.Frame();

        CHECK(viewer.GetFigureHex() == ipos32 {expected.x - origin.x, expected.y - origin.y});

        // A key moves by whole hexes and stands the figure on the centre of the hex it reaches
        viewer.SetFigureHex(ipos32 {});
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {7, -3}));
        harness.Frame();

        io.AddKeyEvent(ImGuiKey_D, true);
        harness.Frame();
        io.AddKeyEvent(ImGuiKey_D, false);
        harness.Frame();

        CHECK(viewer.GetFigureHex() == ipos32 {expected.x - origin.x, expected.y - origin.y});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});

        // A hidden figure ignores the keys
        viewer.SetFigureShown(false);
        viewer.SetFigureHex(ipos32 {});
        harness.Frame();
        io.AddKeyEvent(ImGuiKey_D, true);
        harness.Frame();
        io.AddKeyEvent(ImGuiKey_D, false);
        harness.Frame();

        CHECK(viewer.GetFigureHex() == ipos32 {});
    }
}

TEST_CASE("GeometryViewerGrabsTheFigureByItsDrawnShape")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};

    viewer.Select(bench_pic);

    vector<ItemStrip> strips {GetCurrentStrips(viewer, bench_pic)};
    vector<int32_t> rows {GetStripRows(strips)};
    int32_t min_row {*std::ranges::min_element(rows)};
    int32_t max_row {*std::ranges::max_element(rows)};

    // The figure starts in front of the item, which is drawn under it
    ipos32 start {FindNearestGridOffset([&](int32_t row) { return row > max_row; })};

    viewer.SetFigureHex(start);

    ipos32 foot {GetFigureFoot(viewer)};

    // A point given as a distance from the feet of the figure
    auto at = [&](int32_t dx, int32_t dy) { return ipos32 {foot.x + dx, foot.y + dy}; };

    SECTION("AHiddenFigureIsNotThere")
    {
        CHECK_FALSE(viewer.IsFigureAt(at(0, -26)));
        CHECK_FALSE(viewer.GrabFigureAt(at(0, -26)));
        CHECK_FALSE(viewer.IsFigureGrabbed());
    }

    SECTION("OnlyThePointsOfTheSilhouetteAreTheFigure")
    {
        viewer.SetFigureShown(true);

        // The silhouette is a body 20 wide and 52 tall and over it, 4 pixels higher, a head 12 wide and 16 tall
        CHECK(viewer.IsFigureAt(at(0, -26)));
        CHECK(viewer.IsFigureAt(at(-9, -1)));
        CHECK(viewer.IsFigureAt(at(9, -51)));
        CHECK(viewer.IsFigureAt(at(0, -64)));
        CHECK(viewer.IsFigureAt(at(5, -57)));

        CHECK_FALSE(viewer.IsFigureAt(at(0, -54)));
        CHECK_FALSE(viewer.IsFigureAt(at(9, -64)));
        CHECK_FALSE(viewer.IsFigureAt(at(11, -26)));
        CHECK_FALSE(viewer.IsFigureAt(at(-11, -26)));
        CHECK_FALSE(viewer.IsFigureAt(at(0, 3)));
        CHECK_FALSE(viewer.IsFigureAt(at(0, -80)));
        CHECK_FALSE(viewer.IsFigureAt(at(300, 300)));
    }

    SECTION("APressOnTheFigureTakesItAndAPressBesideItDoesNot")
    {
        viewer.SetFigureShown(true);

        CHECK_FALSE(viewer.GrabFigureAt(at(30, -26)));
        CHECK_FALSE(viewer.IsFigureGrabbed());

        REQUIRE(viewer.GrabFigureAt(at(0, -26)));
        CHECK(viewer.IsFigureGrabbed());

        viewer.ReleaseFigure();

        CHECK_FALSE(viewer.IsFigureGrabbed());
        CHECK(viewer.GetFigureHex() == start);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("TheFigureIsLetGoWhenItIsHiddenAndADragNeedsAGrab")
    {
        viewer.SetFigureShown(true);

        CHECK_THROWS(viewer.DragFigureTo(at(5, -26)));

        REQUIRE(viewer.GrabFigureAt(at(0, -26)));

        viewer.SetFigureShown(false);

        CHECK_FALSE(viewer.IsFigureGrabbed());
        CHECK_THROWS(viewer.DragFigureTo(at(5, -26)));
    }

    SECTION("TheShapeFollowsTheOffsetOfTheFigure")
    {
        viewer.SetFigureShown(true);
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {14, 3}));
        REQUIRE(viewer.GetFigureHex() == start);

        CHECK(viewer.IsFigureAt(at(14, 3 - 26)));
        CHECK_FALSE(viewer.IsFigureAt(at(0, -26)));
        CHECK_FALSE(viewer.IsFigureAt(at(-10, -26)));
    }

    SECTION("AnItemDrawnOverTheFigureCoversItAndOneDrawnUnderItDoesNot")
    {
        viewer.SetFigureShown(true);

        // A figure in front of the item is drawn after it, so every point of its silhouette is the figure
        REQUIRE(viewer.GetDrawOrder().back().Kind == GeometryViewerDrawKind::Figure);

        int32_t whole {CountFigurePoints(viewer)};

        CHECK(whole == 20 * 52 + 12 * 16);

        // One behind it is drawn first and the item lies over it, where the sprite of the item is opaque
        viewer.SetFigureHex(FindNearestGridOffset([&](int32_t row) { return row < min_row; }));

        REQUIRE(viewer.GetDrawOrder().front().Kind == GeometryViewerDrawKind::Figure);

        int32_t visible {CountFigurePoints(viewer)};

        CHECK(visible > 0);
        CHECK(visible < whole);

        // A covered point cannot be grabbed and a free one can
        ipos32 behind_foot {GetFigureFoot(viewer)};
        optional<ipos32> covered {};
        optional<ipos32> uncovered {};

        for (int32_t dy {-51}; dy <= -1; dy++) {
            for (int32_t dx {-9}; dx <= 9; dx++) {
                ipos32 point {behind_foot.x + dx, behind_foot.y + dy};

                if (viewer.IsFigureAt(point)) {
                    uncovered = point;
                }
                else {
                    covered = point;
                }
            }
        }

        REQUIRE(covered.has_value());
        REQUIRE(uncovered.has_value());
        CHECK_FALSE(viewer.GrabFigureAt(covered.value()));
        CHECK(viewer.GrabFigureAt(uncovered.value()));
    }
}

TEST_CASE("GeometryViewerMovesTheFigureWithTheMouseOverTheView")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};

    viewer.Select(bench_pic);

    vector<ItemStrip> strips {GetCurrentStrips(viewer, bench_pic)};
    vector<int32_t> rows {GetStripRows(strips)};
    int32_t max_row {*std::ranges::max_element(rows)};
    ipos32 start {FindNearestGridOffset([&](int32_t row) { return row > max_row; })};

    viewer.SetFigureShown(true);
    viewer.SetFigureHex(start);
    viewer.ResetView();
    harness.Frame(3);

    ImGuiIO& io {ImGui::GetIO()};
    ipos32 image_min {FindViewImageMin()};
    ipos32 foot {GetFigureFoot(viewer)};
    size_t first_angle {viewer.GetAngleIndex()};

    // The mouse goes where a local position is on the screen, in a frame of its own before any button changes
    auto mouse_to = [&](ipos32 local) {
        ipos32 view_pos {viewer.ToView(local)};

        io.AddMousePosEvent(numeric_cast<float32_t>(image_min.x + view_pos.x), numeric_cast<float32_t>(image_min.y + view_pos.y));
        harness.Frame(2);
    };

    auto press = [&](bool down) {
        io.AddMouseButtonEvent(0, down);
        harness.Frame(2);
    };

    REQUIRE(viewer.GetZoom() >= 1.0f);

    SECTION("APressOnTheFigureTakesItAndItFollowsTheMouseUntilTheButtonIsReleased")
    {
        ipos32 grab {foot.x, foot.y - 26};

        mouse_to(grab);
        press(true);

        REQUIRE(viewer.IsFigureGrabbed());

        // Inside the hex only the offset changes
        mouse_to(ipos32 {grab.x + 6, grab.y + 3});

        CHECK(viewer.GetFigureHex() == start);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {6, 3});

        // Past the border of the hex the figure goes to the neighbour with the remainder, as the client normalizes it
        mouse_to(ipos32 {grab.x + 20, grab.y});

        auto [expected_hex, expected_offset] {NormalizeLikeTheClient(start, ipos32 {20, 0})};

        CHECK(viewer.GetFigureHex() == expected_hex);
        CHECK(viewer.GetFigureHexOffset() == expected_offset);
        CHECK(viewer.IsFigureGrabbed());
        CHECK(viewer.GetAngleIndex() == first_angle);

        press(false);

        CHECK_FALSE(viewer.IsFigureGrabbed());

        // The figure stays where the button was released, and a mouse that moves on does not take it along
        ipos32 released_hex {viewer.GetFigureHex()};
        ipos32 released_offset {viewer.GetFigureHexOffset()};

        mouse_to(ipos32 {grab.x - 12, grab.y + 5});

        CHECK(viewer.GetFigureHex() == released_hex);
        CHECK(viewer.GetFigureHexOffset() == released_offset);
        CHECK(viewer.GetAngleIndex() == first_angle);
    }

    SECTION("APressBesideTheFigureKeepsTheAngleDragAndTheHexClick")
    {
        ipos32 beside {foot.x + 40, foot.y - 26};
        ipos32 beside_view {viewer.ToView(beside)};

        mouse_to(beside);
        press(true);

        CHECK_FALSE(viewer.IsFigureGrabbed());

        // A drag of more than the angle step (in view pixels) turns the item and leaves the figure where it stands
        for (int32_t part {1}; part <= 2; part++) {
            io.AddMousePosEvent(numeric_cast<float32_t>(image_min.x + beside_view.x + 30 * part), numeric_cast<float32_t>(image_min.y + beside_view.y));
            harness.Frame(2);
        }

        press(false);

        CHECK(viewer.GetAngleIndex() != first_angle);
        CHECK(viewer.GetFigureHex() == start);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});

        // A click that does not drag picks the hex under the cursor, and no longer places the figure there
        mouse_to(ipos32 {});
        press(true);
        press(false);

        CHECK(viewer.GetInspectedHex().has_value());
        CHECK(viewer.GetFigureHex() == start);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("TheCtrlKeyNoLongerChangesAPress")
    {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        mouse_to(ipos32 {});
        press(true);

        CHECK_FALSE(viewer.IsFigureGrabbed());

        press(false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        harness.Frame(2);

        CHECK(viewer.GetFigureHex() == start);
    }
}

TEST_CASE("GeometryViewerDragsTheFigureInsideItsHexAndAcrossIt")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    // Without a selection no item sprite lies over the figure, and the figure moves all the same
    viewer.SetFigureShown(true);

    // The starts have even and odd columns and rows
    constexpr array<ipos32, 5> starts {ipos32 {0, 0}, ipos32 {1, 0}, ipos32 {0, 1}, ipos32 {-3, 2}, ipos32 {2, -3}};

    SECTION("InsideTheHexOnlyTheOffsetChangesAndTheGrabbedPointFollowsTheMouse")
    {
        viewer.SetFigureHex(ipos32 {});

        ipos32 foot {GetFigureFoot(viewer)};
        ipos32 grab {foot.x + 3, foot.y - 26};

        REQUIRE(viewer.GrabFigureAt(grab));

        // A drag to the point that was grabbed moves nothing
        CHECK(viewer.DragFigureTo(grab));
        CHECK(viewer.GetFigureHex() == ipos32 {});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});

        CHECK(viewer.DragFigureTo(ipos32 {grab.x + 5, grab.y + 2}));
        CHECK(viewer.GetFigureHex() == ipos32 {});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {5, 2});

        CHECK(viewer.DragFigureTo(ipos32 {grab.x - 7, grab.y - 3}));
        CHECK(viewer.GetFigureHex() == ipos32 {});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {-7, -3});

        // The figure stays where the button was released
        viewer.ReleaseFigure();

        CHECK(viewer.GetFigureHex() == ipos32 {});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {-7, -3});

        // The view draws the figure at its offset
        viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
        harness.Frame(2);
    }

    SECTION("PastTheBorderOfTheHexTheFigureGoesToTheNeighbourWithTheRemainder")
    {
        for (const ipos32& start : starts) {
            INFO(start.x << " " << start.y);

            ipos32 start_center {GetHexCenter(start)};

            // A pixel offset to try, and what the client makes of it
            for (ipos32 delta : {ipos32 {17, 0}, ipos32 {-17, 0}, ipos32 {0, 9}, ipos32 {0, -9}, ipos32 {20, 10}, ipos32 {-20, 10}, ipos32 {20, -10}, ipos32 {-20, -10}, ipos32 {40, 0}, ipos32 {-3, 31}}) {
                INFO(delta.x << " " << delta.y);

                viewer.SetFigureHex(start);

                ipos32 foot {GetFigureFoot(viewer)};
                ipos32 grab {foot.x, foot.y - 26};

                REQUIRE(viewer.GrabFigureAt(grab));
                REQUIRE(viewer.DragFigureTo(ipos32 {grab.x + delta.x, grab.y + delta.y}));
                viewer.ReleaseFigure();

                auto [expected_hex, expected_offset] {NormalizeLikeTheClient(start, delta)};

                CHECK(viewer.GetFigureHex() == expected_hex);
                CHECK(viewer.GetFigureHexOffset() == expected_offset);

                // Wherever the figure goes, it stands where the mouse took it
                ipos32 landed {GetFigureFoot(viewer)};

                CHECK(landed == ipos32 {start_center.x + delta.x, start_center.y + delta.y});

                // A figure that crossed the border stands on a hex of its own, and a normal offset needs no second step
                auto [again_hex, again_offset] {NormalizeLikeTheClient(viewer.GetFigureHex(), viewer.GetFigureHexOffset())};

                CHECK(again_hex == viewer.GetFigureHex());
                CHECK(again_offset == viewer.GetFigureHexOffset());
            }
        }
    }

    SECTION("TheBorderIsHalfAHexStepAcrossAndHalfAHexHighWhateverTheColumn")
    {
        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            constexpr int32_t half_width {GameSettings::MAP_HEX_WIDTH / 2};
            constexpr int32_t half_height {GameSettings::MAP_HEX_HEIGHT / 2};

            for (const ipos32& start : starts) {
                INFO(start.x << " " << start.y);

                ipos32 start_center {GetHexCenter(start)};

                viewer.SetFigureHex(start);

                // Just inside the border the figure still stands in its hex
                REQUIRE(viewer.SetFigureHexOffset(ipos32 {half_width - 1, 0}));
                CHECK(viewer.GetFigureHex() == start);
                CHECK(viewer.GetFigureHexOffset() == ipos32 {half_width - 1, 0});

                REQUIRE(viewer.SetFigureHexOffset(ipos32 {1 - half_width, 0}));
                CHECK(viewer.GetFigureHex() == start);

                REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, half_height - 1}));
                CHECK(viewer.GetFigureHex() == start);

                REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, 1 - half_height}));
                CHECK(viewer.GetFigureHex() == start);

                // One pixel past it the neighbour takes the figure: a whole hex step to the side, half a hex step up or down
                viewer.SetFigureHex(start);
                REQUIRE(viewer.SetFigureHexOffset(ipos32 {half_width + 1, 0}));

                ipos32 right_center {GetHexCenter(viewer.GetFigureHex())};

                CHECK(right_center.x - start_center.x == GameSettings::MAP_HEX_WIDTH);
                CHECK(right_center.y == start_center.y);
                CHECK(viewer.GetFigureHexOffset() == ipos32 {half_width + 1 - GameSettings::MAP_HEX_WIDTH, 0});

                viewer.SetFigureHex(start);
                REQUIRE(viewer.SetFigureHexOffset(ipos32 {-half_width - 1, 0}));

                ipos32 left_center {GetHexCenter(viewer.GetFigureHex())};

                CHECK(left_center.x - start_center.x == -GameSettings::MAP_HEX_WIDTH);
                CHECK(left_center.y == start_center.y);
                CHECK(viewer.GetFigureHexOffset() == ipos32 {GameSettings::MAP_HEX_WIDTH - half_width - 1, 0});

                viewer.SetFigureHex(start);
                REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, half_height + 1}));

                ipos32 lower_center {GetHexCenter(viewer.GetFigureHex())};

                CHECK(lower_center.y - start_center.y == GameSettings::MAP_HEX_LINE_HEIGHT);
                CHECK(std::abs(lower_center.x - start_center.x) == half_width);

                viewer.SetFigureHex(start);
                REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, -half_height - 1}));

                ipos32 upper_center {GetHexCenter(viewer.GetFigureHex())};

                CHECK(upper_center.y - start_center.y == -GameSettings::MAP_HEX_LINE_HEIGHT);
                CHECK(std::abs(upper_center.x - start_center.x) == half_width);
            }
        }
    }

    SECTION("TheFigureStopsAtTheEdgeOfTheGrid")
    {
        ipos32 edge {GetGridOffsets().front()};

        viewer.SetFigureHex(edge);

        ipos32 foot {GetFigureFoot(viewer)};
        ipos32 grab {foot.x, foot.y - 26};

        REQUIRE(viewer.GrabFigureAt(grab));

        // A drag far past the grid leaves the figure at the last place that was on it
        REQUIRE(viewer.DragFigureTo(ipos32 {grab.x + 3, grab.y + 2}));
        CHECK_FALSE(viewer.DragFigureTo(ipos32 {grab.x - 4000, grab.y - 4000}));
        CHECK(viewer.GetFigureHex() == edge);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {3, 2});

        // Coming back onto the grid takes it again
        CHECK(viewer.DragFigureTo(ipos32 {grab.x + 1, grab.y}));
        CHECK(viewer.GetFigureHexOffset() == ipos32 {1, 0});

        viewer.ReleaseFigure();

        // The same holds for an offset set directly, even one that does not fit the narrow offset type of the client
        CHECK_FALSE(viewer.SetFigureHexOffset(ipos32 {-4000, -4000}));
        CHECK_FALSE(viewer.SetFigureHexOffset(ipos32 {100000, 100000}));
        CHECK(viewer.GetFigureHex() == edge);
        CHECK(viewer.GetFigureHexOffset() == ipos32 {1, 0});
    }

    SECTION("AWholeHexMoveAndTheResetDropTheOffset")
    {
        viewer.SetFigureHex(ipos32 {});
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {6, -2}));

        CHECK(viewer.GetFigureHexOffset() == ipos32 {6, -2});
        REQUIRE(viewer.MoveFigure(1));
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});

        REQUIRE(viewer.SetFigureHexOffset(ipos32 {6, -2}));
        viewer.SetFigureHex(ipos32 {1, 1});
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});

        REQUIRE(viewer.SetFigureHexOffset(ipos32 {6, -2}));
        viewer.ResetFigure();
        CHECK(viewer.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("TheFootprintMarkFollowsTheHexNotThePixelOffset")
    {
        hstring bench_proto {harness.Picture(GEOMETRY_BENCH)};

        // Angle 0 of the bench claims the main hex and its east neighbour, and not the west one
        viewer.Select(bench_proto, mdir {0});
        viewer.SetFigureHex(ipos32 {});

        REQUIRE(viewer.SetFigureHexOffset(ipos32 {5, 2}));
        CHECK(viewer.IsFigureBlocked());

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            ipos32 origin {SpriteGeometryOverlay::VirtualHex};
            ipos32 west {origin};
            GeometryHelper::MoveHexByDirUnsafe(west, hdir::West);

            REQUIRE(viewer.SetFigureHexOffset(ipos32 {-GameSettings::MAP_HEX_WIDTH / 2 - 1, 0}));
            CHECK(GetRawHex(viewer.GetFigureHex()) == west);
            CHECK_FALSE(viewer.IsFigureBlocked());

            // The pixel offset inside the west hex does not make it a footprint hex either
            REQUIRE(viewer.SetFigureHexOffset(ipos32 {10, 0}));
            CHECK(GetRawHex(viewer.GetFigureHex()) == west);
            CHECK_FALSE(viewer.IsFigureBlocked());
        }
    }
}

TEST_CASE("GeometryViewerSortsAnOffsetFigureByItsHex")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    hstring bench_proto {harness.Picture(GEOMETRY_BENCH)};

    viewer.Select(bench_proto, mdir {0});

    vector<ItemStrip> strips {GetCurrentStrips(viewer, bench_pic)};
    REQUIRE(strips.size() == 2);

    vector<int32_t> rows {GetStripRows(strips)};
    int32_t min_row {*std::ranges::min_element(rows)};

    // The hex nearest to the main one on the row just behind the strips
    ipos32 behind {FindNearestGridOffset([&](int32_t row) { return row == min_row - 1; })};

    viewer.SetFigureShown(true);
    viewer.SetFigureHex(behind);

    auto figure_key = [&]() {
        for (const GeometryViewerDrawEntry& entry : viewer.GetDrawOrder()) {
            if (entry.Kind == GeometryViewerDrawKind::Figure) {
                return entry.Key;
            }
        }

        FAIL("The draw order has no figure");

        return uint64_t {};
    };

    REQUIRE(viewer.GetDrawOrder().front().Kind == GeometryViewerDrawKind::Figure);
    CHECK(figure_key() == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, ToMapHex(GetRawHex(behind)), 0));

    SECTION("AnOffsetInsideTheHexLeavesTheOrderAlone")
    {
        uint64_t key {figure_key()};

        // The figure stands lower on the screen than the strips do, and still counts as the one behind them
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, GameSettings::MAP_HEX_HEIGHT / 2 - 1}));

        CHECK(viewer.GetFigureHex() == behind);
        CHECK(figure_key() == key);
        CHECK(viewer.GetDrawOrder().front().Kind == GeometryViewerDrawKind::Figure);

        harness.Frame(2);
    }

    SECTION("AnOffsetThatCrossesTheBorderSortsByTheNewHex")
    {
        REQUIRE(viewer.SetFigureHexOffset(ipos32 {0, -GameSettings::MAP_HEX_HEIGHT / 2 - 1}));

        CHECK(viewer.GetFigureHex() != behind);
        CHECK(figure_key() == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, ToMapHex(GetRawHex(viewer.GetFigureHex())), 0));
        CHECK(viewer.GetDrawOrder().front().Kind == GeometryViewerDrawKind::Figure);

        // Dragging down past the border brings it to a row of the strips and then in front of them
        // The grab is by the upper body, which the item does not reach
        ipos32 foot {GetFigureFoot(viewer)};
        REQUIRE(viewer.GrabFigureAt(ipos32 {foot.x, foot.y - 40}));
        REQUIRE(viewer.DragFigureTo(ipos32 {foot.x, foot.y - 40 + 3 * GameSettings::MAP_HEX_LINE_HEIGHT}));
        viewer.ReleaseFigure();

        CHECK(figure_key() == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, ToMapHex(GetRawHex(viewer.GetFigureHex())), 0));
        CHECK(GetOffsetRow(viewer.GetFigureHex()) > min_row - 1);
        CHECK(viewer.GetDrawOrder().back().Kind == GeometryViewerDrawKind::Figure);

        harness.Frame(2);
    }
}

TEST_CASE("GeometryViewerMarksTheFigureInsideTheEffectiveFootprint")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};
    MapperEngine& mapper {harness.Mapper()};

    hstring bench_proto {harness.Picture(GEOMETRY_BENCH)};
    viewer.Select(bench_proto, mdir {0});
    viewer.SetFigureShown(true);

    ipos32 origin {SpriteGeometryOverlay::VirtualHex};
    auto geometry {viewer.GetResolvedGeometry()};
    REQUIRE(geometry);

    // Angle 0 of the bench claims the main hex and its east neighbour
    vector<ipos32> hexes {SpriteGeometryHelper::GetWalkOrder(geometry->Angles[0].MultihexLines, origin)};
    REQUIRE(hexes.size() == 2);

    SECTION("EveryHexOfTheFootprintBlocksTheFigure")
    {
        for (const ipos32& hex : hexes) {
            viewer.SetFigureHex(ipos32 {hex.x - origin.x, hex.y - origin.y});

            CHECK(viewer.IsFigureBlocked());
        }

        ipos32 west {origin};
        GeometryHelper::MoveHexByDirUnsafe(west, hdir::West);
        viewer.SetFigureHex(ipos32 {west.x - origin.x, west.y - origin.y});

        CHECK_FALSE(viewer.IsFigureBlocked());

        // A frame draws the crossed-out hex and the one that is free
        harness.Frame(2);
    }

    SECTION("TheMarkFollowsTheAngleOfTheItem")
    {
        viewer.SetFigureHex(ipos32 {hexes[1].x - origin.x, hexes[1].y - origin.y});

        REQUIRE(viewer.IsFigureBlocked());

        // At the angle 60 the bench turns away from the east neighbour
        viewer.SelectAngle(1);

        vector<ipos32> turned {SpriteGeometryHelper::GetWalkOrder(geometry->Angles[1].MultihexLines, origin)};

        CHECK(viewer.IsFigureBlocked() == (std::ranges::find(turned, hexes[1]) != turned.end()));
    }

    SECTION("TheMarkFollowsTheOverrideOfThePrototypeAndNotTheBakedFootprint")
    {
        hstring override_proto {harness.Picture(GEOMETRY_BENCH_OVERRIDE)};
        viewer.Select(override_proto, mdir {0});

        ipos32 west {origin};
        GeometryHelper::MoveHexByDirUnsafe(west, hdir::West);

        // The override claims the west neighbour and not the east one that the baked footprint holds
        viewer.SetFigureHex(ipos32 {west.x - origin.x, west.y - origin.y});

        CHECK(viewer.IsFigureBlocked());

        viewer.SetFigureHex(ipos32 {hexes[1].x - origin.x, hexes[1].y - origin.y});

        CHECK_FALSE(viewer.IsFigureBlocked());
    }

    SECTION("ATryOnThatGrowsTheFootprintBlocksTheNewHexes")
    {
        hstring wide_pic {harness.Picture(BakerTests::WIDE_STRIP_SPRITE_PATH)};
        auto wide_geometry {mapper.GetSpriteGeometry(wide_pic)};
        REQUIRE(wide_geometry);

        viewer.Select(bench_proto, mdir {0});
        viewer.SetTryOnEnabled(true);
        viewer.SetTryOnBox(wide_geometry->Box);
        REQUIRE(viewer.GetAngleDiffs()[0].Added.size() == 1);

        ipos32 added {viewer.GetAngleDiffs()[0].Added.front()};
        viewer.SetFigureHex(added);

        CHECK(viewer.IsFigureBlocked());

        viewer.ResetTryOn();

        CHECK_FALSE(viewer.IsFigureBlocked());
    }
}

TEST_CASE("GeometryViewerDrawsTheFigureAndTheItemStripsInTheClientOrder")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    hstring bench_pic {harness.Picture(BakerTests::STRIP_SPRITE_PATH)};
    hstring bench_proto {harness.Picture(GEOMETRY_BENCH)};

    viewer.Select(bench_proto, mdir {0});

    vector<ItemStrip> strips {GetCurrentStrips(viewer, bench_pic)};
    REQUIRE(strips.size() == 2);

    vector<int32_t> rows {GetStripRows(strips)};
    int32_t min_row {*std::ranges::min_element(rows)};
    int32_t max_row {*std::ranges::max_element(rows)};

    SECTION("WithoutAFigureOnlyTheItemIsInTheOrder")
    {
        REQUIRE(viewer.GetDrawOrder().size() == 2);
        CHECK(GetEntryKinds(viewer.GetDrawOrder()) == vector<GeometryViewerDrawKind> {GeometryViewerDrawKind::ItemStrip, GeometryViewerDrawKind::ItemStrip});

        harness.Frame(2);
    }

    SECTION("AFigureOnARowBehindTheItemIsDrawnBeforeEveryStrip")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(FindGridOffset([&](int32_t row) { return row < min_row; }));

        const auto& order {viewer.GetDrawOrder()};

        REQUIRE(order.size() == 3);
        CHECK(order.front().Kind == GeometryViewerDrawKind::Figure);
        CHECK(order[1].Kind == GeometryViewerDrawKind::ItemStrip);
        CHECK(order[2].Kind == GeometryViewerDrawKind::ItemStrip);

        harness.Frame(2);
    }

    SECTION("AFigureOnARowInFrontOfTheItemIsDrawnAfterEveryStrip")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(FindGridOffset([&](int32_t row) { return row > max_row; }));

        const auto& order {viewer.GetDrawOrder()};

        REQUIRE(order.size() == 3);
        CHECK(order[0].Kind == GeometryViewerDrawKind::ItemStrip);
        CHECK(order[1].Kind == GeometryViewerDrawKind::ItemStrip);
        CHECK(order.back().Kind == GeometryViewerDrawKind::Figure);

        harness.Frame(2);
    }

    SECTION("TheStripsOfTheBenchShareOneRowSoNoRowLiesBetweenThem")
    {
        // The bench lies along a row, so a figure is either behind both strips or in front of both
        CHECK(min_row == max_row);
    }

    SECTION("OnTheSameRowTheKeyOfTheClientDecidesNotTheHexColumn")
    {
        // A hex on the row of the first strip, some columns to its left, where a critter is still drawn in front of an item
        ipos32 strip_hex {numeric_cast<int32_t>(strips[0].Hex.x), numeric_cast<int32_t>(strips[0].Hex.y)};
        ipos32 left_hex {strip_hex.x - 2, strip_hex.y + 1};

        REQUIRE(GeometryHelper::GetHexScreenRow(ToMapHex(left_hex)) == GeometryHelper::GetHexScreenRow(strips[0].Hex));

        viewer.SetFigureShown(true);
        viewer.SetFigureHex(ipos32 {left_hex.x - SpriteGeometryOverlay::VirtualHex.x, left_hex.y - SpriteGeometryOverlay::VirtualHex.y});

        const auto& order {viewer.GetDrawOrder()};
        REQUIRE(order.size() == 3);

        // Every entry carries the key of the client for its hex and slot, and the order is that of the keys
        for (const GeometryViewerDrawEntry& entry : order) {
            if (entry.Kind == GeometryViewerDrawKind::Figure) {
                CHECK(entry.Key == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, ToMapHex(left_hex), 0));
            }
            else {
                CHECK(entry.Key == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, strips[entry.StripIndex].Hex, 0));
            }
        }

        CHECK(std::ranges::is_sorted(order, [](const GeometryViewerDrawEntry& left, const GeometryViewerDrawEntry& right) { return left.Key < right.Key; }));

        // The critter slot is nearer than the item slot, so on the row of a strip the figure follows it
        size_t figure_position {0};
        size_t strip_position {0};

        for (size_t i {0}; i < order.size(); i++) {
            if (order[i].Kind == GeometryViewerDrawKind::Figure) {
                figure_position = i;
            }
            else if (order[i].StripIndex == 0) {
                strip_position = i;
            }
        }

        CHECK(figure_position > strip_position);
    }

    SECTION("ATileAndAFlatItemAreDrawnWholeUnderACritterWhateverItsRow")
    {
        viewer.SetFigureShown(true);
        viewer.SetFigureHex(FindGridOffset([&](int32_t row) { return row < min_row; }));

        for (auto [proto_name, item_order] : {pair<string_view, DrawOrderType> {GEOMETRY_BENCH_TILE, DrawOrderType::Tile}, pair<string_view, DrawOrderType> {GEOMETRY_BENCH_FLAT, DrawOrderType::FlatItemPreLight}}) {
            INFO(proto_name);

            viewer.Select(harness.Picture(proto_name), mdir {0});

            const auto& order {viewer.GetDrawOrder()};

            // The selection keeps the figure where it stands, so it is behind the item here and is still drawn over it
            REQUIRE(order.size() == 2);
            CHECK(order[0].Kind == GeometryViewerDrawKind::Item);
            CHECK(order[0].Key == MapSpriteList::MakeDrawOrderPos(item_order, ToMapHex(SpriteGeometryOverlay::VirtualHex), 0));
            CHECK(order[1].Kind == GeometryViewerDrawKind::Figure);

            harness.Frame(2);
        }
    }

    SECTION("APictureWithoutAPrototypeIsCutByTheBakedStrips")
    {
        viewer.Select(bench_pic);
        viewer.SetFigureShown(true);

        CHECK(viewer.GetDrawOrder().size() == 3);
    }
}

TEST_CASE("GeometryViewerBuildDrawOrderUsesTheClientKey")
{
    mpos item_hex {50, 50};
    vector<ItemStrip> strips {};
    strips.emplace_back(ItemStrip {.Hex = mpos {50, 50}, .Left = std::numeric_limits<int32_t>::min(), .Right = 0});
    strips.emplace_back(ItemStrip {.Hex = mpos {52, 49}, .Left = 0, .Right = 40});
    strips.emplace_back(ItemStrip {.Hex = mpos {54, 48}, .Left = 40, .Right = std::numeric_limits<int32_t>::max()});

    SECTION("WithoutAFigureEveryStripKeepsItsOwnKey")
    {
        auto order {GeometryViewer::BuildDrawOrder(DrawOrderType::Item, 3, strips, std::nullopt)};

        REQUIRE(order.size() == 3);

        for (const GeometryViewerDrawEntry& entry : order) {
            CHECK(entry.Kind == GeometryViewerDrawKind::ItemStrip);
            CHECK(entry.Key == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Item, strips[entry.StripIndex].Hex, 3));
        }

        CHECK(std::ranges::is_sorted(order, [](const GeometryViewerDrawEntry& left, const GeometryViewerDrawEntry& right) { return left.Key < right.Key; }));
    }

    SECTION("AnItemWithoutStripsIsOneWholeEntryAtTheItemHex")
    {
        auto order {GeometryViewer::BuildDrawOrder(DrawOrderType::FlatItemAfterLight, -2, {}, mpos {40, 60})};

        REQUIRE(order.size() == 2);
        CHECK(order[0].Kind == GeometryViewerDrawKind::Item);
        CHECK(order[0].Key == MapSpriteList::MakeDrawOrderPos(DrawOrderType::FlatItemAfterLight, item_hex, -2));
        CHECK(order[1].Kind == GeometryViewerDrawKind::Figure);
        CHECK(order[1].Key == MapSpriteList::MakeDrawOrderPos(DrawOrderType::Critter, mpos {40, 60}, 0));
    }

    SECTION("TheSlotOutranksTheSubLayerAndTheRowOutranksTheSlot")
    {
        // On one row a critter follows an item whatever the sub-layer of the item
        auto same_row {GeometryViewer::BuildDrawOrder(DrawOrderType::Item, std::numeric_limits<int8_t>::max(), strips, mpos {48, 51})};

        REQUIRE(GeometryHelper::GetHexScreenRow(mpos {48, 51}) == GeometryHelper::GetHexScreenRow(strips[0].Hex));
        REQUIRE(same_row.size() == 4);
        CHECK(same_row.back().Kind == GeometryViewerDrawKind::Figure);

        // On a row behind it goes first, and on a row in front it goes last
        auto behind {GeometryViewer::BuildDrawOrder(DrawOrderType::Item, std::numeric_limits<int8_t>::min(), strips, mpos {50, 40})};
        auto in_front {GeometryViewer::BuildDrawOrder(DrawOrderType::Item, std::numeric_limits<int8_t>::min(), strips, mpos {50, 60})};

        CHECK(behind.front().Kind == GeometryViewerDrawKind::Figure);
        CHECK(in_front.back().Kind == GeometryViewerDrawKind::Figure);
    }

    SECTION("AFigureOnARowBetweenTwoStripsIsDrawnBetweenThem")
    {
        // A strip on each of two rows (75 and 77) and a figure on the row between
        vector<ItemStrip> rows {};
        rows.emplace_back(ItemStrip {.Hex = mpos {50, 50}, .Left = std::numeric_limits<int32_t>::min(), .Right = 0});
        rows.emplace_back(ItemStrip {.Hex = mpos {50, 52}, .Left = 0, .Right = std::numeric_limits<int32_t>::max()});

        auto order {GeometryViewer::BuildDrawOrder(DrawOrderType::Item, 0, rows, mpos {50, 51})};

        REQUIRE(order.size() == 3);
        CHECK(order[0].Kind == GeometryViewerDrawKind::ItemStrip);
        CHECK(order[0].StripIndex == 0);
        CHECK(order[1].Kind == GeometryViewerDrawKind::Figure);
        CHECK(order[2].Kind == GeometryViewerDrawKind::ItemStrip);
        CHECK(order[2].StripIndex == 1);
    }

    SECTION("AnItemSlotBehindTheCrittersKeepsTheItemFirstAndARoofKeepsItLast")
    {
        auto tile {GeometryViewer::BuildDrawOrder(DrawOrderType::Tile, 0, {}, mpos {50, 30})};
        auto roof {GeometryViewer::BuildDrawOrder(DrawOrderType::Roof, 0, {}, mpos {50, 70})};

        REQUIRE(tile.size() == 2);
        REQUIRE(roof.size() == 2);
        CHECK(tile[0].Kind == GeometryViewerDrawKind::Item);
        CHECK(roof[1].Kind == GeometryViewerDrawKind::Item);
    }
}

TEST_CASE("GeometryViewerKeepsTheFigureInTheSettingsStore")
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

    hstring critter_proto {mapper->Hashes.to_hashed_string(CRITTER_A)};

    SECTION("TheFigureComesBack")
    {
        ipos32 moved {GetGridOffsets().front()};

        {
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
            viewer.Select(mapper->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH));
            viewer.SetFigureShown(true);
            viewer.SelectFigureProto(critter_proto);
            viewer.SetFigureDir(5);
            viewer.SetFigureHex(moved);
            REQUIRE(viewer.SetFigureHexOffset(ipos32 {-9, 4}));
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK(restored.IsFigureShown());
        CHECK(restored.GetFigureProto() == critter_proto);
        CHECK(restored.GetFigureDir() == 5);
        CHECK(restored.GetFigureHex() == moved);
        CHECK(restored.GetFigureHexOffset() == ipos32 {-9, 4});

        // The restored selection draws with the figure in its order
        CHECK(restored.GetDrawOrder().size() == 3);
    }

    SECTION("AHiddenFigureComesBackHidden")
    {
        {
            GeometryViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};
            viewer.SelectFigureProto(critter_proto);
            viewer.SaveSettings();
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK_FALSE(restored.IsFigureShown());
        CHECK(restored.GetFigureProto() == critter_proto);
    }

    SECTION("AMissingPrototypeAndAHexOffTheGridFallBackSafely")
    {
        {
            SettingsStorage store {"GeometryViewer"};
            store.SetBool("FigureShown", true);
            store.SetString("FigureProto", "RemovedCritter");
            store.SetInt("FigureDir", 17);
            store.SetInt("FigureHexX", 4000);
            store.SetInt("FigureHexY", -4000);
            store.SetInt("FigureOffsetX", 9);
            store.SetInt("FigureOffsetY", 3);
        }

        GeometryViewer defaults {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        // The silhouette stands where a fresh figure does, and the direction wraps into range
        CHECK(defaults.IsFigureShown());
        CHECK_FALSE(defaults.GetFigureProto());
        CHECK_FALSE(defaults.HasFigureSprite());
        CHECK(GeometryHelper::GetDistance(SpriteGeometryOverlay::VirtualHex, GetRawHex(defaults.GetFigureHex())) == GeometryViewer::DefaultFigureDistance);
        CHECK(defaults.GetFigureHexOffset() == ipos32 {});
        CHECK(defaults.GetFigureDir() == 17 % GameSettings::MAP_DIR_COUNT);

        defaults.Select(mapper->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH));
        defaults.SetVisible(true);
        defaults.SetFillViewport(true);

        for (int32_t frame {0}; frame < 3; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(defaults.Draw());
            ImGui::Render();
        }
    }

    SECTION("AnOffsetPastTheBorderOfItsHexIsNormalizedWhenItIsRead")
    {
        {
            SettingsStorage store {"GeometryViewer"};
            store.SetBool("FigureShown", true);
            store.SetInt("FigureHexX", 1);
            store.SetInt("FigureHexY", 0);
            store.SetInt("FigureOffsetX", 40);
            store.SetInt("FigureOffsetY", -13);
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        auto [expected_hex, expected_offset] {NormalizeLikeTheClient(ipos32 {1, 0}, ipos32 {40, -13})};

        CHECK(restored.GetFigureHex() == expected_hex);
        CHECK(restored.GetFigureHexOffset() == expected_offset);
        CHECK(restored.GetFigureHex() != ipos32 {1, 0});

        // The figure stands where the saved position was
        ipos32 start_center {GetHexCenter(ipos32 {1, 0})};

        CHECK(GetFigureFoot(restored) == ipos32 {start_center.x + 40, start_center.y - 13});
    }

    SECTION("AnOffsetThatCannotBeKeptFallsBackToTheCentreOfItsHex")
    {
        ipos32 edge {GetGridOffsets().front()};

        {
            SettingsStorage store {"GeometryViewer"};
            store.SetBool("FigureShown", true);
            store.SetInt("FigureHexX", numeric_cast<int64_t>(edge.x));
            store.SetInt("FigureHexY", numeric_cast<int64_t>(edge.y));
            store.SetInt("FigureOffsetX", 5000000000);
            store.SetInt("FigureOffsetY", -5000000000);
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK(restored.GetFigureHex() == edge);
        CHECK(restored.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("ASavedStateWithoutAnOffsetStandsOnTheCentreOfItsHex")
    {
        ipos32 saved {GetGridOffsets().back()};

        {
            SettingsStorage store {"GeometryViewer"};
            store.SetInt("FigureHexX", numeric_cast<int64_t>(saved.x));
            store.SetInt("FigureHexY", numeric_cast<int64_t>(saved.y));
        }

        GeometryViewer restored {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK(restored.GetFigureHex() == saved);
        CHECK(restored.GetFigureHexOffset() == ipos32 {});
    }

    SECTION("TheDefaultsApplyWithoutAStore")
    {
        GeometryViewer fresh {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames};

        CHECK(fresh.GetFigureHexOffset() == ipos32 {});
        CHECK_FALSE(fresh.IsFigureShown());
        CHECK_FALSE(fresh.GetFigureProto());
        CHECK(fresh.GetFigureDir() == GeometryViewer::DefaultFigureDir);
    }
}

TEST_CASE("GeometryViewerFitsTheFigureIntoTheShownBounds")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));

    irect32 without {viewer.GetShownBounds()};

    viewer.SetFigureShown(true);
    viewer.SetFigureHex(GetGridOffsets().back());

    irect32 with {viewer.GetShownBounds()};
    ipos32 centre {GeometryHelper::GetHexOffset(SpriteGeometryOverlay::VirtualHex, GetRawHex(viewer.GetFigureHex()))};

    // The silhouette stands on the centre of its hex and is taller than the hex
    CHECK(with.x <= without.x);
    CHECK(with.width * with.height > without.width * without.height);
    CHECK(with.x <= centre.x);
    CHECK(with.x + with.width >= centre.x);
    CHECK(with.y <= centre.y - 40);
    CHECK(with.y + with.height >= centre.y);

    // The offset inside the hex moves the figure, and the bounds follow it
    REQUIRE(viewer.SetFigureHexOffset(ipos32 {14, 0}));
    REQUIRE(viewer.GetFigureHex() == GetGridOffsets().back());

    irect32 shifted {viewer.GetShownBounds()};

    CHECK(shifted.x + shifted.width >= centre.x + 14 + 10);

    REQUIRE(viewer.SetFigureHexOffset(ipos32 {}));

    viewer.ResetView();
    harness.Frame(2);

    ipos32 foot {viewer.ToView(centre)};

    CHECK(foot.x >= 0);
    CHECK(foot.x <= GeometryViewer::ViewSize.width);
    CHECK(foot.y >= 0);
    CHECK(foot.y <= GeometryViewer::ViewSize.height);
}

TEST_CASE("GeometryViewerSelectsAFigureCritterByFilter")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
    viewer.SetFigureShown(true);

    CHECK(viewer.GetFilteredCritterProtos() == viewer.GetCritterProtos());

    viewer.SetFigureFilter("coveragecritter");

    REQUIRE(viewer.GetFilteredCritterProtos().size() == 1);
    CHECK(viewer.GetFilteredCritterProtos().front().as_str() == CRITTER_A);

    viewer.SetFigureFilter("no such critter");

    CHECK(viewer.GetFilteredCritterProtos().empty());

    viewer.SetFigureFilter("");

    CHECK(viewer.GetFilteredCritterProtos() == viewer.GetCritterProtos());

    // The panel draws with the figure on and with a critter chosen
    viewer.SelectFigureProto(harness.Picture(CRITTER_A));
    harness.Frame(3);
}

#if FO_HAVE_AGENT_VIEWERS
TEST_CASE("GeometryViewerAgentSelectTakesAMapDirectionIndex")
{
    using namespace AgentHostTests;

    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    AgentHost host {AgentScope::All};
    viewer.RegisterAgentTools(host);

    AgentHostConfig config {};
    config.AppRole = "Viewers";
    config.AppName = "GeometryViewerTest";
    config.Host = "127.0.0.1";
    host.Start(std::move(config));

    AgentTestClient client {host.GetPort()};
    GetAgentTestResult(client.Initialize());

    nlohmann::json tools {};
    tools = GetAgentTestResult(client.Call("tools/list", nlohmann::json::object()))["tools"];
    auto select_it {std::ranges::find_if(tools, [](const nlohmann::json& tool) { return tool["name"] == "viewer.select"; })};
    REQUIRE(select_it != tools.end());
    CHECK((*select_it)["inputSchema"]["properties"]["dir"]["maximum"] == GameSettings::MAP_DIR_COUNT - 1);

    // The index names the map direction, not a degree: the second direction is 90 degrees on hexagonal maps
    nlohmann::json queued {};
    queued = GetAgentTestResult(client.Call("tools/call", {{"name", "viewer.select"}, {"arguments", {{"proto", GEOMETRY_BENCH}, {"dir", 1}}}, {"waitMs", 0}}));
    REQUIRE(queued["status"] == "queued");
    host.DispatchMainLoop();

    nlohmann::json completed {};
    completed = GetAgentTestResult(client.Call("operations/get", {{"operationId", queued["operationId"]}}));
    REQUIRE(completed["status"] == "completed");

    mdir expected {hdir {1}};
    CHECK(viewer.GetSelectedProto().as_str() == GEOMETRY_BENCH);
    CHECK(viewer.GetSelectedDir() == expected);
    CHECK(completed["result"]["dir"] == expected.angle());
    CHECK(FindRow(viewer.GetInfoRows(), "Set angle") == strex("{}", expected.angle()).str());

    CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "viewer.select"}, {"arguments", {{"proto", GEOMETRY_BENCH}, {"dir", GameSettings::MAP_DIR_COUNT}}}})) == -32602);

    host.Stop();
}

TEST_CASE("GeometryViewerCaptureTargetRecordsTheRendererOrientation")
{
    ViewerHarness harness {};
    GeometryViewer& viewer {harness.Viewer()};

    CHECK_FALSE(viewer.GetAgentCaptureTexture());

    viewer.Select(harness.Picture(BakerTests::STRIP_SPRITE_PATH));
    harness.Frame(2);

    // frontend.capture flips a bottom-up target by this flag, as the preview does, so a capture shows the preview upright
    nptr<const RenderTexture> target {viewer.GetAgentCaptureTexture()};
    REQUIRE(target);
    CHECK(target->FlippedHeight == GetApp()->Render.IsRenderTargetFlipped());
}
#endif

FO_END_NAMESPACE
