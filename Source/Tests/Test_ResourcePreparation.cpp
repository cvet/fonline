//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ `
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <aka.cvet@gmail.com>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Client.h"
#include "DefaultSprites.h"
#include "MapLoader.h"
#include "MapView.h"
#include "ResourceManager.h"
#include "ResourcePreparation.h"
#include "Test_BakerHelpers.h"
#include "Test_ClientEngineHelpers.h"

FO_BEGIN_NAMESPACE

struct PreparationInput
{
    ResourcePreparation::Key Identity {};
    vector<uint8_t> Bytes {};
};

class PreparationFailingSource final : public DataSource
{
public:
    explicit PreparationFailingSource(std::string diagnostic) :
        _diagnostic {std::move(diagnostic)}
    {
    }

    [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
    [[nodiscard]] auto GetPackName() const -> string_view override { return "PreparationFailure"; }
    [[nodiscard]] auto IsFileExists(string_view) const -> bool override { return true; }
    [[nodiscard]] auto GetFileInfo(string_view, size_t&, uint64_t&) const -> bool override { return true; }
    [[nodiscard]] auto OpenFile(string_view, size_t&, uint64_t&) const -> unique_del_nptr<const uint8_t> override { throw std::logic_error(_diagnostic); }
    [[nodiscard]] auto GetFileNames(string_view, bool, string_view) const -> vector<string> override { return {}; }
    [[nodiscard]] auto CanReadConcurrently() const -> bool override { return true; }

private:
    std::string _diagnostic;
};

// Every file gets a source of its own, because a source must not change while a worker reads from it
class PreparationFiles final
{
public:
    auto Add(string_view path, vector<uint8_t> bytes) -> FileHeader
    {
        size_t size = bytes.size();
        auto source = safe_alloc::make_unique<BakerTests::MemoryDataSource>("Preparation");
        source->AddFile(path, std::move(bytes));
        return Mount(path, size, std::move(source));
    }

    auto AddFailing(string_view path, size_t size, std::string diagnostic) -> FileHeader { return Mount(path, size, safe_alloc::make_unique<PreparationFailingSource>(std::move(diagnostic))); }

private:
    auto Mount(string_view path, size_t size, unique_ptr<DataSource> source) -> FileHeader
    {
        _sources.emplace_back(std::move(source));
        return FileHeader {path, size, 0, _sources.back().as_ptr()};
    }

    vector<unique_ptr<DataSource>> _sources {};
};

static auto RequestPreparation(ResourcePreparation& lane, PreparationFiles& files, PreparationInput input) -> ResourcePreparation::RequestResult
{
    auto header = files.Add(input.Identity.Path, std::move(input.Bytes));
    return lane.Request(std::move(input.Identity), std::move(header));
}

static auto MakePreparationInput(string path, ucolor pixel = {17, 29, 43, 255}, uint64_t generation = 1) -> PreparationInput
{
    PreparationInput input;
    input.Identity = {std::move(path), ResourcePreparation::Kind::Sprite, 1, generation, 1};
    data_writer writer {input.Bytes};
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length

    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint32_t>(uint32_t {80});

    writer.write<uint32_t>(uint32_t {80});
    writer.write<int32_t>(int32_t {3});
    writer.write<int32_t>(int32_t {-2});
    writer.write<int16_t>(int16_t {0});
    writer.write<int16_t>(int16_t {0});
    writer.write<uint8_t>(uint8_t {0});

    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<ucolor>(pixel);
    writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    return input;
}

static auto MakePreparationDirections(const vector<vector<uint32_t>>& timelines, bool shared_frames) -> vector<uint8_t>
{
    vector<uint8_t> bytes;
    data_writer writer {bytes};
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(numeric_cast<uint8_t>(timelines.size()));
    writer.write<uint16_t>(uint16_t {0}); // Effect path length

    for (size_t direction_index = 0; direction_index < timelines.size(); direction_index++) {
        uint64_t total_duration = 0;

        for (uint32_t duration : timelines[direction_index]) {
            total_duration += duration;
        }

        writer.write<uint16_t>(numeric_cast<uint16_t>(timelines[direction_index].size()));
        writer.write<uint32_t>(numeric_cast<uint32_t>(total_duration));

        for (size_t frame_index = 0; frame_index < timelines[direction_index].size(); frame_index++) {
            bool shared = shared_frames && frame_index != 0;

            writer.write<uint32_t>(timelines[direction_index][frame_index]);
            writer.write<int32_t>(numeric_cast<int32_t>(direction_index));
            writer.write<int32_t>(-numeric_cast<int32_t>(frame_index));
            writer.write<int16_t>(int16_t {1});
            writer.write<int16_t>(int16_t {-1});

            if (shared) {
                writer.write<uint8_t>(uint8_t {1});
                writer.write<uint16_t>(uint16_t {0});
            }
            else {
                writer.write<uint8_t>(uint8_t {0});
                writer.write<uint16_t>(uint16_t {1});
                writer.write<uint16_t>(uint16_t {1});
                writer.write<ucolor>(ucolor {numeric_cast<uint8_t>(direction_index + 1), numeric_cast<uint8_t>(frame_index + 1), 0, 255});
                writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
            }
        }
    }

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    return bytes;
}

static auto MakeExpandedPreparationInput() -> PreparationInput
{
    constexpr uint16_t frame_count = 65535;
    constexpr uint32_t frame_duration = 40;
    constexpr uint32_t direction_duration = uint32_t {frame_count} * frame_duration;

    PreparationInput input;
    input.Identity = {"expanded.png", ResourcePreparation::Kind::Sprite, 1, 1, 1};
    data_writer writer {input.Bytes};
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {2});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length

    for (uint8_t direction_index = 0; direction_index < 2; direction_index++) {
        writer.write<uint16_t>(frame_count);
        writer.write<uint32_t>(direction_duration);

        for (uint16_t frame_index = 0; frame_index < frame_count; frame_index++) {
            writer.write<uint32_t>(frame_duration);
            writer.write<int32_t>(int32_t {0});
            writer.write<int32_t>(int32_t {0});
            writer.write<int16_t>(int16_t {0});
            writer.write<int16_t>(int16_t {0});

            if (frame_index == 0) {
                writer.write<uint8_t>(uint8_t {0});
                writer.write<uint16_t>(uint16_t {1});
                writer.write<uint16_t>(uint16_t {1});
                writer.write<ucolor>(ucolor {17, 29, 43, 255});
                writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
            }
            else {
                writer.write<uint8_t>(uint8_t {1});
                writer.write<uint16_t>(uint16_t {0});
            }
        }
    }

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    return input;
}

class PreparationDecodeGate final
{
public:
    PreparationDecodeGate() :
        _enteredFuture {_entered.get_future()},
        _releaseFuture {_release.get_future().share()}
    {
    }

    [[nodiscard]] auto WaitEntered() -> bool { return _enteredFuture.wait_for(std::chrono::seconds {10}) == std::future_status::ready; }

    [[nodiscard]] auto GetCalls() const -> size_t { return _calls.load(); }

    void Enter()
    {
        if (_calls.fetch_add(1) == 0) {
            _entered.set_value();
        }

        if (_releaseFuture.wait_for(std::chrono::seconds {10}) != std::future_status::ready) {
            throw WorkSchedulerException("Preparation test release deadline expired");
        }
    }

    void Open() noexcept
    {
        if (!_opened.exchange(true)) {
            _release.set_value();
        }
    }

private:
    std::promise<void> _entered {};
    std::promise<void> _release {};
    std::future<void> _enteredFuture;
    std::shared_future<void> _releaseFuture;
    std::atomic<size_t> _calls {};
    std::atomic<bool> _opened {};
};

TEST_CASE("ResourcePreparationAdmissionCoalescesAndRetainsCompletedReservations", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    ResourcePreparation::Limits limits;
    limits.Requests = 2;
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, limits, [gate](const_span<uint8_t> bytes) mutable {
                                  gate->Enter();
                                  return ReadSpriteResource(bytes);
                              }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    auto input = MakePreparationInput("first.png");
    auto key = input.Identity;
    auto first = RequestPreparation(lane, files, std::move(input));
    REQUIRE(first.Status == ResourcePreparation::Admission::Accepted);
    REQUIRE(gate->WaitEntered());
    CHECK(lane.Poll(first.Ticket) == ResourcePreparation::Completion::Pending);
    CHECK(lane.FindRequest(key) == first.Ticket);

    auto duplicate = RequestPreparation(lane, files, MakePreparationInput("first.png"));
    CHECK(duplicate.Status == ResourcePreparation::Admission::Coalesced);
    CHECK(duplicate.Ticket == first.Ticket);
    auto second = RequestPreparation(lane, files, MakePreparationInput("second.png"));
    REQUIRE(second.Status == ResourcePreparation::Admission::Accepted);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("full.png")).Status == ResourcePreparation::Admission::Full);
    size_t reserved = lane.GetDiagnostics().ReservedBytes;
    CHECK(reserved > 0);

    gate->Open();
    lane.Drain();
    CHECK(gate->GetCalls() == 2);
    CHECK(lane.GetDiagnostics().Outstanding == 2);
    CHECK(lane.GetDiagnostics().ReservedBytes == reserved);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("still-full.png")).Status == ResourcePreparation::Admission::Full);

    // A finished request keeps its slot, but its charge shrinks to the decoded data
    size_t trimmed = lane.GetDiagnostics().ReservedBytes;
    CHECK(trimmed > 0);
    CHECK(trimmed < reserved);
    bool published = false;
    CHECK(lane.Consume(first.Ticket, [&](SpriteResourceData&& data) {
        published = true;
        CHECK(lane.GetDiagnostics().ReservedBytes == trimmed);
        REQUIRE(data.Directions.size() == 1);
        REQUIRE(data.Directions[0].Frames.size() == 1);
        const auto& frame = data.Directions[0].Frames[0];
        CHECK(frame.Offset == ipos32 {3, -2});
        CHECK(frame.NextOffset == ipos32 {0, 0});
        CHECK(frame.Size == isize32 {1, 1});
        CHECK(frame.Duration == timespan {std::chrono::milliseconds {80}});

        REQUIRE(frame.Pixels.size() == 1);
        CHECK(frame.Pixels[0] == ucolor {17, 29, 43, 255});
    }));
    CHECK(published);
    CHECK(lane.Poll(first.Ticket) == ResourcePreparation::Completion::Stale);
    CHECK(lane.GetDiagnostics().ReservedBytes < trimmed);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("replacement.png")).Status == ResourcePreparation::Admission::Accepted);
}

TEST_CASE("ResourcePreparationCancelledGenerationCannotReleaseActiveReservation", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation-cancel", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    ResourcePreparation::Limits limits;
    limits.Requests = 2;
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, limits, [gate](const_span<uint8_t> bytes) mutable {
                                  gate->Enter();
                                  return ReadSpriteResource(bytes);
                              }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    auto active = RequestPreparation(lane, files, MakePreparationInput("same.png"));
    REQUIRE(active.Status == ResourcePreparation::Admission::Accepted);
    REQUIRE(gate->WaitEntered());
    size_t active_reservation = lane.GetDiagnostics().ReservedBytes;
    auto queued = RequestPreparation(lane, files, MakePreparationInput("queued.png"));
    REQUIRE(queued.Status == ResourcePreparation::Admission::Accepted);

    lane.CancelGeneration(1);
    CHECK(lane.GetDiagnostics().ReservedBytes == active_reservation);
    CHECK(lane.GetDiagnostics().Outstanding == 1);
    CHECK(lane.Poll(active.Ticket) == ResourcePreparation::Completion::Cancelled);
    CHECK(gate->GetCalls() == 1);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("same.png")).Status == ResourcePreparation::Admission::Stale);
    auto current = RequestPreparation(lane, files, MakePreparationInput("same.png", {201, 19, 7, 255}, 2));
    REQUIRE(current.Status == ResourcePreparation::Admission::Accepted);
    CHECK(current.Ticket != active.Ticket);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("full.png", {}, 2)).Status == ResourcePreparation::Admission::Full);

    gate->Open();
    lane.Drain();
    CHECK(gate->GetCalls() == 2);
    CHECK(lane.Poll(active.Ticket) == ResourcePreparation::Completion::Stale);
    bool published = false;
    CHECK(lane.Consume(current.Ticket, [&](SpriteResourceData&& data) {
        published = true;
        REQUIRE(data.Directions[0].Frames[0].Pixels.size() == 1);
        CHECK(data.Directions[0].Frames[0].Pixels[0] == ucolor {201, 19, 7, 255});
    }));
    CHECK(published);
    CHECK(lane.GetDiagnostics().Outstanding == 0);
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
}

TEST_CASE("ResourcePreparationDistinguishesMalformedAndBudgetDecline", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation-errors", 1};
    PreparationFiles files;
    ResourcePreparation lane {&scheduler};
    int32_t malformed_kind = GENERATE(0, 1, 2, 3);
    auto malformed = MakePreparationInput("bad.png");
    string_view expected_diagnostic;

    switch (malformed_kind) {
    case 0:
        malformed.Bytes[0] = 0;
        expected_diagnostic = "Sprite resource header magic is invalid";
        break;
    case 1:
        malformed.Bytes.resize(32);
        expected_diagnostic = "Sprite frame pixel data is truncated";
        break;
    case 2:
        // Turns the first frame into a reference to frame 0, which nothing has decoded yet
        malformed.Bytes[27] = 1;
        malformed.Bytes[28] = malformed.Bytes[29] = 0;
        expected_diagnostic = "Sprite frame reference points outside previously decoded frames";
        break;
    case 3: {
        SpriteMeshData mesh {{3, 3}, {1, 1}, {{0, 0}, {1, 0}, {0, 1}}, {0, 1, 3}};
        malformed.Bytes = BakerTests::MakeMinimalBakedSprite(1, 1, SpriteMeshKind::Mesh, mesh);
        expected_diagnostic = "Sprite mesh index is outside the vertex array";
        break;
    }
    default:
        FAIL("Unexpected malformed resource variant");
    }

    auto failed = RequestPreparation(lane, files, std::move(malformed));
    REQUIRE(failed.Status == ResourcePreparation::Admission::Accepted);
    lane.Drain();
    CHECK(lane.Poll(failed.Ticket) == ResourcePreparation::Completion::Failed);
    CHECK_THROWS_WITH(lane.Consume(failed.Ticket, [](SpriteResourceData&&) { FAIL("Malformed input must not publish"); }), Catch::Matchers::ContainsSubstring(std::string {expected_diagnostic}));
    CHECK(lane.GetDiagnostics().Outstanding == 0);

    // Its records decode to far more than the file size promises, which only the worker finds out
    auto expanded = MakeExpandedPreparationInput();
    REQUIRE(expanded.Bytes.size() < ResourcePreparation::Limits {}.EncodedBytes);

    auto expanded_estimate = EstimateSpriteResourceStorage(expanded.Bytes, 4 * ResourcePreparation::Limits {}.DecodedBytes);
    REQUIRE(expanded_estimate);
    CHECK(*expanded_estimate > expanded.Bytes.size() * 3);

    auto expanded_request = RequestPreparation(lane, files, std::move(expanded));
    REQUIRE(expanded_request.Status == ResourcePreparation::Admission::Accepted);
    lane.Drain();
    CHECK(lane.Poll(expanded_request.Ticket) == ResourcePreparation::Completion::BudgetDeclined);
    CHECK_FALSE(lane.Consume(expanded_request.Ticket, [](SpriteResourceData&&) { FAIL("A declined resource must not publish"); }));
    CHECK(lane.GetDiagnostics().Outstanding == 0);

    auto outgrown = MakePreparationInput("outgrown.png");
    auto outgrown_header = files.Add("outgrown.png", outgrown.Bytes);
    FileHeader stale_header {"outgrown.png", outgrown.Bytes.size() - 1, 0, outgrown_header.GetDataSource()};
    auto outgrown_request = lane.Request(outgrown.Identity, std::move(stale_header));
    REQUIRE(outgrown_request.Status == ResourcePreparation::Admission::Accepted);
    CHECK_FALSE(lane.Consume(outgrown_request.Ticket, [](SpriteResourceData&&) { FAIL("An outgrown file must not publish"); }));

    auto valid = RequestPreparation(lane, files, MakePreparationInput("valid.png"));
    REQUIRE(valid.Status == ResourcePreparation::Admission::Accepted);
    lane.Drain();
    CHECK(lane.Poll(valid.Ticket) == ResourcePreparation::Completion::Ready);
    lane.Shutdown();
    CHECK(lane.GetDiagnostics().Outstanding == 0);
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("stopped.png")).Status == ResourcePreparation::Admission::Stopped);
    CHECK_NOTHROW(lane.Shutdown());
}

TEST_CASE("ResourcePreparationShutdownDrainsOwnedDecoderBeforeItsDependencies", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    bool explicit_shutdown = GENERATE(false, true);
    WorkScheduler scheduler {"preparation-shutdown", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    auto exited = safe_alloc::make_shared<std::atomic<bool>>();
    PreparationFiles files;
    unique_nptr<ResourcePreparation> lane = safe_alloc::make_unique<ResourcePreparation>(&scheduler, ResourcePreparation::Limits {}, [gate, exited](const_span<uint8_t> bytes) mutable {
        gate->Enter();
        auto result = ReadSpriteResource(bytes);
        exited->store(true);
        return result;
    });
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    auto task = RequestPreparation(*lane, files, MakePreparationInput("shutdown.png"));
    REQUIRE(task.Status == ResourcePreparation::Admission::Accepted);
    REQUIRE(gate->WaitEntered());
    auto release = run_thread("PreparationRelease", [gate]() mutable { gate->Open(); });
    auto join = scope_exit([&]() noexcept { release.join(); });

    if (explicit_shutdown) {
        lane->Shutdown();
        CHECK(exited->load());
        CHECK(lane->GetDiagnostics().Outstanding == 0);
        CHECK(lane->GetDiagnostics().ReservedBytes == 0);
        CHECK(RequestPreparation(*lane, files, MakePreparationInput("after-shutdown.png")).Status == ResourcePreparation::Admission::Stopped);
        CHECK_NOTHROW(lane->Shutdown());
    }
    else {
        lane.reset();
        CHECK(exited->load());
    }
}

TEST_CASE("ResourcePreparationPublicationUnwindKeepsReservationUntilCallbackExit", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation-publication", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, ResourcePreparation::Limits {}, [gate](const_span<uint8_t> bytes) mutable {
                                  gate->Enter();
                                  return ReadSpriteResource(bytes);
                              }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    auto first = RequestPreparation(lane, files, MakePreparationInput("publish.png"));
    REQUIRE(first.Status == ResourcePreparation::Admission::Accepted);
    size_t first_reservation = lane.GetDiagnostics().ReservedBytes;
    REQUIRE(RequestPreparation(lane, files, MakePreparationInput("discard.png")).Status == ResourcePreparation::Admission::Accepted);

    // The worker is held until both are admitted, so no admission shrinks the charge of a finished request in between
    gate->Open();
    lane.Drain();

    CHECK_THROWS_AS(lane.Consume(first.Ticket,
                        [&](SpriteResourceData&& resource) {
                            lane.CancelAll();
                            CHECK(lane.GetDiagnostics().Outstanding == 1);
                            CHECK(lane.GetDiagnostics().ReservedBytes == first_reservation);
                            CHECK(resource.Directions[0].Frames[0].Pixels[0] == ucolor {17, 29, 43, 255});
                            throw GenericException("Expected publication failure");
                        }),
        GenericException);
    CHECK(lane.GetDiagnostics().Outstanding == 0);
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
    CHECK(lane.GetDiagnostics().Consumed == 0);
    CHECK(RequestPreparation(lane, files, MakePreparationInput("recovery.png")).Status == ResourcePreparation::Admission::Accepted);
}

TEST_CASE("ResourcePreparationCompletionOrderDoesNotPublishOnWorkers", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation-order", 2};
    auto first_gate = safe_alloc::make_shared<PreparationDecodeGate>();
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, ResourcePreparation::Limits {}, [first_gate](const_span<uint8_t> bytes) mutable {
                                  auto result = ReadSpriteResource(bytes);

                                  if (result.Directions[0].Frames[0].Pixels[0] == ucolor {17, 29, 43, 255}) {
                                      first_gate->Enter();
                                  }

                                  return result;
                              }};
    auto unblock = scope_exit([&]() noexcept { first_gate->Open(); });
    auto first = RequestPreparation(lane, files, MakePreparationInput("first.png"));
    REQUIRE(first.Status == ResourcePreparation::Admission::Accepted);
    REQUIRE(first_gate->WaitEntered());
    auto second = RequestPreparation(lane, files, MakePreparationInput("second.png", {201, 19, 7, 255}));
    REQUIRE(second.Status == ResourcePreparation::Admission::Accepted);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {10};

    while (lane.Poll(second.Ticket) == ResourcePreparation::Completion::Pending && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }

    REQUIRE(lane.Poll(second.Ticket) == ResourcePreparation::Completion::Ready);
    CHECK(lane.Poll(first.Ticket) == ResourcePreparation::Completion::Pending);
    CHECK(lane.GetDiagnostics().Consumed == 0);
    first_gate->Open();
    lane.Drain();
    std::thread::id owner = std::this_thread::get_id();
    vector<ucolor> published;
    auto publish = [&](SpriteResourceData&& result) {
        CHECK(std::this_thread::get_id() == owner);
        published.emplace_back(result.Directions[0].Frames[0].Pixels[0]);
    };
    CHECK(lane.Consume(first.Ticket, publish));
    CHECK(lane.Consume(second.Ticket, publish));
    REQUIRE(published.size() == 2);
    CHECK(published[0] == ucolor {17, 29, 43, 255});
    CHECK(published[1] == ucolor {201, 19, 7, 255});
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
}

TEST_CASE("ResourcePreparationPreservesOriginalExceptionTypeAndFullDiagnostic", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    bool acquisition_failure = GENERATE(false, true);
    WorkScheduler scheduler {"preparation-exception", 1};
    std::string diagnostic(8192, 'q');
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, ResourcePreparation::Limits {}, [diagnostic](const_span<uint8_t>) -> SpriteResourceData { throw std::logic_error(diagnostic); }};
    auto input = MakePreparationInput("failure.png");
    auto header = acquisition_failure ? files.AddFailing("failure.png", input.Bytes.size(), diagnostic) : files.Add("failure.png", input.Bytes);
    auto failed = lane.Request(std::move(input.Identity), std::move(header));
    REQUIRE(failed.Status == ResourcePreparation::Admission::Accepted);
    size_t reserved = lane.GetDiagnostics().ReservedBytes;
    lane.Drain();
    CHECK(lane.Poll(failed.Ticket) == ResourcePreparation::Completion::Failed);
    CHECK(lane.GetDiagnostics().Outstanding == 1);
    CHECK(lane.GetDiagnostics().ReservedBytes == reserved);
    bool caught_original = false;

    try {
        lane.Consume(failed.Ticket, [](SpriteResourceData&&) { FAIL("A failed resource must not publish"); });
    }
    catch (const std::logic_error& error) {
        caught_original = true;
        CHECK(std::string {error.what()} == diagnostic);
    }

    CHECK(caught_original);
    CHECK(lane.GetDiagnostics().Outstanding == 0);
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
}

TEST_CASE("ResourcePreparationCapacityOracleAndDriftFallback", "[resource-preparation]")
{
    auto input = MakePreparationInput("capacity.png");
    auto estimate = EstimateSpriteResourceStorage(input.Bytes, 16 * 1024 * 1024);
    REQUIRE(estimate);

    auto data = ReadSpriteResource(input.Bytes);
    auto actual = MeasureSpriteResourceStorage(data, *estimate);
    REQUIRE(actual);
    CHECK(*actual <= *estimate);
    CHECK(data.Directions.capacity() == 1);
    CHECK(data.Directions[0].Frames.capacity() == 1);
    CHECK(data.Directions[0].Frames[0].Pixels.capacity() == 1);
    REQUIRE(data.Animation.Sprite);
    CHECK(data.Animation.Sprite->Directions.capacity() == 1);
    CHECK(data.Animation.Sprite->Directions[0].Frames.capacity() == 1);

    SpriteMeshData mesh {{3, 3}, {1, 1}, {{0, 0}, {1, 0}, {0, 1}}, {0, 1, 2}};
    auto mesh_bytes = BakerTests::MakeMinimalBakedSprite(1, 1, SpriteMeshKind::Mesh, mesh);
    auto mesh_estimate = EstimateSpriteResourceStorage(mesh_bytes, 16 * 1024 * 1024);
    REQUIRE(mesh_estimate);

    auto mesh_data = ReadSpriteResource(mesh_bytes);
    REQUIRE(MeasureSpriteResourceStorage(mesh_data, *mesh_estimate));
    REQUIRE(mesh_data.Directions[0].Frames[0].Mesh);
    CHECK(mesh_data.Directions[0].Frames[0].Mesh->Vertices.capacity() == 3);
    CHECK(mesh_data.Directions[0].Frames[0].Mesh->Indices.capacity() == 3);

    vector<vector<uint32_t>> shared_timelines {{100, 40, 60}, {50, 50}, {90, 30, 20, 10}};
    auto shared_bytes = MakePreparationDirections(shared_timelines, true);
    auto shared_estimate = EstimateSpriteResourceStorage(shared_bytes, 16 * 1024 * 1024);
    REQUIRE(shared_estimate);

    auto shared_data = ReadSpriteResource(shared_bytes);
    auto shared_actual = MeasureSpriteResourceStorage(shared_data, *shared_estimate);
    REQUIRE(shared_actual);
    CHECK(*shared_actual <= *shared_estimate);
    CHECK_FALSE(MeasureSpriteResourceStorage(shared_data, *shared_actual - 1));

    auto shared_repeat = EstimateSpriteResourceStorage(shared_bytes, *shared_estimate);
    REQUIRE(shared_repeat);
    CHECK(*shared_repeat == *shared_estimate);
    CHECK_FALSE(EstimateSpriteResourceStorage(shared_bytes, *shared_estimate - 1));
    CHECK(shared_data.Directions.capacity() == shared_timelines.size());
    REQUIRE(shared_data.Animation.Sprite);
    CHECK(shared_data.Animation.Sprite->Directions.capacity() == shared_timelines.size());

    for (size_t direction_index = 0; direction_index < shared_timelines.size(); direction_index++) {
        CHECK(shared_data.Directions[direction_index].Frames.capacity() == shared_timelines[direction_index].size());
        CHECK(shared_data.Animation.Sprite->Directions[direction_index].Frames.capacity() == shared_timelines[direction_index].size());
        CHECK(shared_data.Directions[direction_index].Frames[0].Pixels.capacity() == 1);
        CHECK_FALSE(shared_data.Directions[direction_index].Frames[0].SharedFrameIndex);

        for (size_t frame_index = 1; frame_index < shared_timelines[direction_index].size(); frame_index++) {
            const auto& frame = shared_data.Directions[direction_index].Frames[frame_index];
            REQUIRE(frame.SharedFrameIndex);
            CHECK(*frame.SharedFrameIndex == 0);
            CHECK(frame.Pixels.empty());
            CHECK(frame.Size == shared_data.Directions[direction_index].Frames[0].Size);
        }
    }

    vector<vector<uint32_t>> unequal_timelines {{100}, {40, 70, 20}, {10, 20, 30, 40, 50}};
    auto unequal_bytes = MakePreparationDirections(unequal_timelines, false);
    auto unequal_estimate = EstimateSpriteResourceStorage(unequal_bytes, 16 * 1024 * 1024);
    REQUIRE(unequal_estimate);

    auto unequal_data = ReadSpriteResource(unequal_bytes);
    auto unequal_actual = MeasureSpriteResourceStorage(unequal_data, *unequal_estimate);
    REQUIRE(unequal_actual);
    CHECK(*unequal_actual <= *unequal_estimate);
    CHECK_FALSE(MeasureSpriteResourceStorage(unequal_data, *unequal_actual - 1));

    auto unequal_repeat = EstimateSpriteResourceStorage(unequal_bytes, *unequal_estimate);
    REQUIRE(unequal_repeat);
    CHECK(*unequal_repeat == *unequal_estimate);
    CHECK_FALSE(EstimateSpriteResourceStorage(unequal_bytes, *unequal_estimate - 1));
    CHECK(unequal_data.Directions.capacity() == unequal_timelines.size());
    REQUIRE(unequal_data.Animation.Sprite);
    CHECK(unequal_data.Animation.Sprite->Directions.capacity() == unequal_timelines.size());

    for (size_t direction_index = 0; direction_index < unequal_timelines.size(); direction_index++) {
        uint64_t total_duration = 0;

        for (uint32_t duration : unequal_timelines[direction_index]) {
            total_duration += duration;
        }

        CHECK(unequal_data.Directions[direction_index].Frames.capacity() == unequal_timelines[direction_index].size());
        CHECK(unequal_data.Animation.Sprite->Directions[direction_index].Frames.capacity() == unequal_timelines[direction_index].size());
        CHECK(GetSpriteDirDuration(unequal_data.Animation.Sprite->Directions[direction_index]) == timespan {std::chrono::milliseconds {numeric_cast<int64_t>(total_duration)}});

        for (size_t frame_index = 0; frame_index < unequal_timelines[direction_index].size(); frame_index++) {
            const auto& frame = unequal_data.Directions[direction_index].Frames[frame_index];
            CHECK(frame.Pixels.capacity() == 1);
            CHECK_FALSE(frame.SharedFrameIndex);
        }
    }

    logging::write("Preparation capacity oracle: resource={}, direction={}, frame={}, infoDirection={}, infoFrame={}, estimate={}, actual={}, scheduler={}", sizeof(SpriteResourceData), sizeof(SpriteResourceDirectionData), sizeof(SpriteResourceFrameData), sizeof(SpriteDirInfo), sizeof(SpriteFrameInfo), *estimate, *actual, WorkScheduler::EstimateBackgroundStorage());

    if constexpr (FO_WEB) {
        return;
    }

    WorkScheduler scheduler {"preparation-capacity", 1};
    PreparationFiles files;
    ResourcePreparation lane {&scheduler, ResourcePreparation::Limits {}, [](const_span<uint8_t> bytes) {
                                  auto result = ReadSpriteResource(bytes);
                                  result.Directions[0].Frames[0].Pixels.reserve(64 * 1024);
                                  return result;
                              }};
    auto request = RequestPreparation(lane, files, std::move(input));
    REQUIRE(request.Status == ResourcePreparation::Admission::Accepted);
    lane.Drain();
    CHECK(lane.Poll(request.Ticket) == ResourcePreparation::Completion::BudgetDeclined);
    CHECK_FALSE(lane.Consume(request.Ticket, [](SpriteResourceData&&) { FAIL("Capacity drift must use direct fallback"); }));
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);
}

TEST_CASE("SpriteResourceEstimateBoundsTruncatedAndPartialRecords", "[resource-preparation]")
{
    vector<uint8_t> metadata_only;
    data_writer writer {metadata_only};
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {2});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length
    writer.write<uint16_t>(uint16_t {65535});
    writer.write<uint32_t>(uint32_t {2621400});

    size_t declared_metadata = sizeof(SpriteResourceData) + 2 * (sizeof(SpriteResourceDirectionData) + sizeof(SpriteDirInfo));
    declared_metadata += size_t {65535} * (sizeof(SpriteResourceFrameData) + sizeof(SpriteFrameInfo));
    auto estimate = EstimateSpriteResourceStorage(metadata_only, 16 * 1024 * 1024);
    REQUIRE(estimate);
    CHECK(*estimate >= declared_metadata);

    // The declared frame arrays alone exceed a bound derived only from the short encoded prefix
    CHECK_FALSE(EstimateSpriteResourceStorage(metadata_only, declared_metadata - 1));
    CHECK_FALSE(EstimateSpriteResourceStorage(metadata_only, sizeof(SpriteResourceData) + metadata_only.size() * 2));

    vector<vector<uint32_t>> timelines {{100, 40, 60}, {50, 25}};
    auto complete = MakePreparationDirections(timelines, true);

    for (size_t length = 0; length <= complete.size(); length++) {
        const_span<uint8_t> prefix {complete.data(), length};
        auto prefix_estimate = EstimateSpriteResourceStorage(prefix, 16 * 1024 * 1024);
        REQUIRE(prefix_estimate);
        CHECK(*prefix_estimate <= 16 * 1024 * 1024);
    }

    SpriteMeshData mesh {{3, 3}, {1, 1}, {{0, 0}, {1, 0}, {0, 1}}, {0, 1, 2}};
    auto mesh_bytes = BakerTests::MakeMinimalBakedSprite(1, 1, SpriteMeshKind::Mesh, mesh);

    for (size_t length = 0; length <= mesh_bytes.size(); length++) {
        const_span<uint8_t> prefix {mesh_bytes.data(), length};
        auto prefix_estimate = EstimateSpriteResourceStorage(prefix, 16 * 1024 * 1024);
        REQUIRE(prefix_estimate);
        CHECK(*prefix_estimate <= 16 * 1024 * 1024);
    }
}

TEST_CASE("ResourcePreparationKeysAndByteLimitsKeepTheirDistinctMeaning", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    WorkScheduler scheduler {"preparation-keys", 1};
    PreparationFiles files;
    ResourcePreparation lane {&scheduler};
    auto initial = RequestPreparation(lane, files, MakePreparationInput("key.png"));
    REQUIRE(initial.Status == ResourcePreparation::Admission::Accepted);
    size_t reservation = lane.GetDiagnostics().ReservedBytes;
    set<uint64_t> tickets {initial.Ticket};

    for (int32_t variant = 0; variant < 4; variant++) {
        auto input = MakePreparationInput("key.png");

        switch (variant) {
        case 0:
            input.Identity.Type = ResourcePreparation::Kind::Quad;
            break;
        case 1:
            input.Identity.AtlasIntent++;
            break;
        case 2:
            input.Identity.Generation++;
            break;
        case 3:
            input.Identity.Epoch++;
            break;
        default:
            FAIL("Unexpected key variant");
        }

        auto request = RequestPreparation(lane, files, std::move(input));
        REQUIRE(request.Status == ResourcePreparation::Admission::Accepted);
        CHECK(tickets.insert(request.Ticket).second);
    }

    lane.Drain();
    CHECK(lane.GetDiagnostics().Outstanding == 5);
    lane.CancelAll();
    CHECK(lane.GetDiagnostics().ReservedBytes == 0);

    for (int32_t limit_kind = 0; limit_kind < 4; limit_kind++) {
        ResourcePreparation::Limits limits;
        auto input = MakePreparationInput("key.png");

        switch (limit_kind) {
        case 0:
            limits.Bytes = reservation - 1;
            break;
        case 1:
            limits.EncodedBytes = input.Bytes.size() - 1;
            break;
        case 2:
            limits.DecodedBytes = *EstimateSpriteResourceStorage(input.Bytes, 16 * 1024 * 1024) - 1;
            break;
        case 3:
            limits.PathBytes = input.Identity.Path.size() - 1;
            break;
        default:
            FAIL("Unexpected budget variant");
        }

        std::atomic<bool> decoded {};
        ResourcePreparation bounded {&scheduler, limits, [&](const_span<uint8_t> bytes) {
                                         decoded.store(true);
                                         return ReadSpriteResource(bytes);
                                     }};
        auto bounded_request = RequestPreparation(bounded, files, std::move(input));

        if (limit_kind == 2) {
            // The metadata of the records is known only once a worker has read the file
            REQUIRE(bounded_request.Status == ResourcePreparation::Admission::Accepted);
            CHECK_FALSE(bounded.Consume(bounded_request.Ticket, [](SpriteResourceData&&) { FAIL("A declined resource must not publish"); }));
        }
        else {
            CHECK(bounded_request.Status == ResourcePreparation::Admission::BudgetDeclined);
        }

        CHECK_FALSE(decoded.load());
        CHECK(bounded.GetDiagnostics().Outstanding == 0);
    }
}

struct PreparationReadObservation
{
    nptr<MapView> Map {};
    std::thread::id Owner {std::this_thread::get_id()};
    mutex Locker {};
    // Sprite files in the order they were opened, with the item count of the map or -1 for a read on a worker
    vector<pair<string, int32_t>> SpriteReads FO_TSA_GUARDED_BY(Locker) {};
    size_t HeaderReads {};
    std::atomic<size_t> FileReads {};
    std::atomic<size_t> WorkerReads {};
    std::atomic<bool> ForeignHeaderRead {};
    // Holds the workers that read a sprite file, when set
    shared_ptr<PreparationDecodeGate> WorkerGate {};
};

struct PreparationDecodeObservation
{
    std::thread::id Owner {std::this_thread::get_id()};
    std::atomic<size_t> Calls {};
    std::atomic<size_t> Successes {};
    std::atomic<size_t> WorkerCalls {};
};

class PreparationMapSource final : public DataSource
{
public:
    explicit PreparationMapSource(shared_ptr<PreparationReadObservation> observation) :
        _observation {std::move(observation)}
    {
    }

    [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
    [[nodiscard]] auto GetPackName() const -> string_view override { return _files.GetPackName(); }
    [[nodiscard]] auto IsFileExists(string_view path) const -> bool override { return _files.IsFileExists(path); }
    [[nodiscard]] auto GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool override
    {
        auto observation = _observation;

        if (std::this_thread::get_id() != observation->Owner) {
            observation->ForeignHeaderRead.store(true);
        }
        else {
            observation->HeaderReads++;
        }

        return _files.GetFileInfo(path, size, write_time);
    }
    [[nodiscard]] auto GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string> override { return _files.GetFileNames(dir, recursive, ext); }
    [[nodiscard]] auto CanReadConcurrently() const -> bool override { return _concurrentReads; }

    [[nodiscard]] auto OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t> override
    {
        auto observation = _observation;

        bool on_worker = std::this_thread::get_id() != observation->Owner;
        observation->FileReads.fetch_add(1);

        if (on_worker) {
            observation->WorkerReads.fetch_add(1);
        }

        if (path.ends_with(".png")) {
            int32_t item_count = on_worker || !observation->Map ? -1 : numeric_cast<int32_t>(observation->Map->GetItems().size());

            scoped_lock locker {observation->Locker};
            observation->SpriteReads.emplace_back(string(path), item_count);
        }

        if (on_worker && observation->WorkerGate && path.ends_with(".png")) {
            observation->WorkerGate->Enter();
        }

        return _files.OpenFile(path, size, write_time);
    }

    void AddFile(string_view path, vector<uint8_t> bytes) { _files.AddFile(path, std::move(bytes)); }
    void SetConcurrentReads(bool enabled) { _concurrentReads = enabled; }

private:
    bool _concurrentReads {true};
    BakerTests::MemoryDataSource _files {"PreparationMap"};
    shared_ptr<PreparationReadObservation> _observation;
};

static auto MakePreparationMapResources(shared_ptr<PreparationReadObservation> observation) -> FileSystem
{
    auto metadata = BakerTests::MakeEmptyMetadataBlob();
    auto compiler_source = safe_alloc::make_unique<BakerTests::MemoryDataSource>("PreparationCompiler");
    compiler_source->AddFile("Metadata.fometa-client", metadata);
    FileSystem compiler_resources;
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerClientEngine compiler {compiler_resources};
    auto source = safe_alloc::make_unique<PreparationMapSource>(std::move(observation));
    source->AddFile("Metadata.fometa-client", metadata);
    source->AddFile(FontDefaults::Default, BakerTests::MakeDefaultTestFont());
#if FO_ANGELSCRIPT_SCRIPTING
    source->AddFile("Preparation.fos-bin-client", BakerTests::CompileInlineScripts(&compiler, "PreparationScripts", {{"Scripts/Preparation.fos", "void PreparationEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
    vector<pair<string, function<void(ProtoMap&)>>> maps;
    maps.emplace_back("PreparationMap", [](ProtoMap& proto) { proto.SetSize(msize {20, 20}); });
    source->AddFile("PreparationMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(compiler, compiler.Hashes.to_hashed_string("Map"), maps));
    auto configure_item = [&compiler](ProtoItem& proto) {
        proto.SetStatic(true);
        proto.SetOwnership(ItemOwnership::MapHex);
        proto.SetHex(mpos {4, 4});
        proto.SetPicMap(compiler.Hashes.to_hashed_string("First.png"));
    };
    vector<pair<string, function<void(ProtoItem&)>>> items;
    items.emplace_back("PreparationItem", configure_item);
    source->AddFile("PreparationItem.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(compiler, compiler.Hashes.to_hashed_string("Item"), items));
    ProtoItem proto {compiler.Hashes.to_hashed_string("PreparationItem"), compiler.GetPropertyRegistrar(compiler.Hashes.to_hashed_string("Item"))};
    configure_item(proto);
    vector<uint8_t> records;
    data_writer records_writer {records};
    set<hstring> hashes;

    for (uint32_t index = 0; index < 3; index++) {
        vector<uint8_t> properties;

        if (index == 1) {
            properties = {0};
        }
        else {
            auto props = proto.GetProperties()->Copy();
            props.ApplyFromText(map<string, string> {{"Hex", "4 4"}});
            ItemProperties item_props {props};

            if (index == 2) {
                item_props.SetHex(mpos {6, 4});
                item_props.SetPicMap(compiler.Hashes.to_hashed_string("Second.png"));
            }

            props.StoreAllData(properties, hashes);
        }

        records_writer.write<ident_t::underlying_type>(numeric_cast<ident_t::underlying_type>(101 + index));
        records_writer.write<hstring::hash_t>(proto.GetProtoId().as_hash());
        records_writer.write<uint32_t>(numeric_cast<uint32_t>(properties.size()));
        records_writer.write_bytes(properties);
    }

    vector<uint8_t> map_bytes;
    data_writer writer {map_bytes};
    writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
    writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);
    writer.write<uint32_t>(numeric_cast<uint32_t>(hashes.size()));

    for (hstring hash : hashes) {
        writer.write_string(hash.as_str());
    }

    writer.write<uint32_t>(uint32_t {3});
    writer.write_bytes(records);
    source->AddFile("PreparationMap.fomap-bin-client", std::move(map_bytes));
    source->AddFile("First.png", MakePreparationInput("First.png").Bytes);
    source->AddFile("Second.png", MakePreparationInput("Second.png", {201, 19, 7, 255}).Bytes);
    source->AddFile("Third.png", MakePreparationInput("Third.png", {77, 81, 99, 255}).Bytes);
    source->AddFile("Fourth.png", MakePreparationInput("Fourth.png", {8, 27, 66, 255}).Bytes);
    FileSystem resources;
    resources.AddCustomSource(std::move(source));
    return resources;
}

static auto GetPreparationSpriteReads(PreparationReadObservation& observation) -> vector<pair<string, int32_t>>
{
    scoped_lock locker {observation.Locker};
    return observation.SpriteReads;
}

static auto ReadPreparationAtlasPixel(ptr<const Sprite> sprite) -> ucolor
{
    auto atlas_sprite = sprite.dyn_cast<const AtlasSprite>();
    REQUIRE(atlas_sprite);
    auto texture = atlas_sprite->GetBatchTexture();
    REQUIRE(texture);
    frect32 rect = atlas_sprite->GetAtlasRect();
    ipos32 pixel {iround<int32_t>(rect.x * numeric_cast<float32_t>(texture->Size.width)), iround<int32_t>(rect.y * numeric_cast<float32_t>(texture->Size.height))};
    auto pixels = texture->GetTextureRegion(pixel, {1, 1});
    REQUIRE(pixels.size() == 1);
    return pixels[0];
}

// A load without a deadline reads every static record in one step
static void LoadPreparationStaticData(MapView& map)
{
    map.StartStaticDataLoading();
    REQUIRE(map.ContinueStaticDataLoading(std::nullopt));
}

TEST_CASE("ResourcePreparationSpriteManagerRunsQueuedRequestsAndWaitsForRunningOnes", "[resource-preparation]")
{
    STATIC_REQUIRE(details::function_target_fits_inline<decltype(&ReadSpriteResource)>);

    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(settings);
    auto window = GetAppWindowStub(settings);
    FileSystem resources;
    GameTimer timer {&settings};
    hash_storage hashes;
    EffectManager effects {&settings, &resources, window->GetRender()};
    WorkScheduler scheduler {"preparation-recovery", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    SpriteManager sprites {&settings, window, &timer, &effects, &hashes, &scheduler};
    std::thread::id owner = std::this_thread::get_id();
    ResourceManager assets {&resources, &sprites, nullptr, &scheduler, [gate, owner](const_span<uint8_t> bytes) mutable {
                                if (std::this_thread::get_id() != owner) {
                                    gate->Enter();
                                }

                                return ReadSpriteResource(bytes);
                            }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&sprites, &assets));
    auto observation = safe_alloc::make_shared<PreparationReadObservation>();
    auto source = safe_alloc::make_unique<PreparationMapSource>(observation);
    vector<hstring> paths;

    for (size_t index = 0; index <= ResourcePreparation::Limits {}.Requests; index++) {
        string path = strex("Recovery{}.png", index).str();
        source->AddFile(path, MakePreparationInput(path).Bytes);
        paths.push_back(hashes.to_hashed_string(path));
    }

    resources.AddCustomSource(std::move(source));
    size_t request_limit = ResourcePreparation::Limits {}.Requests;
    CHECK(assets.PrepareSprite(paths.front(), AtlasType::MapSprites) == SpritePreparation::Pending);
    REQUIRE(gate->WaitEntered());

    // A cancelled request keeps its slot for as long as a worker runs it
    assets.DiscardPreparedSpriteResources();
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 1);

    for (size_t index = 1; index < request_limit; index++) {
        REQUIRE(assets.PrepareSprite(paths[index], AtlasType::MapSprites) == SpritePreparation::Pending);
    }

    auto full = assets.GetResourcePreparationDiagnostics();
    CHECK(full.Outstanding == request_limit);
    CHECK(full.Submitted == request_limit);
    REQUIRE(full.ReservedBytes > 0);
    CHECK(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Busy);
    CHECK(assets.PrepareSprite(paths[1], AtlasType::MapSprites) == SpritePreparation::Pending);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes == full.ReservedBytes);

    // The only worker is held, so every load runs its own queued request right here, whatever the order
    for (size_t index = request_limit - 1; index > 0; index--) {
        auto sprite = assets.LoadSprite(paths[index], AtlasType::MapSprites);
        REQUIRE(sprite);
        CHECK(ReadPreparationAtlasPixel(sprite.as_ptr()) == ucolor {17, 29, 43, 255});
        CHECK(assets.PrepareSprite(paths[index], AtlasType::MapSprites) == SpritePreparation::Ready);
    }

    CHECK(gate->GetCalls() == 1);
    CHECK(assets.GetResourcePreparationDiagnostics().Consumed == request_limit - 1);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 1);
    CHECK(observation->WorkerReads.load() == 1);
    CHECK(observation->FileReads.load() == request_limit);

    // The cancelled request never publishes, and its path loads anew
    auto first = assets.LoadSprite(paths.front(), AtlasType::MapSprites);
    REQUIRE(first);
    CHECK(observation->FileReads.load() == request_limit + 1);
    gate->Open();
    assets.DrainPreparedSpriteResources();
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 0);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes == 0);

    // A load that meets a running request waits for its result instead of reading the file once more
    REQUIRE(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Pending);
    auto last = assets.LoadSprite(paths.back(), AtlasType::MapSprites);
    REQUIRE(last);
    CHECK(ReadPreparationAtlasPixel(last.as_ptr()) == ucolor {17, 29, 43, 255});
    CHECK(observation->FileReads.load() == request_limit + 2);
    CHECK(assets.GetResourcePreparationDiagnostics().Consumed == request_limit);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 0);
    CHECK_FALSE(observation->ForeignHeaderRead.load());
}

TEST_CASE("ResourcePreparationSpriteManagerLeavesExclusiveSourcesToTheOwner", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(settings);
    auto window = GetAppWindowStub(settings);
    FileSystem resources;
    GameTimer timer {&settings};
    hash_storage hashes;
    EffectManager effects {&settings, &resources, window->GetRender()};
    WorkScheduler scheduler {"preparation-exclusive", 1};
    SpriteManager sprites {&settings, window, &timer, &effects, &hashes, &scheduler};
    ResourceManager assets {&resources, &sprites, nullptr, &scheduler};
    assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&sprites, &assets));
    auto observation = safe_alloc::make_shared<PreparationReadObservation>();
    auto source = safe_alloc::make_unique<PreparationMapSource>(observation);
    source->SetConcurrentReads(false);
    source->AddFile("Exclusive.png", MakePreparationInput("Exclusive.png").Bytes);
    resources.AddCustomSource(std::move(source));

    hstring path = hashes.to_hashed_string("Exclusive.png");
    CHECK(assets.PrepareSprite(path, AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.PrepareSprite(hashes.to_hashed_string("Absent.png"), AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.PrepareSprite(hashes.to_hashed_string("Exclusive.unknown"), AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.PrepareSprite(hstring {}, AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.GetResourcePreparationDiagnostics().Submitted == 0);

    auto sprite = assets.LoadSprite(path, AtlasType::MapSprites);
    REQUIRE(sprite);
    CHECK(ReadPreparationAtlasPixel(sprite.as_ptr()) == ucolor {17, 29, 43, 255});
    CHECK(observation->FileReads.load() == 1);
    CHECK(observation->WorkerReads.load() == 0);
    CHECK_FALSE(assets.ReindexResources());
}

TEST_CASE("ResourcePreparationBuildsHitMasksForTheRequestedThreshold", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    // Two pixels side by side: one a hit test accepts at any threshold below 255, one only below 10
    auto decode_pair = [](const_span<uint8_t> bytes) {
        auto result = ReadSpriteResource(bytes);
        auto& frame = result.Directions[0].Frames[0];
        frame.Size = {2, 1};
        frame.Pixels.assign({ucolor {17, 29, 43, 255}, ucolor {17, 29, 43, 10}});
        return result;
    };

    SECTION("The worker builds a mask only when the request names a threshold")
    {
        WorkScheduler scheduler {"preparation-hit-mask", 1};
        PreparationFiles files;
        ResourcePreparation lane {&scheduler, ResourcePreparation::Limits {}, decode_pair};
        auto plain = RequestPreparation(lane, files, MakePreparationInput("plain.png"));
        auto input = MakePreparationInput("masked.png");
        auto header = files.Add("masked.png", std::move(input.Bytes));
        auto masked = lane.Request(std::move(input.Identity), std::move(header), 100);
        REQUIRE(plain.Status == ResourcePreparation::Admission::Accepted);
        REQUIRE(masked.Status == ResourcePreparation::Admission::Accepted);
        lane.Drain();

        CHECK(lane.Consume(plain.Ticket, [](SpriteResourceData&& data) { CHECK_FALSE(data.Directions[0].Frames[0].HitMask); }));
        CHECK(lane.Consume(masked.Ticket, [](SpriteResourceData&& data) {
            const auto& mask = data.Directions[0].Frames[0].HitMask;
            REQUIRE(mask);
            CHECK(mask->Threshold == 100);
            CHECK(mask->Pixels == vector<bool> {true, false});
        }));
        CHECK(lane.GetDiagnostics().ReservedBytes == 0);
    }

    SECTION("A published sprite follows the threshold of its publication")
    {
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        BakerTests::ApplySelfContainedClientSettings(settings);
        BakerTests::OverrideSetting(settings.Render.SpriteHitValue, 100);
        auto window = GetAppWindowStub(settings);
        FileSystem resources;
        GameTimer timer {&settings};
        hash_storage hashes;
        EffectManager effects {&settings, &resources, window->GetRender()};
        WorkScheduler scheduler {"preparation-hit-threshold", 1};
        SpriteManager sprites {&settings, window, &timer, &effects, &hashes, &scheduler};
        ResourceManager assets {&resources, &sprites, nullptr, &scheduler, decode_pair};
        assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&sprites, &assets));
        auto source = safe_alloc::make_unique<BakerTests::MemoryDataSource>("PreparationHitMask");
        source->AddFile("Same.png", MakePreparationInput("Same.png").Bytes);
        source->AddFile("Changed.png", MakePreparationInput("Changed.png").Bytes);
        resources.AddCustomSource(std::move(source));
        hstring same = hashes.to_hashed_string("Same.png");
        hstring changed = hashes.to_hashed_string("Changed.png");

        REQUIRE(assets.PrepareSprite(same, AtlasType::MapSprites) == SpritePreparation::Pending);
        REQUIRE(assets.PrepareSprite(changed, AtlasType::MapSprites) == SpritePreparation::Pending);
        assets.DrainPreparedSpriteResources();

        auto same_sprite = assets.LoadSprite(same, AtlasType::MapSprites);
        REQUIRE(same_sprite);
        CHECK(same_sprite->IsHitTest({0, 0}));
        CHECK_FALSE(same_sprite->IsHitTest({1, 0}));

        // The mask built for the old threshold is not used
        BakerTests::OverrideSetting(settings.Render.SpriteHitValue, 5);
        auto changed_sprite = assets.LoadSprite(changed, AtlasType::MapSprites);
        REQUIRE(changed_sprite);
        CHECK(changed_sprite->IsHitTest({0, 0}));
        CHECK(changed_sprite->IsHitTest({1, 0}));
        CHECK(assets.GetResourcePreparationDiagnostics().Consumed == 2);
    }
}

TEST_CASE("ResourcePreparationDeadlineLeavesARunningSpriteToTheNextStep", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(settings);
    auto window = GetAppWindowStub(settings);
    FileSystem resources;
    GameTimer timer {&settings};
    hash_storage hashes;
    EffectManager effects {&settings, &resources, window->GetRender()};
    WorkScheduler scheduler {"preparation-deadline", 1};
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    SpriteManager sprites {&settings, window, &timer, &effects, &hashes, &scheduler};
    std::thread::id owner = std::this_thread::get_id();
    ResourceManager assets {&resources, &sprites, nullptr, &scheduler, [gate, owner](const_span<uint8_t> bytes) mutable {
                                if (std::this_thread::get_id() != owner) {
                                    gate->Enter();
                                }

                                return ReadSpriteResource(bytes);
                            }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&sprites, &assets));
    auto source = safe_alloc::make_unique<BakerTests::MemoryDataSource>("PreparationDeadline");

    source->AddFile("Running.png", MakePreparationInput("Running.png").Bytes);
    source->AddFile("Queued.png", MakePreparationInput("Queued.png").Bytes);
    source->AddFile("Expanded.png", MakeExpandedPreparationInput().Bytes);
    resources.AddCustomSource(std::move(source));
    hstring running = hashes.to_hashed_string("Running.png");
    hstring queued = hashes.to_hashed_string("Queued.png");
    hstring expanded = hashes.to_hashed_string("Expanded.png");

    // A sprite nobody asked for has nothing to wait for
    CHECK(assets.FinishSpritePreparation(running, AtlasType::MapSprites, nanotime::now()));
    REQUIRE(assets.PrepareSprite(running, AtlasType::MapSprites) == SpritePreparation::Pending);
    REQUIRE(gate->WaitEntered());
    REQUIRE(assets.PrepareSprite(queued, AtlasType::MapSprites) == SpritePreparation::Pending);
    REQUIRE(assets.PrepareSprite(expanded, AtlasType::MapSprites) == SpritePreparation::Pending);

    // The held worker keeps one sprite past any deadline, and a queued one runs right here even after it
    CHECK_FALSE(assets.FinishSpritePreparation(running, AtlasType::MapSprites, nanotime::now()));
    CHECK_FALSE(assets.FinishSpritePreparation(running, AtlasType::MapSprites, nanotime::now() + timespan {std::chrono::milliseconds {5}}));
    CHECK(assets.PrepareSprite(running, AtlasType::MapSprites) == SpritePreparation::Pending);
    CHECK(assets.FinishSpritePreparation(queued, AtlasType::MapSprites, nanotime::now()));
    CHECK(assets.PrepareSprite(queued, AtlasType::MapSprites) == SpritePreparation::Ready);

    // A file that decodes past its reservation is left to the load, and asking again does not read it once more
    CHECK(assets.FinishSpritePreparation(expanded, AtlasType::MapSprites, nanotime::now()));
    CHECK(assets.PrepareSprite(expanded, AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.PrepareSprite(expanded, AtlasType::MapSprites) == SpritePreparation::Unavailable);
    CHECK(assets.GetResourcePreparationDiagnostics().Submitted == 3);

    // Trimming frees the unused sprites and keeps every preparation, unlike the full cleanup
    assets.TrimSpriteCache();
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 3);
    CHECK(assets.PrepareSprite(queued, AtlasType::MapSprites) == SpritePreparation::Ready);

    gate->Open();
    CHECK(assets.FinishSpritePreparation(running, AtlasType::MapSprites, nanotime::now() + timespan {std::chrono::seconds {10}}));
    CHECK(assets.PrepareSprite(running, AtlasType::MapSprites) == SpritePreparation::Ready);
    REQUIRE(assets.LoadSprite(running, AtlasType::MapSprites));
    CHECK(assets.GetResourcePreparationDiagnostics().Consumed == 1);

    assets.CleanupSpriteCache();
    assets.DrainPreparedSpriteResources();
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 0);
}

TEST_CASE("ResourcePreparationSpriteManagerRejectsHeaderBudgetBeforeFullRead", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    constexpr size_t image_count = 6;

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(settings);
    auto window = GetAppWindowStub(settings);
    FileSystem resources;
    GameTimer timer {&settings};
    hash_storage hashes;
    EffectManager effects {&settings, &resources, window->GetRender()};
    WorkScheduler scheduler {"preparation-budget", 1};
    auto decode_observation = safe_alloc::make_shared<PreparationDecodeObservation>();
    auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
    SpriteManager sprites {&settings, window, &timer, &effects, &hashes, &scheduler};
    ResourceManager assets {&resources, &sprites, nullptr, &scheduler, [decode_observation, gate](const_span<uint8_t> bytes) mutable {
                                decode_observation->Calls.fetch_add(1);

                                if (std::this_thread::get_id() != decode_observation->Owner) {
                                    decode_observation->WorkerCalls.fetch_add(1);
                                    gate->Enter();
                                }

                                auto data = ReadSpriteResource(bytes);
                                decode_observation->Successes.fetch_add(1);
                                return data;
                            }};
    auto unblock = scope_exit([&]() noexcept { gate->Open(); });
    assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&sprites, &assets));
    auto observation = safe_alloc::make_shared<PreparationReadObservation>();
    auto source = safe_alloc::make_unique<PreparationMapSource>(observation);
    vector<uint8_t> image = BakerTests::MakeMinimalBakedSprite(1024, 1024);
    vector<hstring> paths;

    for (size_t index = 0; index < image_count; index++) {
        string path = strex("Budget{}.png", index).str();
        source->AddFile(path, image);
        paths.push_back(hashes.to_hashed_string(path));
    }

    resources.AddCustomSource(std::move(source));

    for (size_t index = 0; index < image_count - 1; index++) {
        REQUIRE(assets.PrepareSprite(paths[index], AtlasType::MapSprites) == SpritePreparation::Pending);
    }

    auto held = assets.GetResourcePreparationDiagnostics();
    CHECK(held.Outstanding == image_count - 1);
    CHECK(held.Submitted == image_count - 1);
    REQUIRE(held.ReservedBytes > 0);
    CHECK(observation->HeaderReads == image_count - 1);

    // An admitted key coalesces before the header lookup
    CHECK(assets.PrepareSprite(paths.front(), AtlasType::MapSprites) != SpritePreparation::Unavailable);
    CHECK(observation->HeaderReads == image_count - 1);

    CHECK(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Busy);
    CHECK(observation->HeaderReads == image_count);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == held.Outstanding);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes == held.ReservedBytes);

    // Nothing could finish and shrink its charge before the checks above
    gate->Open();
    assets.DrainPreparedSpriteResources();
    auto completed = assets.GetResourcePreparationDiagnostics();
    CHECK(completed.Outstanding == held.Outstanding);
    CHECK(completed.Submitted == held.Submitted);
    CHECK(completed.Consumed == 0);
    CHECK(completed.ReservedBytes == held.ReservedBytes);
    CHECK(observation->FileReads.load() == image_count - 1);
    CHECK(observation->WorkerReads.load() == image_count - 1);
    CHECK(decode_observation->Calls.load() == image_count - 1);
    CHECK(decode_observation->Successes.load() == image_count - 1);
    CHECK(decode_observation->WorkerCalls.load() == image_count - 1);
    CHECK(assets.PrepareSprite(paths.front(), AtlasType::MapSprites) == SpritePreparation::Ready);
    CHECK(observation->FileReads.load() == image_count - 1);

    // A finished request is charged only for its pixels, which leaves room for one more until one of them is given up
    CHECK(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Pending);
    auto trimmed = assets.GetResourcePreparationDiagnostics();
    CHECK(trimmed.Outstanding == image_count);
    CHECK(trimmed.ReservedBytes < held.ReservedBytes);
    CHECK(trimmed.ReservedBytes > (image_count - 1) * image.size());
    assets.CancelSpritePreparation(paths.front(), AtlasType::MapSprites);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == image_count - 1);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes < trimmed.ReservedBytes - image.size() + 1024);
    assets.CancelSpritePreparation(paths.front(), AtlasType::MapSprites);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == image_count - 1);

    assets.DrainPreparedSpriteResources();
    CHECK(observation->FileReads.load() == image_count);
    CHECK(decode_observation->Calls.load() == image_count);

    assets.DiscardPreparedSpriteResources();
    assets.DrainPreparedSpriteResources();
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 0);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes == 0);

    REQUIRE(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Pending);
    assets.DrainPreparedSpriteResources();
    CHECK(assets.PrepareSprite(paths.back(), AtlasType::MapSprites) == SpritePreparation::Ready);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 1);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes > 0);

    bool published = false;
    CHECK(assets.ConsumePreparedSpriteResource(paths.back(), AtlasType::MapSprites, false, [&](SpriteResourceData&& data) {
        published = true;
        CHECK(std::this_thread::get_id() == observation->Owner);
        REQUIRE(data.Directions.size() == 1);
        REQUIRE(data.Directions[0].Frames.size() == 1);
        const auto& frame = data.Directions[0].Frames[0];
        CHECK(frame.Size == isize32 {1024, 1024});
        REQUIRE(frame.Pixels.size() == 1024u * 1024u);
        CHECK(frame.Pixels.front() == ucolor {255, 255, 255, 255});
        CHECK(frame.Pixels.back() == ucolor {255, 255, 255, 255});
    }));
    CHECK(published);
    CHECK(assets.GetResourcePreparationDiagnostics().Outstanding == 0);
    CHECK(assets.GetResourcePreparationDiagnostics().ReservedBytes == 0);
    CHECK(assets.GetResourcePreparationDiagnostics().Consumed == 1);
    CHECK(decode_observation->Calls.load() == image_count + 1);
    CHECK(decode_observation->Successes.load() == image_count + 1);
    CHECK(decode_observation->WorkerCalls.load() == image_count + 1);
    CHECK(observation->FileReads.load() == image_count + 1);
    CHECK_FALSE(observation->ForeignHeaderRead.load());
}

class PreparationClientEngine final : public ClientEngine
{
public:
    using ClientEngine::ClientEngine;
    using ClientEngine::UnloadMap;
};

TEST_CASE("ResourcePreparationActualStaticMapPreservesPixelsOrderAndFailurePrefix", "[resource-preparation]")
{
    int32_t mode = GENERATE(0, 1, 2);
    bool remove_corrupt_record = GENERATE(false, true);
    CAPTURE(mode, remove_corrupt_record);

    if constexpr (FO_WEB) {
        if (mode == 2) {
            SKIP("This build has no worker threads");
        }
    }

    ClientEngineTests::CheckMinimalClientDiagnostics(
        [&] {
            GlobalSettings settings {false};
            settings.SetupDefaultSettings();
            settings.ApplyAutoSettings({});
            BakerTests::ApplySelfContainedClientSettings(settings);
            BakerTests::OverrideSetting(settings.Common.Packaged, false);
            BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
            BakerTests::OverrideSetting(settings.Client.Multithreading, mode != 0);
            BakerTests::OverrideSetting(settings.Client.MultithreadingMaxWorkers, mode == 1 ? 0 : 1);
            auto observation = safe_alloc::make_shared<PreparationReadObservation>();
            auto client = safe_alloc::make_refcounted<PreparationClientEngine>(&settings, MakePreparationMapResources(observation), &GetApp()->MainWindow);
            auto shutdown = scope_exit([&]() noexcept { safe_call([&] { client->Shutdown(); }); });

            if (mode == 2 && !client->WorkSched.IsParallel()) {
                SKIP("This host leaves no core for a client worker");
            }

            auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {5001}, client->GetProtoMap(client->Hashes.to_hashed_string("PreparationMap")), isize32 {320, 200});
            observation->Map = map;
            auto destroy_map = scope_exit([&]() noexcept {
                observation->Map = nullptr;
                safe_call([&] { map->DestroySelf(); });
            });

            if (remove_corrupt_record) {
                map->SetRemovedStaticItemIds(vector<ident_t> {ident_t {102}});
                REQUIRE_NOTHROW(LoadPreparationStaticData(*map));
            }
            else {
                map->StartStaticDataLoading();
                CHECK_THROWS_MATCHES(map->ContinueStaticDataLoading(std::nullopt), DataReadingException, Catch::Matchers::Predicate<DataReadingException>([](const DataReadingException& error) { return error.message() == "Unexpected end of buffer"; }));
            }

            auto first = map->GetItem(ident_t {101});
            REQUIRE(first);
            CHECK(first->GetPicMap().as_str() == "First.png");
            CHECK(first->GetAnim()->GetOffset() == ipos32 {3, -2});
            CHECK(ReadPreparationAtlasPixel(first->GetAnim()) == ucolor {17, 29, 43, 255});
            CHECK_FALSE(map->GetItem(ident_t {102}));
            CHECK(map->GetItems().size() == (remove_corrupt_record ? 2 : 1));
            CHECK(map->GetItems()[0]->GetId() == ident_t {101});
            CHECK_FALSE(observation->ForeignHeaderRead.load());

            // Every sprite is read once, by the owner right before its item or by whoever took the request first
            auto sprite_reads = GetPreparationSpriteReads(*observation);
            REQUIRE(sprite_reads.size() == (remove_corrupt_record ? 2 : 1));

            if (mode == 2) {
                std::ranges::sort(sprite_reads);
            }
            else {
                CHECK(observation->WorkerReads.load() == 0);
                CHECK(sprite_reads[0].second == 0);
            }

            CHECK(sprite_reads[0].first == "First.png");

            if (remove_corrupt_record) {
                auto second = map->GetItem(ident_t {103});
                REQUIRE(second);
                CHECK(second->GetPicMap().as_str() == "Second.png");
                CHECK(ReadPreparationAtlasPixel(second->GetAnim()) == ucolor {201, 19, 7, 255});
                CHECK(map->GetItems()[1]->GetId() == ident_t {103});
                CHECK(sprite_reads[1].first == "Second.png");

                if (mode != 2) {
                    CHECK(sprite_reads[1].second == 1);
                }
            }

            auto diagnostics = client->ResMngr.GetResourcePreparationDiagnostics();
            CHECK(diagnostics.Submitted == (mode == 2 ? remove_corrupt_record ? 2 : 1 : 0));
            CHECK(diagnostics.Consumed == diagnostics.Submitted);
            CHECK(diagnostics.Outstanding == 0);
            CHECK(diagnostics.ReservedBytes == 0);

            if (mode == 2 && remove_corrupt_record) {
                hstring third_path = client->Hashes.to_hashed_string("Third.png");
                REQUIRE(client->ResMngr.PrepareSprite(third_path, AtlasType::MapSprites) == SpritePreparation::Pending);
                client->ResMngr.DrainPreparedSpriteResources();
                CHECK(client->ResMngr.PrepareSprite(third_path, AtlasType::MapSprites) == SpritePreparation::Ready);
                auto held = client->ResMngr.GetResourcePreparationDiagnostics();
                REQUIRE(held.Outstanding == 1);
                size_t reads_before_warm = GetPreparationSpriteReads(*observation).size();
                auto warm_map = safe_alloc::make_refcounted<MapView>(client, ident_t {5002}, client->GetProtoMap(client->Hashes.to_hashed_string("PreparationMap")), isize32 {320, 200});
                observation->Map = warm_map;
                auto destroy_warm_map = scope_exit([&]() noexcept {
                    observation->Map = map;
                    safe_call([&] { warm_map->DestroySelf(); });
                });
                warm_map->SetRemovedStaticItemIds(vector<ident_t> {ident_t {102}});
                REQUIRE_NOTHROW(LoadPreparationStaticData(*warm_map));
                REQUIRE(warm_map->GetItem(ident_t {103}));
                CHECK(ReadPreparationAtlasPixel(warm_map->GetItem(ident_t {103})->GetAnim()) == ucolor {201, 19, 7, 255});
                CHECK(GetPreparationSpriteReads(*observation).size() == reads_before_warm);
                auto after_warm = client->ResMngr.GetResourcePreparationDiagnostics();
                CHECK(after_warm.Submitted == held.Submitted);
                CHECK(after_warm.Consumed == held.Consumed);
                CHECK(after_warm.Outstanding == 1);
                CHECK(after_warm.ReservedBytes == held.ReservedBytes);
                auto third = client->ResMngr.LoadSprite(third_path, AtlasType::MapSprites);
                REQUIRE(third);
                CHECK(ReadPreparationAtlasPixel(third.as_ptr()) == ucolor {77, 81, 99, 255});
                CHECK(GetPreparationSpriteReads(*observation).size() == reads_before_warm);

                hstring fourth_path = client->Hashes.to_hashed_string("Fourth.png");
                REQUIRE(client->ResMngr.PrepareSprite(fourth_path, AtlasType::MapSprites) == SpritePreparation::Pending);
                client->ResMngr.DrainPreparedSpriteResources();
                bool cancelled_before_event = false;
                Entity::EventCallbackData observer;
                observer.Callback = [&](FuncCallData&) {
                    cancelled_before_event = client->ResMngr.GetResourcePreparationDiagnostics().Outstanding == 0;
                    return Entity::EventResult::ContinueChain;
                };
                observer.SubscriptionPtr = 1;
                client->OnMapUnload.Subscribe(std::move(observer));
                auto unsubscribe = scope_exit([&]() noexcept { client->OnMapUnload.Unsubscribe(1); });
                client->UnloadMap(false);
                CHECK(cancelled_before_event);
                REQUIRE(client->ResMngr.PrepareSprite(fourth_path, AtlasType::MapSprites) == SpritePreparation::Pending);
                client->ResMngr.DrainPreparedSpriteResources();
                auto fourth = client->ResMngr.LoadSprite(fourth_path, AtlasType::MapSprites);
                REQUIRE(fourth);
                CHECK(ReadPreparationAtlasPixel(fourth.as_ptr()) == ucolor {8, 27, 66, 255});
            }
        },
        false, ClientEngineTests::MinimalClientEffects::Missing);
}

TEST_CASE("ResourcePreparationOutlivesDeadlineStepsOfAStaticMap", "[resource-preparation]")
{
    int32_t workers = GENERATE(0, 1);
    bool remove_corrupt_record = GENERATE(false, true);
    bool cancel_between_steps = GENERATE(false, true);
    CAPTURE(workers, remove_corrupt_record, cancel_between_steps);

    if constexpr (FO_WEB) {
        if (workers != 0) {
            SKIP("This build has no worker threads");
        }
    }

    ClientEngineTests::CheckMinimalClientDiagnostics(
        [&] {
            GlobalSettings settings {false};
            settings.SetupDefaultSettings();
            settings.ApplyAutoSettings({});
            BakerTests::ApplySelfContainedClientSettings(settings);
            BakerTests::OverrideSetting(settings.Common.Packaged, false);
            BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
            BakerTests::OverrideSetting(settings.Client.Multithreading, true);
            BakerTests::OverrideSetting(settings.Client.MultithreadingMaxWorkers, workers);
            auto observation = safe_alloc::make_shared<PreparationReadObservation>();
            auto client = safe_alloc::make_refcounted<PreparationClientEngine>(&settings, MakePreparationMapResources(observation), &GetApp()->MainWindow);
            auto shutdown = scope_exit([&]() noexcept { safe_call([&] { client->Shutdown(); }); });

            if (workers != 0 && !client->WorkSched.IsParallel()) {
                SKIP("This host leaves no core for a client worker");
            }

            auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {5001}, client->GetProtoMap(client->Hashes.to_hashed_string("PreparationMap")), isize32 {320, 200});
            observation->Map = map;
            auto destroy_map = scope_exit([&]() noexcept {
                observation->Map = nullptr;
                safe_call([&] { map->DestroySelf(); });
            });

            if (remove_corrupt_record) {
                map->SetRemovedStaticItemIds(vector<ident_t> {ident_t {102}});
            }

            map->StartStaticDataLoading();

            // An expired deadline publishes one record per step, while the sprites of the records ahead are already asked for.
            // A step that finds its sprite still on a worker ends empty instead of waiting past the deadline
            auto take_step = [&]() -> bool {
                size_t items_before = map->GetItems().size();

                for (int32_t i = 0; i < 1000; i++) {
                    if (map->ContinueStaticDataLoading(nanotime::now())) {
                        return true;
                    }
                    if (map->GetItems().size() != items_before) {
                        return false;
                    }

                    REQUIRE(workers != 0);
                    coarse_sleep(std::chrono::milliseconds {10});
                }

                FAIL("The step made no progress");
                return false;
            };

            CHECK_FALSE(take_step());
            CHECK(map->IsStaticDataLoading());
            CHECK(map->GetItems().size() == 1);

            auto after_step = client->ResMngr.GetResourcePreparationDiagnostics();
            size_t requested = workers == 0 ? 0 : remove_corrupt_record ? 2 : 1;
            CHECK(after_step.Submitted == requested);
            CHECK(after_step.Consumed == std::min<size_t>(requested, 1));
            CHECK(after_step.Outstanding == requested - std::min<size_t>(requested, 1));

            if (cancel_between_steps) {
                client->ResMngr.AdvanceResourcePreparationGeneration();
                client->ResMngr.DrainPreparedSpriteResources();
                CHECK(client->ResMngr.GetResourcePreparationDiagnostics().Outstanding == 0);
            }

            // The broken record is reported once and costs only its own item
            if (!remove_corrupt_record) {
                CHECK_THROWS_AS(map->ContinueStaticDataLoading(nanotime::now()), DataReadingException);
                CHECK(map->IsStaticDataLoading());
                CHECK(map->GetItems().size() == 1);
            }

            CHECK(take_step());
            CHECK_FALSE(map->IsStaticDataLoading());
            REQUIRE(map->GetItems().size() == 2);
            CHECK(map->GetItems()[1]->GetId() == ident_t {103});
            CHECK(ReadPreparationAtlasPixel(map->GetItems()[1]->GetAnim()) == ucolor {201, 19, 7, 255});

            auto finished = client->ResMngr.GetResourcePreparationDiagnostics();
            CHECK(finished.Outstanding == 0);
            CHECK(finished.ReservedBytes == 0);

            if (!cancel_between_steps) {
                CHECK(finished.Consumed == (workers == 0 ? 0 : 2));
                CHECK(GetPreparationSpriteReads(*observation).size() == 2);
            }
        },
        false, ClientEngineTests::MinimalClientEffects::Missing);
}

TEST_CASE("ResourcePreparationStaticMapStepLeavesARunningSpriteToTheNextStep", "[resource-preparation]")
{
    if constexpr (FO_WEB) {
        SKIP("This build has no worker threads");
    }

    ClientEngineTests::CheckMinimalClientDiagnostics(
        [&] {
            GlobalSettings settings {false};
            settings.SetupDefaultSettings();
            settings.ApplyAutoSettings({});
            BakerTests::ApplySelfContainedClientSettings(settings);
            BakerTests::OverrideSetting(settings.Common.Packaged, false);
            BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
            BakerTests::OverrideSetting(settings.Client.Multithreading, true);
            BakerTests::OverrideSetting(settings.Client.MultithreadingMaxWorkers, 1);
            auto gate = safe_alloc::make_shared<PreparationDecodeGate>();
            auto observation = safe_alloc::make_shared<PreparationReadObservation>();
            observation->WorkerGate = gate;
            auto client = safe_alloc::make_refcounted<PreparationClientEngine>(&settings, MakePreparationMapResources(observation), &GetApp()->MainWindow);
            auto shutdown = scope_exit([&]() noexcept { safe_call([&] { client->Shutdown(); }); });

            if (!client->WorkSched.IsParallel()) {
                SKIP("This host leaves no core for a client worker");
            }

            auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {5001}, client->GetProtoMap(client->Hashes.to_hashed_string("PreparationMap")), isize32 {320, 200});
            auto destroy_map = scope_exit([&]() noexcept { safe_call([&] { map->DestroySelf(); }); });
            auto unblock = scope_exit([&]() noexcept { gate->Open(); });
            map->SetRemovedStaticItemIds(vector<ident_t> {ident_t {102}});

            // The only worker holds the sprite of the first item, so no step may wait for it past the deadline
            REQUIRE(client->ResMngr.PrepareSprite(client->Hashes.to_hashed_string("First.png"), AtlasType::MapSprites) == SpritePreparation::Pending);
            REQUIRE(gate->WaitEntered());
            map->StartStaticDataLoading();

            for (int32_t i = 0; i < 3; i++) {
                CHECK_FALSE(map->ContinueStaticDataLoading(nanotime::now()));
                CHECK(map->IsStaticDataLoading());
                CHECK(map->GetItems().empty());
            }

            gate->Open();
            REQUIRE(map->ContinueStaticDataLoading(std::nullopt));
            REQUIRE(map->GetItems().size() == 2);
            CHECK(map->GetItems()[0]->GetId() == ident_t {101});
            CHECK(map->GetItems()[1]->GetId() == ident_t {103});
            CHECK(ReadPreparationAtlasPixel(map->GetItems()[0]->GetAnim()) == ucolor {17, 29, 43, 255});
        },
        false, ClientEngineTests::MinimalClientEffects::Missing);
}

FO_END_NAMESPACE
