// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "VideoClip.h"

#include "ogg/ogg.h"

FO_BEGIN_NAMESPACE

namespace VideoClipTests
{
    // Each logical stream contributes one beginning-of-stream page with a packet that is not a Theora header
    static auto MakeOggWithLogicalStreams(int32_t stream_count) -> vector<uint8_t>
    {
        vector<uint8_t> data {};
        array<uint8_t, 8> packet_bytes {'n', 'o', 't', 'v', 'i', 'd', 'e', 'o'};

        for (int32_t serial {1}; serial <= stream_count; serial++) {
            ogg_stream_state stream {};
            REQUIRE(ogg_stream_init(&stream, serial) == 0);
            auto clear_stream {scope_exit([&stream]() noexcept { ogg_stream_clear(&stream); })};

            ogg_packet packet {};
            packet.packet = packet_bytes.data();
            packet.bytes = numeric_cast<long>(packet_bytes.size());
            packet.b_o_s = 1;
            REQUIRE(ogg_stream_packetin(&stream, &packet) == 0);

            ogg_page page {};
            REQUIRE(ogg_stream_flush(&stream, &page) != 0);
            const_span<uint8_t> header {page.header, numeric_cast<size_t>(page.header_len)};
            const_span<uint8_t> body {page.body, numeric_cast<size_t>(page.body_len)};
            data.insert(data.end(), header.begin(), header.end());
            data.insert(data.end(), body.begin(), body.end());
        }

        return data;
    }
}

TEST_CASE("VideoClipRejectsMoreLogicalStreamsThanItsStreamTable")
{
    // The decoder keeps ten stream states; an eleventh beginning-of-stream page must be refused before it is
    // initialized past that table, and the clip reports a failed header instead of decoding further
    auto data {VideoClipTests::MakeOggWithLogicalStreams(11)};

    REQUIRE_THROWS_AS(VideoClip(std::move(data)), VideoClipException);
}

TEST_CASE("VideoClipRejectsAStreamWithoutTheoraHeaders")
{
    // Within the stream table a file without Theora headers still fails, at the end of its data
    auto data {VideoClipTests::MakeOggWithLogicalStreams(10)};

    REQUIRE_THROWS_AS(VideoClip(std::move(data)), VideoClipException);
}

FO_END_NAMESPACE
