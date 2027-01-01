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
ptr<MovingContext> Server_Critter_MoveToHex(ptr<Critter> self, mpos hex, int32_t cut, ipos16 endHexOffset, int32_t maxPathLength, int32_t speed, readonly_vector<mpos> excludedHexes, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallback);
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
        ipos16 StartHexOffset {};
        ipos16 EndHexOffset {};
        uint64_t MovingRevision {};
        float32_t LeaseDistance {};
        float32_t ProgressDistance {};
        mpos Hex {}; // The place a CritterPos names
        ipos16 HexOffset {};
        bool OwnOrder {};
        uint32_t OrderSeq {};
        uint32_t RefusalSeq {};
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
            NetworkServerConnection(settings, {.Host = "Test"}),
            _clientChannel {vector<crypto::key_bytes> {ParseSecureChannelKey(BakerTests::TEST_CHANNEL_PUBLIC_KEY, "Test")}}
        {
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

                return DecodeTransportPacket(message, const_span<uint8_t> {received.Data}.subspan(MESSAGE_HEADER_SIZE), nanotime {}, 0).SenderMs;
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

        void ClearReceivedMovement()
        {
            scoped_lock locker {_clientChannelLocker};

            _receivedMovement.clear();
            _moveStates.clear();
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

        // What the server has told this player of a critter's movement: plans, places and changes of speed, oldest first
        [[nodiscard]] auto GetReceivedMoveStates(ident_t cr_id) -> vector<TransportPacketSnapshot>
        {
            scoped_lock locker {_clientChannelLocker};
            vector<TransportPacketSnapshot> states {};
            std::ranges::copy_if(_moveStates, std::back_inserter(states), [cr_id](const TransportPacketSnapshot& state) { return state.CrId == cr_id; });

            return states;
        }

        [[nodiscard]] auto GetLastMoveOrder() -> uint32_t
        {
            scoped_lock locker {_clientChannelLocker};

            return _moveOrderSeq;
        }

        void SetKnownRefusals(uint32_t known_refusals)
        {
            scoped_lock locker {_clientChannelLocker};

            _knownRefusals = known_refusals;
        }

        // Numbers an order and names the refusals received so far, as the client does
        [[nodiscard]] auto TakeMoveOrder(uint32_t order_seq) -> pair<uint32_t, uint32_t>
        {
            scoped_lock locker {_clientChannelLocker};

            _moveOrderSeq = order_seq != 0 ? order_seq : _moveOrderSeq + 1;

            return {_moveOrderSeq, _knownRefusals};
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
        static constexpr size_t MESSAGE_HEADER_SIZE {sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage)};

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

            constexpr size_t header_size {MESSAGE_HEADER_SIZE};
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

                if (message == NetMessage::CritterMove || message == NetMessage::CritterPos || message == NetMessage::CritterDir || message == NetMessage::CritterTeleport || message == NetMessage::CritterAttachments || message == NetMessage::AddCritter) {
                    FO_VERIFY_AND_THROW(message_size >= header_size + sizeof(ident_t), "Truncated outgoing movement message", message_size);

                    ident_t cr_id {};
                    memory::copy(&cr_id, data.data() + offset + header_size, sizeof(cr_id));
                    _receivedCritterMessages.emplace_back(message, cr_id);
                }

                if (message == NetMessage::Ping || message == NetMessage::CritterMove || message == NetMessage::CritterMoveLease) {
                    const_span<uint8_t> payload {data.subspan(offset + header_size, message_size - header_size)};
                    _transportPackets.emplace_back(DecodeTransportPacket(message, payload, nanotime::now(), message_size));
                }

                if (message == NetMessage::CritterMove || message == NetMessage::CritterPos || message == NetMessage::CritterMoveSpeed) {
                    const_span<uint8_t> payload {data.subspan(offset + header_size, message_size - header_size)};
                    TransportPacketSnapshot state {DecodeTransportPacket(message, payload, nanotime::now(), message_size)};
                    _knownRefusals = state.RefusalSeq != 0 ? state.RefusalSeq : _knownRefusals;
                    _moveStates.emplace_back(std::move(state));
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

        // Payloads of Player's senders of pings and movement in their wire order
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
                ReadTransportField(payload, pos, snapshot.ProgressDistance);
                ReadTransportField(payload, pos, snapshot.SenderMs);
                break;
            case NetMessage::CritterPos: {
                mdir dir {};
                ReadTransportField(payload, pos, snapshot.CrId);
                ReadTransportField(payload, pos, snapshot.Hex);
                ReadTransportField(payload, pos, snapshot.HexOffset);
                ReadTransportField(payload, pos, dir);
                ReadTransportField(payload, pos, snapshot.OrderSeq);
                ReadTransportField(payload, pos, snapshot.RefusalSeq);
            } break;
            case NetMessage::CritterMoveSpeed:
                ReadTransportField(payload, pos, snapshot.CrId);
                ReadTransportField(payload, pos, snapshot.Speed);
                ReadTransportField(payload, pos, snapshot.OrderSeq);
                break;
            case NetMessage::CritterMove: {
                ReadTransportField(payload, pos, snapshot.CrId);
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

                ReadTransportField(payload, pos, snapshot.StartHexOffset);
                ReadTransportField(payload, pos, snapshot.EndHexOffset);
                ReadTransportField(payload, pos, snapshot.MovingRevision);
                ReadTransportField(payload, pos, snapshot.LeaseDistance);
                ReadTransportField(payload, pos, snapshot.OwnOrder);
                ReadTransportField(payload, pos, snapshot.OrderSeq);
                ReadTransportField(payload, pos, snapshot.RefusalSeq);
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
        vector<pair<NetMessage, ident_t>> _receivedCritterMessages {};
        vector<CritterAttachmentSnapshot> _receivedAttachmentSnapshots {};
        vector<TransportPacketSnapshot> _transportPackets {};
        vector<TransportPacketSnapshot> _moveStates {};
        uint32_t _moveOrderSeq {};
        uint32_t _knownRefusals {};
        bool _dispatchHeld {};
    };

    auto MakeSettings() -> GlobalSettings
    {
        GlobalSettings settings {false};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedServerSettings(settings);
        BakerTests::OverrideSetting(settings.DataBase.Storage, string {"Memory"});
        BakerTests::OverrideSetting(settings.Server.WriteHealthFile, false);
        BakerTests::OverrideSetting(settings.Common.Packaged, false);
        // The orders are stamped with real time, and the cap on a long frame would leave the clock of the server behind it
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 0);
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

    void SendStopCritterMove(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, mpos client_hex, ipos16 client_hex_offset, mdir client_dir, timespan age = {})
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        auto [order_seq, known_refusals] {connection->TakeMoveOrder(0)};

        packet.StartMsg(NetMessage::SendStopCritterMove);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(client_hex);
        packet.Write(client_hex_offset);
        packet.Write(client_dir);
        packet.Write(order_seq);
        packet.Write(known_refusals);
        packet.Write((nanotime::now() - age).milliseconds());
        packet.EndMsg();

        connection->Receive(packet.GetData());
    }

    // Without control steps of its own the plan leads straight to its end
    void SendCritterMove(ptr<MoveReconciliationConnection> connection, ptr<ServerEngine> server, ident_t map_id, ident_t cr_id, uint16_t speed, mpos start_hex, const vector<mdir>& steps, int64_t sender_ms, uint32_t plan_seq = 0, float32_t lease_time = 0.0f, const vector<uint16_t>& control_steps = {}, ipos16 end_hex_offset = {})
    {
        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        auto [order_seq, known_refusals] {connection->TakeMoveOrder(plan_seq)};

        packet.StartMsg(NetMessage::SendCritterMove);
        packet.Write(map_id);
        packet.Write(cr_id);
        packet.Write(speed);
        packet.Write(start_hex);
        packet.Write(numeric_cast<uint16_t>(steps.size()));

        for (mdir step : steps) {
            packet.Write(step.hex());
        }

        if (control_steps.empty()) {
            packet.Write(uint16_t {1});
            packet.Write(numeric_cast<uint16_t>(steps.size()));
        }
        else {
            packet.Write(numeric_cast<uint16_t>(control_steps.size()));

            for (uint16_t control_step : control_steps) {
                packet.Write(control_step);
            }
        }

        packet.Write(end_hex_offset);
        packet.Write(order_seq);
        packet.Write(known_refusals);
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

    // A message the link carried as fast as it usually does, the given time ago: what a late one after it is measured by.
    // The connection counts as silent since then, so the next messages may be as late as that
    void PlantUsualTransit(ptr<Player> player, timespan ago)
    {
        nanotime time {nanotime::now() - ago};

        player->GetConnection()->RegisterMessage(time);
        REQUIRE(player->GetConnection()->RegisterSenderTime(time.milliseconds(), time) == timespan::zero);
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

    // A player who walks and another who watches, each behind a connection that records what the server tells it. The
    // walker's way leads from START_HEX straight to the east
    class WalkRig final
    {
    public:
        static constexpr uint16_t SPEED {300};
        static constexpr mpos START_HEX {120, 100};
        static constexpr float64_t HEX_WIDTH {GameSettings::MAP_HEX_WIDTH};

        explicit WalkRig(const function<void(GlobalSettings&)>& adjust_settings = {}) :
            _settings {MakeSettings()}
        {
            if (adjust_settings) {
                adjust_settings(_settings);
            }

            // The walker sees as far as the test allows it, everyone else sees the whole map
            _server = safe_alloc::make_refcounted<ServerEngine>(&_settings, MakeResources(), std::nullopt, [this](ServerHooks& hooks) {
                hooks.SetCritterVisibility("WalkRig", [this](ptr<const Map>, ptr<const Critter> observer, ptr<const Critter> target) {
                    if (observer == _walker && GeometryHelper::GetDistance(observer->GetHex(), target->GetHex()) > _walkerSight) {
                        return CritterVisibilityMode::None;
                    }

                    return CritterVisibilityMode::Full;
                });
            });
        }
        WalkRig(const WalkRig&) = delete;
        WalkRig(WalkRig&&) noexcept = delete;
        auto operator=(const WalkRig&) = delete;
        auto operator=(WalkRig&&) noexcept = delete;
        ~WalkRig()
        {
            safe_call([this] {
                if (_locked) {
                    _server->Unlock();
                }
            });
            safe_call([this] {
                if (_server->IsStarted()) {
                    _server->Shutdown();
                }
            });
        }

        [[nodiscard]] auto GetServer() -> ptr<ServerEngine> { return _server.as_ptr(); }
        [[nodiscard]] auto GetMap() -> ptr<Map> { return _map.as_ptr(); }
        [[nodiscard]] auto GetWalker() -> ptr<Critter> { return _walker.as_ptr(); }
        [[nodiscard]] auto GetPlayer() -> ptr<Player> { return _player.as_ptr(); }
        [[nodiscard]] auto GetNet() -> ptr<MoveReconciliationConnection> { return _net.as_ptr(); }
        [[nodiscard]] auto GetWatcherNet() -> ptr<MoveReconciliationConnection> { return _watcherNet.as_ptr(); }
        [[nodiscard]] auto GetWalkedSteps() -> int32_t { return GeometryHelper::GetDistance(START_HEX, _walker->GetHex()); }
        [[nodiscard]] auto GetStopsCount() const -> int32_t { return _stopsCount; }

        [[nodiscard]] auto GetWayHex(size_t steps) -> mpos
        {
            mpos hex {START_HEX};

            for (size_t i {0}; i < steps; i++) {
                REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir {hdir::East}, _map->GetSize()));
            }

            return hex;
        }

        // The walker may be put some way down the road its orders begin at the start of
        void Start(size_t walker_steps = 0)
        {
            string startup_error {WaitForStart(GetServer())};
            INFO(startup_error);
            REQUIRE(startup_error.empty());
            REQUIRE(_server->Lock(timespan {std::chrono::seconds {10}}));
            _locked = true;

            auto fn {[this](string_view name) { return _server->Hashes.to_hashed_string(name); }};
            _net = safe_alloc::make_shared<MoveReconciliationConnection>(_server->Settings);
            _watcherNet = safe_alloc::make_shared<MoveReconciliationConnection>(_server->Settings);
            _player = CreateLoggedPlayer(GetServer(), _net, "Walker").hold_ref();
            _watcherPlayer = CreateLoggedPlayer(GetServer(), _watcherNet, "Watcher").hold_ref();
            _loc = _server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")}).hold_ref();
            _map = _loc->GetMapByIndex(0).try_hold_ref();
            REQUIRE(_map);

            _watcher = _server->CreateCritter(fn("TestCritter"), true).hold_ref();
            _walker = _server->CreateCritter(fn("TestCritter"), true).hold_ref();
            _server->MapMngr.TransferToMap(_watcher.as_ptr(), _map, mpos {100, 120}, mdir {}, std::nullopt);
            _server->MapMngr.TransferToMap(_walker.as_ptr(), _map, GetWayHex(walker_steps), mdir {}, std::nullopt);
            _server->SwitchPlayerCritter(GetPlayer(), _walker);
            _server->SwitchPlayerCritter(_watcherPlayer.as_ptr(), _watcher);
            REQUIRE(_watcher->IsSeeCritter(_walker->GetId()));
            PlantUsualTransit(GetPlayer(), std::chrono::seconds {10});

            Entity::EventCallbackData moved {};
            moved.Callback = [this](FuncCallData& call) {
                if (nptr<Entity> {*cast_from_void<Entity**>(call.ArgsData[0])} == _walker) {
                    _enteredHexes.emplace_back(*cast_from_void<mpos*>(call.ArgsData[1]), _walker->GetHex());

                    if (_stepActionHex == _walker->GetHex()) {
                        _stepActionHex.reset();
                        _stepAction();
                    }
                }

                return Entity::EventResult::ContinueChain;
            };
            moved.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            _server->OnCritterMoved.Subscribe(std::move(moved));

            Entity::EventCallbackData stopped {};
            stopped.Callback = [this](FuncCallData&) {
                _stopsCount++;
                return Entity::EventResult::ContinueChain;
            };
            stopped.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            _server->OnCritterStopMoving.Subscribe(std::move(stopped));

            Entity::EventCallbackData policy {};
            policy.Callback = [this](FuncCallData& call) {
                int32_t& speed {*cast_from_void<int32_t*>(call.ArgsData[2])};
                speed = std::min(speed, _speedLimit);

                if (_nextOrderTeleport) {
                    mpos hex {_nextOrderTeleport.value()};
                    _nextOrderTeleport.reset();
                    _server->MapMngr.TransferToMap(GetWalker(), _map, hex, mdir {}, std::nullopt);
                }

                return _movesRefused ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
            };
            policy.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            _server->OnPlayerMoveCritter.Subscribe(std::move(policy));

            Entity::EventCallbackData authority {};
            authority.Callback = [this](FuncCallData& call) {
                bool& allowed {*cast_from_void<bool*>(call.ArgsData[2])};
                allowed = allowed && !_controlTaken;
                return Entity::EventResult::ContinueChain;
            };
            authority.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
            _server->OnPlayerMovementAuthority.Subscribe(std::move(authority));

            _enteredHexes.clear();
            _stopsCount = 0;
            ForgetStates();
        }

        // What the game says to the player's orders: no move at all, a lower speed, that the critter is not theirs to move,
        // or that it is elsewhere by now
        void RefuseMoves(bool refused) { _movesRefused = refused; }
        void LimitSpeed(int32_t speed) { _speedLimit = speed; }
        void TakeControl(bool taken) { _controlTaken = taken; }
        void TeleportOnNextOrder(mpos hex) { _nextOrderTeleport = hex; }

        // What the game does with the critter as soon as it steps on the hex
        void ActAtHex(mpos hex, function<void()> action)
        {
            _stepActionHex = hex;
            _stepAction = std::move(action);
        }

        // The player's client comes back over a new connection and counts its orders anew
        void Reconnect()
        {
            auto next_net {safe_alloc::make_shared<MoveReconciliationConnection>(_server->Settings)};
            auto candidate {_server->CreateNotLoggedInPlayer(next_net).hold_ref()};
            small_vector<ptr<ServerEntity>, 8> entities {GetPlayer(), _watcherPlayer.as_ptr(), GetWalker(), _watcher.as_ptr(), GetMap(), _loc.as_ptr(), candidate};
            _server->RequireCurrentSyncContext()->SyncEntities(entities);
            REQUIRE(_server->LoginPlayerToExistentRecord(candidate, _player->GetId()) == _player);
            _net = std::move(next_net);
            PlantUsualTransit(GetPlayer(), std::chrono::seconds {10});
            ForgetStates();
        }

        // A route under way for the given time that no movement job has walked yet
        auto StartRoute(const vector<mdir>& steps, const vector<uint16_t>& control_steps, timespan overdue, timespan lease = {}, uint16_t speed = SPEED, uint32_t order_seq = 7) -> ptr<MovingContext>
        {
            nanotime start_time {_server->GameTime.GetFrameTime() - overdue};
            auto moving {safe_alloc::make_refcounted<MovingContext>(_map->GetSize(), speed, steps, control_steps, start_time, timespan::zero, START_HEX, ipos16 {}, ipos16 {})};

            if (lease > timespan::zero) {
                (void)moving->SetLeaseTime(lease, start_time);
            }

            _server->StartCritterMoving(GetWalker(), moving, GetPlayer(), order_seq);
            ForgetStates();

            return moving;
        }

        auto StartOverdueRoute(size_t steps, timespan overdue, timespan lease = {}, uint16_t speed = SPEED, uint32_t order_seq = 7) -> ptr<MovingContext> { return StartRoute(vector<mdir>(steps, mdir {hdir::East}), {numeric_cast<uint16_t>(steps)}, overdue, lease, speed, order_seq); }

        void Move(mpos start_hex, size_t steps, float64_t lease_steps = 0.0, timespan age = {}) { SendCritterMove(GetNet(), GetServer(), _map->GetId(), _walker->GetId(), SPEED, start_hex, vector<mdir>(steps, mdir {hdir::East}), (nanotime::now() - age).milliseconds(), 0, numeric_cast<float32_t>(GetWalkTime(lease_steps).to_ms<float64_t>())); }

        // Any way, any split of it and any end, as a client that is not ours may order it
        void Order(mpos start_hex, const vector<mdir>& steps, const vector<uint16_t>& control_steps = {}, ipos16 end_hex_offset = {}, timespan age = {}) { SendCritterMove(GetNet(), GetServer(), _map->GetId(), _walker->GetId(), SPEED, start_hex, steps, (nanotime::now() - age).milliseconds(), 0, 0.0f, control_steps, end_hex_offset); }

        void Renew(float64_t lease_steps, uint32_t order_seq) { SendCritterMoveLease(GetNet(), GetServer(), _map->GetId(), _walker->GetId(), order_seq, numeric_cast<float32_t>(GetWalkTime(lease_steps).to_ms<float64_t>()), SPEED); }
        void Stop(mpos hex, ipos16 hex_offset = {}, timespan age = {}) { SendStopCritterMove(GetNet(), GetServer(), _map->GetId(), _walker->GetId(), hex, hex_offset, mdir {}, age); }
        void Arrive(mpos end_hex, mdir dir = {}) { SendCritterMoveFinished(GetNet(), GetServer(), _map->GetId(), _walker->GetId(), end_hex, end_hex, ipos16 {}, dir); }

        [[nodiscard]] static auto GetWalkTime(float64_t steps) -> timespan { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<float64_t> {steps * HEX_WIDTH / SPEED}); }

        auto WaitUntil(const function<bool()>& condition, std::chrono::milliseconds timeout = std::chrono::milliseconds {3000}) -> bool
        {
            return WaitForUnlockedServerCondition(
                GetServer(), _locked,
                [this, &condition] {
                    small_vector<ptr<ServerEntity>, 6> entities {GetPlayer(), _watcherPlayer.as_ptr(), GetWalker(), _watcher.as_ptr(), GetMap(), _loc.as_ptr()};
                    _server->RequireCurrentSyncContext()->SyncEntities(entities);
                    return condition();
                },
                timeout);
        }

        // Every order sent so far has been carried out or refused
        auto WaitForOrders() -> bool
        {
            return WaitUntil([this] { return _player->GetLastMoveOrder() == _net->GetLastMoveOrder(); });
        }

        // What the server has told the walker and the watcher of the walker's movement since the last call
        auto TakeStates(ptr<MoveReconciliationConnection> net) -> vector<TransportPacketSnapshot>
        {
            net->Dispatch();
            vector<TransportPacketSnapshot> states {net->GetReceivedMoveStates(_walker->GetId())};
            net->ClearReceivedMovement();
            return states;
        }

        void ForgetStates()
        {
            (void)TakeStates(GetNet());
            (void)TakeStates(GetWatcherNet());
        }

        // No more hexes entered since then than the time for them and the allowance make up for
        void CheckWalkedNoFasterThan(nanotime begin_time)
        {
            float64_t walk_time {numeric_cast<float64_t>(_enteredHexes.size()) * HEX_WIDTH / SPEED};
            float64_t passed_time {(nanotime::now() - begin_time).to_sec<float64_t>()};
            CHECK(walk_time <= passed_time * 1.25 + 2.5);
        }

        // The walker's claims since the start have taken no more than that out of its allowance
        auto IsAllowanceLeft(timespan claimed_time) -> bool
        {
            timespan limit {std::chrono::milliseconds {_server->Settings->ServerMovement.BridgeCatchUpMaxMs}};
            return _walker->TakeMoveCatchUp(limit - claimed_time, limit, _server->GameTime.GetFrameTime());
        }

        // Closes the way at the given step and for the given number of hexes to both sides of it
        void BuildWallAcrossWay(size_t steps, int32_t side_hexes)
        {
            _map->SetHexManualBlock(GetWayHex(steps), true, false);

            for (pair<hdir, hdir> side : {pair {hdir::NorthEast, hdir::NorthWest}, pair {hdir::SouthEast, hdir::SouthWest}}) {
                mpos hex {GetWayHex(steps)};

                for (int32_t i {0}; i < side_hexes; i++) {
                    REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir {i % 2 == 0 ? side.first : side.second}, _map->GetSize()));
                    _map->SetHexManualBlock(hex, true, false);
                }
            }
        }

        // Something else than its own steps has brought the walker to where it is
        void ForgetSteps() { _enteredHexes.clear(); }

        void LimitWalkerSight(int32_t distance)
        {
            _walkerSight = distance;
            _server->MapMngr.ProcessVisibleCritters(GetWalker());
        }

        void CheckEveryStep()
        {
            for (size_t i {0}; i < _enteredHexes.size(); i++) {
                CHECK(GeometryHelper::GetDistance(_enteredHexes[i].first, _enteredHexes[i].second) == 1);
                CHECK((i == 0 || _enteredHexes[i].first == _enteredHexes[i - 1].second));
            }

            CHECK((_enteredHexes.empty() || _enteredHexes.back().second == _walker->GetHex()));
        }

        [[nodiscard]] auto GetEnteredHexes() const -> const vector<pair<mpos, mpos>>& { return _enteredHexes; }

    private:
        GlobalSettings _settings;
        refcount_nptr<ServerEngine> _server {};
        bool _locked {};
        shared_ptr<MoveReconciliationConnection> _net {};
        shared_ptr<MoveReconciliationConnection> _watcherNet {};
        refcount_nptr<Player> _player {};
        refcount_nptr<Player> _watcherPlayer {};
        refcount_nptr<Location> _loc {};
        refcount_nptr<Map> _map {};
        refcount_nptr<Critter> _walker {};
        refcount_nptr<Critter> _watcher {};
        vector<pair<mpos, mpos>> _enteredHexes {};
        int32_t _stopsCount {};
        int32_t _walkerSight {100};
        int32_t _speedLimit {std::numeric_limits<int32_t>::max()};
        bool _movesRefused {};
        bool _controlTaken {};
        optional<mpos> _nextOrderTeleport {};
        optional<mpos> _stepActionHex {};
        function<void()> _stepAction {};
    };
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

        // The allowance is min(round trip / 2, FinishCatchUpMaxMs) + UpdatePeriodMs of ServerMovement. This movement
        // is authored to fit inside it, and the guard fails loudly if the hex metric or the defaults change
        int32_t allowed_catch_up_ms {std::min(400, server->Settings->ServerMovement.FinishCatchUpMaxMs) + server->Settings->ServerMovement.UpdatePeriodMs};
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

    SECTION("MoveExclusionsBelongToOneRoute")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto mover {server->CreateCritter(fn("TestCritter"), false)};
        mpos start {24, 20};
        mpos goal {24, 32};
        mpos middle {24, 26};
        server->MapMngr.TransferToMap(mover, map, start, mdir {}, std::nullopt);

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {mover, map, loc};
        ctx->SyncEntities(sync_entities);

        auto request {[&](int32_t cut, readonly_vector<mpos> excluded) {
            return refcount_ptr<MovingContext>::from_adopted_ref(Server_Critter_MoveToHex(mover, goal, cut, {}, 0, 1, excluded, {}).get());
        }};

        auto around {request(0, {middle, middle})};
        REQUIRE_FALSE(around->IsCompleted());
        CHECK(around->GetEndHex() == goal);
        CHECK_FALSE(vec_exists(around->EvaluatePathHexes(start), middle));

        auto near_goal {request(1, {goal})};
        REQUIRE_FALSE(near_goal->IsCompleted());
        CHECK(GeometryHelper::GetDistance(near_goal->GetEndHex(), goal) == 1);

        auto blocked {request(0, {goal})};
        REQUIRE(blocked->IsCompleted());
        CHECK(blocked->GetCompleteReason() == MovingState::Deadlock);
        CHECK_FALSE(mover->IsMoving());
        CHECK(map->IsHexMovable(goal));

        auto direct {request(0, {})};
        REQUIRE_FALSE(direct->IsCompleted());
        CHECK(vec_exists(direct->EvaluatePathHexes(start), middle));

        server->StopCritterMoving(mover);
        server->CrMngr.DestroyCritter(mover);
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

        // A script gets a copy of its movement, so the end of a route shows on the movement that the critter itself had
        auto start_route {[&]() -> refcount_ptr<MovingContext> {
            auto started {request_move(far_hex, 1)};
            CHECK_FALSE(started->IsCompleted());

            auto moving {mover->GetMoving()};
            REQUIRE(moving);
            return moving.as_ptr().hold_ref();
        }};

        CHECK(observer->HasMovementObservers());
        CHECK(mover->HasMovementObservers());

        // The server keeps the critter where it is, so the observer must be told to stop playing the route it last
        // received; left alone, its client walks the critter to the end of that route and leaves it there
        auto refuse_mid_route {[&](mpos hex, int32_t speed, MovingState refusal) {
            auto route {start_route()};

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
        auto route {start_route()};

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
        CHECK_FALSE(observer->HasMovementObservers());
        CHECK_FALSE(mover->HasMovementObservers());

        observer->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(mover);
        server->CrMngr.DestroyCritter(observer);
        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("MoveRequestAnswersForItsOwnPlan")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), false).hold_ref()};
        mpos far_hex {40, 20};
        mpos other_hex {20, 40};
        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {cr, map, loc};
        ctx->SyncEntities(sync_entities);

        auto request_move {[&cr](mpos hex) { return refcount_ptr<MovingContext>::from_adopted_ref(Server_Critter_MoveToHex(cr, hex, 0, 1, {}).get()); }};

        function<void()> reaction {};
        Entity::EventCallbackData start_moving {};
        start_moving.SubscriptionPtr = reinterpret_cast<uintptr_t>(&reaction);
        start_moving.Callback = [&reaction](FuncCallData&) {
            // A reaction that starts the critter again gets no reaction of its own
            if (auto action {std::exchange(reaction, {})}) {
                action();
            }

            return Entity::EventResult::ContinueChain;
        };
        server->OnCritterStartMoving.Subscribe(std::move(start_moving));
        auto unsubscribe {scope_exit([&]() noexcept { server->OnCritterStartMoving.Unsubscribe(reinterpret_cast<uintptr_t>(&reaction)); })};

        auto undisturbed {request_move(far_hex)};
        CHECK_FALSE(undisturbed->IsCompleted());
        CHECK(undisturbed->GetEndHex() == far_hex);
        CHECK(cr->IsMoving());

        reaction = [&] { server->StopCritterMoving(cr); };
        auto stopped {request_move(far_hex)};
        CHECK(stopped->GetCompleteReason() == MovingState::Stopped);
        CHECK_FALSE(cr->IsMoving());

        // The answer tells that the asked route has ended and says nothing about the one that has replaced it
        reaction = [&] { CHECK_FALSE(request_move(other_hex)->IsCompleted()); };
        auto replaced {request_move(far_hex)};
        CHECK(replaced->GetCompleteReason() == MovingState::Stopped);
        CHECK(replaced->GetEndHex() == far_hex);
        REQUIRE(cr->IsMoving());
        CHECK(cr->GetMoving()->GetEndHex() == other_hex);

        // The present plan is a stranger's when the critter has been stopped after another start
        reaction = [&] {
            (void)request_move(other_hex);
            server->StopCritterMoving(cr);
        };
        auto superseded {request_move(far_hex)};
        CHECK(superseded->GetCompleteReason() == MovingState::Stopped);
        CHECK(superseded->GetEndHex() == far_hex);
        CHECK_FALSE(cr->IsMoving());

        reaction = [&] { server->CrMngr.DestroyCritter(cr); };
        auto ended {request_move(far_hex)};
        CHECK(ended->GetCompleteReason() == MovingState::Stopped);
        CHECK(cr->IsDestroyed());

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

    // Echoing the position the player just acknowledged can stop a newer run already playing on the client
    SECTION("RepeatedStopAfterServerStopOnlyCorrectsMismatches")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "RepeatedStop")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        ipos16 server_offset {-3, 0};
        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        server->StartCritterMoving(cr, uint16_t {120}, vector<mdir> {hdir::East, hdir::East}, vector<uint16_t> {2}, ipos16 {}, player);
        REQUIRE(cr->IsMoving());
        cr->SetHexOffset(server_offset);
        server->StopCritterMoving(cr);
        REQUIRE_FALSE(cr->IsMoving());
        REQUIRE_FALSE(static_cast<bool>(cr->GetFinishedPlayerMoving()));
        REQUIRE(cr->GetHexOffset() == server_offset);

        mdir server_dir {cr->GetDir()};
        mdir other_dir {server_dir == mdir {} ? mdir {180} : mdir {}};
        test_connection->Dispatch();

        auto check_stop {[&](mpos hex, ipos16 offset, mdir dir, size_t positions, size_t directions) {
            test_connection->ClearReceivedCritterMessages();
            SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), hex, offset, dir);

            // A ping behind the stop distinguishes a deliberately silent reply from a request still in flight
            size_t before {test_connection->CountReceivedMovement(NetMessage::Ping, ident_t {})};
            NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
            packet.StartMsg(NetMessage::Ping);
            packet.Write(false);
            packet.Write(nanotime::now().milliseconds());
            packet.EndMsg();
            test_connection->Receive(packet.GetData());

            REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&] { return test_connection->CountReceivedMovement(NetMessage::Ping, ident_t {}) > before; }));

            small_vector<ptr<ServerEntity>, 4> sync_entities {player, cr, map, loc};
            server->RequireCurrentSyncContext()->SyncEntities(sync_entities);

            CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterPos, cr->GetId()) == positions);
            CHECK(test_connection->CountReceivedCritterMessage(NetMessage::CritterDir, cr->GetId()) == directions);
            CHECK_FALSE(cr->IsMoving());
            CHECK(cr->GetHex() == server_hex);
            CHECK(cr->GetHexOffset() == server_offset);
            CHECK(cr->GetDir() == server_dir);
        }};

        check_stop(server_hex, server_offset, server_dir, 0, 0);
        check_stop(server_hex, server_offset, other_dir, 0, 1);
        check_stop(server_hex, ipos16 {-2, 0}, server_dir, 1, 0);
        check_stop(mpos {21, 20}, server_offset, server_dir, 1, 0);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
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
            PlantUsualTransit(player, std::chrono::seconds {10});
            cr->SetStandingSince(server->GameTime.GetFrameTime() - std::chrono::seconds {10});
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

    // A plan that starts where the player already stands is walked from there at once, so the way the server missed does
    // not delay the rest of the run; a way longer than the allowance is walked as part of the plan
    SECTION("PlanStartsWhereThePlayerAlreadyStands")
    {
        for (uint16_t speed : {uint16_t {300}, uint16_t {20}}) {
            bool affordable {speed == 300};
            auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
            auto player {CreateLoggedPlayer(server, test_connection, affordable ? "PlanStartCaughtUp" : "PlanStartBridged")};

            auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
            auto map {loc->GetMapByIndex(0)};
            REQUIRE(static_cast<bool>(map));

            auto cr {server->CreateCritter(fn("TestCritter"), true)};
            mpos server_hex {20, 20};
            mpos client_hex {server_hex};

            for (int32_t i {0}; i < 3; i++) {
                REQUIRE(GeometryHelper::MoveHexByDir(client_hex, mdir {hdir::East}, map->GetSize()));
            }

            server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
            server->SwitchPlayerCritter(player, cr);
            REQUIRE(player->GetControlledCritter() == cr.get());

            vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::SouthEast})};
            SendPing(test_connection, server, nanotime::now().milliseconds());
            SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), speed, client_hex, move_steps, nanotime::now().milliseconds());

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

            if (affordable) {
                CHECK(moving->GetStartHex() == client_hex);
                CHECK(moving->GetSteps().size() == move_steps.size());
            }
            else {
                CHECK(moving->GetStartHex() == server_hex);
                CHECK(moving->GetSteps().size() == move_steps.size() + 3);
            }

            server->StopCritterMoving(cr.get());
            server->SwitchPlayerCritter(player, nullptr);
            cr->UnmarkIsForPlayer();
            server->CrMngr.DestroyCritter(cr);
            server->MapMngr.DestroyLocation(loc);
        }
    }

    // The allowance for being brought ahead comes back slower than time passes
    SECTION("MoveCatchUpAllowanceComesBackSlowerThanTimePasses")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};
        nanotime start_time {server->GameTime.GetFrameTime()};
        timespan max_time {std::chrono::milliseconds {2000}};

        CHECK(cr->TakeMoveCatchUp(std::chrono::milliseconds {1500}, max_time, start_time));
        CHECK_FALSE(cr->TakeMoveCatchUp(std::chrono::milliseconds {1000}, max_time, start_time));
        CHECK_FALSE(cr->TakeMoveCatchUp(std::chrono::milliseconds {1000}, max_time, start_time + timespan {std::chrono::milliseconds {1900}}));
        CHECK(cr->TakeMoveCatchUp(std::chrono::milliseconds {1000}, max_time, start_time + timespan {std::chrono::milliseconds {2100}}));

        server->CrMngr.DestroyCritter(cr);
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

    SECTION("CritterDestroyedByItsStartMovingEventEndsTheMoveRequest")
    {
        auto test_connection {safe_alloc::make_shared<MoveReconciliationConnection>(server->Settings)};
        auto player {CreateLoggedPlayer(server, test_connection, "DestroyedOnStart").hold_ref()};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true).hold_ref()};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);

        // A blocked hex shortens the plan, so the request still has an answer to send after the start
        mpos blocker_hex {start_hex};

        for (int32_t i {0}; i < 3; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(blocker_hex, hdir::East, map->GetSize()));
        }

        map->SetHexManualBlock(blocker_hex, true, false);

        std::atomic_int start_events {};
        Entity::EventCallbackData start_moving {};
        start_moving.SubscriptionPtr = reinterpret_cast<uintptr_t>(&start_events);
        start_moving.Callback = [&](FuncCallData&) {
            start_events.fetch_add(1);
            server->SwitchPlayerCritter(player, nullptr);
            cr->UnmarkIsForPlayer();
            server->CrMngr.DestroyCritter(cr);
            return Entity::EventResult::ContinueChain;
        };
        server->OnCritterStartMoving.Subscribe(std::move(start_moving));
        auto unsubscribe {scope_exit([&]() noexcept { server->OnCritterStartMoving.Unsubscribe(reinterpret_cast<uintptr_t>(&start_events)); })};

        vector<mdir> move_steps {vector<mdir>(6, mdir {hdir::East})};
        SendCritterMove(test_connection, server, map->GetId(), cr->GetId(), uint16_t {100}, start_hex, move_steps, nanotime::now().milliseconds());

        REQUIRE(WaitForUnlockedServerCondition(server, server_locked, [&start_events] { return start_events.load() != 0; }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {player, map, loc};
        ctx->SyncEntities(sync_entities);

        CHECK(start_events.load() == 1);
        CHECK(cr->IsDestroyed());
        REQUIRE_FALSE(player->IsDestroyed());
        CHECK_FALSE(player->GetConnection()->IsHardDisconnected());
        CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));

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

// Whatever a player's client says of the way it has walked, the server walks it step by step, and no more of it than the
// player can have walked in the time it had
TEST_CASE("ServerWalksWhatThePlayerCouldHaveWalked")
{
    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};

    SECTION("LatePlanIsWalkedHexByHex")
    {
        walker->SetStandingSince(server->GameTime.GetFrameTime() - std::chrono::seconds {10});
        rig.Move(WalkRig::START_HEX, 100, 0.0, std::chrono::milliseconds {1500});
        REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 13; }));
    }

    SECTION("SpeedChangeKeepsTheWayStillOwed")
    {
        auto moving {rig.StartOverdueRoute(100, std::chrono::seconds {1})};
        server->ChangeCritterMovingSpeed(walker, WalkRig::SPEED / 2);

        // A second at the old speed is two at the new one
        CHECK(moving->GetRuntimeElapsedTime(server->GameTime.GetFrameTime()) >= timespan {std::chrono::milliseconds {1990}});
        CHECK(rig.GetWalkedSteps() == 0);

        REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 9; }));
    }

    SECTION("StopCannotClaimAWayNotWalkedYet")
    {
        rig.StartOverdueRoute(100, {});
        rig.Stop(rig.GetWayHex(100));
        REQUIRE(rig.WaitForOrders());

        // The whole way takes ten seconds, and the player is told where the critter really stands
        CHECK_FALSE(walker->IsMoving());
        CHECK(rig.GetWalkedSteps() < 30);
        vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().Hex == walker->GetHex());
    }

    // The offset leads from the end of the way back to where the critter is, but into a hex it cannot stand in, so the
    // place belongs to the far hex after all
    SECTION("StopCannotNameAFarHexByAnOffsetBackFromIt")
    {
        mpos near_hex {rig.GetWayHex(1)};
        REQUIRE(GeometryHelper::MoveHexByDir(near_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        rig.GetMap()->SetHexManualBlock(near_hex, true, false);

        rig.StartOverdueRoute(100, {});
        mpos far_hex {rig.GetWayHex(100)};
        ipos32 way_back {GeometryHelper::GetHexOffset(far_hex, near_hex)};
        rig.Stop(far_hex, ipos16 {numeric_cast<int16_t>(way_back.x), numeric_cast<int16_t>(way_back.y)});
        REQUIRE(rig.WaitForOrders());

        CHECK_FALSE(walker->IsMoving());
        CHECK(rig.GetWalkedSteps() < 30);
        vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Hex == walker->GetHex());
    }

    // The way leads along one side of a wall and back along the other. The place named lies between the two, nearer in
    // hexes to the lane the critter has not come to yet
    SECTION("StopBetweenTwoLanesStaysOnTheOneWalked")
    {
        vector<mdir> steps(30, mdir {hdir::East});
        steps.insert(steps.end(), 3, mdir {hdir::SouthEast});
        steps.insert(steps.end(), 30, mdir {hdir::West});
        timespan lease {WalkRig::GetWalkTime(10.0)};
        auto route {rig.StartRoute(steps, {30, 33, 63}, lease, lease)};
        REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
        REQUIRE(rig.GetWalkedSteps() == 10);

        mpos between_hex {rig.GetWayHex(10)};
        REQUIRE(GeometryHelper::MoveHexByDir(between_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(between_hex, mdir {hdir::SouthWest}, rig.GetMap()->GetSize()));
        vector<mpos> way_hexes {route->EvaluatePathHexes(WalkRig::START_HEX)};
        REQUIRE(std::ranges::any_of(way_hexes, [between_hex](mpos hex) { return GeometryHelper::GetDistance(hex, between_hex) == 1; }));
        REQUIRE(GeometryHelper::GetDistance(rig.GetWayHex(10), between_hex) == 2);

        rig.Stop(between_hex, ipos16 {0, numeric_cast<int16_t>(-GameSettings::MAP_HEX_LINE_HEIGHT / 2)});
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == between_hex);
        CHECK(rig.GetEnteredHexes().size() <= 10 + 4);
        CHECK(rig.TakeStates(rig.GetNet()).empty());
    }

    SECTION("StopALittleAheadIsTaken")
    {
        rig.StartOverdueRoute(100, {});
        rig.Stop(rig.GetWayHex(4));
        REQUIRE(rig.WaitForOrders());

        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == rig.GetWayHex(4));
        CHECK(rig.TakeStates(rig.GetNet()).empty());
    }

    // The game speeds the critter up while its stop is carried out, and the plan is shorter than its player's place then
    SECTION("StopOutlivesASpeedRaisedOnItsWay")
    {
        rig.StartOverdueRoute(5, {});
        rig.ActAtHex(rig.GetWayHex(1), [&] { server->ChangeCritterMovingSpeed(walker, WalkRig::SPEED * 4); });
        rig.Stop(rig.GetWayHex(4));
        REQUIRE(rig.WaitForOrders());

        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == rig.GetWayHex(4));
    }

    // Such a step ends where it has begun and takes no time at all. The way from there to the stop still does
    SECTION("StopsBesideAPlanWithoutLengthCostTheirWay")
    {
        nanotime begin_time {nanotime::now()};

        for (size_t i {0}; i < 20; i++) {
            mpos aside_hex {walker->GetHex()};

            for (int32_t step {0}; step < 4; step++) {
                REQUIRE(GeometryHelper::MoveHexByDir(aside_hex, mdir {hdir::East}, rig.GetMap()->GetSize()));
            }

            rig.Order(walker->GetHex(), {mdir {hdir::NorthEast}}, {}, ipos16 {-8, 8});
            rig.Stop(aside_hex, ipos16 {8, -4});
            REQUIRE(rig.WaitForOrders());
        }

        rig.CheckWalkedNoFasterThan(begin_time);
        // Claims within the allowance are taken
        CHECK(rig.GetEnteredHexes().size() >= 8);
    }

    // The end of each step is drawn back towards its beginning, yet the next hex is no nearer for that
    SECTION("StepsWithTheirEndDrawnBackTakeTheirTime")
    {
        constexpr size_t steps {12};
        nanotime begin_time {nanotime::now()};

        for (size_t i {0}; i < steps; i++) {
            mpos next_hex {walker->GetHex()};
            REQUIRE(GeometryHelper::MoveHexByDir(next_hex, mdir {hdir::NorthEast}, rig.GetMap()->GetSize()));
            rig.Order(walker->GetHex(), {mdir {hdir::NorthEast}}, {}, ipos16 {-GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2});
            REQUIRE(rig.WaitUntil([&] { return walker->GetHex() == next_hex && !walker->IsMoving(); }));
        }

        CHECK(nanotime::now() - begin_time >= WalkRig::GetWalkTime(numeric_cast<float64_t>(steps) - 1.0));
    }

    // One claim a little ahead of the server is transit, a chain of them is a way to outrun the critter's speed. All the
    // ways to claim draw on one allowance, so neither repeating nor mixing them gains more
    SECTION("ChainedClaimsRunOutOfAllowance")
    {
        enum class Claim
        {
            Arrival,
            Stop,
            StartAhead,
            Lateness,
        };

        vector<Claim> claims {};

        SECTION("Arrivals")
        {
            claims = {Claim::Arrival};
        }
        SECTION("Stops")
        {
            claims = {Claim::Stop};
        }
        SECTION("PlansStartedAhead")
        {
            claims = {Claim::StartAhead};
        }
        SECTION("LatePlans")
        {
            claims = {Claim::Lateness};
        }
        SECTION("AllInTurn")
        {
            claims = {Claim::Arrival, Claim::Stop, Claim::StartAhead};
        }

        // Its player may have left the hex long ago, and may say so
        walker->SetStandingSince(server->GameTime.GetFrameTime() - std::chrono::seconds {10});
        PlantConnectionRoundTrip(rig.GetPlayer(), server, std::chrono::milliseconds {600});
        nanotime begin_time {nanotime::now()};
        size_t claimed_steps {0};

        for (size_t i {0}; i < 24; i++) {
            Claim claim {claims[i % claims.size()]};
            // An arrival is taken only when no more of the way is left than the link accounts for
            size_t plan_steps {claim == Claim::Arrival ? size_t {3} : size_t {4}};
            size_t next_steps {claimed_steps + plan_steps};

            // Each plan begins where the one before it claims to have ended
            if (claim == Claim::StartAhead) {
                rig.Move(rig.GetWayHex(next_steps), plan_steps);
            }
            else {
                rig.Move(rig.GetWayHex(claimed_steps), plan_steps, 0.0, claim == Claim::Lateness ? timespan {std::chrono::seconds {1}} : timespan {});
            }

            if (claim == Claim::Arrival) {
                rig.Arrive(rig.GetWayHex(next_steps));
            }
            else if (claim == Claim::Stop) {
                rig.Stop(rig.GetWayHex(next_steps));
            }
            else if (claim == Claim::Lateness) {
                // No order can be later than the one before it is old
                (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {50});
                CHECK((i != 0 || rig.GetWalkedSteps() == 4));
            }

            claimed_steps = next_steps;
        }

        REQUIRE(rig.WaitForOrders());
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {300});

        float64_t walk_time {rig.GetWalkedSteps() * WalkRig::HEX_WIDTH / WalkRig::SPEED};
        float64_t passed_time {(nanotime::now() - begin_time).to_sec<float64_t>()};
        // The first late plan was given before the count began
        float64_t first_age {claims.front() == Claim::Lateness ? 1.0 : 0.0};
        CHECK(walk_time <= passed_time * 1.25 + 2.5 + first_age);
        // Claims within the allowance are taken
        CHECK(rig.GetWalkedSteps() >= 12);
    }

    // The critter has only just come here, so its player cannot have left five seconds ago
    SECTION("LatenessCannotReachBeforeTheCritterStoodThere")
    {
        rig.Move(WalkRig::START_HEX, 100, 0.0, std::chrono::seconds {5});
        REQUIRE(rig.WaitUntil([&] { return walker->IsMoving(); }));

        CHECK(walker->GetMoving()->GetRuntimeElapsedTime(server->GameTime.GetFrameTime()) < timespan {std::chrono::milliseconds {2500}});
    }

    // It has stood here for long, but the game has held it, so its player cannot have left while it was held
    SECTION("LatenessCannotReachBeforeTheGameLetTheCritterGo")
    {
        walker->SetStandingSince(server->GameTime.GetFrameTime() - std::chrono::seconds {10});
        server->StopCritterMoving(walker);
        rig.Move(WalkRig::START_HEX, 100, 0.0, std::chrono::seconds {5});
        REQUIRE(rig.WaitUntil([&] { return walker->IsMoving(); }));

        CHECK(walker->GetMoving()->GetRuntimeElapsedTime(server->GameTime.GetFrameTime()) < timespan {std::chrono::milliseconds {2500}});
    }

    // The clock of a slowed plan tells of a longer walk than there has been, and an order dated back into it would gain
    // the difference
    SECTION("LatenessCannotReachBehindAChangeOfSpeed")
    {
        rig.StartOverdueRoute(100, std::chrono::seconds {1});
        REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 9; }));

        nanotime change_time {server->GameTime.GetFrameTime()};
        server->ChangeCritterMovingSpeed(walker, WalkRig::SPEED / 2);
        uint64_t route_revision {walker->GetMovingRevision()};
        rig.Move(rig.GetWayHex(5), 60, 0.0, std::chrono::seconds {1});
        REQUIRE(rig.WaitUntil([&] { return walker->IsMoving() && walker->GetMovingRevision() != route_revision; }));

        nanotime now {server->GameTime.GetFrameTime()};
        CHECK(walker->GetMoving()->GetRuntimeElapsedTime(now) <= now - change_time);
    }

    // The steps the critter has already walked along a way a late plan orders anew are part of the time the plan is late by
    SECTION("LatePlanOfTheSameWayIsNotAdvancedTwice")
    {
        nanotime route_start_time {server->GameTime.GetFrameTime() - std::chrono::milliseconds {800}};
        rig.StartOverdueRoute(100, std::chrono::milliseconds {800});
        REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 5; }));

        // The player ordered the same way anew three hexes in, and the order was held back on the link since then
        timespan late_time {server->GameTime.GetFrameTime() - route_start_time - WalkRig::GetWalkTime(3.0)};
        uint64_t route_revision {walker->GetMovingRevision()};
        rig.Move(rig.GetWayHex(3), 80, 0.0, late_time);
        REQUIRE(rig.WaitUntil([&] { return walker->IsMoving() && walker->GetMovingRevision() != route_revision; }));

        nanotime now {server->GameTime.GetFrameTime()};
        auto moving {walker->GetMoving()};
        float64_t due_steps {(now - route_start_time).to_sec<float64_t>() * WalkRig::SPEED / WalkRig::HEX_WIDTH};
        float64_t plan_steps {GeometryHelper::GetDistance(WalkRig::START_HEX, moving->GetStartHex()) + moving->GetRuntimeElapsedTime(now).to_sec<float64_t>() * WalkRig::SPEED / WalkRig::HEX_WIDTH};
        CHECK(std::abs(plan_steps - due_steps) <= 1.0);
    }

    // The critter has waited at its lease since before the order, so the order finds it where it was then
    SECTION("LatePlanIsJoinedWhereTheCritterHasWaited")
    {
        timespan lease {WalkRig::GetWalkTime(5.0)};
        auto route {rig.StartOverdueRoute(40, lease + timespan {std::chrono::seconds {2}}, lease)};
        REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
        rig.Move(rig.GetWayHex(3), 20, 0.0, std::chrono::seconds {1});
        REQUIRE(rig.WaitForOrders());

        REQUIRE(walker->IsMoving());
        CHECK(walker->GetMoving()->GetStartHex() == rig.GetWayHex(5));
        CHECK(walker->GetMoving()->GetSteps().size() == 18);
    }

    // The line of a way between two directions cuts the corners of hexes its steps pass by. The player was drawn in such a
    // hex when it turned off, and what the critter has walked since then is not its claim
    SECTION("AHexTheLineOfTheWayCutsIsAsNearAsTheLine")
    {
        constexpr uint16_t speed {70};
        constexpr timespan overdue {std::chrono::seconds {6}};
        vector<mdir> steps {};

        for (size_t i {0}; i < 40; i++) {
            steps.emplace_back(i % 2 == 0 ? hdir::East : hdir::NorthEast);
        }

        auto route {rig.StartRoute(steps, {numeric_cast<uint16_t>(steps.size())}, overdue, {}, speed)};
        nanotime route_start_time {server->GameTime.GetFrameTime() - overdue};
        REQUIRE(rig.WaitUntil([&] { return walker->GetHex() != WalkRig::START_HEX && walker->GetHex() == route->EvaluateProgressAt(overdue).Hex; }));

        // The last corner cut at least two and a half seconds ago, and the moment the line leaves it
        vector<mpos> way_hexes {route->EvaluatePathHexes(WalkRig::START_HEX)};
        optional<mpos> corner_hex {};
        timespan corner_time {};

        for (timespan time {}; time < overdue - timespan {std::chrono::milliseconds {2500}}; time += std::chrono::milliseconds {5}) {
            MovingProgress progress {route->EvaluateProgressAt(time)};
            REQUIRE(GeometryHelper::NormalizeHexOffset(progress.Hex, progress.HexOffset, rig.GetMap()->GetSize()));

            if (std::ranges::find(way_hexes, progress.Hex) == way_hexes.end()) {
                corner_hex = progress.Hex;
                corner_time = time;
            }
        }

        REQUIRE(corner_hex.has_value());

        // An uneven link lets the server think of a moment a little later
        timespan age {nanotime::now() - (route_start_time + corner_time + timespan {std::chrono::milliseconds {200}})};
        vector<mdir> new_steps(30, mdir {hdir::NorthWest});
        SendCritterMove(rig.GetNet(), server, rig.GetMap()->GetId(), walker->GetId(), speed, corner_hex.value(), new_steps, (nanotime::now() - age).milliseconds());
        REQUIRE(rig.WaitForOrders());

        REQUIRE(walker->IsMoving());
        CHECK(walker->GetMoving()->GetStartHex() == corner_hex.value());
        CHECK(walker->GetMoving()->GetSteps().size() == new_steps.size());
        CHECK(rig.TakeStates(rig.GetNet()).empty());
        CHECK(rig.IsAllowanceLeft(std::chrono::milliseconds {400}));
    }

    // A wall has come up across the way since, and the order begins behind it. The route leads there in a few steps, but the
    // critter has to walk round the wall
    SECTION("AWallAcrossTheWayIsWalkedRoundInItsTime")
    {
        bool beside_way {GENERATE(false, true)};
        CAPTURE(beside_way);
        timespan lease {WalkRig::GetWalkTime(5.0)};
        auto route {rig.StartOverdueRoute(40, lease, lease)};
        REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
        rig.BuildWallAcrossWay(7, 30);
        rig.ForgetSteps();

        mpos start_hex {rig.GetWayHex(9)};

        if (beside_way) {
            REQUIRE(GeometryHelper::MoveHexByDir(start_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        }

        nanotime begin_time {nanotime::now()};
        rig.Move(start_hex, 10);
        REQUIRE(rig.WaitForOrders());
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {300});

        CHECK(walker->IsMoving());
        CHECK_FALSE(rig.GetEnteredHexes().empty());
        rig.CheckWalkedNoFasterThan(begin_time);
    }

    // The way before has left the critter drawn two and a half steps along the new one, and it still makes every step
    SECTION("PlanFromAPlaceFarAheadEntersEveryHex")
    {
        constexpr size_t plan_steps {10};
        ipos32 way {GeometryHelper::GetHexOffset(WalkRig::START_HEX, rig.GetWayHex(5))};
        walker->SetHexOffset(ipos16 {numeric_cast<int16_t>(way.x / 2), numeric_cast<int16_t>(way.y / 2)});
        rig.Move(WalkRig::START_HEX, plan_steps);
        REQUIRE(rig.WaitForOrders());
        REQUIRE(rig.WaitUntil([&] { return !walker->IsMoving(); }));
        CHECK(rig.GetEnteredHexes().size() == plan_steps);
        CHECK(walker->GetHex() == rig.GetWayHex(plan_steps));
    }

    // The player walked on while the critter waited at its lease, and that wait is all there is to make up
    SECTION("LateRenewalGivesBackTheWaitAtTheLease")
    {
        nanotime route_start_time {server->GameTime.GetFrameTime() - std::chrono::milliseconds {700}};
        auto moving {rig.StartOverdueRoute(100, std::chrono::milliseconds {700}, std::chrono::milliseconds {200})};
        REQUIRE(rig.WaitUntil([&] { return moving->IsHeldByLease(); }));

        NetOutBuffer packet {numeric_cast<size_t>(server->Settings->Network.NetBufferSize)};
        packet.StartMsg(NetMessage::SendCritterMoveLease);
        packet.Write(rig.GetMap()->GetId());
        packet.Write(walker->GetId());
        packet.Write(uint32_t {7});
        packet.Write(numeric_cast<float32_t>(WalkRig::SPEED) * 9.0f);
        packet.Write((nanotime::now() - std::chrono::seconds {4}).milliseconds());
        packet.EndMsg();
        rig.GetNet()->Receive(packet.GetData());
        REQUIRE(rig.WaitUntil([&] { return moving->GetLeaseTime() > timespan {std::chrono::seconds {8}}; }));

        nanotime now {server->GameTime.GetFrameTime()};
        timespan due_time {now - route_start_time};
        timespan plan_time {moving->GetRuntimeElapsedTime(now)};
        CHECK(plan_time <= due_time);
        CHECK(plan_time >= due_time - timespan {std::chrono::milliseconds {5}});
    }

    rig.CheckEveryStep();
}

// A player's client carries its orders out by itself, so it has to hear of each one the server does not, and to tell from
// the answer whether an order still on its way has made it out of date
TEST_CASE("ServerAnswersOrdersItDoesNotCarryOut")
{
    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    auto net {rig.GetNet()};

    SECTION("AnOrderCarriedOutAsGivenIsNotAnswered")
    {
        rig.Move(WalkRig::START_HEX, 20, 4.0);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(rig.TakeStates(net).empty());
        CHECK(rig.TakeStates(rig.GetWatcherNet()).size() == 1);

        rig.Stop(rig.GetWayHex(2));
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());
        CHECK(rig.TakeStates(net).empty());
        CHECK(rig.TakeStates(rig.GetWatcherNet()).size() == 1);
    }

    SECTION("ARefusalNamesTheOrderAndWhatTheCritterDoesInstead")
    {
        rig.RefuseMoves(true);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().Hex == WalkRig::START_HEX);
        CHECK(states.front().OrderSeq == net->GetLastMoveOrder());
        CHECK(states.front().RefusalSeq == 1);

        // The way ordered before goes on, and the player gets it back
        rig.RefuseMoves(false);
        rig.Move(WalkRig::START_HEX, 40);
        REQUIRE(rig.WaitForOrders());
        uint64_t route_revision {walker->GetMovingRevision()};
        CHECK(rig.TakeStates(net).empty());

        rig.RefuseMoves(true);
        rig.Move(WalkRig::START_HEX, 10);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(walker->GetMovingRevision() == route_revision);

        states = rig.TakeStates(net);
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK(states.front().Steps.size() == 40);
        CHECK(states.front().OwnOrder);
        CHECK(states.front().OrderSeq == net->GetLastMoveOrder());
        CHECK(states.front().RefusalSeq == 2);
    }

    SECTION("ASpeedOfNothingIsARefusal")
    {
        rig.LimitSpeed(0);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().RefusalSeq == 1);
    }

    // The critter has been brought to the start of the plan before the plan turned out to lead nowhere
    SECTION("ARefusedOrderTellsTheOthersWhereItHasLedTheCritter")
    {
        bool on_the_way {GENERATE(false, true)};
        CAPTURE(on_the_way);

        mpos start_hex {rig.GetWayHex(3)};
        mpos blocked_hex {start_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(blocked_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        rig.GetMap()->SetHexManualBlock(blocked_hex, true, false);

        if (on_the_way) {
            rig.StartOverdueRoute(40, {});
        }

        rig.Order(start_hex, vector<mdir>(5, mdir {hdir::SouthEast}));
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == start_hex);

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE_FALSE(states.empty());
        CHECK(states.back().Message == NetMessage::CritterPos);
        CHECK(states.back().Hex == start_hex);
        CHECK(states.back().RefusalSeq == 1);

        states = rig.TakeStates(rig.GetWatcherNet());
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().Hex == start_hex);
    }

    // The player has left the held direction with the refused order, and no renewal of it will come
    SECTION("ARefusedOrderEndsTheDirectionHeldBeforeIt")
    {
        rig.StartOverdueRoute(40, {}, WalkRig::GetWalkTime(20.0));
        rig.RefuseMoves(true);
        rig.Move(rig.GetWayHex(1), 10, 4.0);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().RefusalSeq == 1);

        states = rig.TakeStates(rig.GetWatcherNet());
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().RefusalSeq == 0);
    }

    // The refusal makes the player's client drop whatever it plays, the orders given after the refused one included
    SECTION("AnOrderGivenBeforeItsPlayerHeardOfARefusalIsConfirmed")
    {
        rig.RefuseMoves(true);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(rig.TakeStates(net).size() == 1);

        rig.RefuseMoves(false);
        net->SetKnownRefusals(0);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK(states.front().OwnOrder);
        CHECK(states.front().OrderSeq == net->GetLastMoveOrder());
        CHECK(states.front().RefusalSeq == 0);

        rig.Stop(rig.GetWayHex(2));
        REQUIRE(rig.WaitForOrders());

        states = rig.TakeStates(net);
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().Hex == rig.GetWayHex(2));
        CHECK(states.front().RefusalSeq == 0);

        // From here on the player knows, and its orders are its own business again
        net->SetKnownRefusals(1);
        rig.Move(rig.GetWayHex(2), 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(rig.TakeStates(net).empty());
    }

    SECTION("EveryStateNamesTheNewestOrderOfItsReceiver")
    {
        rig.Move(WalkRig::START_HEX, 40);
        REQUIRE(rig.WaitForOrders());
        rig.ForgetStates();
        server->ChangeCritterMovingSpeed(walker, WalkRig::SPEED / 2);
        server->StopCritterMoving(walker);

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 2);
        CHECK(states[0].Message == NetMessage::CritterMoveSpeed);
        CHECK(states[0].Speed == WalkRig::SPEED / 2);
        CHECK(states[1].Message == NetMessage::CritterPos);

        for (const TransportPacketSnapshot& state : states) {
            CHECK(state.OrderSeq == net->GetLastMoveOrder());
            CHECK(state.RefusalSeq == 0);
        }

        states = rig.TakeStates(rig.GetWatcherNet());
        REQUIRE(states.size() == 2);
        CHECK(states[0].OrderSeq == 0);
        CHECK(states[1].OrderSeq == 0);
    }

    // The order was given from the old place, before the player saw its critter put elsewhere
    SECTION("AnOrderGivenBeforeATeleportDoesNotLeadTheCritterBack")
    {
        mpos new_hex {60, 60};
        server->MapMngr.TransferToMap(walker, rig.GetMap(), new_hex, mdir {}, std::nullopt);
        rig.ForgetStates();
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == new_hex);

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Hex == new_hex);
        CHECK(states.front().RefusalSeq == 1);

        rig.Move(new_hex, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(rig.TakeStates(net).empty());
    }

    // The refused order began where the game has put the critter, so by then its player knew. The next one goes on from
    // the way the client has played until it hears of the refusal
    SECTION("AnOrderFromTheNewPlaceShowsThatItIsKnown")
    {
        mpos new_hex {60, 60};
        mpos played_hex {new_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(played_hex, mdir {hdir::East}, rig.GetMap()->GetSize()));
        server->MapMngr.TransferToMap(walker, rig.GetMap(), new_hex, mdir {}, std::nullopt);
        rig.ForgetStates();

        rig.RefuseMoves(true);
        rig.Move(new_hex, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(rig.TakeStates(net).size() == 1);
        CHECK_FALSE(walker->IsMoving());

        rig.RefuseMoves(false);
        rig.Move(played_hex, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(walker->GetMoving()->GetEndHex() != new_hex);
    }

    // The game sends the critter elsewhere because of the very order that would lead it on from the old place
    SECTION("AnOrderDuringWhichTheGameMovesTheCritterIsVoid")
    {
        mpos new_hex {60, 60};
        rig.TeleportOnNextOrder(new_hex);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == new_hex);

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE_FALSE(states.empty());
        CHECK(states.back().Hex == new_hex);
        CHECK(states.back().OrderSeq == net->GetLastMoveOrder());

        rig.Move(new_hex, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
    }

    // Another critter has carried this one away, so what its player orders from the old place costs the whole way back
    SECTION("ARideLeavesNoFreeWayBack")
    {
        rig.StartOverdueRoute(2, WalkRig::GetWalkTime(2.0));
        REQUIRE(rig.WaitUntil([&] { return walker->GetHex() == rig.GetWayHex(2) && !walker->IsMoving(); }));

        auto carrier {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false)};
        server->MapMngr.TransferToMap(carrier, rig.GetMap(), rig.GetWayHex(3), mdir {}, std::nullopt);
        walker->AttachToCritter(carrier);
        server->StartCritterMoving(carrier, uint16_t {3000}, vector<mdir>(40, mdir {hdir::East}), vector<uint16_t> {40}, ipos16 {}, nullptr);
        mpos ride_end_hex {rig.GetWayHex(43)};
        REQUIRE(rig.WaitUntil([&] { return walker->GetHex() == ride_end_hex; }));

        small_vector<ptr<ServerEntity>, 5> entities {rig.GetPlayer(), walker, carrier, rig.GetMap()};
        server->RequireCurrentSyncContext()->SyncEntities(entities);
        walker->DetachFromCritter();
        rig.ForgetSteps();
        rig.ForgetStates();

        rig.Move(rig.GetWayHex(2), 10);
        REQUIRE(rig.WaitForOrders());
        REQUIRE(walker->IsMoving());
        CHECK(walker->GetMoving()->GetStartHex() == ride_end_hex);
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), ride_end_hex) <= 3);
    }

    SECTION("ANewConnectionCountsItsOrdersAnew")
    {
        rig.RefuseMoves(true);
        rig.Move(WalkRig::START_HEX, 20);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(rig.GetPlayer()->GetMoveRefusals() == 2);

        rig.RefuseMoves(false);
        rig.Reconnect();
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(rig.GetPlayer()->GetLastMoveOrder() == 1);
        CHECK(rig.TakeStates(rig.GetNet()).empty());

        server->StopCritterMoving(walker);
        vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
        REQUIRE(states.size() == 1);
        CHECK(states.front().OrderSeq == 1);
        CHECK(states.front().RefusalSeq == 0);
    }

    SECTION("AnOrderIsAnsweredWhileTheGameKeepsTheCritter")
    {
        rig.TakeControl(true);
        rig.Move(WalkRig::START_HEX, 20);
        REQUIRE(rig.WaitForOrders());
        CHECK_FALSE(walker->IsMoving());

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Hex == WalkRig::START_HEX);
        CHECK(states.front().RefusalSeq == 1);

        // The game leads the critter itself, and the player's stop is answered with the way it is led
        server->StartCritterMoving(walker, WalkRig::SPEED, vector<mdir>(20, mdir {hdir::East}), vector<uint16_t> {20}, ipos16 {}, nullptr);
        rig.ForgetStates();
        rig.Stop(WalkRig::START_HEX);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());

        states = rig.TakeStates(net);
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK_FALSE(states.front().OwnOrder);
        CHECK(states.front().RefusalSeq == 2);
    }

    // Walking does not turn a player's critter on the server, so an arrival tells how it faces even when it comes after
    // the server's own
    SECTION("AnArrivalAfterTheServersOwnTurnsTheCritter")
    {
        rig.Move(WalkRig::START_HEX, 2);
        REQUIRE(rig.WaitUntil([&] { return walker->GetHex() == rig.GetWayHex(2) && !walker->IsMoving(); }));
        rig.ForgetStates();

        // A report about another way turns nobody
        rig.Arrive(rig.GetWayHex(1), mdir {hdir::West});
        CHECK_FALSE(rig.WaitUntil([&] { return walker->GetDir() == mdir {hdir::West}; }, std::chrono::milliseconds {300}));

        rig.Arrive(rig.GetWayHex(2), mdir {hdir::East});
        REQUIRE(rig.WaitUntil([&] { return walker->GetDir() == mdir {hdir::East}; }));
        CHECK(rig.TakeStates(net).empty());
    }

    // An arrival the server does not take yet is walked out here, but no other report will tell how the critter faces
    SECTION("AnArrivalReportedTooEarlyTurnsTheCritter")
    {
        constexpr size_t steps {20};
        rig.Move(WalkRig::START_HEX, steps);
        rig.Arrive(rig.GetWayHex(steps), mdir {hdir::East});
        REQUIRE(rig.WaitUntil([&] { return walker->GetDir() == mdir {hdir::East}; }));
        CHECK(walker->IsMoving());
        CHECK(walker->GetHex() != rig.GetWayHex(steps));
    }

    // Another critter is not this player's to order about, and one out of its sight is not to be found out by asking
    SECTION("AnOrderToAnotherCritterIsAnsweredOnlyInSight")
    {
        auto stranger {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false)};
        mpos stranger_hex {110, 110};
        server->MapMngr.TransferToMap(stranger, rig.GetMap(), stranger_hex, mdir {}, std::nullopt);
        REQUIRE(walker->IsSeeCritter(stranger->GetId()));

        auto order_stranger {[&] {
            rig.ForgetStates();
            SendCritterMove(net, server, rig.GetMap()->GetId(), stranger->GetId(), WalkRig::SPEED, stranger->GetHex(), vector<mdir>(5, mdir {hdir::East}), nanotime::now().milliseconds());
            REQUIRE(rig.WaitForOrders());
            net->Dispatch();
            return net->GetReceivedMoveStates(stranger->GetId());
        }};

        vector<TransportPacketSnapshot> states {order_stranger()};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Hex == stranger_hex);
        CHECK(states.front().RefusalSeq == 1);

        rig.LimitWalkerSight(1);
        REQUIRE_FALSE(walker->IsSeeCritter(stranger->GetId()));
        CHECK(order_stranger().empty());
        CHECK_FALSE(rig.GetPlayer()->GetConnection()->IsHardDisconnected());
    }

    rig.CheckEveryStep();
}

// The job that walks the critter hardly ever runs here, so an order itself leads it along the way before the order
TEST_CASE("OrderMeetsWhatBecomesOfTheWayBeforeIt")
{
    constexpr mpos teleport_hex {60, 60};

    WalkRig rig {[](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, 30000); }};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    auto net {rig.GetNet()};

    auto start_old_way {[&] {
        rig.StartOverdueRoute(20, {});
        // The job runs once as soon as the route begins
        REQUIRE(rig.WaitUntil([] { return true; }));
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {500});
        REQUIRE(rig.GetWalkedSteps() < 2);
        rig.ForgetStates();
    }};

    // Whichever of them meets the obstacle first, the job or the order, the player's newest wish is carried out
    SECTION("AnObstacleEndsOnlyTheOldWay")
    {
        start_old_way();
        rig.GetMap()->SetHexManualBlock(rig.GetWayHex(3), true, false);

        vector<mdir> new_steps(5, mdir {hdir::SouthEast});
        SendCritterMove(net, server, rig.GetMap()->GetId(), walker->GetId(), WalkRig::SPEED, rig.GetWayHex(2), new_steps, nanotime::now().milliseconds());
        REQUIRE(rig.WaitForOrders());
        REQUIRE(walker->IsMoving());
        CHECK(walker->GetMoving()->GetStartHex() == rig.GetWayHex(2));
        CHECK(walker->GetMoving()->GetSteps().size() == new_steps.size());

        // The player has left the old way, and its end is no news of the new one
        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().OrderSeq < net->GetLastMoveOrder());
        CHECK(states.front().RefusalSeq == 0);

        states = rig.TakeStates(rig.GetWatcherNet());
        REQUIRE(states.size() == 2);
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.back().Message == NetMessage::CritterMove);
        rig.CheckEveryStep();
    }

    SECTION("WhatTheGameDoesOnTheWayVoidsTheOrder")
    {
        // Along the old way, or from where the critter stands to where its player has gone on
        bool standing {GENERATE(false, true)};
        CAPTURE(standing);
        bool teleported {GENERATE(false, true)};
        CAPTURE(teleported);

        if (!standing) {
            start_old_way();
        }

        rig.ActAtHex(rig.GetWayHex(2), [&] {
            if (teleported) {
                server->MapMngr.TransferToMap(walker, rig.GetMap(), teleport_hex, mdir {}, std::nullopt);
            }
            else {
                server->StopCritterMoving(walker);
            }
        });
        rig.Move(rig.GetWayHex(4), 10);
        REQUIRE(rig.WaitForOrders());

        mpos expected_hex {teleported ? teleport_hex : rig.GetWayHex(2)};
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == expected_hex);

        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE_FALSE(states.empty());
        CHECK(states.back().Message == NetMessage::CritterPos);
        CHECK(states.back().Hex == expected_hex);
        CHECK(states.back().OrderSeq == net->GetLastMoveOrder());
        CHECK(states.back().RefusalSeq == 1);

        // Whoever watches has been told as well, though nobody hears of the way a critter is led to a plan. A teleport from
        // the old way tells of itself
        states = rig.TakeStates(rig.GetWatcherNet());
        CHECK(rig.GetWatcherNet()->CountReceivedCritterMessage(NetMessage::CritterTeleport, walker->GetId()) == (teleported ? 1 : 0));

        if (!teleported || standing) {
            REQUIRE_FALSE(states.empty());
            CHECK(states.back().Message == NetMessage::CritterPos);
            CHECK(states.back().Hex == expected_hex);
        }

        // From there on the player goes where it likes
        rig.Move(expected_hex, 10);
        REQUIRE(rig.WaitForOrders());
        CHECK(walker->IsMoving());
        CHECK(rig.TakeStates(net).empty());
    }
}

// The order has led the critter on before it turns out that nothing can come of it. The stop this makes is told to the game,
// and the game may take the critter away from it
TEST_CASE("RefusalOutlivesACritterTheGameDestroys")
{
    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    timespan lease {WalkRig::GetWalkTime(5.0)};
    auto route {rig.StartOverdueRoute(20, lease, lease)};
    REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
    rig.GetMap()->SetHexManualBlock(rig.GetWayHex(8), true, false);

    Entity::EventCallbackData stopped {};
    stopped.Callback = [&](FuncCallData&) {
        server->SwitchPlayerCritter(rig.GetPlayer(), nullptr);
        walker->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(walker);
        return Entity::EventResult::ContinueChain;
    };
    stopped.SubscriptionPtr = reinterpret_cast<uintptr_t>(&rig);
    server->OnCritterStopMoving.Subscribe(std::move(stopped));

    rig.Move(rig.GetWayHex(7), 10);
    REQUIRE(rig.WaitForOrders());
    CHECK(walker->IsDestroyed());
    CHECK(rig.GetEnteredHexes().size() == 7);

    // The connection goes on
    rig.Move(WalkRig::START_HEX, 10);
    REQUIRE(rig.WaitForOrders());
    CHECK_FALSE(rig.GetPlayer()->IsDestroyed());
}

// The way leads to a turn and back over the same hexes. By its clock the critter is on the way back, but none of its steps
// has been made yet, and a stop there leads it round the turn
TEST_CASE("StopPastATurnIsWalkedRoundIt")
{
    WalkRig rig {[](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, 30000); }};
    rig.Start();

    vector<mdir> steps(4, mdir {hdir::East});
    steps.insert(steps.end(), 4, mdir {hdir::West});
    rig.StartRoute(steps, {4, 8}, WalkRig::GetWalkTime(5.5));
    rig.Stop(rig.GetWayHex(2));
    REQUIRE(rig.WaitForOrders());

    CHECK_FALSE(rig.GetWalker()->IsMoving());
    CHECK(rig.GetWalker()->GetHex() == rig.GetWayHex(2));
    CHECK(rig.GetEnteredHexes().size() == 6);
    CHECK(rig.TakeStates(rig.GetNet()).empty());
    rig.CheckEveryStep();
}

// A step handler ends the way right after the step, and whoever rides on the critter has made that step with it
TEST_CASE("RidersStayWithACarrierStoppedOnItsWay")
{
    // By the plan itself, or led to where the plan begins
    bool led {GENERATE(false, true)};
    CAPTURE(led);

    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    auto rider {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false)};
    server->MapMngr.TransferToMap(rider, rig.GetMap(), WalkRig::START_HEX, mdir {}, std::nullopt);
    rider->AttachToCritter(walker);

    mpos stop_hex {rig.GetWayHex(3)};
    rig.ActAtHex(stop_hex, [&] { server->StopCritterMoving(walker); });
    rig.Move(led ? rig.GetWayHex(5) : WalkRig::START_HEX, 10);
    REQUIRE(rig.WaitForOrders());
    REQUIRE(rig.WaitUntil([&] { return walker->GetHex() == stop_hex && !walker->IsMoving(); }));

    small_vector<ptr<ServerEntity>, 5> entities {rig.GetPlayer(), walker, rider, rig.GetMap()};
    server->RequireCurrentSyncContext()->SyncEntities(entities);
    CHECK(rider->GetHex() == stop_hex);
}

// The player sees its critter at the start of the plan already. A way there of a few hexes is made up on the run, a long
// one would show everybody else another walk than the player's
TEST_CASE("LongWayToThePlanIsToldOrRefused")
{
    constexpr size_t way_steps {6};
    constexpr size_t plan_steps {12};
    bool held {GENERATE(false, true)};
    CAPTURE(held);

    WalkRig rig {[](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.ServerMovement.BridgeCatchUpMaxMs, 0); }};
    rig.Start(way_steps);

    auto walker {rig.GetWalker()};
    rig.Move(WalkRig::START_HEX, plan_steps, held ? 5.0 : 0.0);
    REQUIRE(rig.WaitForOrders());

    vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
    vector<TransportPacketSnapshot> watcher_states {rig.TakeStates(rig.GetWatcherNet())};
    REQUIRE(states.size() == 1);

    if (held) {
        CHECK_FALSE(walker->IsMoving());
        CHECK(walker->GetHex() == rig.GetWayHex(way_steps));
        CHECK(states.front().Message == NetMessage::CritterPos);
        CHECK(states.front().RefusalSeq == 1);
        CHECK(watcher_states.empty());
    }
    else {
        CHECK(walker->IsMoving());
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK(states.front().OwnOrder);
        CHECK(states.front().RefusalSeq == 0);
        CHECK(states.front().Steps.size() == way_steps + plan_steps);
        CHECK(watcher_states.size() == 1);
    }
}

// Each click along the way names the hex the critter is drawn in by then. What the server's own count of the steps differs
// from that by must not add up from order to order
TEST_CASE("OrdersRepeatedAlongTheWayDoNotDriveTheCritterOn")
{
    constexpr uint16_t speed {70};
    constexpr size_t way_steps {40};
    constexpr float64_t lead_limit {12.0};

    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    msize map_size {rig.GetMap()->GetSize()};
    vector<mdir> steps(way_steps, mdir {hdir::East});
    float64_t way_sign {GeometryHelper::GetHexOffset(WalkRig::START_HEX, rig.GetWayHex(1)).x > 0 ? 1.0 : -1.0};

    // What the player's own client plays
    auto play_way {[&](mpos hex, ipos16 hex_offset) { return safe_alloc::make_refcounted<MovingContext>(map_size, speed, steps, vector<uint16_t> {numeric_cast<uint16_t>(way_steps)}, nanotime::now(), timespan::zero, hex, hex_offset, ipos16 {}); }};
    auto order_way {[&](mpos hex) { SendCritterMove(rig.GetNet(), server, rig.GetMap()->GetId(), walker->GetId(), speed, hex, steps, nanotime::now().milliseconds()); }};
    auto drawn_way {[&](const MovingProgress& place) { return way_sign * numeric_cast<float64_t>(GeometryHelper::GetHexOffset(WalkRig::START_HEX, place.Hex).x + place.HexOffset.x); }};

    auto played {play_way(WalkRig::START_HEX, {})};
    order_way(WalkRig::START_HEX);

    for (int32_t i {0}; i < 24; i++) {
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {120});
        MovingProgress place {played->EvaluateProgressAt(played->GetRuntimeElapsedTime(nanotime::now()))};
        REQUIRE(GeometryHelper::NormalizeHexOffset(place.Hex, place.HexOffset, map_size));
        played = play_way(place.Hex, place.HexOffset);
        order_way(place.Hex);
    }

    REQUIRE(rig.WaitForOrders());
    REQUIRE(walker->IsMoving());
    auto moving {walker->GetMoving()};
    // The clock of the server's frame is never ahead of this one, so a busy machine can only lessen the lead
    float64_t server_way {drawn_way(moving->EvaluateProgressAt(moving->GetRuntimeElapsedTime(server->GameTime.GetFrameTime())))};
    float64_t player_way {drawn_way(played->EvaluateProgressAt(played->GetRuntimeElapsedTime(nanotime::now())))};
    CHECK(server_way - player_way <= lead_limit);
    CHECK(rig.TakeStates(rig.GetNet()).empty());
    rig.CheckEveryStep();
}

// The player orders the way on each time its critter has come into the next hex, and lets the server end every other plan.
// The hexes entered have to keep to the way walked, or each order would gain a little
TEST_CASE("OrdersFromEachNewHexDoNotOutrunTheCritter")
{
    enum class PlanEnd
    {
        NextOrder,
        RefusedOrder,
        RefusedStop,
    };

    constexpr size_t orders {24};
    constexpr size_t plan_steps {40};
    PlanEnd plan_end {GENERATE(PlanEnd::NextOrder, PlanEnd::RefusedOrder, PlanEnd::RefusedStop)};
    CAPTURE(static_cast<int32_t>(plan_end));

    WalkRig rig {[](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, 10); }};
    rig.Start();

    auto walker {rig.GetWalker()};
    nanotime begin_time {nanotime::now()};

    for (size_t i {0}; i < orders; i++) {
        CAPTURE(i);
        mpos hex {walker->GetHex()};
        rig.Move(hex, plan_steps, plan_end == PlanEnd::RefusedOrder ? 100.0 : 0.0);
        REQUIRE(rig.WaitForOrders());
        REQUIRE(rig.WaitUntil([&] { return walker->GetHex() != hex; }));

        if (plan_end == PlanEnd::RefusedOrder) {
            rig.RefuseMoves(true);
            rig.Move(walker->GetHex(), 10);
            REQUIRE(rig.WaitForOrders());
            CHECK_FALSE(walker->IsMoving());
            rig.RefuseMoves(false);
        }
        else if (plan_end == PlanEnd::RefusedStop) {
            rig.Stop(rig.GetWayHex(100));
            REQUIRE(rig.WaitForOrders());
            CHECK_FALSE(walker->IsMoving());
        }
    }

    float64_t walked_time {WalkRig::GetWalkTime(numeric_cast<float64_t>(rig.GetWalkedSteps())).to_sec<float64_t>()};
    float64_t passed_time {(nanotime::now() - begin_time).to_sec<float64_t>()};
    CHECK(rig.GetWalkedSteps() >= numeric_cast<int32_t>(orders));
    // An offset is told in whole pixels, so a plan may begin one of them ahead
    CHECK(walked_time <= passed_time * 1.1 + WalkRig::GetWalkTime(1.0).to_sec<float64_t>());
    rig.CheckEveryStep();
}

// The game ends the way on the very step into a hex, and the critter stays where it was drawn then: at the edge it has
// come over
TEST_CASE("StopOnAStepLeavesTheCritterAtTheEdge")
{
    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    int32_t way_sign {GeometryHelper::GetHexOffset(WalkRig::START_HEX, rig.GetWayHex(1)).x > 0 ? 1 : -1};
    mpos stop_hex {rig.GetWayHex(5)};

    rig.ActAtHex(stop_hex, [&] { server->StopCritterMoving(walker); });
    rig.Move(WalkRig::START_HEX, 20);
    REQUIRE(rig.WaitForOrders());
    REQUIRE(rig.WaitUntil([&] { return !walker->IsMoving(); }));

    CHECK(walker->GetHex() == stop_hex);
    CHECK(walker->GetHexOffset().x * way_sign <= -GameSettings::MAP_HEX_WIDTH / 2 + 2);
    CHECK(walker->GetHexOffset().x * way_sign >= -GameSettings::MAP_HEX_WIDTH / 2);

    // Everyone is told that place
    for (auto net : {rig.GetNet(), rig.GetWatcherNet()}) {
        vector<TransportPacketSnapshot> states {rig.TakeStates(net)};
        REQUIRE_FALSE(states.empty());
        CHECK(states.back().Message == NetMessage::CritterPos);
        CHECK(states.back().Hex == stop_hex);
        CHECK(states.back().HexOffset == walker->GetHexOffset());
    }
}

// What a silence of the link has held back comes in a few portions. More orders than that, each of them as late as the
// silence was long and taking back the way of the one before, would let the critter be in two places by turns
TEST_CASE("OneSilenceDoesNotExcuseEveryOrderAfterIt")
{
    constexpr size_t excused_orders {4};
    constexpr timespan lateness {std::chrono::seconds {1}};
    constexpr timespan allowance {std::chrono::milliseconds {300}};

    // Pays for an order that reaches the server late in the test itself, but not for the way back
    WalkRig rig {[allowance](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.ServerMovement.BridgeCatchUpMaxMs, numeric_cast<int32_t>(allowance.milliseconds())); }};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    rig.StartOverdueRoute(100, lateness);
    REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 9; }));

    for (size_t i {0}; i < excused_orders * 2; i++) {
        CAPTURE(i);
        auto route {walker->GetMoving()};
        REQUIRE(route);

        // Off to the other side from where the critter was that long ago
        mpos start_hex {route->EvaluateProgressAt(route->GetElapsedTimeBefore(server->GameTime.GetFrameTime(), lateness)).Hex};
        size_t entered_before {rig.GetEnteredHexes().size()};
        nanotime order_time {nanotime::now()};
        rig.Order(start_hex, vector<mdir>(60, mdir {i % 2 == 0 ? hdir::West : hdir::East}), {}, {}, lateness);
        REQUIRE(rig.WaitForOrders());
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {60});

        // The critter's steps lag by up to a period of their job, and the order brings them up
        size_t entered {rig.GetEnteredHexes().size() - entered_before};
        timespan steps_lag {std::chrono::milliseconds {server->Settings->ServerMovement.UpdatePeriodMs}};
        float64_t walkable {(nanotime::now() - order_time + steps_lag + allowance).to_sec<float64_t>() * WalkRig::SPEED / WalkRig::HEX_WIDTH};

        if (i < excused_orders) {
            CHECK(entered >= 9);
        }
        else {
            CHECK(numeric_cast<float64_t>(entered) <= walkable + 2.0);
        }
    }

    rig.CheckEveryStep();
}

// A stall lets go of several orders at once, and between two of them the job leads the critter on to where the first puts it
// by now. Each of them is given by a player on the way the ones before it told of, and none claims more than that way
TEST_CASE("OrdersOfOneStallAreDatedByTheWayOfTheirPlayer")
{
    constexpr uint16_t speed {70};
    constexpr timespan route_age {std::chrono::seconds {5}};
    constexpr timespan first_order_age {std::chrono::milliseconds {1200}};
    constexpr timespan order_interval {std::chrono::milliseconds {250}};

    WalkRig rig {};
    rig.Start();

    auto server {rig.GetServer()};
    auto walker {rig.GetWalker()};
    msize map_size {rig.GetMap()->GetSize()};
    rig.StartOverdueRoute(40, route_age, {}, speed);
    nanotime route_start_time {server->GameTime.GetFrameTime() - route_age};
    REQUIRE(rig.WaitUntil([&] { return rig.GetWalkedSteps() >= 10; }));

    // What the player's own client has played meanwhile
    auto play {[&](mpos hex, ipos16 hex_offset, mdir dir, nanotime start_time) { return safe_alloc::make_refcounted<MovingContext>(map_size, speed, vector<mdir>(40, dir), vector<uint16_t> {40}, start_time, timespan::zero, hex, hex_offset, ipos16 {}); }};
    auto played {play(WalkRig::START_HEX, {}, mdir {hdir::East}, route_start_time)};
    nanotime order_time {nanotime::now() - first_order_age};
    auto get_played_place {[&] {
        MovingProgress place {played->EvaluateProgressAt(played->GetRuntimeElapsedTime(order_time))};
        REQUIRE(GeometryHelper::NormalizeHexOffset(place.Hex, place.HexOffset, map_size));
        return place;
    }};

    // The direction held on, two turns and the release
    for (hdir dir : {hdir::East, hdir::NorthEast, hdir::East}) {
        MovingProgress place {get_played_place()};
        played = play(place.Hex, place.HexOffset, mdir {dir}, order_time);
        SendCritterMove(rig.GetNet(), server, rig.GetMap()->GetId(), walker->GetId(), speed, place.Hex, vector<mdir>(40, mdir {dir}), order_time.milliseconds());
        REQUIRE(rig.WaitForOrders());
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {100});
        order_time += order_interval;
    }

    MovingProgress stop_place {get_played_place()};
    rig.Stop(stop_place.Hex, stop_place.HexOffset, nanotime::now() - order_time);
    REQUIRE(rig.WaitForOrders());

    CHECK_FALSE(walker->IsMoving());
    CHECK(walker->GetHex() == stop_place.Hex);
    CHECK(walker->GetHexOffset() == stop_place.HexOffset);
    CHECK(rig.TakeStates(rig.GetNet()).empty());
    CHECK(rig.IsAllowanceLeft(std::chrono::milliseconds {400}));
    rig.CheckEveryStep();
}

// A stamp is only the player's word. What it claims counts as far as the connection itself has been silent
TEST_CASE("OrderIsNoLaterThanItsConnectionWasSilent")
{
    timespan silence {std::chrono::milliseconds {GENERATE(0, 500)}};
    CAPTURE(silence.milliseconds());

    WalkRig rig {[](GlobalSettings& settings) { BakerTests::OverrideSetting(settings.Network.LinkDelayRebaseMs, 300); }};
    rig.Start();

    rig.GetWalker()->SetStandingSince(rig.GetServer()->GameTime.GetFrameTime() - std::chrono::seconds {10});

    // Talks until the silence before it is forgotten
    nanotime talk_since {nanotime::now()};

    for (int32_t i {0}; i < 30; i++) {
        SendPing(rig.GetNet(), rig.GetServer(), nanotime::now().milliseconds());
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {20});
    }

    if (silence > timespan::zero) {
        (void)rig.WaitUntil([] { return false; }, std::chrono::milliseconds {silence.milliseconds()});
    }

    rig.Move(WalkRig::START_HEX, 60, 0.0, std::chrono::seconds {5});
    REQUIRE(rig.WaitForOrders());

    auto moving {rig.GetWalker()->GetMoving()};
    REQUIRE(moving);
    timespan played {moving->GetRuntimeElapsedTime(rig.GetServer()->GameTime.GetFrameTime())};
    CHECK(played <= nanotime::now() - talk_since);
    // A busy machine may have read the last word of the talk some time into the silence
    CHECK(played >= timespan {std::chrono::milliseconds {silence.milliseconds() / 2}});
}

// One pass over a connection reads only so much. Nothing new has to come for the rest to be read before older work
TEST_CASE("OrdersLeftByAPassGoAheadOfOlderWork")
{
    constexpr int32_t work_count {40};
    // Written by the server's worker, so it outlives the server
    std::atomic_int32_t finished_work {0};

    WalkRig rig {[](GlobalSettings& settings) {
        BakerTests::OverrideSetting(settings.Server.SingleThreadedLogic, true);
        BakerTests::OverrideSetting(settings.ServerNetwork.ConnectionProcessPeriodMs, 10);
        BakerTests::OverrideSetting(settings.ServerNetwork.MaxMessagesPerProcessPass, 1);
    }};
    rig.Start();

    for (int32_t i {0}; i < work_count; i++) {
        rig.GetServer()->ScheduleDelayedCallback(timespan::zero, [&finished_work]() {
            std::this_thread::sleep_for(std::chrono::milliseconds {10});
            finished_work.fetch_add(1);
        });
    }

    rig.Move(WalkRig::START_HEX, 20);
    rig.Stop(WalkRig::START_HEX);
    rig.Move(WalkRig::START_HEX, 10);
    REQUIRE(rig.WaitForOrders());
    CHECK(finished_work.load() < work_count / 2);
    REQUIRE(rig.WaitUntil([&] { return finished_work.load() == work_count; }));
}

// The walker waits five hexes into its way, so where the server has it is known exactly
TEST_CASE("StopOnTheWayIsToldToThoseWhoNeedIt")
{
    WalkRig rig {};
    rig.Start();

    auto walker {rig.GetWalker()};
    timespan lease {WalkRig::GetWalkTime(5.0)};
    auto route {rig.StartOverdueRoute(12, lease, lease)};
    REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
    REQUIRE(rig.GetWalkedSteps() == 5);
    rig.ForgetStates();

    mpos server_hex {rig.GetWayHex(5)};
    mpos client_hex {server_hex};
    bool taken {true};

    SECTION("OneHexBehind")
    {
        client_hex = rig.GetWayHex(4);
    }
    SECTION("OneHexAhead")
    {
        client_hex = rig.GetWayHex(6);
    }
    SECTION("TwoHexesPastTheLease")
    {
        client_hex = rig.GetWayHex(7);
    }
    SECTION("AtTheVeryPlace")
    {
    }
    SECTION("TwoHexesAside")
    {
        REQUIRE(GeometryHelper::MoveHexByDir(client_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(client_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
    }
    SECTION("TooFarAside")
    {
        for (int32_t i {0}; i < 5; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(client_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        }

        taken = false;
    }
    SECTION("InsideAnObstacle")
    {
        REQUIRE(GeometryHelper::MoveHexByDir(client_hex, mdir {hdir::SouthEast}, rig.GetMap()->GetSize()));
        rig.GetMap()->SetHexManualBlock(client_hex, true, false);
        taken = false;
    }

    rig.Stop(client_hex);
    REQUIRE(rig.WaitForOrders());

    CHECK_FALSE(walker->IsMoving());
    CHECK(rig.GetStopsCount() == 1);

    if (taken) {
        CHECK(walker->GetHex() == client_hex);
    }
    else {
        // It stays on its own way, at most a step nearer to the place it cannot stand at
        vector<mpos> way_hexes {route->EvaluatePathHexes(WalkRig::START_HEX)};
        CHECK(std::ranges::find(way_hexes, walker->GetHex()) != way_hexes.end());
        CHECK(GeometryHelper::GetDistance(walker->GetHex(), server_hex) <= 1);
        CHECK(walker->GetHexOffset() == ipos16 {});
    }

    vector<TransportPacketSnapshot> watcher_states {rig.TakeStates(rig.GetWatcherNet())};
    REQUIRE(watcher_states.size() == 1);
    CHECK(watcher_states.front().Message == NetMessage::CritterPos);
    CHECK(watcher_states.front().Hex == walker->GetHex());

    // The player stands there already, unless the server did not take its word
    vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
    CHECK(states.size() == (taken ? 0 : 1));
    CHECK((states.empty() || states.front().Hex == walker->GetHex()));
    rig.CheckEveryStep();
}

// The critter has walked a little into the new plan before it arrives, or the player has not said yet that it is there
TEST_CASE("PlanGoesOnFromWhereTheCritterStands")
{
    constexpr size_t plan_steps {10};
    size_t walked_steps {GENERATE(size_t {0}, size_t {1}, size_t {2}, size_t {3}, size_t {4})};
    CAPTURE(walked_steps);
    bool bridged {GENERATE(false, true)};
    CAPTURE(bridged);

    WalkRig rig {[bridged](GlobalSettings& settings) {
        if (bridged) {
            BakerTests::OverrideSetting(settings.ServerMovement.BridgeCatchUpMaxMs, 0);
        }
    }};
    rig.Start(walked_steps);

    auto walker {rig.GetWalker()};
    rig.Move(WalkRig::START_HEX, plan_steps, 5.0);
    REQUIRE(rig.WaitUntil([&] { return walker->IsMoving(); }));

    auto route {walker->GetMoving().try_hold_ref()};
    CHECK(route->GetEndHex() == rig.GetWayHex(plan_steps));

    // The first few hexes of the plan are left out rather than walked back to; past them the way back is walked
    if (walked_steps <= numeric_cast<size_t>(rig.GetServer()->Settings->Movement.PlanJoinMaxSteps)) {
        CHECK(route->GetStartHex() == rig.GetWayHex(walked_steps));
        CHECK(route->GetSteps().size() == plan_steps - walked_steps);
    }
    else {
        CHECK(route->GetStartHex() == rig.GetWayHex(bridged ? walked_steps : 0));
        CHECK(route->GetSteps().size() == plan_steps + (bridged ? walked_steps : 0));
    }

    // The lease ends at the same place of the player's way, wherever the critter has set off
    REQUIRE(rig.WaitUntil([&] { return route->IsHeldByLease(); }));
    CHECK(rig.GetWalkedSteps() == 5);
    rig.Renew(8.0, rig.GetNet()->GetLastMoveOrder());
    REQUIRE(rig.WaitUntil([&] { return route->GetLeaseTime() > timespan::zero && route->IsHeldByLease() && rig.GetWalkedSteps() > 5; }));
    CHECK(rig.GetWalkedSteps() == 8);
    CHECK(rig.TakeStates(rig.GetNet()).empty());
    rig.CheckEveryStep();
}

TEST_CASE("ShortenedOrSlowedPlanIsTold")
{
    WalkRig rig {};
    rig.Start();

    auto walker {rig.GetWalker()};

    SECTION("AnObstacleShortensThePlan")
    {
        rig.GetMap()->SetHexManualBlock(rig.GetWayHex(6), true, false);
        rig.Move(WalkRig::START_HEX, 10, 4.0);
        REQUIRE(rig.WaitForOrders());

        vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK(states.front().Steps.size() == 5);
        CHECK(states.front().LeaseDistance == 0.0f);
        CHECK(states.front().OwnOrder);
        CHECK(states.front().OrderSeq == rig.GetNet()->GetLastMoveOrder());
        CHECK(states.front().RefusalSeq == 0);
        CHECK(rig.TakeStates(rig.GetWatcherNet()).size() == 1);

        // The plan runs to its end by itself, and what the player says of its own one no longer matters
        rig.Renew(8.0, rig.GetNet()->GetLastMoveOrder());
        REQUIRE(rig.WaitUntil([&] { return !walker->IsMoving(); }));
        CHECK(rig.GetWalkedSteps() == 5);
        rig.GetWatcherNet()->Dispatch();
        CHECK(rig.GetWatcherNet()->CountReceivedMovement(NetMessage::CritterMoveLease, walker->GetId()) == 0);
    }

    SECTION("TheGameSlowsThePlan")
    {
        rig.LimitSpeed(WalkRig::SPEED / 2);
        rig.Move(WalkRig::START_HEX, 10);
        REQUIRE(rig.WaitForOrders());

        vector<TransportPacketSnapshot> states {rig.TakeStates(rig.GetNet())};
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMoveSpeed);
        CHECK(states.front().Speed == WalkRig::SPEED / 2);
        CHECK(states.front().OrderSeq == rig.GetNet()->GetLastMoveOrder());

        states = rig.TakeStates(rig.GetWatcherNet());
        REQUIRE(states.size() == 1);
        CHECK(states.front().Message == NetMessage::CritterMove);
        CHECK(states.front().Speed == WalkRig::SPEED / 2);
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

    SECTION("RidersFollowAStopThatIsRefusedHalfway")
    {
        subscribe_authority();
        SendCritterMove(net, server, map->GetId(), vehicle->GetId(), uint16_t {300}, start, vector<mdir>(12, mdir {hdir::East}), nanotime::now().milliseconds(), 7, 600.0f);
        REQUIRE(wait([&] { return vehicle->IsMoving() && GeometryHelper::GetDistance(vehicle->GetHex(), start) >= 3 && vehicle->GetMoving()->IsHeldByLease(); }));

        mpos held {vehicle->GetHex()};
        REQUIRE(actor->GetHex() == held);

        // The request itself is admitted, while the step back that it leads to is refused after it has been made
        mutate_target = [&] { grant = false; };
        SendStopCritterMove(net, server, map->GetId(), vehicle->GetId(), start, ipos16 {}, mdir {});

        CHECK(wait([&] { return !vehicle->IsMoving(); }));
        CHECK_FALSE(grant);
        CHECK(GeometryHelper::GetDistance(vehicle->GetHex(), held) == 1);
        CHECK(actor->GetIsAttached());
        CHECK(actor->GetHex() == vehicle->GetHex());
        CHECK(passenger_actor->GetHex() == vehicle->GetHex());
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

        // The first renewal that is not the passenger's to give is answered, and the next one says nothing new
        passenger_net->Dispatch();
        passenger_net->ClearReceivedMovement();
        SendCritterMoveLease(passenger_net, server, map->GetId(), vehicle->GetId(), 7, 5000.0f);
        drain(passenger_net);
        vector<TransportPacketSnapshot> answers {passenger_net->GetReceivedMoveStates(vehicle->GetId())};
        REQUIRE(answers.size() == 1);
        CHECK(answers.front().RefusalSeq == 1);
        SendCritterMoveLease(passenger_net, server, map->GetId(), vehicle->GetId(), 8, 5000.0f);
        drain(passenger_net);
        CHECK(passenger_net->GetReceivedMoveStates(vehicle->GetId()).size() == 1);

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

        SECTION("TargetOfARenewalDestroyed")
        {
            vector<mdir> steps(12, mdir {hdir::East});
            auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, steps, vector<uint16_t> {12}, server->GameTime.GetFrameTime(), timespan {}, start, ipos16 {}, ipos16 {})};
            moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
            server->StartCritterMoving(vehicle, moving, player, 7);
            REQUIRE(wait([&] { return vehicle->GetMoving()->IsHeldByLease(); }));

            // The job of the plan asks for the same grant, and it is the renewal that has to meet the destruction
            BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, 30000);
            (void)WaitForUnlockedServerCondition(server, locked, [] { return false; }, std::chrono::milliseconds {150});
            cover();

            mutate_target = [&] {
                cover();
                server->CrMngr.DestroyCritter(vehicle);
            };

            SendCritterMoveLease(net, server, map->GetId(), vehicle->GetId(), 7, 2000.0f);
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
    BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, int32_t {30000});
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
        BakerTests::OverrideSetting(settings.ServerMovement.UpdatePeriodMs, int32_t {30000});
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
        // Slow enough to be in the first hex when the stop comes, fast enough for the hex the stop names to be within reach
        server->StartCritterMoving(actor, uint16_t {20}, vector<mdir>(3, mdir {hdir::East}), vector<uint16_t> {3}, ipos16 {}, player);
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
    move_callback.HasExplicitResult = true;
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
        auto original_plan {master->GetMoving().hold_ref()};
        on_move = [] { return Entity::EventResult::StopChain; };
        SendCritterMoveLease(test_connection, server, map->GetId(), master->GetId(), 7, 1000.0f, uint16_t {1});
        REQUIRE(wait_move_calls(1));
        CHECK(original_plan->GetLeaseTime() == timespan {std::chrono::duration<float64_t, std::milli> {200.0f}});
        // The player's client gives the refused direction up, so nothing would ever renew it
        CHECK_FALSE(master->IsMoving());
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

        // Keep the short route from finishing naturally while the test waits for the refused arrival report
        server->GameTime.Pause();
        auto resume {scope_exit([&server]() noexcept { safe_call([&server] { server->GameTime.Resume(); }); })};

        start_master_move(uint16_t {400});
        mpos end_hex {master->GetMoving()->GetEndHex()};
        uint64_t moving_revision {master->GetMovingRevision()};
        SendCritterMoveFinished(test_connection, server, map->GetId(), master->GetId(), end_hex, master->GetHex(), ipos16 {}, mdir {});
        REQUIRE(wait_move_calls(1));
        CHECK(master->IsMoving());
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

        vector<mdir> move_steps {vector<mdir>(12, mdir {hdir::East})};
        vector<uint16_t> control_steps {12};
        auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {300}, move_steps, control_steps, server->GameTime.GetFrameTime(), timespan {std::chrono::milliseconds {100}}, start_hex, ipos16 {}, ipos16 {})};
        moving->SetLeaseTime(timespan {std::chrono::milliseconds {200}}, server->GameTime.GetFrameTime());
        // A direction another player holds: the plan of its own one is never sent back to it
        server->StartCritterMoving(cr, moving, nullptr);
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

        timespan catch_up_min {std::chrono::milliseconds {server->Settings->Network.LinkDelayLateMs}};
        timespan catch_up_max {std::chrono::milliseconds {server->Settings->Movement.LateCatchUpMaxMs}};
        auto make_estimator {[&server] { return LinkDelayEstimator {std::chrono::milliseconds {server->Settings->Network.LinkDelayWindowMs}, std::chrono::milliseconds {server->Settings->Network.LinkDelayLateMs}, std::chrono::milliseconds {server->Settings->Network.LinkDelayRebaseMs}}; }};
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
// that hex, so the server cuts it to the edge of its own; an offset inside the hex is the critter's own and stays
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

        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos start_hex {20, 20};
        server->MapMngr.TransferToMap(cr, map, start_hex, mdir {}, std::nullopt);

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
        mpos kept_hex {start_hex};
        ipos16 kept_offset {cr->GetHexOffset()};
        CHECK(kept_offset != ipos16 {});
        CHECK(GeometryHelper::NormalizeHexOffset(kept_hex, kept_offset, map->GetSize()));
        CHECK(kept_hex == start_hex);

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

FO_END_NAMESPACE
