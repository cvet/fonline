// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Baker.h"
#include "DataSerialization.h"
#include "LinkDelay.h"
#include "NetBuffer.h"
#include "Server.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

// Move requests go through the export scripts call, because that is where a refused request decides what observers hear
ptr<MovingContext> Server_Critter_MoveToHex(ptr<Critter> self, mpos hex, int32_t cut, int32_t speed, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallabck);
FO_SCRIPT_API void Server_Player_ViewMapArea(ptr<Player> self, ptr<Map> map, mpos hex, int32_t radius, nptr<ServerEntity> context);
FO_SCRIPT_API void Server_Player_ReturnFromViewMap(ptr<Player> self);
FO_SCRIPT_API void Server_Critter_SendOffMapGroupInfo(ptr<Critter> self);

// An arrival report settles the server position before the action behind it is read. The rig runs no script; an
// AngelScript build still needs one bytecode file to start, so it gets an empty one
namespace
{
    // One decoded outgoing packet: fields actually written by the production sender, never reconstructed state
    struct TransportPacketSnapshot
    {
        NetMessage Message {};
        uint32_t FrameBytes {};
        bool PingAnswer {};
        ident_t CrId {};
        int32_t WholeMs {};
        int32_t ElapsedMs {};
        uint16_t Speed {};
        mpos StartHex {};
        vector<hdir> Steps {};
        vector<uint16_t> ControlSteps {};
        ipos16 EndHexOffset {};
        uint64_t MovingRevision {};
        float32_t LeaseDistance {};
        int64_t SenderMs {};
        nanotime ReceiveTime {};
    };

    // Copied CritterAttachments wire payload, so recipient assertions never read production attachment state
    struct CritterAttachmentSnapshot
    {
        ident_t CrId {};
        bool IsAttached {};
        ident_t MasterId {};
        vector<ident_t> AttachedIds {};
    };

    class MoveReconciliationConnection final : public NetworkServerConnection
    {
    public:
        // Plays the client half of the secure channel: the offer waits until a ServerConnection takes it over, and
        // its answer, read back in DispatchImpl, opens the channel the reports are sealed into
        explicit MoveReconciliationConnection(ptr<ServerNetworkSettings> settings) :
            NetworkServerConnection(settings),
            _clientChannel {vector<crypto::key_bytes> {ParseSecureChannelKey(BakerTests::TEST_CHANNEL_PUBLIC_KEY, "Test")}}
        {
            _host = "Test";

            vector<uint8_t> offer {};
            _clientChannel.TakeHandshakeOutput(offer);
            ReceiveCallback(offer);
        }
        MoveReconciliationConnection(const MoveReconciliationConnection&) = delete;
        MoveReconciliationConnection(MoveReconciliationConnection&&) noexcept = delete;
        auto operator=(const MoveReconciliationConnection&) = delete;
        auto operator=(MoveReconciliationConnection&&) noexcept = delete;
        ~MoveReconciliationConnection() override = default;

        [[nodiscard]] auto CountReceivedMovement(NetMessage message, ident_t cr_id) -> size_t
        {
            scoped_lock locker {_clientChannelLocker};

            return numeric_cast<size_t>(std::ranges::count_if(_receivedMovement, [message, cr_id](const ReceivedMovement& received) { return received.Message == message && received.CritterId == cr_id; }));
        }

        [[nodiscard]] auto CountReceivedCritterMessage(NetMessage message, ident_t cr_id) -> size_t
        {
            scoped_lock locker {_clientChannelLocker};

            return numeric_cast<size_t>(std::ranges::count(_receivedCritterMessages, std::pair {message, cr_id}));
        }

        [[nodiscard]] auto ReadReceivedSenderTime(NetMessage message, ident_t cr_id) -> int64_t
        {
            scoped_lock locker {_clientChannelLocker};

            for (auto it {_receivedMovement.rbegin()}; it != _receivedMovement.rend(); ++it) {
                const ReceivedMovement& received {*it};

                if (received.Message != message || received.CritterId != cr_id) {
                    continue;
                }

                NetInBuffer packet {numeric_cast<size_t>(_settings->Network.NetBufferSize)};
                packet.AddData(received.Data);
                REQUIRE(packet.ReadMsg() == message);
                REQUIRE(packet.Read<ident_t>() == cr_id);

                if (message == NetMessage::CritterMove) {
                    (void)packet.Read<uint32_t>();
                    (void)packet.Read<uint32_t>();
                    (void)packet.Read<uint32_t>();
                    (void)packet.Read<uint16_t>();
                    (void)packet.Read<mpos>();

                    uint16_t steps_count {packet.Read<uint16_t>()};

                    for (uint16_t i {0}; i < steps_count; i++) {
                        (void)packet.Read<hdir>();
                    }

                    uint16_t control_steps_count {packet.Read<uint16_t>()};

                    for (uint16_t i {0}; i < control_steps_count; i++) {
                        (void)packet.Read<uint16_t>();
                    }

                    (void)packet.Read<ipos16>();
                    (void)packet.Read<uint64_t>();
                    (void)packet.Read<float32_t>();
                }
                else {
                    REQUIRE(message == NetMessage::CritterMoveLease);
                    (void)packet.Read<uint64_t>();
                    (void)packet.Read<float32_t>();
                }

                return packet.Read<int64_t>();
            }

            FO_VERIFY_AND_THROW(false, "Movement message was not received", message, cr_id);
        }

        void Receive(const_span<uint8_t> buf)
        {
            vector<uint8_t> sealed {};

            {
                scoped_lock locker {_clientChannelLocker};

                _clientChannel.Seal(buf, sealed);
            }

            ReceiveCallback(sealed);
        }

        // The last correction of a critter this connection's player moves, which every order names back
        [[nodiscard]] auto GetSeenMoveCorrection() -> uint32_t
        {
            scoped_lock locker {_clientChannelLocker};

            return _seenMoveCorrection;
        }

        void ClearReceivedMovement()
        {
            scoped_lock locker {_clientChannelLocker};

            _receivedMovement.clear();
        }

        [[nodiscard]] auto GetReceivedAttachmentSnapshots() -> vector<CritterAttachmentSnapshot>
        {
            scoped_lock locker {_clientChannelLocker};

            return _receivedAttachmentSnapshots;
        }

        [[nodiscard]] auto GetReceivedCritterMessages() -> vector<std::pair<NetMessage, ident_t>>
        {
            scoped_lock locker {_clientChannelLocker};

            return _receivedCritterMessages;
        }

        [[nodiscard]] auto GetReceivedTransportPackets() -> vector<TransportPacketSnapshot>
        {
            scoped_lock locker {_clientChannelLocker};

            return _transportPackets;
        }

        void ClearReceivedCritterMessages()
        {
            scoped_lock locker {_clientChannelLocker};

            _receivedCritterMessages.clear();
        }

        void ClearReceivedAttachmentSnapshots()
        {
            scoped_lock locker {_clientChannelLocker};

            _receivedAttachmentSnapshots.clear();
        }

        void ClearReceivedTransportPackets()
        {
            scoped_lock locker {_clientChannelLocker};

            _transportPackets.clear();
        }

        // Holding dispatch leaves framed output queued; the next dispatch compresses and seals it in order
        void SetDispatchHold(bool held)
        {
            scoped_lock locker {_clientChannelLocker};

            _dispatchHeld = held;
        }

    protected:
        void DispatchImpl() override
        {
            scoped_lock locker {_clientChannelLocker};

            if (_dispatchHeld) {
                return;
            }

            vector<uint8_t> encoded_data {SendCallback()};

            if (!encoded_data.empty()) {
                _clientChannel.Receive(encoded_data, _plainData);
                RecordCritterMessages();
                _plainData.clear();
            }
        }

        void DisconnectImpl() override { }

    private:
        struct ReceivedMovement
        {
            NetMessage Message {};
            ident_t CritterId {};
            vector<uint8_t> Data {};
        };

        // The compressed stream is continuous, so every packet is unpacked in order even when nothing in it is recorded
        void RecordCritterMessages()
        {
            if (_plainData.empty()) {
                return;
            }

            const_span<uint8_t> data {_plainData};

            if (!_settings->Network.DisableZlibCompression) {
                _decompressor.decompress(_plainData, _unpackedData);
                data = _unpackedData;
            }

            constexpr size_t header_size {sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage)};
            size_t offset {0};

            while (offset < data.size()) {
                FO_VERIFY_AND_THROW(data.size() - offset >= header_size, "Truncated outgoing network message header", data.size(), offset);

                uint32_t message_signature {};
                uint32_t message_size {};
                NetMessage message {};
                memory::copy(&message_signature, data.data() + offset, sizeof(message_signature));
                memory::copy(&message_size, data.data() + offset + sizeof(uint32_t), sizeof(message_size));
                memory::copy(&message, data.data() + offset + sizeof(uint32_t) + sizeof(message_size), sizeof(message));

                FO_VERIFY_AND_THROW(message_signature == NetBuffer::NETMSG_SIGNATURE, "Invalid outgoing network message signature", message_signature, offset);
                FO_VERIFY_AND_THROW(message_size >= header_size && message_size <= data.size() - offset, "Invalid outgoing network message size", message_size, data.size(), offset);

                if (message == NetMessage::Ping) {
                    FO_VERIFY_AND_THROW(message_size >= header_size + sizeof(bool), "Truncated ping answer");

                    if (data[offset + header_size] != 0) {
                        _receivedMovement.push_back(ReceivedMovement {.Message = message, .CritterId = ident_t {}});
                    }
                }
                else if (message == NetMessage::CritterMove || message == NetMessage::CritterPos || message == NetMessage::CritterMoveLease) {
                    FO_VERIFY_AND_THROW(message_size >= header_size + sizeof(ident_t), "Truncated outgoing movement message", message_size);

                    ident_t cr_id {};
                    memory::copy(&cr_id, data.data() + offset + header_size, sizeof(cr_id));
                    const_span<uint8_t> message_data {data.subspan(offset, message_size)};
                    _receivedMovement.push_back(ReceivedMovement {.Message = message, .CritterId = cr_id, .Data = vector<uint8_t>(message_data.begin(), message_data.end())});
                }

                if (message == NetMessage::CritterMove || message == NetMessage::CritterPos) {
                    FO_VERIFY_AND_THROW(message_size >= header_size + sizeof(ident_t) + sizeof(uint32_t), "Truncated outgoing movement message", message_size);

                    uint32_t correction {};
                    memory::copy(&correction, data.data() + offset + header_size + sizeof(ident_t), sizeof(correction));
                    _seenMoveCorrection = correction != 0 ? correction : _seenMoveCorrection;
                }

                if (message == NetMessage::CritterMove || message == NetMessage::CritterPos || message == NetMessage::CritterAttachments || message == NetMessage::AddCritter) {
                    FO_VERIFY_AND_THROW(message_size >= header_size + sizeof(ident_t), "Truncated outgoing movement message", message_size);

                    ident_t cr_id {};
                    memory::copy(&cr_id, data.data() + offset + header_size, sizeof(cr_id));
                    _receivedCritterMessages.emplace_back(message, cr_id);
                }

                if (message == NetMessage::Ping || message == NetMessage::CritterMove || message == NetMessage::CritterMoveLease) {
                    const_span<uint8_t> payload {data.subspan(offset + header_size, message_size - header_size)};
                    _transportPackets.emplace_back(DecodeTransportPacket(message, payload, nanotime::now(), message_size));
                }

                if (message == NetMessage::CritterAttachments) {
                    _receivedAttachmentSnapshots.emplace_back(DecodeAttachmentSnapshot(data.subspan(offset + header_size, message_size - header_size)));
                }

                offset += message_size;
            }
        }

        template<typename T>
        static void ReadTransportField(const_span<uint8_t> payload, size_t& pos, T& value)
        {
            FO_VERIFY_AND_THROW(pos <= payload.size() && sizeof(T) <= payload.size() - pos, "Truncated outgoing transport payload", payload.size(), pos, sizeof(T));
            memory::copy(&value, payload.data() + pos, sizeof(T));
            pos += sizeof(T);
        }

        // Payloads of Player::Send_Ping, Player::SendCritterMoving and Player::Send_MovingLease in their wire order
        [[nodiscard]] static auto DecodeTransportPacket(NetMessage message, const_span<uint8_t> payload, nanotime receive_time, uint32_t frame_bytes) -> TransportPacketSnapshot
        {
            TransportPacketSnapshot snapshot {};
            snapshot.Message = message;
            snapshot.FrameBytes = frame_bytes;
            snapshot.ReceiveTime = receive_time;

            size_t pos {0};

            switch (message) {
            case NetMessage::Ping:
                ReadTransportField(payload, pos, snapshot.PingAnswer);
                ReadTransportField(payload, pos, snapshot.SenderMs);
                break;
            case NetMessage::CritterMoveLease:
                ReadTransportField(payload, pos, snapshot.CrId);
                ReadTransportField(payload, pos, snapshot.MovingRevision);
                ReadTransportField(payload, pos, snapshot.LeaseDistance);
                ReadTransportField(payload, pos, snapshot.SenderMs);
                break;
            case NetMessage::CritterMove: {
                uint32_t correction {0};
                ReadTransportField(payload, pos, snapshot.CrId);
                ReadTransportField(payload, pos, correction);
                ReadTransportField(payload, pos, snapshot.WholeMs);
                ReadTransportField(payload, pos, snapshot.ElapsedMs);
                ReadTransportField(payload, pos, snapshot.Speed);
                ReadTransportField(payload, pos, snapshot.StartHex);

                uint16_t step_count {0};
                ReadTransportField(payload, pos, step_count);
                FO_VERIFY_AND_THROW(step_count <= (payload.size() - pos) / sizeof(hdir), "Outgoing movement step count exceeds remaining bytes", step_count, payload.size(), pos);
                snapshot.Steps.resize(step_count);

                for (uint16_t i = 0; i < step_count; i++) {
                    ReadTransportField(payload, pos, snapshot.Steps[i]);
                }

                uint16_t control_count {0};
                ReadTransportField(payload, pos, control_count);
                FO_VERIFY_AND_THROW(control_count <= (payload.size() - pos) / sizeof(uint16_t), "Outgoing movement control count exceeds remaining bytes", control_count, payload.size(), pos);
                snapshot.ControlSteps.resize(control_count);

                for (uint16_t i = 0; i < control_count; i++) {
                    ReadTransportField(payload, pos, snapshot.ControlSteps[i]);
                }

                ReadTransportField(payload, pos, snapshot.EndHexOffset);
                ReadTransportField(payload, pos, snapshot.MovingRevision);
                ReadTransportField(payload, pos, snapshot.LeaseDistance);
                ReadTransportField(payload, pos, snapshot.SenderMs);
            } break;
            default:
                throw GenericException("Unsupported outgoing transport packet", message);
            }

            FO_VERIFY_AND_THROW(pos == payload.size(), "Outgoing transport payload has trailing bytes", message, payload.size(), pos);

            return snapshot;
        }

        // Payload of Player::Send_Attachments: id, attached flag, master id, attached count and each attached id
        [[nodiscard]] static auto DecodeAttachmentSnapshot(const_span<uint8_t> payload) -> CritterAttachmentSnapshot
        {
            constexpr size_t fixed_size {sizeof(ident_t) + sizeof(bool) + sizeof(ident_t) + sizeof(uint16_t)};
            FO_VERIFY_AND_THROW(payload.size() >= fixed_size, "Truncated outgoing attachments payload", payload.size());

            size_t pos {0};
            CritterAttachmentSnapshot snapshot {};

            memory::copy(&snapshot.CrId, payload.data() + pos, sizeof(snapshot.CrId));
            pos += sizeof(snapshot.CrId);

            memory::copy(&snapshot.IsAttached, payload.data() + pos, sizeof(snapshot.IsAttached));
            pos += sizeof(snapshot.IsAttached);

            memory::copy(&snapshot.MasterId, payload.data() + pos, sizeof(snapshot.MasterId));
            pos += sizeof(snapshot.MasterId);

            uint16_t attached_count {0};
            memory::copy(&attached_count, payload.data() + pos, sizeof(attached_count));
            pos += sizeof(attached_count);

            FO_VERIFY_AND_THROW(attached_count <= (payload.size() - pos) / sizeof(ident_t), "Outgoing attachments payload count exceeds remaining bytes", attached_count, payload.size(), pos);

            snapshot.AttachedIds.reserve(attached_count);

            for (uint16_t i = 0; i < attached_count; i++) {
                ident_t attached_id {};
                memory::copy(&attached_id, payload.data() + pos, sizeof(attached_id));
                pos += sizeof(attached_id);
                snapshot.AttachedIds.emplace_back(attached_id);
            }

            FO_VERIFY_AND_THROW(pos == payload.size(), "Outgoing attachments payload has trailing bytes", payload.size(), pos);

            return snapshot;
        }

        mutex _clientChannelLocker {};
        SecureChannel _clientChannel;
        vector<uint8_t> _plainData {};
        stream_decompressor _decompressor {};
        vector<uint8_t> _unpackedData {};
        vector<ReceivedMovement> _receivedMovement {};
        uint32_t _seenMoveCorrection {};
        vector<pair<NetMessage, ident_t>> _receivedCritterMessages {};
        vector<CritterAttachmentSnapshot> _receivedAttachmentSnapshots {};
        vector<TransportPacketSnapshot> _transportPackets {};
        bool _dispatchHeld {};
    };

    auto MakeSettings() -> GlobalSettings
    {
        GlobalSettings settings {false};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedServerSettings(settings);
        BakerTests::OverrideSetting(settings.Server.DbStorage, string {"Memory"});
        BakerTests::OverrideSetting(settings.Server.WriteHealthFile, false);
        BakerTests::OverrideSetting(settings.Common.Packaged, false);
        BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
        return settings;
    }

    auto MakeEmptyMapBlob() -> vector<uint8_t>
    {
        vector<uint8_t> map_data {};
        data_writer writer {map_data};

        writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
        writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);
        writer.write<uint32_t>(uint32_t {0}); // hashes_count
        writer.write<uint32_t>(uint32_t {0}); // cr_count
        writer.write<uint32_t>(uint32_t {0}); // item_count
        return map_data;
    }

    auto MakeMapProtoBlob(BakerServerEngine& proto_engine, hstring type_name, string_view proto_name, msize map_size) -> vector<uint8_t>
    {
        vector<uint8_t> props_data {};
        set<hstring> str_hashes {};

        auto registrar {proto_engine.GetPropertyRegistrar(type_name)};
        REQUIRE(static_cast<bool>(registrar));

        ProtoMap proto {proto_engine.Hashes.to_hashed_string(proto_name), registrar};
        proto.SetSize(map_size);
        proto.GetProperties()->StoreAllData(props_data, str_hashes);
        ignore_unused(str_hashes);

        vector<uint8_t> protos_data {};
        data_writer writer {protos_data};

        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint16_t>(numeric_cast<uint16_t>(type_name.as_str().length()));
        writer.write_string_bytes(type_name.as_str());
        writer.write<uint16_t>(numeric_cast<uint16_t>(proto_name.length()));
        writer.write_string_bytes(proto_name);
        writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));

        if (!props_data.empty()) {
            writer.write_bytes({props_data.data(), props_data.size()});
        }

        return protos_data;
    }

    auto MakeResources(bool with_commit_trigger = false) -> FileSystem
    {
        vector<uint8_t> metadata_blob {BakerTests::MakeEmptyMetadataBlob()};

        auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("MoveReconciliationCompiler")};
        compiler_source->AddFile("Metadata.fometa-server", metadata_blob);

        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_source));

        BakerServerEngine proto_engine {compiler_resources};
        hstring critter_type {proto_engine.Hashes.to_hashed_string("Critter")};
        hstring location_type {proto_engine.Hashes.to_hashed_string("Location")};
        hstring map_type {proto_engine.Hashes.to_hashed_string("Map")};

        auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("MoveReconciliationRuntime")};
        runtime_source->AddFile("Metadata.fometa-server", metadata_blob);
#if FO_ANGELSCRIPT_SCRIPTING
        runtime_source->AddFile("MoveReconciliation.fos-bin-server", BakerTests::CompileInlineScripts(&proto_engine, "MoveReconciliationScripts", {{"Scripts/MoveReconciliation.fos", "void MoveReconciliationFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
        runtime_source->AddFile("MoveCritter.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, critter_type, "TestCritter"));
        runtime_source->AddFile("MoveLocation.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoLocation>(proto_engine, location_type, "TestLocation"));
        runtime_source->AddFile("TestMap.fopro-bin-server", MakeMapProtoBlob(proto_engine, map_type, "TestMap", msize {200, 200}));
        runtime_source->AddFile("TestMap.fomap-bin-server", MakeEmptyMapBlob());

        if (with_commit_trigger) {
            hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
            vector<pair<string, function<void(ProtoItem&)>>> trigger_protos {};
            trigger_protos.emplace_back("CommitTrigger", nullptr);
            trigger_protos.emplace_back("MultihexTrigger", [](ProtoItem& proto) { proto.SetMultihexLines(vector<uint8_t> {numeric_cast<uint8_t>(hdir::NorthEast.value()), 1}); });
            runtime_source->AddFile("CommitTrigger.fopro-bin-server", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, item_type, trigger_protos));
        }

        FileSystem resources {};
        resources.AddCustomSource(std::move(runtime_source));
        return resources;
    }

    auto WaitForStart(ptr<ServerEngine> server) -> string
    {
        for (int32_t i {0}; i < 6000; i++) {
            if (server->IsStarted()) {
                return {};
            }
            if (server->IsStartingError()) {
                return "ServerEngine startup failed";
            }

            coarse_sleep(std::chrono::milliseconds {10});
        }

        return "ServerEngine startup timed out";
    }

    auto CreateLoggedPlayer(ptr<ServerEngine> server, shared_ptr<NetworkServerConnection> net_connection, string_view name) -> ptr<Player>
    {
        auto not_logged_in_player {server->CreateNotLoggedInPlayer(std::move(net_connection))};

        not_logged_in_player->SetName(name);
        not_logged_in_player->SetLastControlledCritterId(ident_t {1});

        return server->LoginPlayerToNewRecord(not_logged_in_player);
    }

    void SendCritterMoveFinished(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, mpos reported_end_hex, mpos client_hex, ipos16 client_hex_offset, mdir client_dir)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::SendCritterMoveFinished);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(reported_end_hex);
        packet.Write(client_hex);
        packet.Write(client_hex_offset);
        packet.Write(client_dir);
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    void SendCritterInWay(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, ident_t blocker_id)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::SendCritterInWay);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(blocker_id);
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    void SendStopCritterMove(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, mpos client_hex, ipos16 client_hex_offset, mdir client_dir, optional<uint32_t> seen_correction = std::nullopt)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::SendStopCritterMove);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(seen_correction.value_or(connection->GetSeenMoveCorrection()));
        packet.Write(client_hex);
        packet.Write(client_hex_offset);
        packet.Write(client_dir);
        packet.Write(nanotime::now().milliseconds());
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    void SendCritterMove(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, uint16_t speed, mpos start_hex, const vector<mdir>& steps, int64_t sender_ms, uint32_t plan_seq = 0, float32_t lease_time = 0.0f, optional<mpos> ordered_hex = std::nullopt, optional<uint32_t> seen_correction = std::nullopt)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        ipos32 end_hex {start_hex.x, start_hex.y};

        for (mdir step : steps) {
            GeometryHelper::MoveHexByDirUnsafe(end_hex, step.hex());
        }

        packet.StartMsg(NetMessage::SendCritterMove);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(seen_correction.value_or(connection->GetSeenMoveCorrection()));
        packet.Write(speed);
        packet.Write(start_hex);
        packet.Write(numeric_cast<uint16_t>(steps.size()));

        for (mdir step : steps) {
            packet.Write(step.hex());
        }

        packet.Write(uint16_t {1});
        packet.Write(numeric_cast<uint16_t>(steps.size()));
        packet.Write(ipos16 {});
        packet.Write(ordered_hex.value_or(mpos {numeric_cast<mcoord_t>(end_hex.x), numeric_cast<mcoord_t>(end_hex.y)}));
        packet.Write(plan_seq);
        packet.Write(lease_time * numeric_cast<float32_t>(speed) / 1000.0f);
        packet.Write(sender_ms);
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    void SendCritterMoveLease(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, uint32_t plan_seq, float32_t lease_time, uint16_t sender_speed = 300)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::SendCritterMoveLease);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(plan_seq);
        packet.Write(lease_time * numeric_cast<float32_t>(sender_speed) / 1000.0f);
        packet.Write(nanotime::now().milliseconds());
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    // A ping stamped with the client's clock gives the link its usual transit before any move is measured against it
    void SendPing(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, int64_t sender_ms)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::Ping);
        packet.Write(true);
        packet.Write(sender_ms);
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    void SendCritterMove(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ptr<Critter> cr, uint16_t speed)
    {
        SendCritterMove(connection, server, cr->GetMapId(), cr->GetId(), speed, cr->GetHex(), vector<mdir> {mdir {hdir::East}, mdir {hdir::East}, mdir {hdir::East}}, nanotime::now().milliseconds());
    }

    void SendCritterStop(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ptr<Critter> cr)
    {
        SendStopCritterMove(connection, server, cr->GetMapId(), cr->GetId(), cr->GetHex(), cr->GetHexOffset(), cr->GetDir());
    }

    void SendCritterDir(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ptr<Critter> cr, mdir dir)
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};

        packet.StartMsg(NetMessage::SendCritterDir);
        packet.Write(cr->GetMapId());
        packet.Write(cr->GetId());
        packet.Write(dir);
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    // Plants a measured round trip the way a ping exchange would, so a test exercises the real arrival
    // allowance instead of the bare movement period a never-pinged connection is limited to
    void PlantConnectionRoundTrip(ptr<Player> player, ptr<ServerEngine> server, timespan round_trip)
    {
        auto connection {player->GetConnection()};
        nanotime request_time {server->GameTime.GetFrameTime()};

        connection->RegisterPingRequest(request_time);
        connection->RegisterPingAnswer(request_time + round_trip);
    }

    auto WaitForUnlockedServerCondition(ptr<ServerEngine> server, bool& locked, const function<bool()>& condition, std::chrono::milliseconds timeout = std::chrono::milliseconds {1000}) -> bool
    {
        FO_VERIFY_AND_THROW(locked, "Server must be locked before waiting on condition");

        server->Unlock();
        locked = false;

        auto deadline {std::chrono::steady_clock::now() + timeout};

        while (std::chrono::steady_clock::now() < deadline) {
            coarse_sleep(std::chrono::milliseconds {5});

            if (!server->Lock(timespan {std::chrono::seconds {10}})) {
                continue;
            }

            locked = true;

            if (condition()) {
                return true;
            }

            server->Unlock();
            locked = false;
        }

        if (!locked) {
            if (!server->Lock(timespan {std::chrono::seconds {10}})) {
                return false;
            }

            locked = true;
        }

        return condition();
    }
}

TEST_CASE("ServerCritterMovePositionReconciliation")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    bool server_locked {true};
    auto unlock {scope_exit([&server, &server_locked]() noexcept {
        safe_call([&server, &server_locked] {
            if (server_locked) {
                server->Unlock();
            }
        });
    })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("TransferLandsOnTheHexWithoutTheInterruptedStep")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos landing_hex {40, 40};

        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);

        // A critter caught between two hexes carries that step as a sub-hex offset; a teleport must not keep it,
        // or every client normalizes it into a neighbouring hex and the next move starts one hex off
        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {1}, move_steps, control_steps, ipos16 {}, nullptr);
        cr->SetHexOffset(ipos16 {12, -6});
        REQUIRE(cr->IsMoving());

        server->MapMngr.TransferToMap(cr, map, landing_hex, mdir {}, std::nullopt);

        CHECK_FALSE(cr->IsMoving());
        CHECK(cr->GetHex() == landing_hex);
        CHECK(cr->GetHexOffset() == ipos16 {});

        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("RefusesArrivalBeyondCatchUpAllowance")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "MoveFinishedTooEarly")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        // One pixel per second leaves the whole movement far outside any allowance this connection can earn,
        // so the reported arrival is a claim to skip travel the client cannot have performed
        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {1}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        auto moving {cr->GetMoving()};
        REQUIRE(static_cast<bool>(moving));
        mpos end_hex {moving->GetEndHex()};

        SendCritterMoveFinished(test_connection, server, map->GetId(), cr->GetId(), end_hex, end_hex, ipos16 {}, mdir {});

        // Nothing is expected to change, so this wait must run out instead of succeeding
        CHECK_FALSE(WaitForUnlockedServerCondition(
            server, server_locked,
            [&server, &cr] {
                auto ctx {server->RequireCurrentSyncContext()};
                ctx->SyncEntity(cr);
                return !cr->IsMoving();
            },
            std::chrono::milliseconds {300}));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK(cr->IsMoving());
        CHECK(cr->GetHex() == server_hex);

        server->StopCritterMoving(cr.get());
        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("ReconcilesReportedPositionWithinAllowance")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "MoveFinishedAccepted")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos first_step_hex {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(first_step_hex, hdir::East, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        PlantConnectionRoundTrip(player, server, timespan {std::chrono::milliseconds {800}});

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {400}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        auto moving {cr->GetMoving()};
        REQUIRE(static_cast<bool>(moving));
        mpos end_hex {moving->GetEndHex()};

        // The allowance is min(round trip / 2, MoveFinishCatchUpMaxMs) + CritterMovingPeriodMs. This movement
        // is authored to fit inside it, and the guard fails loudly if the hex metric or the defaults change
        int32_t allowed_catch_up_ms {std::min(400, server->Settings->Server.MoveFinishCatchUpMaxMs) + server->Settings->Server.CritterMovingPeriodMs};
        REQUIRE(moving->GetWholeTime().to_ms<float64_t>() < numeric_cast<float32_t>(allowed_catch_up_ms));

        // Reporting arrival one hex in must settle the critter there, short of where the plan ends. Left to
        // itself the movement would carry it to end_hex, so this is what the reconciliation actually decides
        SendCritterMoveFinished(test_connection, server, map->GetId(), cr->GetId(), end_hex, first_step_hex, ipos16 {}, mdir {});

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK_FALSE(cr->IsMoving());
        CHECK(cr->GetHex() == first_step_hex);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("IgnoresArrivalNamingAnotherPlan")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "MoveFinishedStalePlan")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos first_step_hex {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(first_step_hex, hdir::East, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        PlantConnectionRoundTrip(player, server, timespan {std::chrono::milliseconds {800}});

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {400}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        auto moving {cr->GetMoving()};
        REQUIRE(static_cast<bool>(moving));
        mpos end_hex {moving->GetEndHex()};

        // The same report as the accepted case except for the plan it names, which this critter is not
        // walking. It must be dropped, leaving the movement to finish where its own plan ends
        SendCritterMoveFinished(test_connection, server, map->GetId(), cr->GetId(), server_hex, first_step_hex, ipos16 {}, mdir {});

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK(cr->GetHex() == end_hex);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("RefusedMoveRequestStopsTheCritterForItsObservers")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "RefusedMoveObserver")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto observer {server->CreateCritter(fn("TestCritter"), true)};
        observer->SetLookDistance(40);
        server->MapMngr.TransferToMap(observer, map, mpos {20, 20}, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, observer);
        REQUIRE(player->GetControlledCritter() == observer.get());

        auto mover {server->CreateCritter(fn("TestCritter"), false)};
        mpos mover_hex {24, 20};
        mpos far_hex {44, 20};
        server->MapMngr.TransferToMap(mover, map, mover_hex, mdir {}, std::nullopt);
        REQUIRE(observer->IsSeeCritter(mover->GetId()));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 5> sync_entities {player, observer, mover, map, loc};
        ctx->SyncEntities(sync_entities);

        auto request_move {[&mover](mpos hex, int32_t speed) { return refcount_ptr<MovingContext>::from_adopted_ref(Server_Critter_MoveToHex(mover, hex, 0, speed, {}).get()); }};

        // The server keeps the critter where it is, so the observer must be told to stop playing the route it last
        // received; left alone, its client walks the critter to the end of that route and leaves it there
        auto refuse_mid_route {[&](mpos hex, int32_t speed, MovingState refusal) {
            auto route {request_move(far_hex, 1)};
            REQUIRE(mover->IsMoving());

            test_connection->Dispatch();
            test_connection->ClearReceivedCritterMessages();

            auto refused {request_move(hex, speed)};
            test_connection->Dispatch();

            CHECK(refused->IsCompleted());
            CHECK(refused->GetCompleteReason() == refusal);
            CHECK(route->GetCompleteReason() == MovingState::Stopped);
            CHECK_FALSE(mover->IsMoving());
            CHECK(mover->GetHex() == mover_hex);
            CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterPos, mover->GetId()) == 1);
            CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterMove, mover->GetId()) == 0);
        }};

        refuse_mid_route(mover_hex, 1, MovingState::Success);
        refuse_mid_route(far_hex, 0, MovingState::CantMove);

        // A request that finds a route replaces the one in progress with a single CritterMove, not a stop and a start
        auto route {request_move(far_hex, 1)};
        REQUIRE(mover->IsMoving());

        test_connection->Dispatch();
        test_connection->ClearReceivedCritterMessages();

        auto retarget {request_move(mpos {24, 40}, 1)};
        test_connection->Dispatch();

        CHECK_FALSE(retarget->IsCompleted());
        CHECK(route->GetCompleteReason() == MovingState::Stopped);
        CHECK(mover->IsMoving());
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterMove, mover->GetId()) == 1);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterPos, mover->GetId()) == 0);

        server->StopCritterMoving(mover);
        server->SwitchPlayerCritter(player, nullptr);
        observer->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(mover);
        server->CrMngr.DestroyCritter(observer);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("MovementMessagesAreStampedAtSendTime")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "MovementSendTime")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
        server->StartCritterMoving(cr, uint16_t {70}, vector<mdir> {hdir::East, hdir::East, hdir::East}, vector<uint16_t> {3}, ipos16 {}, nullptr);

        server->GameTime.Pause();
        auto resume {scope_exit([&server]() noexcept { safe_call([&server] { server->GameTime.Resume(); }); })};

        coarse_sleep(std::chrono::milliseconds {250});
        test_connection->ClearReceivedMovement();

        // A frame snapshot can be old, but its link timestamp belongs to the actual send, not that frame
        int64_t before_send_ms {nanotime::now().milliseconds()};
        player->Send_Moving(cr);
        player->Send_MovingLease(cr);
        int64_t after_send_ms {nanotime::now().milliseconds()};
        test_connection->Dispatch();

        CHECK(test_connection->ReadReceivedSenderTime(NetMessage::CritterMove, cr->GetId()) >= before_send_ms);
        CHECK(test_connection->ReadReceivedSenderTime(NetMessage::CritterMove, cr->GetId()) <= after_send_ms);
        CHECK(test_connection->ReadReceivedSenderTime(NetMessage::CritterMoveLease, cr->GetId()) >= before_send_ms);
        CHECK(test_connection->ReadReceivedSenderTime(NetMessage::CritterMoveLease, cr->GetId()) <= after_send_ms);

        server->StopCritterMoving(cr);
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    // A stop reaching the server after the player's own plan ran out there still names a point on that plan: the server
    // walks back to it rather than correcting the player to the plan's end while its later messages move the server on
    SECTION("StopArrivingAfterTheOwnPlanEndedWalksBackAlongIt")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "LateStopOwnPlan")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos first_step_hex {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(first_step_hex, hdir::East, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {400}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        auto moving {cr->GetMoving()};
        REQUIRE(static_cast<bool>(moving));
        mpos end_hex {moving->GetEndHex()};

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        REQUIRE(cr->GetHex() == end_hex);

        SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), first_step_hex, ipos16 {}, mdir {});

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr, first_step_hex] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return cr->GetHex() == first_step_hex;
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK_FALSE(cr->IsMoving());
        CHECK(cr->GetHex() == first_step_hex);
        CHECK_FALSE(static_cast<bool>(cr->GetFinishedPlayerMoving()));

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    // A move a stall held back for three seconds is played from where the player has walked it by now, not from its
    // start, while a move on time starts at the beginning as before
    SECTION("LateMoveIsPlayedFromWhereThePlayerIsByNow")
    {
        for (int64_t delay_ms : {int64_t {3000}, int64_t {0}}) {
            auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
            auto player {CreateLoggedPlayer(server, test_connection, delay_ms != 0 ? "LateMoveCaughtUp" : "MoveOnTime")};

            auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
            auto map {loc->GetMapByIndex(0)};
            REQUIRE(static_cast<bool>(map));

            auto cr {server->CreateCritter(fn("TestCritter"), true)};
            mpos server_hex {20, 20};

            server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
            server->SwitchPlayerCritter(player, cr);
            REQUIRE(player->GetControlledCritter() == cr.get());

            vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
            SendPing(test_connection, server, nanotime::now().milliseconds());
            SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), uint16_t {20}, server_hex, move_steps, nanotime::now().milliseconds() - delay_ms);

            REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
                auto ctx {server->RequireCurrentSyncContext()};
                ctx->SyncEntity(cr);
                return cr->IsMoving();
            }));

            auto ctx {server->RequireCurrentSyncContext()};
            small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
            ctx->SyncEntities(sync_entities);

            auto moving {cr->GetMoving()};
            REQUIRE(static_cast<bool>(moving));
            float64_t elapsed_ms {moving->GetRuntimeElapsedTime(server->GameTime.GetFrameTime()).to_ms<float64_t>()};

            if (delay_ms != 0) {
                CHECK(elapsed_ms >= 2800.0f);
            }
            else {
                CHECK(elapsed_ms < 1000.0f);
            }

            server->StopCritterMoving(cr.get());
            server->SwitchPlayerCritter(player, nullptr);
            cr->UnmarkIsForPlayer();
            server->CrMngr.DestroyCritter(cr);
            server->MapMngr.DestroyLocation(loc);
        }
    }

    // A held direction is traced far ahead but the server walks it only as far as the player has confirmed holding it:
    // it waits at the lease and walks on once the player renews it
    SECTION("LeasedMoveWaitsAtTheLeaseUntilRenewed")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "LeasedMove")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        // Two hundred milliseconds of a fast plan are about two hexes of twelve
        vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
        SendPing(test_connection, server, nanotime::now().milliseconds());
        SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), uint16_t {300}, server_hex, move_steps, nanotime::now().milliseconds(), 7, 200.0f);

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return cr->IsMoving() && cr->GetMoving()->IsHeldByLease();
        }));

        mpos held_hex {};
        {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            held_hex = cr->GetHex();
        }

        CHECK(GeometryHelper::GetDistance(server_hex, held_hex) <= 3);

        // A renewal under another plan's number is spent; the plan's own moves it on
        SendCritterMoveLease(test_connection, server, map->GetId(), cr->GetId(), 6, 5000.0f);
        SendCritterMoveLease(test_connection, server, map->GetId(), cr->GetId(), 7, 5000.0f);

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr, held_hex] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return GeometryHelper::GetDistance(held_hex, cr->GetHex()) >= 3;
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        if (cr->IsMoving()) {
            server->StopCritterMoving(cr.get());
        }

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("TruncatedDirectionBecomesAnAuthoritativeFinitePlan")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "TruncatedLease")};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);

        mpos blocker_hex {start_hex};

        for (int32_t i {0}; i < 6; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(blocker_hex, hdir::East, map->GetSize()));
        }

        map->SetHexManualBlock(blocker_hex, true, false);
        vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
        SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), uint16_t {100}, start_hex, move_steps, nanotime::now().milliseconds(), 7, 200.0f);

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);
        REQUIRE(cr->GetMoving()->GetSteps().size() == 5);
        CHECK(cr->GetMoving()->GetLeaseTime().to_ms<float64_t>() == 0.0f);

        server->StopCritterMoving(cr);
        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("LeaseRenewalPreservesItsPointAcrossASpeedChange")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "LeaseSpeedChange")};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);

        vector<mdir> steps {vector<mdir>(12, mdir {hdir::East})};
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan::zero, start_hex, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {200.0f}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(cr, moving, player, 7);
        server->ChangeCritterMovingSpeed(cr, uint16_t {150});
        REQUIRE(moving->GetLeaseTime().to_ms<float64_t>() == 400.0f);

        // This renewal was sent before the player learned the new speed: its boundary is still ninety pixels in
        SendCritterMoveLease(test_connection, server, map->GetId(), cr->GetId(), 7, 300.0f, uint16_t {300});

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return cr->IsMoving() && cr->GetMoving()->GetLeaseTime().to_ms<float64_t>() >= 590.0f;
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);
        CHECK(moving->GetLeaseTime().to_ms<float64_t>() == 600.0f);

        server->StopCritterMoving(cr);
        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    // A held direction ends with the session that held it: a player who drops while the server waits at the lease comes
    // back to a critter standing there, not to a plan still under way
    SECTION("LeasedMoveStopsWhenThePlayerDisconnects")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "LeasedMoveDropped")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
        SendPing(test_connection, server, nanotime::now().milliseconds());
        SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), uint16_t {300}, server_hex, move_steps, nanotime::now().milliseconds(), 7, 200.0f);

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return cr->IsMoving() && cr->GetMoving()->IsHeldByLease();
        }));

        player->GetConnection()->HardDisconnect(DisconnectReason::ClientClosed);

        // Movement can stop before the logout worker detaches the player
        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving() && !cr->HasPlayer();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK(GeometryHelper::GetDistance(server_hex, cr->GetHex()) <= 3);

        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }

    // A plan the player did not start - a script walked the critter - is not the player's to take back: a stop naming a
    // point on it after it has ended is answered with the server position, as before
    SECTION("StopArrivingAfterAScriptPlanEndedKeepsTheServerPosition")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "LateStopScriptPlan")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos first_step_hex {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(first_step_hex, hdir::East, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {400}, move_steps, control_steps, ipos16 {}, nullptr);
        REQUIRE(cr->IsMoving());

        auto moving {cr->GetMoving()};
        REQUIRE(static_cast<bool>(moving));
        mpos end_hex {moving->GetEndHex()};

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), first_step_hex, ipos16 {}, mdir {});

        bool walked_back {WaitForUnlockedServerCondition(
            server, server_locked,
            [&server, &cr, first_step_hex] {
                auto ctx {server->RequireCurrentSyncContext()};
                ctx->SyncEntity(cr);
                return cr->GetHex() == first_step_hex;
            },
            std::chrono::milliseconds {300})};

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK_FALSE(walked_back);
        CHECK(cr->GetHex() == end_hex);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    }
}

TEST_CASE("ServerMovementAuthority")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    REQUIRE(WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    bool locked {true};

    auto unlock {scope_exit([&]() noexcept {
        safe_call([&] {
            if (locked) {
                server->Unlock();
            }
        });
    })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto player {CreateLoggedPlayer(server, net, "Driver").hold_ref()};
    auto passenger_net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto passenger {CreateLoggedPlayer(server, passenger_net, "Passenger").hold_ref()};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);

    auto actor {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    auto passenger_actor {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    auto vehicle {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    mpos start {20, 20};
    server->MapMngr.TransferToMap(vehicle, map, start, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(actor, map, mpos {18, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(passenger_actor, map, mpos {18, 22}, mdir {}, std::nullopt);
    server->SwitchPlayerCritter(player, actor);
    server->SwitchPlayerCritter(passenger, passenger_actor);
    actor->AttachToCritter(vehicle);
    passenger_actor->AttachToCritter(vehicle);

    auto cover {[&] {
        small_vector<ptr<ServerEntity>, 7> entities {map, loc};

        for (nptr<ServerEntity> entity : {nptr<ServerEntity> {player}, nptr<ServerEntity> {passenger}, nptr<ServerEntity> {actor}, nptr<ServerEntity> {passenger_actor}, nptr<ServerEntity> {vehicle}}) {
            if (!entity->IsDestroyed()) {
                entities.emplace_back(entity);
            }
        }

        server->RequireCurrentSyncContext()->SyncEntities(entities);
    }};

    auto wait {[&](const function<bool()>& predicate) {
        return WaitForUnlockedServerCondition(
            server, locked,
            [&] {
                cover();
                return predicate();
            },
            std::chrono::milliseconds {1500});
    }};

    auto drain {[&](ptr<MoveReconciliationConnection> connection) {
        size_t before {connection->CountReceivedMovement(NetMessage::Ping, ident_t {})};
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        packet.StartMsg(NetMessage::Ping);
        packet.Write(false);
        packet.Write(nanotime::now().milliseconds());
        packet.EndMsg();
        connection->Receive(packet.GetData());

        REQUIRE(wait([&] { return connection->CountReceivedMovement(NetMessage::Ping, ident_t {}) > before; }));
    }};

    auto send_dir {[&](ptr<MoveReconciliationConnection> connection, mdir dir) {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        packet.StartMsg(NetMessage::SendCritterDir);
        packet.Write(map->GetId());
        packet.Write(vehicle->GetId());
        packet.Write(dir);
        packet.EndMsg();
        connection->Receive(packet.GetData());
    }};

    bool grant {true};
    bool allow_passenger {false};
    bool mutate_attachment {false};
    function<void()> mutate_target {};
    Entity::EventCallbackData authority {};
    authority.SubscriptionPtr = reinterpret_cast<uintptr_t>(&grant);
    authority.Callback = [&](FuncCallData& call) {
        ptr<void> sender_data {call.ArgsData[0]};
        ptr<void> target_data {call.ArgsData[1]};
        ptr<void> allowed_data {call.ArgsData[2]};
        auto sender {make_nptr(*cast_from_void<Entity**>(sender_data.get())).dyn_cast<Player>()};
        auto target {make_nptr(*cast_from_void<Entity**>(target_data.get())).dyn_cast<Critter>()};
        *cast_from_void<bool*>(allowed_data.get()) = grant && target == vehicle && (sender == player || (allow_passenger && sender == passenger));

        if (mutate_attachment && actor->GetIsAttached()) {
            actor->DetachFromCritter();
            actor->AttachToCritter(vehicle);
        }

        if (mutate_target) {
            auto mutation {std::move(mutate_target)};
            mutation();
        }

        return Entity::EventResult::ContinueChain;
    };

    bool subscribed {false};

    auto unsubscribe {scope_exit([&]() noexcept {
        if (subscribed) {
            server->OnPlayerMovementAuthority.Unsubscribe(reinterpret_cast<uintptr_t>(&grant));
        }
    })};

    auto subscribe_authority {[&] {
        server->OnPlayerMovementAuthority.Subscribe(std::move(authority));
        subscribed = true;
    }};

    SECTION("ExplicitDriverGrantMovesTurnsAndStops")
    {
        subscribe_authority();
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(12, mdir {hdir::East}), nanotime::now().milliseconds(), 7, 200.0f);

        CHECK(wait([&] { return vehicle->IsMoving() && vehicle->GetHex() != start && vehicle->GetMoving()->IsHeldByLease(); }));
        CHECK(player->GetControlledCritter() == actor.get());

        if (vehicle->IsMoving()) {
            mpos held {vehicle->GetHex()};
            SendStopCritterMove(net, server, map->GetId(), vehicle->GetId(), held, ipos16 {}, mdir {});

            CHECK(wait([&] { return !vehicle->IsMoving(); }));

            send_dir(net, mdir {180});
            drain(net);

            CHECK(vehicle->GetDir() == mdir {180});
        }
    }

    SECTION("MissingMovementTargetsKeepTheConnectionUsable")
    {
        ident_t missing {vehicle->GetId().underlying_value() + 10000};
        SendCritterMove(net, server, map->GetId(), missing, uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
        SendCritterMoveLease(net, server, map->GetId(), missing, 7, 1000.0f);
        SendStopCritterMove(net, server, map->GetId(), missing, start, ipos16 {}, mdir {});
        SendCritterMoveFinished(net, server, map->GetId(), missing, start, start, ipos16 {}, mdir {});
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        packet.StartMsg(NetMessage::SendCritterDir);
        packet.Write(map->GetId());
        packet.Write(missing);
        packet.Write(mdir {180});
        packet.EndMsg();
        net->Receive(packet.GetData());
        drain(net);

        CHECK_FALSE(vehicle->IsMoving());
        CHECK_FALSE(player->GetConnection()->IsHardDisconnected());
    }

    SECTION("ReconnectInsideMovePolicyRetiresTheOriginalRequestAndBuffer")
    {
        subscribe_authority();
        auto next_net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        bool reconnected {false};
        bool restored_same {false};
        bool candidate_destroyed {false};
        Entity::EventCallbackData policy {};
        policy.SubscriptionPtr = reinterpret_cast<uintptr_t>(&reconnected);
        policy.Callback = [&](FuncCallData&) {
            if (!reconnected) {
                auto candidate {server->CreateNotLoggedInPlayer(next_net).hold_ref()};
                small_vector<ptr<ServerEntity>, 8> entities {player, passenger, actor, passenger_actor, vehicle, map, loc, candidate};
                server->RequireCurrentSyncContext()->SyncEntities(entities);
                auto restored {server->LoginPlayerToExistentRecord(candidate, player->GetId())};
                restored_same = restored == player;
                candidate_destroyed = candidate->IsDestroyed();

                // Drop the displaced Player's cover before returning from the callback
                cover();
                reconnected = true;
            }

            return Entity::EventResult::ContinueChain;
        };

        server->OnPlayerMoveCritter.Subscribe(std::move(policy));

        auto unsubscribe_policy {scope_exit([&]() noexcept { server->OnPlayerMoveCritter.Unsubscribe(reinterpret_cast<uintptr_t>(&reconnected)); })};
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());

        REQUIRE(wait([&] { return reconnected; }));

        drain(next_net);

        CHECK(restored_same);
        CHECK(candidate_destroyed);
        CHECK_FALSE(vehicle->IsMoving());
        CHECK(vehicle->GetHex() == start);

        send_dir(next_net, mdir {180});
        drain(next_net);

        CHECK(vehicle->GetDir() == mdir {180});
    }

    SECTION("ReconnectInsideNestedScriptContextRetiresTheOriginalBuffer")
    {
        subscribe_authority();
        auto next_net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        bool reconnected {false};
        bool restored_same {false};
        bool candidate_destroyed {false};
        Entity::EventCallbackData policy {};
        policy.SubscriptionPtr = reinterpret_cast<uintptr_t>(&reconnected);
        policy.Callback = [&](FuncCallData&) {
            if (!reconnected) {
                (void)server->RunScriptContext([&] {
                    auto candidate {server->CreateNotLoggedInPlayer(next_net).hold_ref()};
                    small_vector<ptr<ServerEntity>, 8> entities {player, passenger, actor, passenger_actor, vehicle, map, loc, candidate};
                    server->RequireCurrentSyncContext()->SyncEntities(entities);
                    auto restored {server->LoginPlayerToExistentRecord(candidate, player->GetId())};
                    restored_same = restored == player;
                    candidate_destroyed = candidate->IsDestroyed();
                    reconnected = true;
                });
            }

            return Entity::EventResult::ContinueChain;
        };

        server->OnPlayerMoveCritter.Subscribe(std::move(policy));

        auto unsubscribe_policy {scope_exit([&]() noexcept { server->OnPlayerMoveCritter.Unsubscribe(reinterpret_cast<uintptr_t>(&reconnected)); })};
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());

        REQUIRE(wait([&] { return reconnected; }));

        drain(next_net);

        CHECK(restored_same);
        CHECK(candidate_destroyed);
        CHECK_FALSE(vehicle->IsMoving());
        CHECK(vehicle->GetHex() == start);

        send_dir(next_net, mdir {180});
        drain(next_net);

        CHECK(vehicle->GetDir() == mdir {180});
    }

    SECTION("NoGrantRejectsAttachedAndUnrelatedTargets")
    {
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
        send_dir(net, mdir {180});
        drain(net);

        CHECK_FALSE(vehicle->IsMoving());
        CHECK(vehicle->GetHex() == start);
        CHECK(vehicle->GetDir() == mdir {});

        actor->DetachFromCritter();
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
        drain(net);

        CHECK_FALSE(vehicle->IsMoving());
    }

    SECTION("PassengerCannotRenewStopFinishOrTurnOwnersPlan")
    {
        subscribe_authority();
        vector<mdir> steps(12, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        uint64_t revision {vehicle->GetMovingRevision()};
        mpos held {vehicle->GetHex()};
        timespan lease {moving->GetLeaseTime()};
        SendCritterMoveLease(passenger_net, server, map->GetId(), vehicle->GetId(), 7, 5000.0f);
        SendStopCritterMove(passenger_net, server, map->GetId(), vehicle->GetId(), held, ipos16 {}, mdir {180});
        SendCritterMoveFinished(passenger_net, server, map->GetId(), vehicle->GetId(), moving->GetEndHex(), held, ipos16 {}, mdir {180});
        send_dir(passenger_net, mdir {180});
        drain(passenger_net);

        CHECK(vehicle->IsMoving());
        CHECK(vehicle->GetMovingRevision() == revision);
        CHECK(vehicle->GetHex() == held);
        CHECK(moving->GetLeaseTime() == lease);

        SendCritterMoveLease(net, server, map->GetId(), vehicle->GetId(), 7, 5000.0f);

        CHECK(wait([&] { return vehicle->GetHex() != held; }));
    }

    SECTION("AnotherGrantedPlayerCannotRenewOwnersPlan")
    {
        allow_passenger = true;
        subscribe_authority();
        vector<mdir> steps(12, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        mpos held {vehicle->GetHex()};
        SendCritterMoveLease(passenger_net, server, map->GetId(), vehicle->GetId(), 7, 5000.0f);
        SendStopCritterMove(passenger_net, server, map->GetId(), vehicle->GetId(), held, ipos16 {}, mdir {});
        drain(passenger_net);

        CHECK(vehicle->IsMoving());
        CHECK(vehicle->GetHex() == held);
        CHECK(moving->GetLeaseTime() == timespan {std::chrono::milliseconds {200}});
    }

    SECTION("StopPolicyReplacementPreservesTheNewOwnersPlan")
    {
        allow_passenger = true;
        subscribe_authority();
        vector<mdir> steps(6, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {6}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        refcount_nptr<MovingContext> replacement {};
        Entity::EventCallbackData stop_policy {};
        stop_policy.SubscriptionPtr = reinterpret_cast<uintptr_t>(&replacement);
        stop_policy.Callback = [&](FuncCallData&) {
            cover();
            refcount_ptr<MovingContext> next {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {1}, steps, vector<uint16_t> {6}, server->GameTime.GetFrameTime(), timespan {}, vehicle->GetHex(), ipos16 {}, ipos16 {})};
            next->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
            replacement = next;
            server->StartCritterMoving(vehicle, std::move(next), passenger, 9);
            return Entity::EventResult::ContinueChain;
        };

        server->OnPlayerMoveCritter.Subscribe(std::move(stop_policy));

        auto unsubscribe_stop {scope_exit([&]() noexcept { server->OnPlayerMoveCritter.Unsubscribe(reinterpret_cast<uintptr_t>(&replacement)); })};
        SendStopCritterMove(net, server, map->GetId(), vehicle->GetId(), vehicle->GetHex(), ipos16 {}, mdir {});
        drain(net);

        CHECK(replacement);
        CHECK(vehicle->IsMoving());
        CHECK(vehicle->GetMoving() == replacement.get());
        CHECK(vehicle->IsPlayerMovementOwner(passenger));
    }

    SECTION("OnlyThePlanOwnerCanReportTheVehiclesArrival")
    {
        allow_passenger = true;
        subscribe_authority();
        vector<mdir> steps(3, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {400}, steps, vector<uint16_t> {3}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(moving->GetWholeTime() - timespan {std::chrono::milliseconds {5}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        SendCritterMoveFinished(passenger_net, server, map->GetId(), vehicle->GetId(), moving->GetEndHex(), moving->GetEndHex(), ipos16 {}, mdir {});
        drain(passenger_net);

        CHECK(vehicle->IsMoving());

        SendCritterMoveFinished(net, server, map->GetId(), vehicle->GetId(), moving->GetEndHex(), moving->GetEndHex(), ipos16 {}, mdir {});

        CHECK(wait([&] { return !vehicle->IsMoving(); }));
        CHECK(vehicle->GetHex() == moving->GetEndHex());
    }

    SECTION("UncontrolledInitiatorDoesNotLeaveAnUnscheduledPlan")
    {
        server->SwitchPlayerCritter(player, nullptr);

        CHECK_THROWS(server->StartCritterMoving(vehicle, uint16_t {300}, vector<mdir>(6, mdir {hdir::East}), vector<uint16_t> {6}, ipos16 {}, player));
        CHECK_FALSE(vehicle->IsMoving());
    }

    SECTION("LivePlanRetiresWhenAuthorityOrDriverLinkChanges")
    {
        subscribe_authority();
        vector<mdir> steps(12, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        SECTION("GrantRevoked")
        {
            grant = false;
        }

        SECTION("SelectedActorRoundTrip")
        {
            server->SwitchPlayerCritter(player, nullptr);
            server->SwitchPlayerCritter(player, actor);
        }

        SECTION("AttachmentRoundTrip")
        {
            actor->DetachFromCritter();
            actor->AttachToCritter(vehicle);
        }

        CHECK(wait([&] { return !vehicle->IsMoving(); }));
    }

    SECTION("DriverDisconnectRetiresLivePlan")
    {
        subscribe_authority();
        vector<mdir> steps(12, mdir {hdir::East});
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(vehicle, moving, player, 7);

        REQUIRE(wait([&] { return vehicle->IsMoving() && vehicle->GetMoving()->IsHeldByLease(); }));

        player->GetConnection()->HardDisconnect(DisconnectReason::ClientClosed);

        CHECK(wait([&] { return !vehicle->IsMoving(); }));
    }

    SECTION("DestroyedGrantArgumentsDoNotLeaveMovementOrDanglingBorrows")
    {
        subscribe_authority();

        SECTION("TargetDestroyed")
        {
            mutate_target = [&] {
                cover();
                server->CrMngr.DestroyCritter(vehicle);
            };

            SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
            drain(net);

            CHECK(vehicle->IsDestroyed());
        }

        SECTION("SelectedActorDestroyed")
        {
            mutate_target = [&] {
                cover();
                server->SwitchPlayerCritter(player, nullptr);
                actor->UnmarkIsForPlayer();
                server->CrMngr.DestroyCritter(actor);
            };

            SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
            drain(net);

            CHECK(actor->IsDestroyed());
            CHECK_FALSE(vehicle->IsMoving());
        }
    }

    SECTION("ActorTransferredDuringGrantInvalidatesRequest")
    {
        auto next_loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")}).hold_ref()};
        auto next_map {next_loc->GetMapByIndex(0).try_hold_ref()};
        REQUIRE(next_map);

        auto cover_both {[&] {
            small_vector<ptr<ServerEntity>, 9> entities {player, passenger, actor, passenger_actor, vehicle, map, loc, next_map, next_loc};
            server->RequireCurrentSyncContext()->SyncEntities(entities);
        }};

        mutate_target = [&] {
            cover_both();
            server->MapMngr.TransferToMap(actor, next_map, mpos {40, 40}, mdir {}, std::nullopt);
        };

        subscribe_authority();
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
        drain(net);

        CHECK(actor->GetMapId() == next_map->GetId());
        CHECK_FALSE(vehicle->IsMoving());

        cover_both();
        server->MapMngr.TransferToMap(actor, map, mpos {18, 20}, mdir {}, std::nullopt);
        server->MapMngr.DestroyLocation(next_loc);
    }

    SECTION("AttachmentChangeInsideGrantInvalidatesRequest")
    {
        mutate_attachment = true;
        subscribe_authority();
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(6, mdir {hdir::East}), nanotime::now().milliseconds());
        drain(net);

        CHECK_FALSE(vehicle->IsMoving());
        CHECK(vehicle->GetHex() == start);
    }

    cover();

    if (!vehicle->IsDestroyed() && vehicle->IsMoving()) {
        server->StopCritterMoving(vehicle);
    }
    if (!actor->IsDestroyed() && actor->GetIsAttached()) {
        actor->DetachFromCritter();
    }

    if (passenger_actor->GetIsAttached()) {
        passenger_actor->DetachFromCritter();
    }
    if (!player->IsDestroyed()) {
        server->SwitchPlayerCritter(player, nullptr);
    }

    server->SwitchPlayerCritter(passenger, nullptr);

    if (!actor->IsDestroyed()) {
        actor->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(actor);
    }

    passenger_actor->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(passenger_actor);

    if (!vehicle->IsDestroyed()) {
        server->CrMngr.DestroyCritter(vehicle);
    }

    server->MapMngr.DestroyLocation(loc);
}

TEST_CASE("ServerMovementSessionIdentity")
{
    auto settings {MakeSettings()};

    // Keep the first submitted plan alive across logout/login without racing its next movement tick
    BakerTests::OverrideSetting(settings.Server.CritterMovingPeriodMs, int32_t {30000});
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    REQUIRE(WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    bool locked {true};

    auto unlock {scope_exit([&]() noexcept {
        safe_call([&] {
            if (locked) {
                server->Unlock();
            }
        });
    })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto player {CreateLoggedPlayer(server, net, "SessionIdentity").hold_ref()};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);

    auto actor {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    mpos start {20, 20};
    server->MapMngr.TransferToMap(actor, map, start, mdir {}, std::nullopt);
    server->SwitchPlayerCritter(player, actor);
    uint64_t original_revision {player->GetMovementControlRevision()};
    ident_t player_id {player->GetId()};
    server->StartCritterMoving(actor, uint16_t {300}, vector<mdir>(12, mdir {hdir::East}), vector<uint16_t> {12}, ipos16 {}, player, timespan {std::chrono::milliseconds {150}});

    auto cover {[&] {
        small_vector<ptr<ServerEntity>, 4> entities {map, loc, actor};

        if (!player->IsDestroyed()) {
            entities.emplace_back(player);
        }

        server->RequireCurrentSyncContext()->SyncEntities(entities);
    }};

    auto wait {[&](const function<bool()>& predicate) {
        return WaitForUnlockedServerCondition(
            server, locked,
            [&] {
                cover();
                return predicate();
            },
            std::chrono::milliseconds {1500});
    }};

    REQUIRE(wait([&] { return actor->IsMoving() && actor->GetHex() != start; }));
    CHECK(actor->IsPlayerMovementOwner(player));

    player->GetConnection()->HardDisconnect(DisconnectReason::ClientClosed);

    REQUIRE(wait([&] { return player->IsDestroyed() && !actor->HasPlayer(); }));
    REQUIRE(actor->IsMoving());
    REQUIRE_FALSE(server->EntityMngr.GetPlayer(player_id));

    auto next_net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto candidate {server->CreateNotLoggedInPlayer(next_net).hold_ref()};
    small_vector<ptr<ServerEntity>, 4> login_entities {map, loc, actor, candidate};
    server->RequireCurrentSyncContext()->SyncEntities(login_entities);
    auto next_player {server->LoginPlayerToExistentRecord(candidate, player_id).hold_ref()};
    server->SwitchPlayerCritter(next_player, actor);

    CHECK(next_player->GetId() == player_id);
    // Revisions come from one engine sequence, so the new session cannot repeat the one the plan recorded
    CHECK(next_player->GetMovementControlRevision() != original_revision);
    CHECK_FALSE(actor->IsPlayerMovementOwner(next_player));

    server->StopCritterMoving(actor);
    server->SwitchPlayerCritter(next_player, nullptr);
    actor->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(actor);
    server->MapMngr.DestroyLocation(loc);
}

struct MovementAuthorityCommitPilotControl
{
    ident_t TargetId {};
    ident_t TriggerId {};
    std::atomic_bool Armed {};
    std::atomic_bool ArmedOnce {};
    std::atomic_uint32_t AfterCommitCalls {};
    std::atomic_uint32_t Mutations {};
    std::atomic_uint32_t WalkIn {};
    std::atomic_uint32_t WalkOut {};
    std::atomic_uint64_t OriginalRevision {};
    std::atomic_uint64_t MutatedRevision {};
    std::atomic_uint32_t Reports {};
    mpos CommittedHex {};
};

TEST_CASE("ServerMovementAuthorityAfterCommitPilot")
{
    int32_t route {GENERATE(0, 1)};
    int32_t mutation {GENERATE(0, 1, 2, 3)};
    CAPTURE(route, mutation);
    auto settings {MakeSettings()};

    if (route == 1) {
        BakerTests::OverrideSetting(settings.Server.CritterMovingPeriodMs, int32_t {30000});
    }

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources(true))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool locked {true};
    auto unlock {scope_exit([&]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    auto net {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto player {CreateLoggedPlayer(server, net, "CommitAuthority").hold_ref()};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {server->Hashes.to_hashed_string("TestMap")}).hold_ref()};
    auto map {location->GetMapByIndex(0).try_hold_ref()};
    REQUIRE(map);
    auto actor {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), true).hold_ref()};
    ident_t actor_id {actor->GetId()};
    ident_t map_id {map->GetId()};
    mpos start {20, 20};
    mpos first_hex {start};
    mpos relocated_hex {40, 40};
    REQUIRE(GeometryHelper::MoveHexByDir(first_hex, hdir::East, map->GetSize()));
    REQUIRE(first_hex != start);
    REQUIRE(first_hex != relocated_hex);
    server->MapMngr.TransferToMap(actor, map, start, mdir {}, std::nullopt);
    server->SwitchPlayerCritter(player, actor);
    auto trigger {server->ItemMngr.CreateItemOnHex(map, first_hex, mdir {}, server->Hashes.to_hashed_string("CommitTrigger"), nullptr).hold_ref()};
    ident_t trigger_id {trigger->GetId()};
    trigger->SetNoBlock(true);
    trigger->SetShootThru(true);
    trigger->SetIsTrigger(true);
    auto cover {[&] {
        small_vector<ptr<ServerEntity>, 5> entities {player, location, map, actor, trigger};
        server->RequireCurrentSyncContext()->SyncEntities(entities);
    }};
    cover();
    REQUIRE(map->IsHexMovable(first_hex));
    REQUIRE(map->IsTriggerItemOnHex(first_hex));
    REQUIRE(map->GetTriggerItemsOnHex(first_hex).size() == 1);
    REQUIRE(player->GetControlledCritter() == actor.get());
    auto control {safe_alloc::make_shared<MovementAuthorityCommitPilotControl>()};
    control->TargetId = actor_id;
    control->TriggerId = trigger_id;
    auto previous_reporter {exceptions::get_callback()};
    exceptions::set_callback([control, previous_reporter](string_view message, const stack_trace::catched_data& trace, bool fatal) mutable {
        control->Reports.fetch_add(1);

        if (previous_reporter) {
            previous_reporter(message, trace, fatal);
        }
    });
    auto restore_reporter {scope_exit([previous = std::move(previous_reporter)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};
    bool subscribed {false};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&subscribed)};
    auto cleanup_fixture {[&] {
        control->Armed.store(false);

        if (!locked) {
            locked = server->Lock(timespan {std::chrono::seconds {10}});
            FO_VERIFY_AND_THROW(locked, "Authority commit pilot could not acquire cleanup boundary");
        }

        cover();

        if (subscribed) {
            server->OnPlayerMovementAuthority.Unsubscribe(subscription_id);
            subscribed = false;
        }
        if (!actor->IsDestroyed()) {
            if (actor->IsMoving()) {
                server->StopCritterMoving(actor);
            }

            server->SwitchPlayerCritter(player, nullptr);
            actor->UnmarkIsForPlayer();
            server->CrMngr.DestroyCritter(actor);
        }
        if (!location->IsDestroyed()) {
            server->MapMngr.DestroyLocation(location);
        }
    }};
    auto cleanup {scope_exit([&]() noexcept { safe_call(cleanup_fixture); })};

    Entity::EventCallbackData walk {};
    walk.SubscriptionPtr = subscription_id;
    walk.Callback = [control](FuncCallData& call) mutable {
        FO_VERIFY_AND_THROW(call.ArgsData.size() == 4, "Authority commit pilot item event arity mismatch");
        ptr<void> receiver_data {call.ArgsData[0]};
        auto receiver {make_nptr(*cast_from_void<Entity**>(receiver_data.get())).dyn_cast<Item>()};
        ptr<void> target_data {call.ArgsData[1]};
        auto target {make_nptr(*cast_from_void<Entity**>(target_data.get())).dyn_cast<Critter>()};
        FO_VERIFY_AND_THROW(receiver && target && receiver->GetId() == control->TriggerId && target->GetId() == control->TargetId, "Authority commit pilot item event identity mismatch");
        ptr<void> entered_data {call.ArgsData[2]};
        bool entered {*cast_from_void<bool*>(entered_data.get())};

        if (entered) {
            control->WalkIn.fetch_add(1);
        }
        else {
            control->WalkOut.fetch_add(1);
        }

        return Entity::EventResult::ContinueChain;
    };
    trigger->OnCritterWalk.Subscribe(std::move(walk));
    actor->GetPropertyHex()->AddPostSetter([control](nptr<Entity> entity, ptr<const Property>) mutable {
        auto target {entity.dyn_cast<Critter>()};

        if (!target || target->GetId() != control->TargetId || control->ArmedOnce.exchange(true)) {
            return;
        }

        auto owner {target->GetParent<Map>()};
        FO_VERIFY_AND_THROW(owner && owner->IsCritterOnHex(target->GetHex(), target), "Authority commit pilot armed before consistent raw publication");
        control->CommittedHex = target->GetHex();
        control->OriginalRevision.store(target->GetMovingRevision());
        control->Armed.store(true, std::memory_order_release);
    });

    Entity::EventCallbackData authority {};
    authority.SubscriptionPtr = subscription_id;
    authority.Callback = [&, control](FuncCallData& call) mutable {
        FO_VERIFY_AND_THROW(call.ArgsData.size() == 3, "Authority commit pilot global event arity mismatch");
        ptr<void> sender_data {call.ArgsData[0]};
        auto sender {make_nptr(*cast_from_void<Entity**>(sender_data.get())).dyn_cast<Player>()};
        ptr<void> target_data {call.ArgsData[1]};
        ptr<void> allowed_data {call.ArgsData[2]};
        auto target {make_nptr(*cast_from_void<Entity**>(target_data.get())).dyn_cast<Critter>()};

        if (!target || target->GetId() != control->TargetId || !control->Armed.exchange(false, std::memory_order_acq_rel)) {
            return Entity::EventResult::ContinueChain;
        }

        FO_VERIFY_AND_THROW(sender == player, "Authority commit pilot global event sender mismatch");
        FO_VERIFY_AND_THROW(IsEntityAccessValid(player) && IsEntityAccessValid(map) && IsEntityAccessValid(target), "Authority commit pilot callback lacks ordinary caller cover");
        FO_VERIFY_AND_THROW(target->GetHex() == control->CommittedHex && map->IsCritterOnHex(control->CommittedHex, target), "Authority commit pilot callback entered inconsistent position");
        control->AfterCommitCalls.fetch_add(1);

        if (mutation == 1 || mutation == 2) {
            control->Mutations.fetch_add(1);
            map->MoveCritterOnField(target, relocated_hex);
            control->MutatedRevision.store(target->GetMovingRevision());

            if (mutation == 2) {
                *cast_from_void<bool*>(allowed_data.get()) = false;
            }
        }
        else if (mutation == 3) {
            control->Mutations.fetch_add(1);
            auto replacement {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {1}, vector<mdir>(12, mdir {hdir::East}), vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, target->GetHex(), ipos16 {}, ipos16 {})};
            server->StartCritterMoving(target, replacement, player, 19);
            control->MutatedRevision.store(target->GetMovingRevision());
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnPlayerMovementAuthority.Subscribe(std::move(authority));
    subscribed = true;

    if (route == 0) {
        SendCritterMove(net, server, map_id, actor_id, uint16_t {300}, start, vector<mdir> {hdir::East}, nanotime::now().milliseconds());
    }
    else {
        server->StartCritterMoving(actor, uint16_t {1}, vector<mdir>(3, mdir {hdir::East}), vector<uint16_t> {3}, ipos16 {}, player);
        SendStopCritterMove(net, server, map_id, actor_id, first_hex, ipos16 {}, mdir {});
    }

    auto wait {[&](const function<bool()>& condition) {
        return WaitForUnlockedServerCondition(
            server, locked,
            [&] {
                cover();
                return condition();
            },
            std::chrono::milliseconds {3000});
    }};
    REQUIRE(wait([&] {
        if (control->AfterCommitCalls.load() != 1) {
            return false;
        }

        return mutation == 3 ? actor->IsMoving() && actor->GetMovingRevision() == control->MutatedRevision.load() : !actor->IsMoving();
    }));

    size_t ping_before {net->CountReceivedMovement(NetMessage::Ping, ident_t {})};
    NetOutBuffer ping {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
    ping.StartMsg(NetMessage::Ping);
    ping.Write(false);
    ping.Write(nanotime::now().milliseconds());
    ping.EndMsg();
    net->Receive(ping.GetData());
    REQUIRE(wait([&] { return net->CountReceivedMovement(NetMessage::Ping, ident_t {}) > ping_before; }));
    REQUIRE(control->ArmedOnce.load());
    REQUIRE(control->CommittedHex == first_hex);
    REQUIRE(control->AfterCommitCalls.load() == 1);
    REQUIRE(control->Mutations.load() == (mutation == 0 ? uint32_t {0} : uint32_t {1}));
    REQUIRE(control->WalkIn.load() == (mutation == 0 ? uint32_t {1} : uint32_t {0}));
    REQUIRE(control->WalkOut.load() == 0);
    REQUIRE(control->Reports.load() == 0);
    REQUIRE_FALSE(player->GetConnection()->IsHardDisconnected());
    REQUIRE_FALSE(actor->IsDestroyed());
    REQUIRE(map->GetCritter(actor_id) == actor);
    REQUIRE(actor->GetParent<Map>() == map);
    REQUIRE(actor->GetMapId() == map_id);
    REQUIRE(map->IsCritterOnHex(actor->GetHex(), actor));
    REQUIRE_FALSE(map->IsCritterOnHex(start, actor));

    if (mutation == 1 || mutation == 2) {
        REQUIRE(actor->GetHex() == relocated_hex);
        REQUIRE_FALSE(map->IsCritterOnHex(first_hex, actor));
        REQUIRE(control->MutatedRevision.load() == control->OriginalRevision.load());
    }
    else {
        REQUIRE(actor->GetHex() == first_hex);
    }
    if (mutation == 3) {
        REQUIRE(control->MutatedRevision.load() != control->OriginalRevision.load());
        REQUIRE(actor->IsMoving());
        REQUIRE(actor->GetMovingRevision() == control->MutatedRevision.load());
        REQUIRE(actor->IsPlayerMovementOwner(player));
    }

    logging::write("MOVEMENT_CALLER_AUTHORITY_RESULT route={} mutation={} after_commit={} mutations={} trigger_in={} trigger_out={} original_revision={} mutation_revision={} actual_uid={} hex={},{}", route, mutation, control->AfterCommitCalls.load(), control->Mutations.load(), control->WalkIn.load(), control->WalkOut.load(), control->OriginalRevision.load(), control->MutatedRevision.load(), actor->GetMovingRevision(), actor->GetHex().x, actor->GetHex().y);
    cleanup_fixture();
    cleanup.release();
    REQUIRE_FALSE(server->EntityMngr.GetCritter(actor_id));
    REQUIRE_FALSE(server->EntityMngr.GetMap(map_id));
    REQUIRE_FALSE(server->EntityMngr.GetItem(trigger_id));
    REQUIRE(control->Reports.load() == 0);
    logging::write("MOVEMENT_CALLER_AUTHORITY_CLEANUP route={} mutation={} subscribed=false actor_absent=true map_absent=true trigger_absent=true", route, mutation);
}

TEST_CASE("ServerAttachedMasterMovementAuthority")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    bool server_locked {true};
    auto unlock {scope_exit([&server, &server_locked]() noexcept {
        safe_call([&server, &server_locked] {
            if (server_locked) {
                server->Unlock();
            }
        });
    })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto player {CreateLoggedPlayer(server, test_connection, "AttachedMasterMovement")};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(static_cast<bool>(map));

    auto chosen {server->CreateCritter(fn("TestCritter"), true)};
    auto master {server->CreateCritter(fn("TestCritter"), false)};
    auto stranger {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(chosen, map, mpos {19, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(master, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(stranger, map, mpos {40, 40}, mdir {}, std::nullopt);
    server->SwitchPlayerCritter(player, chosen);
    chosen->AttachToCritter(master);
    REQUIRE(player->GetControlledCritter() == chosen.get());

    int32_t move_calls {0};
    int32_t dir_calls {0};
    uintptr_t authority_id {reinterpret_cast<uintptr_t>(&chosen)};
    Entity::EventCallbackData authority_callback {};
    authority_callback.SubscriptionPtr = authority_id;
    authority_callback.Callback = [&](FuncCallData& call) {
        ptr<void> target_data {call.ArgsData[1]};
        ptr<void> allowed_data {call.ArgsData[2]};
        auto target {make_nptr(*cast_from_void<Entity**>(target_data.get())).dyn_cast<Critter>()};
        *cast_from_void<bool*>(allowed_data.get()) = target == chosen || (target == master && chosen->GetIsAttached() && chosen->GetAttachMaster() == master->GetId());
        return Entity::EventResult::ContinueChain;
    };
    server->OnPlayerMovementAuthority.Subscribe(std::move(authority_callback));
    function<Entity::EventResult()> on_move {[] { return Entity::EventResult::ContinueChain; }};
    Entity::EventCallbackData move_callback {};
    move_callback.Callback = [&](FuncCallData&) {
        move_calls++;
        return on_move();
    };
    move_callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&move_calls);
    server->OnPlayerMoveCritter.Subscribe(std::move(move_callback));
    Entity::EventCallbackData dir_callback {};
    dir_callback.Callback = [&](FuncCallData&) {
        dir_calls++;
        return Entity::EventResult::ContinueChain;
    };
    dir_callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&dir_calls);
    server->OnPlayerDirCritter.Subscribe(std::move(dir_callback));
    auto unsubscribe {scope_exit([&]() noexcept {
        server->OnPlayerMovementAuthority.Unsubscribe(authority_id);
        server->OnPlayerMoveCritter.Unsubscribe(reinterpret_cast<uintptr_t>(&move_calls));
        server->OnPlayerDirCritter.Unsubscribe(reinterpret_cast<uintptr_t>(&dir_calls));
    })};

    auto sync_fixture {[&] {
        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 6> entities {player, chosen, master, stranger, map, loc};
        ctx->SyncEntities(entities);
    }};
    auto wait_move_calls {[&](int32_t count) {
        return WaitForUnlockedServerCondition(server, server_locked, [&] {
            sync_fixture();
            return move_calls >= count;
        });
    }};
    auto start_master_move {[&](uint16_t speed) {
        server->StartCritterMoving(master, speed, vector<mdir> {hdir::East, hdir::East, hdir::East}, vector<uint16_t> {3}, ipos16 {}, player);
        REQUIRE(master->IsMoving());
    }};
    auto start_master_lease {[&] {
        auto plan {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {1}, vector<mdir> {hdir::East, hdir::East, hdir::East}, vector<uint16_t> {3}, server->GameTime.GetFrameTime(), timespan {}, master->GetHex(), ipos16 {}, ipos16 {})};
        plan->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {200.0f}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(master, std::move(plan), player, 7);
        REQUIRE(master->IsMoving());
    }};

    SECTION("AttachedChosenReplacesItsMovingMastersPlan")
    {
        start_master_move(uint16_t {1});
        uint64_t previous_revision {master->GetMovingRevision()};
        SendCritterMove(test_connection, server, master, uint16_t {2});
        REQUIRE(wait_move_calls(1));
        REQUIRE(master->IsMoving());
        CHECK(master->GetMovingRevision() != previous_revision);
        CHECK(master->GetMoving()->GetSpeed() == 2);
        CHECK(player->GetControlledCritter() == chosen.get());
    }

    SECTION("AttachedChosenRenewsItsMastersLease")
    {
        start_master_lease();
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK(master->GetMoving()->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {1000.0f}});
        CHECK(player->GetControlledCritter() == chosen.get());
    }

    SECTION("ScriptCanRefuseMastersLease")
    {
        start_master_lease();
        on_move = [] { return Entity::EventResult::StopChain; };
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK(master->GetMoving()->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {200.0f}});
    }

    SECTION("DetachmentDuringLeasePermissionCheckInvalidatesTheRenewal")
    {
        start_master_lease();
        auto original_plan {master->GetMoving().hold_ref()};
        on_move = [&] {
            chosen->DetachFromCritter();
            return Entity::EventResult::ContinueChain;
        };
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK(original_plan->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {200.0f}});
        CHECK_FALSE(chosen->GetIsAttached());
    }

    SECTION("ControllerSwitchDuringLeasePermissionCheckInvalidatesTheRenewal")
    {
        start_master_lease();
        auto original_plan {master->GetMoving().hold_ref()};
        on_move = [&] {
            sync_fixture();
            server->SwitchPlayerCritter(player, stranger);
            return Entity::EventResult::ContinueChain;
        };
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK(original_plan->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {200.0f}});
        CHECK(player->GetControlledCritter() == stranger.get());
    }

    SECTION("ReplacementPlanDuringLeasePermissionCheckIsNotRenewed")
    {
        start_master_lease();
        on_move = [&] {
            start_master_move(uint16_t {1});
            return Entity::EventResult::ContinueChain;
        };
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK_FALSE(master->GetPlayerPlanMoving(7));
        CHECK(master->GetMoving()->GetLeaseTime() == timespan::zero);
    }

    SECTION("AttachedChosenStartsTurnsAndStopsItsMaster")
    {
        SendCritterMove(test_connection, server, master, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        REQUIRE(master->IsMoving());
        CHECK_FALSE(chosen->IsMoving());
        CHECK(player->GetControlledCritter() == chosen.get());

        // A moving pass turns an uncontrolled master back along its route, so the turn is read at rest by its effect:
        // the stop reconciliation fires the same event, and the facing is neither the default nor the route
        SendCritterStop(test_connection, server, master);
        REQUIRE(wait_move_calls(2));
        CHECK_FALSE(master->IsMoving());

        mdir dir {hdir::NorthWest};
        SendCritterDir(test_connection, server, master, dir);
        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&] {
            sync_fixture();
            return master->GetDir() == dir;
        }));

        CHECK(chosen->GetIsAttached());
    }

    SECTION("AttachedChosenReconcilesItsMastersArrival")
    {
        PlantConnectionRoundTrip(player, server, timespan {std::chrono::milliseconds {800}});
        start_master_move(uint16_t {400});
        mpos end_hex {master->GetMoving()->GetEndHex()};
        mpos first_hex {master->GetHex()};
        REQUIRE(GeometryHelper::MoveHexByDir(first_hex, hdir::East, map->GetSize()));
        SendCritterMoveFinished(test_connection, server, map->GetId(), master->GetId(), end_hex, first_hex, ipos16 {}, mdir {});
        REQUIRE(wait_move_calls(1));
        CHECK_FALSE(master->IsMoving());
        CHECK(master->GetHex() == first_hex);
        CHECK(chosen->GetHex() == first_hex);
    }

    SECTION("ScriptCanRefuseMastersArrival")
    {
        on_move = [] { return Entity::EventResult::StopChain; };
        PlantConnectionRoundTrip(player, server, timespan {std::chrono::milliseconds {800}});
        start_master_move(uint16_t {400});
        mpos end_hex {master->GetMoving()->GetEndHex()};
        uint64_t moving_revision {master->GetMovingRevision()};
        SendCritterMoveFinished(test_connection, server, map->GetId(), master->GetId(), end_hex, master->GetHex(), ipos16 {}, mdir {});
        REQUIRE(wait_move_calls(1));
        CHECK(master->IsMoving());
        // The refused report leaves the route to run on, so the plan stays the same rather than the hex
        CHECK(master->GetMovingRevision() == moving_revision);
    }

    SECTION("ScriptCanRefuseMastersMoveAndStop")
    {
        on_move = [] { return Entity::EventResult::StopChain; };
        SendCritterMove(test_connection, server, master, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK_FALSE(master->IsMoving());

        start_master_move(uint16_t {1});
        SendCritterStop(test_connection, server, master);
        REQUIRE(wait_move_calls(2));
        CHECK(master->IsMoving());
    }

    SECTION("DetachmentDuringPermissionCheckInvalidatesTheMove")
    {
        on_move = [&] {
            chosen->DetachFromCritter();
            return Entity::EventResult::ContinueChain;
        };
        SendCritterMove(test_connection, server, master, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK_FALSE(master->IsMoving());
        CHECK_FALSE(chosen->GetIsAttached());
    }

    SECTION("ControllerSwitchDuringPermissionCheckInvalidatesTheMove")
    {
        on_move = [&] {
            sync_fixture();
            server->SwitchPlayerCritter(player, stranger);
            return Entity::EventResult::ContinueChain;
        };
        SendCritterMove(test_connection, server, master, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK_FALSE(master->IsMoving());
        CHECK(player->GetControlledCritter() == stranger.get());
    }

    SECTION("AnUnrelatedCritterNeverReachesScriptPermissionChecks")
    {
        auto stranger_plan {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {1}, vector<mdir> {hdir::East}, vector<uint16_t> {1}, server->GameTime.GetFrameTime(), timespan {}, stranger->GetHex(), ipos16 {}, ipos16 {})};
        stranger_plan->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {200.0f}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(stranger, std::move(stranger_plan), player, 7);
        SendCritterMoveLease(test_connection, server, map->GetId(), stranger->GetId(), 7, 1000.0f, uint16_t {1});
        mdir dir {hdir::NorthEast};
        SendCritterMove(test_connection, server, stranger, uint16_t {1});
        SendCritterDir(test_connection, server, stranger, dir);
        SendCritterDir(test_connection, server, chosen, dir);
        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&] {
            sync_fixture();
            return dir_calls == 1;
        }));
        CHECK(move_calls == 0);
        if (stranger->IsMoving()) {
            CHECK(stranger->GetMoving()->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {200.0f}});
        }
        else {
            CHECK_FALSE(stranger->GetMoving());
        }
        CHECK(stranger->GetDir() != dir);
        CHECK(chosen->GetDir() == dir);
        server->StopCritterMoving(stranger);
    }

    sync_fixture();
    server->StopCritterMoving(master);
    if (chosen->GetIsAttached()) {
        chosen->DetachFromCritter();
    }
    server->SwitchPlayerCritter(player, nullptr);
    chosen->UnmarkIsForPlayer();
    stranger->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(chosen);
    server->CrMngr.DestroyCritter(master);
    server->CrMngr.DestroyCritter(stranger);
    server->MapMngr.DestroyLocation(loc);
}

TEST_CASE("ServerCritterVisibilityUnion")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);

    auto actor {server->CreateCritter(fn("TestCritter"), false)};
    auto observer {server->CreateCritter(fn("TestCritter"), false)};
    auto seen {server->CreateCritter(fn("TestCritter"), false)};
    auto mutual {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(actor, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(observer, map, mpos {19, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(seen, map, mpos {21, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(mutual, map, mpos {20, 21}, mdir {}, std::nullopt);

    // Install two different orders independently of automatic sight checks on map entry
    actor->ClearVisibleEnitites();
    REQUIRE(actor->AddVisibleCritter(mutual, CritterVisibilityMode::Full));
    REQUIRE(actor->AddVisibleCritter(observer, CritterVisibilityMode::Full));
    REQUIRE(seen->AddVisibleCritter(actor, CritterVisibilityMode::Full));
    REQUIRE(mutual->AddVisibleCritter(actor, CritterVisibilityMode::Full));

    auto all {actor->GetCritters(CritterSeeType::Any, CritterFindType::Any)};
    REQUIRE(all.size() == 3);
    CHECK(all[0] == mutual.get());
    CHECK(all[1] == observer.get());
    CHECK(all[2] == seen.get());

    auto players {actor->GetCritters(CritterSeeType::Any, CritterFindType::Players)};
    REQUIRE(players.size() == 1);
    CHECK(players[0] == mutual.get());

    auto non_players {actor->GetCritters(CritterSeeType::Any, CritterFindType::NonPlayers)};
    REQUIRE(non_players.size() == 2);
    CHECK(non_players[0] == observer.get());
    CHECK(non_players[1] == seen.get());

    REQUIRE(actor->RemoveVisibleCritter(mutual));
    auto changed {actor->GetCritters(CritterSeeType::Any, CritterFindType::Any)};
    REQUIRE(changed.size() == 3);
    CHECK(changed[0] == observer.get());
    CHECK(changed[1] == seen.get());
    CHECK(changed[2] == mutual.get());

    mutual->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(mutual);
    server->CrMngr.DestroyCritter(seen);
    server->CrMngr.DestroyCritter(observer);
    server->CrMngr.DestroyCritter(actor);
    server->MapMngr.DestroyLocation(loc);
}

TEST_CASE("CritterAttachmentDestruction")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto player {CreateLoggedPlayer(server, test_connection, "AttachmentDestruction")};
    auto master {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    auto passenger {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    auto other_passenger {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    server->MapMngr.TransferToMap(master, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(passenger, map, mpos {19, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(other_passenger, map, mpos {21, 20}, mdir {}, std::nullopt);
    server->SwitchPlayerCritter(player, passenger);
    (void)master->AddVisibleCritter(passenger, CritterVisibilityMode::Full);
    (void)other_passenger->AddVisibleCritter(passenger, CritterVisibilityMode::Full);

    for (ptr<Critter> member : {passenger.as_ptr(), other_passenger.as_ptr()}) {
        member->AttachToCritter(master);
    }
    test_connection->Dispatch();
    test_connection->ClearReceivedCritterMessages();

    std::atomic<size_t> error_count {};
    logging::set_callback("critter-attachment-destruction-test", [&](logging::type type, string_view, nptr<const stack_trace::catched_data>) {
        if (type == logging::type::error) {
            error_count.fetch_add(1, std::memory_order_relaxed);
        }
    });
    auto remove_callback {scope_exit([]() noexcept { logging::set_callback("critter-attachment-destruction-test", {}); })};

    SECTION("MasterDestroyedBeforePassengers")
    {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(master));
        CHECK(master->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetCritter(master->GetId()));
        CHECK_FALSE(passenger->GetIsAttached());
        CHECK_FALSE(passenger->GetAttachMaster());
        CHECK_FALSE(other_passenger->GetIsAttached());
        CHECK_FALSE(other_passenger->GetAttachMaster());
        CHECK_FALSE(passenger->IsDestroyed());
        CHECK_FALSE(other_passenger->IsDestroyed());
        CHECK(player->GetControlledCritter() == passenger.get());
        test_connection->Dispatch();
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, master->GetId()) == 0);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, passenger->GetId()) >= 1);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, other_passenger->GetId()) >= 1);
        CHECK(error_count.load(std::memory_order_relaxed) == 0);
        server->CrMngr.DestroyCritter(other_passenger);
    }

    SECTION("PassengerDestroyedBeforeMaster")
    {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(other_passenger));
        CHECK(other_passenger->IsDestroyed());
        REQUIRE(master->GetAttachedCritters().size() == 1);
        CHECK(master->GetAttachedCritters().front() == passenger.get());
        CHECK(passenger->GetAttachMaster() == master->GetId());
        test_connection->Dispatch();
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, master->GetId()) >= 1);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, other_passenger->GetId()) == 0);
        CHECK(error_count.load(std::memory_order_relaxed) == 0);
        test_connection->ClearReceivedCritterMessages();
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(master));
        CHECK(master->IsDestroyed());
        CHECK_FALSE(passenger->GetIsAttached());
        CHECK_FALSE(passenger->IsDestroyed());
        test_connection->Dispatch();
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, master->GetId()) == 0);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterAttachments, passenger->GetId()) >= 1);
        CHECK(error_count.load(std::memory_order_relaxed) == 0);
    }

    server->SwitchPlayerCritter(player, nullptr);
    passenger->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(passenger);
    server->MapMngr.DestroyLocation(loc);
    CHECK(error_count.load(std::memory_order_relaxed) == 0);
}

// A rider's client rebuilds who sits with it from the master's CritterAttachments frames, so a real local-to-global
// transfer must leave both riders holding one listing exactly their two ids and leave other groups deaf to it

TEST_CASE("CritterGlobalAttachmentSnapshotsReachOnlyTheirGroupOnce")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    auto driver_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto passenger_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto outsider_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
    auto driver_player {CreateLoggedPlayer(server, driver_connection, "GlobalAttachmentDriver")};
    auto passenger_player {CreateLoggedPlayer(server, passenger_connection, "GlobalAttachmentPassenger")};
    auto outsider_player {CreateLoggedPlayer(server, outsider_connection, "GlobalAttachmentOutsider")};

    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(static_cast<bool>(map));

    auto master {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    auto driver {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    auto passenger {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
    auto outsider {server->CreateCritter(fn("TestCritter"), true).hold_ref()};

    server->MapMngr.TransferToMap(master, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(driver, map, mpos {19, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(passenger, map, mpos {21, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(outsider, map, mpos {40, 40}, mdir {}, std::nullopt);

    server->SwitchPlayerCritter(driver_player, driver);
    server->SwitchPlayerCritter(passenger_player, passenger);
    server->SwitchPlayerCritter(outsider_player, outsider);

    auto sync_fixture {[&] {
        auto ctx {server->RequireCurrentSyncContext()};
        ptr<Critter> master_ref {master};
        ptr<Critter> driver_ref {driver};
        ptr<Critter> passenger_ref {passenger};
        ptr<Critter> outsider_ref {outsider};
        small_vector<ptr<ServerEntity>, 10> entities {driver_player, passenger_player, outsider_player, master_ref, driver_ref, passenger_ref, outsider_ref, map, loc};
        ctx->SyncEntities(entities);
    }};

    sync_fixture();
    driver->AttachToCritter(master);
    passenger->AttachToCritter(master);

    // Outsider leaves for a global group of its own first, so it keeps no map-visibility path into the tested
    // transfer and stays a real third player in a different group
    server->MapMngr.TransferOffMap(outsider, ident_t {});

    auto flush_observations {[&] {
        driver_connection->Dispatch();
        passenger_connection->Dispatch();
        outsider_connection->Dispatch();
    }};
    auto clear_observations {[&] {
        flush_observations();

        driver_connection->ClearReceivedCritterMessages();
        driver_connection->ClearReceivedAttachmentSnapshots();
        passenger_connection->ClearReceivedCritterMessages();
        passenger_connection->ClearReceivedAttachmentSnapshots();
        outsider_connection->ClearReceivedCritterMessages();
        outsider_connection->ClearReceivedAttachmentSnapshots();
    }};
    auto latest_attachment {[](const vector<CritterAttachmentSnapshot>& snapshots, ident_t cr_id) -> optional<CritterAttachmentSnapshot> {
        for (size_t i = snapshots.size(); i > 0; i--) {
            const CritterAttachmentSnapshot& snapshot {snapshots[i - 1]};

            if (snapshot.CrId == cr_id) {
                return snapshot;
            }
        }

        return std::nullopt;
    }};
    auto attachment_ids_match {[](const vector<ident_t>& actual, const vector<ident_t>& expected) -> bool {
        if (actual.size() != expected.size()) {
            return false;
        }

        return std::ranges::all_of(expected, [&actual](ident_t id) { return std::ranges::find(actual, id) != actual.end(); });
    }};
    auto count_attachments {[](const vector<CritterAttachmentSnapshot>& snapshots, ident_t cr_id) -> size_t { return numeric_cast<size_t>(std::ranges::count_if(snapshots, [cr_id](const CritterAttachmentSnapshot& snapshot) { return snapshot.CrId == cr_id; })); }};

    // Oracles are the fixture's own actor ids, never the critters' current attachment state
    ident_t master_id {master->GetId()};
    ident_t driver_id {driver->GetId()};
    ident_t passenger_id {passenger->GetId()};
    vector<ident_t> expected_full_master_ids {driver_id, passenger_id};
    vector<ident_t> expected_detached_master_ids {driver_id};

    // A known nonempty packet validates the independent decoder before missing broadcasts can satisfy the RED
    clear_observations();
    driver_player->Send_Attachments(master);
    flush_observations();
    auto known_snapshot {latest_attachment(driver_connection->GetReceivedAttachmentSnapshots(), master_id)};
    REQUIRE(known_snapshot.has_value());
    REQUIRE(attachment_ids_match(known_snapshot->AttachedIds, expected_full_master_ids));

    std::atomic<size_t> error_count {};
    logging::set_callback("critter-global-attachment-test", [&](logging::type type, string_view, nptr<const stack_trace::catched_data>) {
        if (type == logging::type::error) {
            error_count.fetch_add(1, std::memory_order_relaxed);
        }
    });
    auto remove_callback {scope_exit([]() noexcept { logging::set_callback("critter-global-attachment-test", {}); })};

    clear_observations();
    server->MapMngr.TransferOffMap(master, ident_t {});
    flush_observations();

    // The master's own snapshot is the riders' whole model of who sits with them, so the transfer window must close
    // with one whose attached list is exactly their two ids
    SECTION("TransferLeavesBothRidersHoldingTheFullMasterList")
    {
        auto expect_full_master_list {[&](const vector<CritterAttachmentSnapshot>& snapshots) {
            optional<CritterAttachmentSnapshot> master_snapshot {latest_attachment(snapshots, master_id)};

            CHECK(master_snapshot.has_value());

            if (master_snapshot.has_value()) {
                CHECK(attachment_ids_match(master_snapshot->AttachedIds, expected_full_master_ids));
            }
        }};

        expect_full_master_list(driver_connection->GetReceivedAttachmentSnapshots());
        expect_full_master_list(passenger_connection->GetReceivedAttachmentSnapshots());
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());
    }

    // A global detach publishes two states: the master's list narrowed to the rider still aboard and the child's
    // own cleared attachment, and both must reach the riders still sharing the group
    SECTION("GlobalDetachNarrowsTheMasterListAndClearsTheChild")
    {
        clear_observations();
        passenger->DetachFromCritter();
        flush_observations();

        auto expect_detach_state {[&](const vector<CritterAttachmentSnapshot>& snapshots) {
            optional<CritterAttachmentSnapshot> master_snapshot {latest_attachment(snapshots, master_id)};
            optional<CritterAttachmentSnapshot> passenger_snapshot {latest_attachment(snapshots, passenger_id)};

            CHECK(master_snapshot.has_value());

            if (master_snapshot.has_value()) {
                CHECK(attachment_ids_match(master_snapshot->AttachedIds, expected_detached_master_ids));
            }

            CHECK(passenger_snapshot.has_value());

            if (passenger_snapshot.has_value()) {
                CHECK_FALSE(passenger_snapshot->IsAttached);
                CHECK(passenger_snapshot->MasterId == ident_t {});
            }
        }};

        expect_detach_state(driver_connection->GetReceivedAttachmentSnapshots());
        expect_detach_state(passenger_connection->GetReceivedAttachmentSnapshots());
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());
    }

    // An explicit rider broadcast is one snapshot per real recipient: its own connection exactly once, its group peer
    // once and never a second copy back through the peer path
    SECTION("ExplicitRiderSendArrivesOnceAtItsOwnConnectionAndItsPeer")
    {
        clear_observations();
        driver->SendAndBroadcast_Attachments();
        flush_observations();

        vector<CritterAttachmentSnapshot> driver_frames {driver_connection->GetReceivedAttachmentSnapshots()};
        vector<CritterAttachmentSnapshot> passenger_frames {passenger_connection->GetReceivedAttachmentSnapshots()};

        CHECK(count_attachments(driver_frames, driver_id) == 1);
        CHECK(driver_frames.size() == 1);
        CHECK(count_attachments(passenger_frames, driver_id) == 1);
        CHECK(passenger_frames.size() == 1);
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());
    }

    SECTION("GlobalSnapshotsRespectBoundedMapViewAndResumeAfterReturn")
    {
        sync_fixture();
        Server_Player_ViewMapArea(passenger_player, map, mpos {20, 20}, 5, nullptr);
        clear_observations();
        master->SendAndBroadcast_Attachments();
        flush_observations();
        CHECK(count_attachments(driver_connection->GetReceivedAttachmentSnapshots(), master_id) == 1);
        CHECK(passenger_connection->GetReceivedAttachmentSnapshots().empty());
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());

        clear_observations();
        passenger->SendAndBroadcast_Attachments();
        flush_observations();
        CHECK(count_attachments(driver_connection->GetReceivedAttachmentSnapshots(), passenger_id) == 1);
        CHECK(passenger_connection->GetReceivedAttachmentSnapshots().empty());
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());

        driver->DetachFromCritter();
        clear_observations();
        Server_Player_ReturnFromViewMap(passenger_player);
        Server_Critter_SendOffMapGroupInfo(passenger);
        flush_observations();

        for (ident_t id : vector<ident_t> {master_id, driver_id, passenger_id}) {
            CHECK(passenger_connection->CountReceivedCritterMessage(NetMessage::AddCritter, id) == 1);
        }

        auto resumed_master {latest_attachment(passenger_connection->GetReceivedAttachmentSnapshots(), master_id)};
        CHECK(resumed_master.has_value());
        if (resumed_master) {
            CHECK(attachment_ids_match(resumed_master->AttachedIds, vector<ident_t> {passenger_id}));
        }

        auto resumed_driver {latest_attachment(passenger_connection->GetReceivedAttachmentSnapshots(), driver_id)};
        CHECK(resumed_driver.has_value());
        if (resumed_driver) {
            CHECK_FALSE(resumed_driver->IsAttached);
            CHECK(resumed_driver->MasterId == ident_t {});
        }

        auto resumed_passenger {latest_attachment(passenger_connection->GetReceivedAttachmentSnapshots(), passenger_id)};
        CHECK(resumed_passenger.has_value());
        if (resumed_passenger) {
            CHECK(resumed_passenger->IsAttached);
            CHECK(resumed_passenger->MasterId == master_id);
        }

        vector<ident_t> added_ids {};
        for (const auto& [message, id] : passenger_connection->GetReceivedCritterMessages()) {
            if (message == NetMessage::AddCritter) {
                added_ids.emplace_back(id);
            }
            else if (message == NetMessage::CritterAttachments) {
                CHECK(std::ranges::find(added_ids, id) != added_ids.end());
            }
        }

        clear_observations();
        master->SendAndBroadcast_Attachments();
        flush_observations();
        CHECK(count_attachments(driver_connection->GetReceivedAttachmentSnapshots(), master_id) == 1);
        CHECK(count_attachments(passenger_connection->GetReceivedAttachmentSnapshots(), master_id) == 1);
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());
    }

    SECTION("QueuedMapContextFollowsTheConnectionAcrossSwapAndRollback")
    {
        auto reconnect_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto reconnect_player {server->CreateNotLoggedInPlayer(reconnect_connection)};
        clear_observations();
        driver_player->SwapConnection(reconnect_player);
        master->SendAndBroadcast_Attachments();
        reconnect_connection->Dispatch();
        CHECK(reconnect_connection->GetReceivedAttachmentSnapshots().empty());

        driver_player->Send_LoadMap(nullptr);
        reconnect_connection->ClearReceivedAttachmentSnapshots();
        master->SendAndBroadcast_Attachments();
        reconnect_connection->Dispatch();
        CHECK(count_attachments(reconnect_connection->GetReceivedAttachmentSnapshots(), master_id) == 1);

        driver_player->Send_LoadMap(map);
        driver_player->SwapConnection(reconnect_player);
        clear_observations();
        master->SendAndBroadcast_Attachments();
        flush_observations();
        CHECK(count_attachments(driver_connection->GetReceivedAttachmentSnapshots(), master_id) == 1);
        CHECK(outsider_connection->GetReceivedAttachmentSnapshots().empty());
        reconnect_player->MarkAsDestroyed();
    }

    SECTION("PinnedRecipientCannotReceiveTheOldGroupAfterSwitchingCritter")
    {
        auto replacement {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
        auto pending_player {passenger->GetPlayerForSend()};
        REQUIRE(pending_player);
        server->SwitchPlayerCritter(passenger_player, replacement);
        clear_observations();

        // Models a recipient pinned before the switch but queued only after the new controller is installed
        pending_player->Send_Attachments(master, passenger);
        flush_observations();
        CHECK(passenger_connection->GetReceivedAttachmentSnapshots().empty());

        pending_player->Send_Attachments(replacement, replacement);
        flush_observations();
        CHECK(count_attachments(passenger_connection->GetReceivedAttachmentSnapshots(), replacement->GetId()) == 1);

        server->SwitchPlayerCritter(passenger_player, passenger);
        replacement->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(replacement);
    }

    sync_fixture();

    if (driver->GetIsAttached()) {
        driver->DetachFromCritter();
    }
    if (passenger->GetIsAttached()) {
        passenger->DetachFromCritter();
    }

    server->SwitchPlayerCritter(driver_player, nullptr);
    server->SwitchPlayerCritter(passenger_player, nullptr);
    server->SwitchPlayerCritter(outsider_player, nullptr);
    driver->UnmarkIsForPlayer();
    passenger->UnmarkIsForPlayer();
    outsider->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(driver);
    server->CrMngr.DestroyCritter(passenger);
    server->CrMngr.DestroyCritter(outsider);
    server->CrMngr.DestroyCritter(master);
    server->MapMngr.DestroyLocation(loc);
    CHECK(error_count.load(std::memory_order_relaxed) == 0);
}

TEST_CASE("ServerMovementTransportClock")
{
    auto settings {MakeSettings()};
    REQUIRE(settings.Network.NetBufferSize > 0);

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE_FALSE(server->GameTime.IsPaused());
    REQUIRE(server->IsConnectionAdmissionOpen());
    REQUIRE_FALSE(server->GetCurrentSyncContext());

    bool callback_invoked {false};
    bool quiesced {server->RunInQuiescence(timespan {std::chrono::seconds {10}}, [&](const ServerQuiescenceState&) {
        callback_invoked = true;

        CHECK(server->GameTime.IsPaused());
        CHECK_FALSE(server->IsConnectionAdmissionOpen());

        auto ctx {server->RequireCurrentSyncContext()};
        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "MovementTransportClock")};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
        ctx->SyncEntities(sync_entities);

        vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
        vector<uint16_t> control_steps {12};
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, move_steps, control_steps, server->GameTime.GetFrameTime(), timespan {std::chrono::milliseconds {100}}, start_hex, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        server->StartCritterMoving(cr, moving, player, 7);
        REQUIRE(cr->IsMoving());

        uint64_t expected_moving_revision {cr->GetMovingRevision()};
        int32_t expected_whole_ms {iround<int32_t>(std::ceil(moving->GetWholeTime().to_ms<float64_t>()))};

        test_connection->Dispatch();
        test_connection->ClearReceivedTransportPackets();
        test_connection->ClearReceivedCritterMessages();
        test_connection->ClearReceivedAttachmentSnapshots();

        nanotime frozen_frame {server->GameTime.GetFrameTime()};
        nanotime sleep_started {nanotime::now()};
        coarse_sleep(std::chrono::milliseconds {250});
        nanotime sleep_finished {nanotime::now()};
        server->GameTime.FrameAdvance(true);

        REQUIRE(server->GameTime.GetFrameTime() == frozen_frame);
        REQUIRE(sleep_finished - sleep_started >= std::chrono::milliseconds {250});
        REQUIRE(sleep_finished - frozen_frame >= std::chrono::milliseconds {250});

        auto check_sender_stamp {[&](const TransportPacketSnapshot& packet, nanotime before, nanotime after) {
            CHECK(numeric_cast<size_t>(packet.FrameBytes) <= numeric_cast<size_t>(settings.Network.NetBufferSize));
            CHECK(packet.SenderMs >= before.milliseconds());
            CHECK(packet.SenderMs <= after.milliseconds());
            CHECK(packet.SenderMs > frozen_frame.milliseconds());
        }};

        nanotime ping_before {nanotime::now()};
        player->Send_Ping(false);
        nanotime ping_after {nanotime::now()};
        nanotime move_before {nanotime::now()};
        player->Send_Moving(cr);
        nanotime move_after {nanotime::now()};
        nanotime lease_before {nanotime::now()};
        player->Send_MovingLease(cr);
        nanotime lease_after {nanotime::now()};
        test_connection->Dispatch();

        vector<TransportPacketSnapshot> packets {test_connection->GetReceivedTransportPackets()};
        REQUIRE(packets.size() == 3);
        REQUIRE(packets[0].Message == NetMessage::Ping);
        REQUIRE(packets[1].Message == NetMessage::CritterMove);
        REQUIRE(packets[2].Message == NetMessage::CritterMoveLease);
        CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterMove, cr->GetId()) == 1);

        CHECK_FALSE(packets[0].PingAnswer);
        check_sender_stamp(packets[0], ping_before, ping_after);

        CHECK(packets[1].CrId == cr->GetId());
        CHECK(packets[1].WholeMs == expected_whole_ms);
        CHECK(packets[1].ElapsedMs == 100);
        CHECK(packets[1].Speed == 300);
        CHECK(packets[1].StartHex == start_hex);
        REQUIRE(packets[1].Steps.size() == move_steps.size());
        CHECK(std::ranges::all_of(packets[1].Steps, [](hdir step) { return step == hdir::East; }));
        REQUIRE(packets[1].ControlSteps.size() == control_steps.size());
        CHECK(packets[1].ControlSteps == control_steps);
        CHECK(packets[1].EndHexOffset == ipos16 {});
        CHECK(packets[1].MovingRevision == expected_moving_revision);
        CHECK(packets[1].LeaseDistance == 60.0f);
        check_sender_stamp(packets[1], move_before, move_after);

        CHECK(packets[2].CrId == cr->GetId());
        CHECK(packets[2].MovingRevision == expected_moving_revision);
        CHECK(packets[2].LeaseDistance == 60.0f);
        check_sender_stamp(packets[2], lease_before, lease_after);

        TransportPacketSnapshot expected_move {packets[1]};
        TransportPacketSnapshot expected_lease {packets[2]};

        timespan catch_up_min {std::chrono::milliseconds {server->Settings->Network.MoveLateCatchUpMinMs}};
        timespan catch_up_max {std::chrono::milliseconds {server->Settings->Network.MoveLateCatchUpMaxMs}};
        auto make_estimator {[&server] { return LinkDelayEstimator {std::chrono::milliseconds {server->Settings->Network.LinkDelayWindowMs}, std::chrono::milliseconds {server->Settings->Network.MoveLateCatchUpMinMs}, std::chrono::milliseconds {server->Settings->Network.LinkDelayRebaseMs}}; }};
        auto evaluate_catch_up {[&](timespan late) { return EvaluateLateCatchUp(late, catch_up_min, catch_up_max); }};
        auto check_move_payload {[&](const TransportPacketSnapshot& actual, const TransportPacketSnapshot& expected) {
            CHECK(actual.Message == NetMessage::CritterMove);
            CHECK(actual.CrId == expected.CrId);
            CHECK(actual.WholeMs == expected.WholeMs);
            CHECK(actual.ElapsedMs == expected.ElapsedMs);
            CHECK(actual.ElapsedMs == 100);
            CHECK(actual.Speed == expected.Speed);
            CHECK(actual.StartHex == expected.StartHex);
            CHECK(std::ranges::equal(actual.Steps, expected.Steps));
            CHECK(actual.ControlSteps == expected.ControlSteps);
            CHECK(actual.EndHexOffset == expected.EndHexOffset);
            CHECK(actual.MovingRevision == expected.MovingRevision);
            CHECK(actual.LeaseDistance == expected.LeaseDistance);
        }};
        auto check_lease_payload {[&](const TransportPacketSnapshot& actual, const TransportPacketSnapshot& expected) {
            CHECK(actual.Message == NetMessage::CritterMoveLease);
            CHECK(actual.CrId == expected.CrId);
            CHECK(actual.MovingRevision == expected.MovingRevision);
            CHECK(actual.LeaseDistance == expected.LeaseDistance);
            CHECK(actual.LeaseDistance == 60.0f);
        }};
        auto capture_fresh_ping {[&]() -> TransportPacketSnapshot {
            test_connection->Dispatch();
            test_connection->ClearReceivedTransportPackets();

            player->Send_Ping(false);
            test_connection->Dispatch();

            vector<TransportPacketSnapshot> ping_packets {test_connection->GetReceivedTransportPackets()};
            REQUIRE(ping_packets.size() == 1);
            REQUIRE(ping_packets.front().Message == NetMessage::Ping);

            return ping_packets.front();
        }};

        LinkDelayEstimator immediate_estimator {make_estimator()};
        TransportPacketSnapshot baseline_ping {capture_fresh_ping()};
        (void)immediate_estimator.AddSample(baseline_ping.SenderMs, baseline_ping.ReceiveTime);
        test_connection->ClearReceivedTransportPackets();

        move_before = nanotime::now();
        player->Send_Moving(cr);
        move_after = nanotime::now();
        lease_before = nanotime::now();
        player->Send_MovingLease(cr);
        lease_after = nanotime::now();
        test_connection->Dispatch();
        packets = test_connection->GetReceivedTransportPackets();
        REQUIRE(packets.size() == 2);
        REQUIRE(packets[0].Message == NetMessage::CritterMove);
        REQUIRE(packets[1].Message == NetMessage::CritterMoveLease);
        check_sender_stamp(packets[0], move_before, move_after);
        check_sender_stamp(packets[1], lease_before, lease_after);
        check_move_payload(packets[0], expected_move);
        check_lease_payload(packets[1], expected_lease);

        // Millisecond rounding can leave a timely sample nonzero; the production threshold decides lateness
        timespan immediate_move_late {immediate_estimator.AddSample(packets[0].SenderMs, packets[0].ReceiveTime)};
        CHECK(evaluate_catch_up(immediate_move_late) == timespan::zero);
        timespan immediate_lease_late {immediate_estimator.AddSample(packets[1].SenderMs, packets[1].ReceiveTime)};
        CHECK(evaluate_catch_up(immediate_lease_late) == timespan::zero);

        LinkDelayEstimator delayed_move_estimator {make_estimator()};
        baseline_ping = capture_fresh_ping();
        (void)delayed_move_estimator.AddSample(baseline_ping.SenderMs, baseline_ping.ReceiveTime);
        test_connection->ClearReceivedTransportPackets();

        test_connection->SetDispatchHold(true);
        move_before = nanotime::now();
        player->Send_Moving(cr);
        move_after = nanotime::now();
        CHECK(test_connection->GetReceivedTransportPackets().empty());
        coarse_sleep(std::chrono::milliseconds {250});
        CHECK(test_connection->GetReceivedTransportPackets().empty());
        test_connection->SetDispatchHold(false);
        test_connection->Dispatch();

        packets = test_connection->GetReceivedTransportPackets();
        REQUIRE(packets.size() == 1);
        REQUIRE(packets.front().Message == NetMessage::CritterMove);
        check_sender_stamp(packets.front(), move_before, move_after);
        CHECK(packets.front().ReceiveTime - move_after >= std::chrono::milliseconds {250});
        check_move_payload(packets.front(), expected_move);

        timespan delayed_move_late {delayed_move_estimator.AddSample(packets.front().SenderMs, packets.front().ReceiveTime)};
        CHECK(evaluate_catch_up(delayed_move_late) > timespan::zero);
        CHECK(server->GameTime.GetFrameTime() == frozen_frame);

        LinkDelayEstimator delayed_lease_estimator {make_estimator()};
        baseline_ping = capture_fresh_ping();
        (void)delayed_lease_estimator.AddSample(baseline_ping.SenderMs, baseline_ping.ReceiveTime);
        test_connection->ClearReceivedTransportPackets();

        test_connection->SetDispatchHold(true);
        lease_before = nanotime::now();
        player->Send_MovingLease(cr);
        lease_after = nanotime::now();
        CHECK(test_connection->GetReceivedTransportPackets().empty());
        coarse_sleep(std::chrono::milliseconds {250});
        CHECK(test_connection->GetReceivedTransportPackets().empty());
        test_connection->SetDispatchHold(false);
        test_connection->Dispatch();

        packets = test_connection->GetReceivedTransportPackets();
        REQUIRE(packets.size() == 1);
        REQUIRE(packets.front().Message == NetMessage::CritterMoveLease);
        check_sender_stamp(packets.front(), lease_before, lease_after);
        CHECK(packets.front().ReceiveTime - lease_after >= std::chrono::milliseconds {250});
        check_lease_payload(packets.front(), expected_lease);

        timespan delayed_lease_late {delayed_lease_estimator.AddSample(packets.front().SenderMs, packets.front().ReceiveTime)};
        CHECK(evaluate_catch_up(delayed_lease_late) > timespan::zero);
        CHECK(server->GameTime.GetFrameTime() == frozen_frame);

        server->StopCritterMoving(cr);
        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    })};

    CHECK(callback_invoked);
    REQUIRE(quiesced);
    CHECK_FALSE(server->GameTime.IsPaused());
    CHECK(server->IsConnectionAdmissionOpen());
    CHECK_FALSE(server->GetCurrentSyncContext());
}

// A stop between two steps leaves a lag offset that can reach into the next hex. The client re-homes such an offset to
// that hex, so the server drops it and keeps its own hex; an offset inside the hex is the critter's own and stays
TEST_CASE("ServerStopSettlesHexOffset")
{
    auto settings {MakeSettings()};
    REQUIRE(settings.Network.NetBufferSize > 0);

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    bool callback_invoked {false};
    bool quiesced {server->RunInQuiescence(timespan {std::chrono::seconds {10}}, [&](const ServerQuiescenceState&) {
        callback_invoked = true;

        auto ctx {server->RequireCurrentSyncContext()};
        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);

        small_vector<ptr<ServerEntity>, 3> sync_entities {cr, map, loc};
        ctx->SyncEntities(sync_entities);

        auto stop_with_offset {[&](ipos16 hex_offset) {
            cr->SetHexOffset(hex_offset);

            vector<mdir> steps {vector<mdir>(6, mdir {hdir::East})};
            auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {6}, server->GameTime.GetFrameTime(), timespan::zero, start_hex, hex_offset, hex_offset)};
            server->StartCritterMoving(cr, moving, nullptr);
            REQUIRE(cr->IsMoving());

            server->StopCritterMoving(cr);
            REQUIRE_FALSE(cr->IsMoving());
        }};

        // Reaches the hex next to its own, so the client would move the critter there
        ipos16 lag_offset {-14, -5};
        mpos lag_hex {start_hex};
        ipos16 lag_normalized_offset {lag_offset};
        REQUIRE(GeometryHelper::NormalizeHexOffset(lag_hex, lag_normalized_offset, map->GetSize()));
        REQUIRE(lag_hex != start_hex);

        stop_with_offset(lag_offset);
        CHECK(cr->GetHex() == start_hex);
        CHECK(cr->GetHexOffset() == ipos16 {});

        ipos16 own_offset {3, 2};
        mpos own_hex {start_hex};
        ipos16 own_normalized_offset {own_offset};
        REQUIRE(GeometryHelper::NormalizeHexOffset(own_hex, own_normalized_offset, map->GetSize()));
        REQUIRE(own_hex == start_hex);

        stop_with_offset(own_offset);
        CHECK(cr->GetHex() == start_hex);
        CHECK(cr->GetHexOffset() == own_offset);

        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
        server->MapMngr.DestroyLocation(loc);
    })};

    CHECK(callback_invoked);
    REQUIRE(quiesced);
}

// A critter with a multihex crosses a trigger with its whole footprint, so a step enters the triggers under the
// hexes it newly covers and exits those under the hexes it uncovers; a hex covered before and after stays quiet

struct MultihexTriggerCounts
{
    std::atomic_uint32_t Entered {};
    std::atomic_uint32_t Exited {};
};

TEST_CASE("ServerMapTriggerFollowsMultihexFootprint")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources(true))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto location {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")}).hold_ref()};
    auto map {location->GetMapByIndex(0).try_hold_ref()};
    REQUIRE(map);

    int32_t multihex {GENERATE(0, 1, 2)};
    CAPTURE(multihex);
    auto cr {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    cr->SetMultihex(multihex);
    mpos to_hex {50, 50};
    server->MapMngr.TransferToMap(cr, map, to_hex, mdir {}, std::nullopt);
    REQUIRE(cr->GetHex() == to_hex);

    // The step runs east, from the hex behind the critter to its own hex
    auto step_by {[&map](mpos hex, hdir dir, int32_t count) {
        for (int32_t i {0}; i < count; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir {dir}, map->GetSize()));
        }

        return hex;
    }};
    mpos from_hex {step_by(to_hex, hdir::West, 1)};
    mpos ahead_hex {step_by(to_hex, hdir::East, 2)};
    mpos behind_hex {step_by(to_hex, hdir::West, 3)};
    mpos far_hex {step_by(to_hex, hdir::East, 5)};

    auto make_trigger {[&](mpos hex, const shared_ptr<MultihexTriggerCounts>& counts, string_view proto_name, int16_t variant) {
        auto trigger {server->ItemMngr.CreateItemOnHex(map, hex, mdir {}, fn(proto_name), nullptr).hold_ref()};
        trigger->SetLightDistance(variant);
        trigger->SetNoBlock(true);
        trigger->SetShootThru(true);
        trigger->SetIsTrigger(true);

        Entity::EventCallbackData walk {};
        walk.SubscriptionPtr = numeric_cast<uintptr_t>(trigger->GetId().underlying_value());
        walk.Callback = [counts = shared_ptr<MultihexTriggerCounts> {counts}](FuncCallData& call) mutable {
            ptr<void> entered_data {call.ArgsData[2]};

            if (*cast_from_void<bool*>(entered_data.get())) {
                counts->Entered.fetch_add(1);
            }
            else {
                counts->Exited.fetch_add(1);
            }

            return Entity::EventResult::ContinueChain;
        };
        trigger->OnCritterWalk.Subscribe(std::move(walk));
        return trigger;
    }};

    // One trigger per case: where the footprint is before the step, after it, in both and in neither
    mpos near_hex {step_by(to_hex, hdir::East, 1)};
    struct TriggerCase
    {
        mpos Hex {};
        shared_ptr<MultihexTriggerCounts> Counts {};
        uint32_t ExpectedEntered {};
        uint32_t ExpectedExited {};
    };
    vector<TriggerCase> cases {};
    auto add_case {[&](mpos hex, bool entered_at_multihex_1, bool entered_at_multihex_2, bool exited_at_multihex_0, bool exited_at_multihex_2) {
        TriggerCase trigger_case {};
        trigger_case.Hex = hex;
        trigger_case.Counts = safe_alloc::make_shared<MultihexTriggerCounts>();
        trigger_case.ExpectedEntered = (multihex == 0 ? (hex == to_hex ? 1u : 0u) : (multihex == 1 ? (entered_at_multihex_1 ? 1u : 0u) : (entered_at_multihex_2 ? 1u : 0u)));
        trigger_case.ExpectedExited = (multihex == 0 ? (exited_at_multihex_0 ? 1u : 0u) : (multihex == 1 ? 0u : (exited_at_multihex_2 ? 1u : 0u)));
        cases.emplace_back(std::move(trigger_case));
    }};

    // hex, entered at radius 1, entered at radius 2, exited at radius 0, exited at radius 2
    add_case(to_hex, false, false, false, false);
    add_case(from_hex, false, false, true, false);
    add_case(near_hex, true, false, false, false);
    add_case(ahead_hex, false, true, false, false);
    add_case(behind_hex, false, false, false, true);
    add_case(far_hex, false, false, false, false);

    small_vector<ptr<ServerEntity>, 32> entities {location, map, cr};

    int16_t next_variant {1};

    for (auto& trigger_case : cases) {
        entities.emplace_back(make_trigger(trigger_case.Hex, trigger_case.Counts, "CommitTrigger", next_variant++));
    }

    // The same placements distinguish an item crossing from an interior step across a linked group
    auto per_item {safe_alloc::make_shared<MultihexTriggerCounts>()};
    auto per_step {safe_alloc::make_shared<MultihexTriggerCounts>()};
    auto mesh_steps {safe_alloc::make_shared<MultihexTriggerCounts>()};

    for (mpos hex : {from_hex, to_hex}) {
        auto individual {make_trigger(hex, per_item, "CommitTrigger", 100)};
        auto grouped {make_trigger(hex, per_step, "CommitTrigger", 100)};
        REQUIRE(individual->GetTriggerPolicy() == TriggerPolicyType::GroupBoundary);
        individual->SetTriggerPolicy(TriggerPolicyType::ItemBoundary);
        grouped->SetTriggerPolicy(TriggerPolicyType::EachStep);
        entities.emplace_back(individual);
        entities.emplace_back(grouped);
    }

    auto mesh {make_trigger(to_hex, mesh_steps, "MultihexTrigger", 100)};
    mesh->SetTriggerPolicy(TriggerPolicyType::EachStep);
    entities.emplace_back(mesh);

    // A two-hex trigger is entered once any of its hexes lands under the footprint and left only when no hex remains
    struct SpanningCase
    {
        bool AInFrom {};
        bool AInTo {};
        bool BInFrom {};
        bool BInTo {};
        uint32_t ExpectedEntered {};
        uint32_t ExpectedExited {};
        shared_ptr<MultihexTriggerCounts> Counts {};
    };
    vector<SpanningCase> spanning_cases {};

    auto footprint_of {[&map, multihex](mpos center) {
        vector<mpos> hexes {};

        for (int32_t i {0}; i < GeometryHelper::HexesInRadius(multihex); i++) {
            mpos hex {center};

            if (i == 0 || GeometryHelper::MoveHexAroundAway(hex, i, map->GetSize())) {
                hexes.emplace_back(hex);
            }
        }

        return hexes;
    }};
    auto from_footprint {footprint_of(from_hex)};
    auto to_footprint {footprint_of(to_hex)};

    if (multihex == 2) {
        // a and b are the two hexes of the trigger, b lying north-east of a; each case names where they stand
        spanning_cases = {
            {false, true, false, true, 1, 0, {}}, // both newly covered
            {true, true, false, true, 0, 0, {}}, // slides along: a stays covered
            {true, false, true, true, 0, 0, {}}, // a is uncovered while b stays covered
            {true, false, true, false, 0, 1, {}}, // every hex uncovered
        };

        for (auto& spanning_case : spanning_cases) {
            spanning_case.Counts = safe_alloc::make_shared<MultihexTriggerCounts>();
            bool found {false};

            for (mpos a_hex : footprint_of(to_hex)) {
                for (mpos candidate : vector<mpos> {a_hex}) {
                    mpos b_hex {candidate};
                    REQUIRE(GeometryHelper::MoveHexByDir(b_hex, mdir {hdir::NorthEast}, map->GetSize()));

                    if (vec_exists(from_footprint, candidate) == spanning_case.AInFrom && vec_exists(to_footprint, candidate) == spanning_case.AInTo && //
                        vec_exists(from_footprint, b_hex) == spanning_case.BInFrom && vec_exists(to_footprint, b_hex) == spanning_case.BInTo) {
                        entities.emplace_back(make_trigger(candidate, spanning_case.Counts, "MultihexTrigger", next_variant++));
                        found = true;
                        break;
                    }
                }

                if (found) {
                    break;
                }
            }

            if (!found) {
                for (mpos a_hex : from_footprint) {
                    mpos b_hex {a_hex};
                    REQUIRE(GeometryHelper::MoveHexByDir(b_hex, mdir {hdir::NorthEast}, map->GetSize()));

                    if (vec_exists(from_footprint, a_hex) == spanning_case.AInFrom && vec_exists(to_footprint, a_hex) == spanning_case.AInTo && //
                        vec_exists(from_footprint, b_hex) == spanning_case.BInFrom && vec_exists(to_footprint, b_hex) == spanning_case.BInTo) {
                        entities.emplace_back(make_trigger(a_hex, spanning_case.Counts, "MultihexTrigger", next_variant++));
                        found = true;
                        break;
                    }
                }
            }

            CAPTURE(spanning_case.AInFrom, spanning_case.AInTo, spanning_case.BInFrom, spanning_case.BInTo);
            REQUIRE(found);
        }
    }

    // Identical triggers on neighbouring hexes act as one trigger; differing ones stay separate
    struct LinkedGroup
    {
        vector<mpos> Hexes {};
        bool Identical {};
        vector<shared_ptr<MultihexTriggerCounts>> Counts {};
    };
    vector<LinkedGroup> groups {};
    groups.push_back({{from_hex, to_hex}, true, {}});
    groups.push_back({{step_by(to_hex, hdir::West, 3), step_by(to_hex, hdir::West, 2), from_hex, to_hex, near_hex, ahead_hex}, true, {}});
    groups.push_back({{ahead_hex, step_by(ahead_hex, hdir::East, 1)}, true, {}});
    groups.push_back({{from_hex, to_hex}, false, {}});
    int16_t group_variant {200};

    for (auto& group : groups) {
        int16_t variant {group_variant++};

        for (mpos hex : group.Hexes) {
            group.Counts.emplace_back(safe_alloc::make_shared<MultihexTriggerCounts>());
            entities.emplace_back(make_trigger(hex, group.Counts.back(), "CommitTrigger", group.Identical ? variant : group_variant++));
        }
    }

    server->RequireCurrentSyncContext()->SyncEntities(entities);

    map->VerifyTrigger(cr, from_hex, to_hex, mdir {hdir::East});

    for (auto& group : groups) {
        size_t members {group.Hexes.size()};
        CAPTURE(group.Identical, members);

        // An identical group is one trigger; a group of different ones is a trigger per member
        auto touches {[&](const vector<mpos>& footprint, size_t first, size_t last) {
            for (size_t i {first}; i < last; i++) {
                if (vec_exists(footprint, group.Hexes[i])) {
                    return true;
                }
            }

            return false;
        }};
        uint32_t expected_entered {};
        uint32_t expected_exited {};
        uint32_t entered {};
        uint32_t exited {};

        for (size_t i {0}; i < members; i++) {
            entered += group.Counts[i]->Entered.load();
            exited += group.Counts[i]->Exited.load();
        }
        if (group.Identical) {
            expected_entered = !touches(from_footprint, 0, members) && touches(to_footprint, 0, members) ? 1u : 0u;
            expected_exited = touches(from_footprint, 0, members) && !touches(to_footprint, 0, members) ? 1u : 0u;
        }
        else {
            for (size_t i {0}; i < members; i++) {
                expected_entered += !touches(from_footprint, i, i + 1) && touches(to_footprint, i, i + 1) ? 1u : 0u;
                expected_exited += touches(from_footprint, i, i + 1) && !touches(to_footprint, i, i + 1) ? 1u : 0u;
            }
        }

        CHECK(entered == expected_entered);
        CHECK(exited == expected_exited);
    }

    for (auto& spanning_case : spanning_cases) {
        CAPTURE(spanning_case.AInFrom, spanning_case.AInTo, spanning_case.BInFrom, spanning_case.BInTo);
        CHECK(spanning_case.Counts->Entered.load() == spanning_case.ExpectedEntered);
        CHECK(spanning_case.Counts->Exited.load() == spanning_case.ExpectedExited);
    }

    for (auto& trigger_case : cases) {
        CAPTURE(trigger_case.Hex);
        CHECK(trigger_case.Counts->Entered.load() == trigger_case.ExpectedEntered);
        CHECK(trigger_case.Counts->Exited.load() == trigger_case.ExpectedExited);
    }

    CHECK(per_item->Entered.load() == (multihex == 0 ? 1u : 0u));
    CHECK(per_item->Exited.load() == (multihex == 0 ? 1u : 0u));
    CHECK(per_step->Entered.load() == 1u);
    CHECK(per_step->Exited.load() == 0u);
    CHECK(mesh_steps->Entered.load() == 1u);
    CHECK(mesh_steps->Exited.load() == 0u);

    map->VerifyTrigger(cr, to_hex, to_hex, mdir {});
    CHECK(per_step->Entered.load() == 1u);
    CHECK(mesh_steps->Entered.load() == 1u);

    mpos mesh_end {step_by(to_hex, hdir::NorthEast, 1)};
    map->VerifyTrigger(cr, to_hex, mesh_end, mdir {hdir::NorthEast});
    CHECK(mesh_steps->Entered.load() == 2u);
    CHECK(mesh_steps->Exited.load() == 0u);

    map->VerifyTrigger(cr, mesh_end, far_hex, mdir {hdir::East});
    CHECK(mesh_steps->Entered.load() == 2u);
    CHECK(mesh_steps->Exited.load() == 1u);
    CHECK(per_step->Exited.load() == 1u);

    server->CrMngr.DestroyCritter(cr);
    server->MapMngr.DestroyLocation(location);
}

// The facing of an item is placement like its hex, so identical neighbouring triggers that face differently still act
// as one trigger, while a difference in other data keeps them separate
TEST_CASE("ServerMapTriggerJoinsIdenticalNeighboursFacingDifferently")
{
    auto settings {MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources(true))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto location {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")}).hold_ref()};
    auto map {location->GetMapByIndex(0).try_hold_ref()};
    REQUIRE(map);

    bool same_data {GENERATE(true, false)};
    CAPTURE(same_data);

    auto cr {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
    mpos to_hex {50, 50};
    server->MapMngr.TransferToMap(cr, map, to_hex, mdir {}, std::nullopt);
    REQUIRE(cr->GetHex() == to_hex);

    mpos from_hex {to_hex};
    REQUIRE(GeometryHelper::MoveHexByDir(from_hex, mdir {hdir::West}, map->GetSize()));

    auto make_trigger {[&](mpos hex, mdir dir, int16_t variant, const shared_ptr<MultihexTriggerCounts>& counts) {
        auto trigger {server->ItemMngr.CreateItemOnHex(map, hex, dir, fn("CommitTrigger"), nullptr).hold_ref()};
        trigger->SetLightDistance(variant);
        trigger->SetNoBlock(true);
        trigger->SetShootThru(true);
        trigger->SetIsTrigger(true);

        Entity::EventCallbackData walk {};
        walk.SubscriptionPtr = std::bit_cast<uintptr_t>(trigger.get());
        walk.Callback = [counts = shared_ptr<MultihexTriggerCounts> {counts}](FuncCallData& call) mutable {
            ptr<void> entered_data {call.ArgsData[2]};

            if (*cast_from_void<bool*>(entered_data.get())) {
                counts->Entered.fetch_add(1);
            }
            else {
                counts->Exited.fetch_add(1);
            }

            return Entity::EventResult::ContinueChain;
        };
        trigger->OnCritterWalk.Subscribe(std::move(walk));
        return trigger;
    }};

    auto from_counts {safe_alloc::make_shared<MultihexTriggerCounts>()};
    auto to_counts {safe_alloc::make_shared<MultihexTriggerCounts>()};
    auto from_trigger {make_trigger(from_hex, mdir(0), 7, from_counts)};
    auto to_trigger {make_trigger(to_hex, mdir(120), same_data ? int16_t {7} : int16_t {8}, to_counts)};
    REQUIRE(from_trigger->GetDir() != to_trigger->GetDir());

    small_vector<ptr<ServerEntity>, 5> entities {location, map, cr, from_trigger, to_trigger};
    server->RequireCurrentSyncContext()->SyncEntities(entities);

    map->VerifyTrigger(cr, from_hex, to_hex, mdir {hdir::East});

    uint32_t expected {same_data ? 0u : 1u};
    CHECK(from_counts->Exited.load() == expected);
    CHECK(to_counts->Entered.load() == expected);
    CHECK(from_counts->Entered.load() == 0u);
    CHECK(to_counts->Exited.load() == 0u);

    server->CrMngr.DestroyCritter(cr);
    server->MapMngr.DestroyLocation(location);
}

// A map with critters that hold their hexes against each other under Geometry.CritterBlockStop and
// Geometry.CritterBlockPass. It writes down every hex each of them walks and every step onto a hex another one holds
namespace
{
    class CritterBlockingRig final
    {
    public:
        explicit CritterBlockingRig(bool block_stop, bool block_pass, optional<int32_t> grace_ms = std::nullopt) :
            _settings {MakeSettings()}
        {
            if (grace_ms.has_value()) {
                BakerTests::OverrideSetting(_settings.Geometry.CritterBlockGraceMs, grace_ms.value());
            }

            BakerTests::OverrideSetting(_settings.Geometry.CritterBlockStop, block_stop);
            BakerTests::OverrideSetting(_settings.Geometry.CritterBlockPass, block_pass);
            _server = safe_alloc::make_refcounted<ServerEngine>(&_settings, MakeResources(true));

            string startup_error {WaitForStart(GetServer())};
            INFO(startup_error);
            REQUIRE(startup_error.empty());
            REQUIRE(_server->Lock(timespan {std::chrono::seconds {10}}));
            _locked = true;

            _loc = _server->MapMngr.CreateLocation(Hash("TestLocation"), vector<hstring> {Hash("TestMap")}).hold_ref();
            _map = _loc->GetMapByIndex(0).try_hold_ref();
            REQUIRE(static_cast<bool>(_map));

            Entity::EventCallbackData step_callback {};
            step_callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            step_callback.Callback = [this](FuncCallData& call) {
                ptr<void> cr_data {call.ArgsData[0]};
                auto cr {make_nptr(*cast_from_void<Entity**>(cr_data.get())).dyn_cast<Critter>()};
                RecordStep(cr.as_ptr());
                return Entity::EventResult::ContinueChain;
            };
            _server->OnCritterMoved.Subscribe(std::move(step_callback));

            Entity::EventCallbackData hold_up_callback {};
            hold_up_callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            hold_up_callback.Callback = [this](FuncCallData& call) {
                ptr<void> cr_data {call.ArgsData[0]};
                ptr<void> blocker_data {call.ArgsData[1]};
                auto cr {make_nptr(*cast_from_void<Entity**>(cr_data.get())).dyn_cast<Critter>()};
                auto blocker {make_nptr(*cast_from_void<Entity**>(blocker_data.get())).dyn_cast<Critter>()};
                scoped_lock locker {_walksLocker};
                _holdUps.emplace_back(cr->GetId(), blocker->GetId());
                return Entity::EventResult::ContinueChain;
            };
            _server->OnCritterWayBlocked.Subscribe(std::move(hold_up_callback));
        }
        CritterBlockingRig(const CritterBlockingRig&) = delete;
        CritterBlockingRig(CritterBlockingRig&&) noexcept = delete;
        auto operator=(const CritterBlockingRig&) = delete;
        auto operator=(CritterBlockingRig&&) noexcept = delete;
        ~CritterBlockingRig()
        {
            safe_call([this] {
                if (!_locked) {
                    _locked = _server->Lock(timespan {std::chrono::seconds {10}});
                }

                _server->OnCritterMoved.Unsubscribe(reinterpret_cast<uintptr_t>(this));
                _server->OnCritterWayBlocked.Unsubscribe(reinterpret_cast<uintptr_t>(this));

                if (_locked) {
                    _server->Unlock();
                }

                _server->Shutdown();
            });
        }

        [[nodiscard]] auto GetServer() -> ptr<ServerEngine> { return _server.as_ptr(); }
        [[nodiscard]] auto GetMap() -> ptr<Map> { return _map.as_ptr(); }
        [[nodiscard]] auto GetWalk(ptr<const Critter> cr) const -> vector<mpos>
        {
            scoped_lock locker {_walksLocker};
            auto it {_walks.find(cr->GetId())};
            return it != _walks.end() ? it->second : vector<mpos> {};
        }
        [[nodiscard]] auto GetSharedSteps() const -> int32_t
        {
            scoped_lock locker {_walksLocker};
            return _sharedSteps;
        }
        // Who was told off by whom, in order
        [[nodiscard]] auto GetHoldUps() const -> vector<pair<ident_t, ident_t>>
        {
            scoped_lock locker {_walksLocker};
            return _holdUps;
        }

        auto AddCritter(mpos hex, bool for_player = false, int32_t multihex = 0) -> ptr<Critter>
        {
            auto cr {_server->CreateCritter(Hash("TestCritter"), for_player)};
            cr->SetLookDistance(60);
            cr->SetPathfindingObstacle(true);
            cr->SetMultihex(multihex);
            _server->MapMngr.TransferToMap(cr, GetMap(), hex, mdir {}, std::nullopt);
            _critters.emplace_back(cr.hold_ref());
            Cover();
            return cr;
        }

        auto AddPlayer(ptr<Critter> cr, string_view name) -> pair<ptr<Player>, shared_ptr<MoveReconciliationConnection>>
        {
            auto connection {safe_alloc::make_shared<MoveReconciliationConnection>(_server->Settings)};
            auto player {CreateLoggedPlayer(GetServer(), connection, name)};
            _server->SwitchPlayerCritter(player, cr);
            REQUIRE(player->GetControlledCritter() == cr.get());
            _players.emplace_back(player.hold_ref());
            Cover();
            return {player, connection};
        }

        // The hex so many steps straight ahead
        auto Ahead(mpos hex, int32_t steps) -> mpos
        {
            for (int32_t i {0}; i < steps; i++) {
                REQUIRE(GeometryHelper::MoveHexByDir(hex, hdir::West, GetMap()->GetSize()));
            }

            return hex;
        }

        // Puts a critter on a hex of a plan that has already started
        void PutInTheWay(ptr<Critter> cr, ptr<const Critter> walker, size_t steps_ahead)
        {
            auto moving {walker->GetMoving()};
            REQUIRE(static_cast<bool>(moving));
            vector<mpos> path_hexes {moving->EvaluatePathHexes(walker->GetHex())};
            REQUIRE(path_hexes.size() > steps_ahead);
            _server->MapMngr.TransferToMap(cr, GetMap(), path_hexes[steps_ahead], mdir {}, std::nullopt);
            Cover();
        }

        // A closed passage one hex wide along a row, its ends included
        void AddPassage(int16_t row, int16_t first_x, int16_t last_x)
        {
            for (int32_t x {first_x - 2}; x <= last_x + 2; x++) {
                for (int32_t y {row - 1}; y <= row + 1; y++) {
                    if (y != row || x < first_x || x > last_x) {
                        GetMap()->SetHexManualBlock(GetMap()->GetSize().from_raw_pos(x, y), true, true);
                    }
                }
            }
        }

        // A straight wall along a column with some of its hexes left open
        void AddWall(int32_t column, int32_t first_y, int32_t last_y, const vector<int32_t>& gaps = {})
        {
            for (int32_t y {first_y}; y <= last_y; y++) {
                if (std::ranges::find(gaps, y) == gaps.end()) {
                    GetMap()->SetHexManualBlock(GetMap()->GetSize().from_raw_pos(column, y), true, true);
                }
            }
        }

        void AddTrigger(mpos hex)
        {
            auto trigger {_server->ItemMngr.CreateItemOnHex(GetMap(), hex, mdir {}, Hash("CommitTrigger"), nullptr)};
            trigger->SetNoBlock(true);
            trigger->SetShootThru(true);
            trigger->SetIsTrigger(true);
            REQUIRE(GetMap()->IsTriggerItemOnHex(hex));
        }

        // A closed door the critters are let through by the callback of their route
        void AddDoor(mpos hex)
        {
            auto door {_server->ItemMngr.CreateItemOnHex(GetMap(), hex, mdir {}, Hash("CommitTrigger"), nullptr)};
            door->SetNoBlock(false);
            door->SetShootThru(true);
            door->SetIsGag(true);
            REQUIRE_FALSE(GetMap()->IsHexMovable(hex));
            REQUIRE(GetMap()->CheckGagItem(hex, [](ptr<const Item>) { return true; }));
        }

        auto Move(ptr<Critter> cr, mpos hex, int32_t speed = 600) -> refcount_ptr<MovingContext> { return refcount_ptr<MovingContext>::from_adopted_ref(Server_Critter_MoveToHex(cr, hex, 0, speed, {}).get()); }

        auto Wait(const function<bool()>& condition, std::chrono::milliseconds timeout = std::chrono::milliseconds {8000}) -> bool
        {
            return WaitForUnlockedServerCondition(
                GetServer(), _locked,
                [this, &condition] {
                    Cover();
                    return condition();
                },
                timeout);
        }

        // Lets the server run for a while with nothing in particular to wait for
        void Run(std::chrono::milliseconds time)
        {
            (void)Wait([] { return false; }, time);
        }

        void Cover()
        {
            small_vector<ptr<ServerEntity>, 8> entities {_map.as_ptr(), _loc.as_ptr()};

            for (refcount_ptr<Critter>& cr : _critters) {
                entities.emplace_back(cr);
            }
            for (refcount_ptr<Player>& player : _players) {
                entities.emplace_back(player);
            }

            _server->RequireCurrentSyncContext()->SyncEntities(entities);
        }

    private:
        [[nodiscard]] auto Hash(string_view name) -> hstring { return _server->Hashes.to_hashed_string(name); }

        void RecordStep(ptr<Critter> cr)
        {
            auto map {cr->GetParent<Map>()};
            size_t others {0};

            for (ptr<Critter> other : map->GetCrittersOnHex(cr->GetHex(), CritterFindType::Any)) {
                others += other != cr && other->GetPathfindingObstacle() ? 1 : 0;
            }

            scoped_lock locker {_walksLocker};
            _walks[cr->GetId()].emplace_back(cr->GetHex());
            _sharedSteps += others != 0 ? 1 : 0;
        }

        GlobalSettings _settings;
        refcount_nptr<ServerEngine> _server {};
        refcount_nptr<Location> _loc {};
        refcount_nptr<Map> _map {};
        vector<refcount_ptr<Critter>> _critters {};
        vector<refcount_ptr<Player>> _players {};
        bool _locked {};
        mutable mutex _walksLocker {};
        unordered_map<ident_t, vector<mpos>> _walks {};
        int32_t _sharedSteps {};
        vector<pair<ident_t, ident_t>> _holdUps {};
    };
}

TEST_CASE("ServerCrittersShareHexesWithoutTheBlockingSettings")
{
    CritterBlockingRig rig {false, false};
    rig.AddPassage(20, 20, 30);
    auto standing {rig.AddCritter(mpos {25, 20})};
    auto walker {rig.AddCritter(mpos {20, 20})};

    rig.Move(walker, mpos {30, 20});
    REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
    CHECK(walker->GetHex() == mpos {30, 20});
    CHECK(rig.GetSharedSteps() == 1);

    rig.Move(walker, mpos {25, 20});
    REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
    rig.Run(std::chrono::milliseconds {150});
    CHECK(walker->GetHex() == standing->GetHex());
    CHECK(standing->GetHex() == mpos {25, 20});
}

TEST_CASE("ServerCritterDoesNotRestWhereAnotherRests")
{
    CritterBlockingRig rig {true, false};
    auto standing {rig.AddCritter(mpos {60, 60})};
    auto walker {rig.AddCritter(mpos {50, 60})};

    SECTION("WalkThroughStaysAllowed")
    {
        rig.AddPassage(20, 20, 30);
        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), mpos {25, 20}, mdir {}, std::nullopt);
        rig.GetServer()->MapMngr.TransferToMap(walker, rig.GetMap(), mpos {20, 20}, mdir {}, std::nullopt);
        rig.Cover();
        rig.Move(walker, mpos {30, 20});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {30, 20});
        CHECK(rig.GetSharedSteps() == 1);
    }

    SECTION("RouteToATakenHexEndsBesideIt")
    {
        auto moving {rig.Move(walker, mpos {60, 60})};
        CHECK(GeometryHelper::GetDistance(moving->GetEndHex(), mpos {60, 60}) == 1);

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), standing->GetHex()) == 1);
        CHECK(moving->GetCompleteReason() == MovingState::Success);
    }

    SECTION("HexTakenOnTheWayIsLeftForOneBesideIt")
    {
        rig.Move(walker, mpos {58, 60});
        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), mpos {58, 60}, mdir {}, std::nullopt);
        rig.Cover();

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(standing->GetHex() == mpos {58, 60});
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), standing->GetHex()) == 1);
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("CritterStoppedOnATakenHexGivesWay")
    {
        // A walk across the one who rests, stopped by the game right there
        auto moving {rig.Move(walker, mpos {70, 60}, 100)};
        REQUIRE(moving->GetEndHex() == mpos {70, 60});
        rig.GetServer()->StopCritterMoving(walker);
        rig.GetMap()->MoveCritterOnField(walker, mpos {60, 60});
        rig.GetServer()->ScheduleCritterSeparation(walker);

        REQUIRE(rig.Wait([&] { return walker->GetHex() != standing->GetHex(); }));
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), standing->GetHex()) == 1);
        CHECK(standing->GetHex() == mpos {60, 60});
        CHECK(walker->GetHexOffset() == ipos16 {});
    }

    SECTION("TransferLandsBesideTheOneWhoRests")
    {
        rig.GetServer()->MapMngr.TransferToMap(walker, rig.GetMap(), mpos {60, 60}, mdir {}, std::nullopt);

        REQUIRE(rig.Wait([&] { return walker->GetHex() != standing->GetHex(); }));
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), mpos {60, 60}) == 1);
        CHECK(standing->GetHex() == mpos {60, 60});
    }

    SECTION("RisenCritterFindsAFreeHex")
    {
        standing->SetPathfindingObstacle(false);
        rig.Move(walker, mpos {60, 60});
        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        rig.Run(std::chrono::milliseconds {150});
        CHECK(walker->GetHex() == standing->GetHex());

        standing->SetPathfindingObstacle(true);
        REQUIRE(rig.Wait([&] { return walker->GetHex() != standing->GetHex(); }));
        CHECK(walker->GetHex() == mpos {60, 60});
    }

    SECTION("BodyThatHoldsNoHexIsPlacedWhereItWasSent")
    {
        walker->SetPathfindingObstacle(false);
        rig.GetServer()->MapMngr.TransferToMap(walker, rig.GetMap(), mpos {60, 60}, mdir {}, 2);
        rig.Run(std::chrono::milliseconds {150});
        CHECK(walker->GetHex() == mpos {60, 60});
    }

    SECTION("PlacementNeverLandsBehindAWall")
    {
        // One free hex beside the wall is left on the side of the requested one, and every hex behind the wall is free
        rig.AddWall(61, 40, 80);

        for (int32_t i {0}; i < 12; i++) {
            rig.GetServer()->MapMngr.TransferToMap(walker, rig.GetMap(), mpos {60, 60}, mdir {}, 2);
            CHECK(walker->GetHex().x <= 60);
            CHECK(GeometryHelper::GetDistance(walker->GetHex(), mpos {60, 60}) == 1);
        }
    }

    SECTION("SeparationKeepsOffTriggers")
    {
        mpos shared_hex {60, 60};
        mpos open_hex {shared_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(open_hex, hdir::SouthWest, rig.GetMap()->GetSize()));

        for (int32_t i {1}; i < GeometryHelper::HexesInRadius(1); i++) {
            mpos hex {shared_hex};
            REQUIRE(GeometryHelper::MoveHexAroundAway(hex, i, rig.GetMap()->GetSize()));

            if (hex != open_hex) {
                rig.AddTrigger(hex);
            }
        }

        rig.GetMap()->MoveCritterOnField(walker, shared_hex);
        rig.GetServer()->ScheduleCritterSeparation(walker);
        REQUIRE(rig.Wait([&] { return walker->GetHex() != shared_hex; }));
        CHECK(walker->GetHex() == open_hex);
    }

    SECTION("RouteInsideATriggerZoneStillEndsBesideTheTakenHex")
    {
        for (int32_t i {0}; i < GeometryHelper::HexesInRadius(3); i++) {
            mpos hex {60, 60};
            REQUIRE(GeometryHelper::MoveHexAroundAway(hex, i, rig.GetMap()->GetSize()));
            rig.AddTrigger(hex);
        }

        auto moving {rig.Move(walker, mpos {60, 60})};
        CHECK(GeometryHelper::GetDistance(moving->GetEndHex(), mpos {60, 60}) == 1);
    }

    SECTION("CrowdWithoutRoomSharesUntilOneWalks")
    {
        rig.AddPassage(20, 20, 20);
        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), mpos {20, 20}, mdir {}, std::nullopt);
        rig.GetServer()->MapMngr.TransferToMap(walker, rig.GetMap(), mpos {20, 20}, mdir {}, std::nullopt);
        rig.Run(std::chrono::milliseconds {200});

        CHECK(standing->GetHex() == mpos {20, 20});
        CHECK(walker->GetHex() == mpos {20, 20});
    }
}

TEST_CASE("ServerCritterDoesNotWalkThroughAnother")
{
    CritterBlockingRig rig {false, true};

    SECTION("CritterStandingInTheOpenIsWalkedRound")
    {
        auto standing {rig.AddCritter(mpos {55, 60})};
        auto walker {rig.AddCritter(mpos {50, 60})};
        rig.Move(walker, mpos {60, 60});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {60, 60});
        CHECK(standing->GetHex() == mpos {55, 60});
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("CritterThatStepsIntoTheWayIsWalkedRound")
    {
        auto walker {rig.AddCritter(mpos {50, 60})};
        auto comer {rig.AddCritter(mpos {55, 70})};
        auto moving {rig.Move(walker, mpos {60, 60}, 300)};
        rig.PutInTheWay(comer, walker, 5);

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(moving->GetCompleteReason() != MovingState::Success);
        CHECK(walker->GetHex() == mpos {60, 60});
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("RestingCritterClosesAPassage")
    {
        rig.AddPassage(20, 20, 30);
        auto standing {rig.AddCritter(mpos {25, 20})};
        auto walker {rig.AddCritter(mpos {20, 20})};
        rig.Move(walker, mpos {30, 20});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {24, 20});
        CHECK(walker->GetHexOffset() == ipos16 {});
        CHECK(walker->GetMovementBlocker() == standing->GetId());
        CHECK(rig.GetSharedSteps() == 0);
        CHECK(rig.GetHoldUps() == vector<pair<ident_t, ident_t>> {{walker->GetId(), standing->GetId()}});

        // The refusal names the critter in the way, and no critter is held against the one that moves on
        auto refused {rig.Move(walker, mpos {30, 20})};
        CHECK(refused->IsCompleted());
        CHECK(refused->GetCompleteReason() == MovingState::GagCritter);
        CHECK(refused->GetPreBlockHex() == mpos {24, 20});
        CHECK(refused->GetBlockHex() == mpos {25, 20});
        CHECK(rig.GetHoldUps().size() == 2);

        rig.Move(walker, mpos {21, 20});
        CHECK(walker->GetMovementBlocker() == ident_t {});
        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {21, 20});
    }

    SECTION("WallAndNotTheNeighbourIsBlamedForAClosedWay")
    {
        rig.AddPassage(20, 20, 30);
        rig.AddCritter(mpos {25, 20});
        auto walker {rig.AddCritter(mpos {24, 20})};
        auto refused {rig.Move(walker, mpos {50, 20})};

        CHECK(refused->GetCompleteReason() == MovingState::Deadlock);
        CHECK(walker->GetMovementBlocker() == ident_t {});
        CHECK(rig.GetHoldUps().empty());
    }

    SECTION("RowOfStandersEndsTheWayInsteadOfSendingItToAndFro")
    {
        rig.AddWall(56, 20, 100, {59, 60, 61});
        rig.AddCritter(mpos {56, 59});
        rig.AddCritter(mpos {56, 60});
        rig.AddCritter(mpos {56, 61});
        auto walker {rig.AddCritter(mpos {50, 60})};
        rig.Move(walker, mpos {66, 60});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex().x < 56);
        CHECK(walker->GetMovementBlocker() != ident_t {});
        CHECK(rig.GetWalk(walker).size() <= 12);
    }

    SECTION("WayRoundKeepsTheDoorsOfThePlan")
    {
        // The door is the only way on, so without it no way leads round the one who steps in long before it
        mpos door_hex {rig.Ahead(mpos {50, 60}, 12)};
        rig.AddWall(door_hex.x, 20, 100, {door_hex.y});
        rig.AddDoor(door_hex);
        auto walker {rig.AddCritter(mpos {50, 60})};
        auto comer {rig.AddCritter(mpos {55, 75})};
        rig.GetServer()->StartCritterMoving(walker, 300, vector<mdir>(14, mdir {hdir::West}), vector<uint16_t> {14}, ipos16 {}, nullptr);
        rig.PutInTheWay(comer, walker, 5);

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), door_hex) == 1);
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("PlanThatEndsAtACritterIsNotLedRound")
    {
        auto walker {rig.AddCritter(mpos {50, 60})};
        auto comer {rig.AddCritter(mpos {55, 75})};
        auto moving {rig.Move(walker, mpos {60, 60}, 300)};
        moving->SetEndAtCritter(true);
        rig.PutInTheWay(comer, walker, 5);

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(moving->GetCompleteReason() == MovingState::GagCritter);
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), comer->GetHex()) == 1);
        CHECK(rig.GetWalk(walker).size() == 4);
    }

    SECTION("TwoWhoMeetInAPassageExchangePlaces")
    {
        rig.AddPassage(20, 20, 31);
        auto left {rig.AddCritter(mpos {22, 20})};
        auto right {rig.AddCritter(mpos {29, 20})};
        rig.Move(left, mpos {31, 20}, 300);
        rig.Move(right, mpos {20, 20}, 300);

        REQUIRE(rig.Wait([&] { return !left->IsMoving() && !right->IsMoving(); }));
        CHECK(left->GetHex() == mpos {31, 20});
        CHECK(right->GetHex() == mpos {20, 20});
        CHECK(rig.GetSharedSteps() <= 1);
    }

    SECTION("NeighboursSwapPlacesOnTheirLastStep")
    {
        // Open ground on every side, but each is bound for the very hex the other leaves
        auto left {rig.AddCritter(mpos {20, 40})};
        auto right {rig.AddCritter(mpos {29, 40})};
        rig.Move(left, mpos {25, 40}, 200);
        rig.Move(right, mpos {24, 40}, 200);

        REQUIRE(rig.Wait([&] { return !left->IsMoving() && !right->IsMoving(); }));
        CHECK(left->GetHex() == mpos {25, 40});
        CHECK(right->GetHex() == mpos {24, 40});
        CHECK(rig.GetWalk(left).size() == 5);
        CHECK(rig.GetWalk(right).size() == 5);
        CHECK(rig.GetHoldUps().empty());
    }

    SECTION("StoppedCritterLetsTheOneThatStoppedItPass")
    {
        rig.AddPassage(20, 20, 31);
        auto left {rig.AddCritter(mpos {20, 20})};
        auto right {rig.AddCritter(mpos {25, 20})};
        rig.Move(left, mpos {31, 20});
        REQUIRE(rig.Wait([&] { return !left->IsMoving(); }));
        REQUIRE(left->GetHex() == mpos {24, 20});

        rig.Move(right, mpos {20, 20});
        REQUIRE(rig.Wait([&] { return !right->IsMoving(); }));
        CHECK(right->GetHex() == mpos {20, 20});
        CHECK(left->GetHex() == mpos {24, 20});
    }

    SECTION("QueueWaitsForTheOneAhead")
    {
        rig.AddPassage(20, 20, 40);
        auto ahead {rig.AddCritter(mpos {22, 20})};
        auto behind {rig.AddCritter(mpos {20, 20})};
        rig.Move(ahead, mpos {40, 20}, 300);
        rig.Move(behind, mpos {38, 20}, 300);

        REQUIRE(rig.Wait([&] { return !ahead->IsMoving() && !behind->IsMoving(); }));
        CHECK(ahead->GetHex() == mpos {40, 20});
        CHECK(behind->GetHex() == mpos {38, 20});
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("GroupDeadAndRiderAreNoObstacle")
    {
        rig.AddPassage(20, 20, 30);
        auto standing {rig.AddCritter(mpos {25, 20})};
        auto walker {rig.AddCritter(mpos {20, 20})};

        SECTION("Group")
        {
            standing->SetMovementGroup(ident_t {77});
            walker->SetMovementGroup(ident_t {77});
        }
        SECTION("Dead")
        {
            standing->SetPathfindingObstacle(false);
        }
        SECTION("Flying")
        {
            walker->SetPathfindingObstacle(false);
        }

        rig.Move(walker, mpos {30, 20});
        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {30, 20});
    }

    SECTION("BodiesOnOneHexPartFreely")
    {
        rig.AddPassage(20, 20, 30);
        auto standing {rig.AddCritter(mpos {25, 20})};
        auto walker {rig.AddCritter(mpos {25, 20})};
        rig.GetMap()->MoveCritterOnField(walker, mpos {25, 20});
        rig.Move(walker, mpos {30, 20});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == mpos {30, 20});
        CHECK(standing->GetHex() == mpos {25, 20});
    }

    SECTION("WideBodyKeepsItsWholeFootprintClear")
    {
        auto standing {rig.AddCritter(mpos {57, 60})};
        auto wide {rig.AddCritter(mpos {50, 60}, false, 1)};
        rig.Move(wide, mpos {64, 60}, 300);

        REQUIRE(rig.Wait([&] { return !wide->IsMoving(); }));
        CHECK(wide->GetHex() == mpos {64, 60});

        for (mpos hex : rig.GetWalk(wide)) {
            CHECK(GeometryHelper::GetDistance(hex, standing->GetHex()) > 1);
        }
    }
}

// A target that is taken is answered with the nearest hex left, the same from any distance and under either setting
TEST_CASE("ServerCritterStaysWhereNothingNearerIsFree")
{
    bool block_stop {GENERATE(true, false)};
    CAPTURE(block_stop);
    CritterBlockingRig rig {block_stop, !block_stop};
    constexpr mpos target {60, 60};
    auto standing {rig.AddCritter(target)};

    SECTION("TakenHexBesideItIsNoOrderToMove")
    {
        auto beside {rig.AddCritter(rig.Ahead(target, 1))};
        auto moving {rig.Move(beside, target)};

        CHECK(moving->GetCompleteReason() == MovingState::Success);
        CHECK_FALSE(beside->IsMoving());
        CHECK(beside->GetHex() == rig.Ahead(target, 1));
        CHECK(rig.GetHoldUps().empty());
    }

    SECTION("FullRingIsNotWalkedRound")
    {
        for (int32_t i {1}; i < GeometryHelper::HexesInRadius(1); i++) {
            mpos hex {target};
            REQUIRE(GeometryHelper::MoveHexAroundAway(hex, i, rig.GetMap()->GetSize()));
            rig.AddCritter(hex);
        }

        mpos hex {rig.Ahead(target, 2)};
        auto late {rig.AddCritter(hex)};

        for (int32_t i {0}; i < 3; i++) {
            auto moving {rig.Move(late, target)};
            CHECK(moving->GetCompleteReason() == MovingState::Success);
            CHECK_FALSE(late->IsMoving());
            CHECK(late->GetHex() == hex);
        }

        CHECK(rig.GetHoldUps().empty());
    }

    SECTION("HexTakenAtTheLastMomentEndsTheWayBesideIt")
    {
        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), mpos {20, 20}, mdir {}, std::nullopt);
        rig.Cover();
        auto walker {rig.AddCritter(mpos {50, 60})};
        auto moving {rig.Move(walker, target)};
        REQUIRE(moving->GetEndHex() == target);
        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), target, mdir {}, std::nullopt);
        rig.Cover();

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(standing->GetHex() == target);
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), target) == 1);
        CHECK(rig.GetSharedSteps() == 0);
        CHECK(rig.GetHoldUps().empty());
    }
}

// The player's client settles a stopped critter by who it sees around, and the server takes the hex it settled on
TEST_CASE("ServerPlayerStopKeepsTheReportedHexBesideATakenOne")
{
    bool block_stop {GENERATE(true, false)};
    CAPTURE(block_stop);
    CritterBlockingRig rig {block_stop, !block_stop};
    constexpr mpos from {50, 60};
    auto walker {rig.AddCritter(from, true)};
    auto [player, connection] {rig.AddPlayer(walker, "StoppingPlayer")};
    ignore_unused(player);
    mpos stop_hex {rig.Ahead(from, 3)};
    mpos taken_hex {};
    ipos16 reported_offset {};

    for (hdir dir : {hdir::NorthEast, hdir::SouthEast, hdir::SouthWest, hdir::NorthWest}) {
        mpos hex {stop_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(hex, dir, rig.GetMap()->GetSize()));

        if (hex == rig.Ahead(from, 2) || hex == rig.Ahead(from, 4)) {
            continue;
        }

        ipos32 hex_offset {GeometryHelper::GetHexOffset(stop_hex, hex)};
        ipos16 offset {numeric_cast<int16_t>(hex_offset.x * 2 / 5), numeric_cast<int16_t>(hex_offset.y * 2 / 5)};
        mpos reached_hex {stop_hex};
        ipos16 reached_offset {offset};
        REQUIRE(GeometryHelper::NormalizeHexOffset(reached_hex, reached_offset, rig.GetMap()->GetSize()));

        if (reached_hex == stop_hex) {
            taken_hex = hex;
            reported_offset = offset;
        }
    }

    REQUIRE(taken_hex != mpos {});
    auto standing {rig.AddCritter(taken_hex)};
    SendCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), uint16_t {150}, from, vector<mdir>(8, mdir {hdir::West}), nanotime::now().milliseconds(), 1);
    REQUIRE(rig.Wait([&] { return walker->GetHex() == stop_hex; }));
    connection->ClearReceivedMovement();
    SendStopCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), stop_hex, reported_offset, mdir {});

    REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
    rig.Run(std::chrono::milliseconds {200});
    connection->Dispatch();
    CHECK(walker->GetHex() == stop_hex);
    CHECK(walker->GetHexOffset() == reported_offset);
    CHECK(standing->GetHex() == taken_hex);
    CHECK(connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) == 0);
}

TEST_CASE("ServerPlanLedAsideSetsOffNoTrigger")
{
    CritterBlockingRig rig {true, true};
    constexpr mpos from {50, 60};
    auto walker {rig.AddCritter(from, true)};
    auto [player, connection] {rig.AddPlayer(walker, "LedAsidePlayer")};
    ignore_unused(player);
    mpos trigger_hex {rig.Ahead(from, 3)};
    rig.AddTrigger(trigger_hex);
    rig.AddTrigger(rig.Ahead(from, 2));
    auto send_plan {[&](size_t steps, mpos ordered_hex) { SendCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), uint16_t {600}, walker->GetHex(), vector<mdir>(steps, mdir {hdir::West}), nanotime::now().milliseconds(), 1, 0.0f, ordered_hex); }};

    SECTION("WayEndsBeforeTheTriggerNobodyOrdered")
    {
        connection->ClearReceivedMovement();
        send_plan(3, rig.Ahead(from, 4));
        REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 1) && !walker->IsMoving(); }));

        // The player's own copy of the plan is longer, so it is told of the shorter one
        connection->Dispatch();
        CHECK(connection->CountReceivedMovement(NetMessage::CritterMove, walker->GetId()) != 0);

        connection->ClearReceivedMovement();
        send_plan(2, rig.Ahead(from, 4));
        REQUIRE(rig.Wait([&] {
            connection->Dispatch();
            return connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) != 0;
        }));
        CHECK(walker->GetHex() == rig.Ahead(from, 1));
        CHECK_FALSE(walker->IsMoving());
    }

    SECTION("OrderedTriggerIsSteppedOn")
    {
        send_plan(3, trigger_hex);
        REQUIRE(rig.Wait([&] { return walker->GetHex() == trigger_hex && !walker->IsMoving(); }));
    }

    SECTION("WayAsideInsideATriggerZoneIsLeftAlone")
    {
        send_plan(3, rig.Ahead(from, 2));
        REQUIRE(rig.Wait([&] { return walker->GetHex() == trigger_hex && !walker->IsMoving(); }));
    }
}

// An order travels an uplink, and a correction sent meanwhile takes the critter off the way the order was made for
TEST_CASE("ServerDropsOrdersGivenBeforeACorrection")
{
    constexpr mpos from {50, 60};
    constexpr uint32_t seen_none {0};
    auto send_plan {[](CritterBlockingRig& rig, ptr<MoveReconciliationConnection> connection, ptr<const Critter> cr, uint16_t speed, mpos start_hex, hdir dir, size_t steps, optional<uint32_t> seen, optional<mpos> ordered_hex = std::nullopt) { SendCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), cr->GetId(), speed, start_hex, vector<mdir>(steps, mdir {dir}), nanotime::now().milliseconds(), 1, 0.0f, ordered_hex, seen); }};

    SECTION("PlanMadeForAnotherPlaceIsNotPlayed")
    {
        CritterBlockingRig rig {true, true};
        ignore_unused(rig.AddCritter(rig.Ahead(from, 3)));
        auto walker {rig.AddCritter(from, true)};
        auto [player, connection] {rig.AddPlayer(walker, "LatePlanPlayer")};
        ignore_unused(player);
        mpos held_hex {rig.Ahead(from, 2)};
        send_plan(rig, connection, walker, 600, from, hdir::West, 8, seen_none);
        REQUIRE(rig.Wait([&] { return walker->GetHex() == held_hex && !walker->IsMoving(); }));
        connection->Dispatch();
        REQUIRE(connection->GetSeenMoveCorrection() == 1);

        // The client still believed it walked further back when it sent this one
        connection->ClearReceivedMovement();
        send_plan(rig, connection, walker, 600, rig.Ahead(from, 1), hdir::NorthEast, 3, seen_none);
        rig.Run(std::chrono::milliseconds {400});
        connection->Dispatch();
        CHECK(walker->GetHex() == held_hex);
        CHECK(rig.GetWalk(walker) == vector<mpos> {rig.Ahead(from, 1), held_hex});
        CHECK(connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) == 0);
        CHECK(connection->CountReceivedMovement(NetMessage::CritterMove, walker->GetId()) == 0);

        // Neither is a critter that stands moved to the point of a late stop, and there is nothing to tell its player
        SendStopCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), rig.Ahead(from, 1), ipos16 {}, mdir {}, seen_none);
        rig.Run(std::chrono::milliseconds {200});
        connection->Dispatch();
        CHECK(walker->GetHex() == held_hex);
        CHECK(connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) == 0);

        // The next order is given from where the correction put the critter
        mpos aside_hex {held_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(aside_hex, hdir::NorthEast, rig.GetMap()->GetSize()));
        send_plan(rig, connection, walker, 600, held_hex, hdir::NorthEast, 1, std::nullopt);
        CHECK(rig.Wait([&] { return walker->GetHex() == aside_hex && !walker->IsMoving(); }));
    }

    SECTION("LateStopEndsThePlanWhereTheServerHasIt")
    {
        CritterBlockingRig rig {true, true};
        auto walker {rig.AddCritter(from, true)};
        auto [player, connection] {rig.AddPlayer(walker, "LateStopPlayer")};
        ignore_unused(player);
        rig.AddTrigger(rig.Ahead(from, 6));

        // The way is cut before the trigger nobody ordered, so the player is corrected while its critter walks
        send_plan(rig, connection, walker, 150, from, hdir::West, 6, seen_none, rig.Ahead(from, 7));
        REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 2); }));
        connection->Dispatch();
        REQUIRE(connection->GetSeenMoveCorrection() == 1);
        REQUIRE(walker->IsMoving());

        connection->ClearReceivedMovement();
        SendStopCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), from, ipos16 {}, mdir {}, seen_none);
        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        connection->Dispatch();
        CHECK(GeometryHelper::GetDistance(from, walker->GetHex()) >= 2);
        CHECK(GeometryHelper::GetDistance(from, walker->GetHex()) < 5);
        CHECK(connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) == 1);
        CHECK(connection->GetSeenMoveCorrection() == 2);
    }

    SECTION("CritterThePlayerOnlyDrivesCountsToo")
    {
        CritterBlockingRig rig {true, true};
        ignore_unused(rig.AddCritter(rig.Ahead(from, 3)));
        auto vehicle {rig.AddCritter(from)};
        auto driver {rig.AddCritter(mpos {50, 70}, true)};
        auto [player, connection] {rig.AddPlayer(driver, "DrivingPlayer")};
        ignore_unused(player);

        int32_t subscription {};
        Entity::EventCallbackData authority {};
        authority.SubscriptionPtr = reinterpret_cast<uintptr_t>(&subscription);
        authority.Callback = [](FuncCallData& call) {
            ptr<void> allowed_data {call.ArgsData[2]};
            *cast_from_void<bool*>(allowed_data.get()) = true;
            return Entity::EventResult::ContinueChain;
        };
        rig.GetServer()->OnPlayerMovementAuthority.Subscribe(std::move(authority));
        auto unsubscribe {scope_exit([&]() noexcept { safe_call([&] { rig.GetServer()->OnPlayerMovementAuthority.Unsubscribe(reinterpret_cast<uintptr_t>(&subscription)); }); })};

        mpos held_hex {rig.Ahead(from, 2)};
        send_plan(rig, connection, vehicle, 600, from, hdir::West, 8, seen_none);
        REQUIRE(rig.Wait([&] { return vehicle->GetHex() == held_hex && !vehicle->IsMoving(); }));
        connection->Dispatch();
        REQUIRE(connection->GetSeenMoveCorrection() == 1);

        send_plan(rig, connection, vehicle, 600, rig.Ahead(from, 1), hdir::NorthEast, 3, seen_none);
        rig.Run(std::chrono::milliseconds {400});
        CHECK(vehicle->GetHex() == held_hex);

        // A correction of one critter does not make the orders to another late
        mpos driver_hex {driver->GetHex()};
        send_plan(rig, connection, driver, 600, driver_hex, hdir::West, 2, seen_none);
        CHECK(rig.Wait([&] { return driver->GetHex() == rig.Ahead(driver_hex, 2); }));
    }

    SECTION("NewConnectionCountsAnew")
    {
        CritterBlockingRig rig {true, true};
        ignore_unused(rig.AddCritter(rig.Ahead(from, 1)));
        auto walker {rig.AddCritter(from, true)};
        auto [player, connection] {rig.AddPlayer(walker, "ReconnectedPlayer")};
        send_plan(rig, connection, walker, 600, from, hdir::West, 2, seen_none);
        REQUIRE(rig.Wait([&] {
            connection->Dispatch();
            return connection->GetSeenMoveCorrection() == 1;
        }));
        CHECK_FALSE(player->RegisterMoveOrder(walker->GetId(), seen_none));
        CHECK(player->RegisterMoveOrder(walker->GetId(), 1));

        auto next_connection {safe_alloc::make_shared<MoveReconciliationConnection>(rig.GetServer()->Settings)};
        auto candidate {rig.GetServer()->CreateNotLoggedInPlayer(next_connection).hold_ref()};
        small_vector<ptr<ServerEntity>, 2> swapped {player, candidate};
        rig.GetServer()->RequireCurrentSyncContext()->SyncEntities(swapped);
        player->SwapConnection(candidate);
        CHECK(player->RegisterMoveOrder(walker->GetId(), seen_none));
        player->SwapConnection(candidate);
        rig.Cover();
    }

    SECTION("CrittersThatShareHexesKeepTheirLateOrders")
    {
        CritterBlockingRig rig {false, false};
        auto walker {rig.AddCritter(from, true)};
        auto [player, connection] {rig.AddPlayer(walker, "SharingPlayer")};
        ignore_unused(player);

        // A plan without a speed is refused with a correction
        send_plan(rig, connection, walker, 0, from, hdir::West, 2, seen_none);
        REQUIRE(rig.Wait([&] {
            connection->Dispatch();
            return connection->GetSeenMoveCorrection() == 1;
        }));

        send_plan(rig, connection, walker, 600, from, hdir::West, 2, seen_none);
        CHECK(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 2); }));
    }
}

// A held direction runs only as far as its lease, which ends a little short of the plan; the arrival the player reports
// while a critter still crosses the last hex must not leave the plan waiting there for good
TEST_CASE("ServerLeasedPlanEndsAfterTheHexItWaitedFor")
{
    CritterBlockingRig rig {false, true, 3000};
    constexpr mpos from {50, 60};
    auto standing {rig.AddCritter(rig.Ahead(from, 4))};
    auto walker {rig.AddCritter(from, true)};
    auto [player, connection] {rig.AddPlayer(walker, "LeasedPlayer")};
    PlantConnectionRoundTrip(player, rig.GetServer(), std::chrono::milliseconds {900});
    SendCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), uint16_t {300}, from, vector<mdir>(4, mdir {hdir::West}), nanotime::now().milliseconds(), 1, 400.0f);

    REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 3); }));
    auto moving {walker->GetMoving()};
    REQUIRE(static_cast<bool>(moving));
    REQUIRE(moving->GetLeaseTime() < moving->GetWholeTime());
    SendCritterMoveFinished(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), rig.Ahead(from, 4), rig.Ahead(from, 4), ipos16 {}, mdir {});
    rig.Run(std::chrono::milliseconds {200});
    REQUIRE(walker->IsMoving());
    REQUIRE(walker->GetHex() == rig.Ahead(from, 3));

    standing->SetPathfindingObstacle(false);
    REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
    CHECK(walker->GetHex() == rig.Ahead(from, 4));
}

TEST_CASE("ServerPlayerPlanEndsAtTheCritterInItsWay")
{
    CritterBlockingRig rig {false, true};
    constexpr mpos from {50, 60};
    auto standing {rig.AddCritter(rig.Ahead(from, 3))};
    auto walker {rig.AddCritter(from, true)};
    auto [player, connection] {rig.AddPlayer(walker, "BlockedPlayer")};
    auto send_plan {[&](size_t steps, uint16_t speed, int64_t late_ms, uint32_t plan_seq) { SendCritterMove(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), speed, walker->GetHex(), vector<mdir>(steps, mdir {hdir::West}), nanotime::now().milliseconds() - late_ms, plan_seq); }};

    SECTION("PlanIsNotTurnedForThePlayerAndTheOwnerIsCorrected")
    {
        connection->ClearReceivedMovement();
        send_plan(8, 600, 0, 1);

        REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 2) && !walker->IsMoving(); }));
        CHECK(walker->GetHexOffset() == ipos16 {});
        CHECK(walker->GetMovementBlocker() == standing->GetId());
        CHECK(rig.GetWalk(walker) == vector<mpos> {rig.Ahead(from, 1), rig.Ahead(from, 2)});
        CHECK(rig.Wait([&] {
            connection->Dispatch();
            return connection->CountReceivedMovement(NetMessage::CritterPos, walker->GetId()) != 0;
        }));
    }

    SECTION("StandingPlayerTellsWhoHoldsItUp")
    {
        auto report {[&](ptr<const Critter> blocker) { SendCritterInWay(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), blocker->GetId()); }};

        // Not beside it yet
        report(standing);
        rig.Run(std::chrono::milliseconds {200});
        CHECK(walker->GetMovementBlocker() == ident_t {});

        rig.GetServer()->MapMngr.TransferToMap(standing, rig.GetMap(), rig.Ahead(from, 1), mdir {}, std::nullopt);
        rig.Cover();
        report(standing);
        REQUIRE(rig.Wait([&] { return walker->GetMovementBlocker() == standing->GetId(); }));
        CHECK(rig.GetHoldUps() == vector<pair<ident_t, ident_t>> {{walker->GetId(), standing->GetId()}});

        // One who may be walked through holds nobody up
        send_plan(1, 600, 0, 1);
        rig.Move(standing, rig.Ahead(from, 2));
        rig.Run(std::chrono::milliseconds {400});
        standing->SetPathfindingObstacle(false);
        size_t hold_ups {rig.GetHoldUps().size()};
        report(standing);
        rig.Run(std::chrono::milliseconds {200});
        CHECK(rig.GetHoldUps().size() == hold_ups);
    }

    SECTION("CritterThatLeavesWithinTheGraceIsWaitedFor")
    {
        // The one ahead has just begun a step, so the hex is free some moments after the plan comes to it
        send_plan(8, 300, 0, 1);
        REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 2); }));
        rig.Move(standing, rig.Ahead(from, 20), 600);

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == rig.Ahead(from, 8));
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("LatePlanDoesNotJumpOverTheCritter")
    {
        SendPing(connection, rig.GetServer(), nanotime::now().milliseconds());
        send_plan(8, 100, 3000, 1);

        REQUIRE(rig.Wait([&] { return walker->GetHex() == rig.Ahead(from, 2) && !walker->IsMoving(); }));
        CHECK(rig.GetSharedSteps() == 0);
    }

    SECTION("ArrivalReportedBeyondTheCritterIsNotTaken")
    {
        PlantConnectionRoundTrip(player, rig.GetServer(), std::chrono::milliseconds {900});
        send_plan(4, 600, 0, 1);
        REQUIRE(rig.Wait([&] { return walker->IsMoving(); }));
        SendCritterMoveFinished(connection, rig.GetServer(), rig.GetMap()->GetId(), walker->GetId(), rig.Ahead(from, 4), rig.Ahead(from, 4), ipos16 {}, mdir {});

        REQUIRE(rig.Wait([&] { return !walker->IsMoving(); }));
        CHECK(walker->GetHex() == rig.Ahead(from, 2));
        CHECK(rig.GetSharedSteps() == 0);
    }
}

FO_END_NAMESPACE
