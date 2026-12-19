// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "AgentHost.h"

#if FO_HAVE_AGENT_INTERFACE

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

namespace AgentHostTests
{
    constexpr timespan AGENT_TEST_TIMEOUT {std::chrono::seconds(5)};
    constexpr timespan AGENT_TEST_LINE_TIMEOUT {std::chrono::seconds(20)};

    // Speaks the agent protocol to a host over loopback TCP, one request line per response line
    class AgentTestClient final
    {
    public:
        explicit AgentTestClient(uint16_t port) { REQUIRE(_socket.connect("127.0.0.1", port)); }

        auto Call(string_view method, const nlohmann::json& params) -> nlohmann::json
        {
            nlohmann::json request {};
            request["jsonrpc"] = "2.0";
            request["id"] = ++_nextId;
            request["method"] = method;
            request["params"] = params;

            return CallLine(request.dump());
        }

        auto CallLine(string_view line) -> nlohmann::json
        {
            Send(strex("{}\n", line).str());

            optional<string> response_line {ReadLine()};
            REQUIRE(response_line.has_value());

            nlohmann::json response {};
            response = nlohmann::json::parse(*response_line);
            REQUIRE(response.is_object());
            return response;
        }

        auto Initialize(string_view token = {}, const nlohmann::json& scopes = nullptr) -> nlohmann::json
        {
            nlohmann::json params {};
            params["protocolVersion"] = AgentHost::PROTOCOL_VERSION;

            if (!token.empty()) {
                params["token"] = token;
            }

            if (!scopes.is_null()) {
                params["scopes"] = scopes;
            }

            return Call("initialize", params);
        }

        void Send(string_view text)
        {
            const_span<uint8_t> remaining {make_const_span(text.data(), text.size())};

            while (!remaining.empty()) {
                REQUIRE(_socket.can_write(AGENT_TEST_TIMEOUT));
                int32_t sent {_socket.send(remaining)};
                REQUIRE(sent > 0);
                remaining = remaining.subspan(numeric_cast<size_t>(sent));
            }
        }

        // Returns an empty optional when the host closed the connection before a full line arrived
        auto ReadLine() -> optional<string>
        {
            nanotime deadline {nanotime::now() + AGENT_TEST_LINE_TIMEOUT};

            while (true) {
                size_t line_end {_pending.find('\n')};

                if (line_end != string::npos) {
                    string line {_pending.substr(0, line_end)};
                    _pending.erase(0, line_end + 1);
                    return line;
                }

                REQUIRE(nanotime::now() < deadline);

                if (!_socket.can_read(std::chrono::milliseconds(50))) {
                    continue;
                }

                array<uint8_t, 4096> buffer {};
                int32_t received {_socket.receive(span<uint8_t> {buffer.data(), buffer.size()})};

                if (received <= 0) {
                    return std::nullopt;
                }

                _pending.append(span_to_string(const_span<uint8_t> {buffer.data(), numeric_cast<size_t>(received)}));
            }
        }

    private:
        tcp_socket _socket {};
        string _pending {};
        int32_t _nextId {};
    };

    inline auto GetAgentTestErrorCode(const nlohmann::json& response) -> int64_t
    {
        REQUIRE(response.contains("error"));
        REQUIRE_FALSE(response.contains("result"));
        return response["error"]["code"].get<int64_t>();
    }

    inline auto GetAgentTestResult(const nlohmann::json& response) -> nlohmann::json
    {
        INFO(response.dump());
        REQUIRE(response.contains("result"));
        return response["result"];
    }

    inline auto ListToolNames(const nlohmann::json& tools_result) -> vector<string>
    {
        vector<string> names {};

        for (const nlohmann::json& tool : tools_result["tools"]) {
            names.emplace_back(tool["name"].get<string>());
        }

        return names;
    }
}

FO_END_NAMESPACE

#endif
