// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "OutboundHashes.h"
#include "Properties.h"
#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

static auto ToStrings(const vector<hstring>& hashes) -> set<string>
{
    set<string> strings {};

    for (hstring value : hashes) {
        strings.emplace(value.as_str());
    }

    return strings;
}

TEST_CASE("OutboundHashCollector")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterValueType("HashPair");
    meta.RegisterValueTypeLayout("HashPair", {{"First", "hstring"}, {"Count", "int64"}});
    meta.RegisterRefType("HashRecord");
    meta.RegisterRefTypeLayout("HashRecord", {{"Label", "string"}, {"Tags", "hstring[]"}, {"Owner", "hstring"}});
    meta.RegisterRefType("PlainRecord");
    meta.RegisterRefTypeLayout("PlainRecord", {{"Label", "string"}, {"Count", "int32"}});

    PropertyRegistrar registrar {"OutboundHashEntity", EngineSideKind::ServerSide, &meta.Hashes, &meta};
    auto single {registrar.RegisterProperty({"Common", "hstring", "Single"})};
    auto many {registrar.RegisterProperty({"Common", "hstring[]", "Many"})};
    auto keyed {registrar.RegisterProperty({"Common", "hstring=>int32", "Keyed"})};
    auto record {registrar.RegisterProperty({"Common", "HashRecord", "Record"})};
    auto records {registrar.RegisterProperty({"Common", "HashRecord[]", "Records"})};
    auto plain {registrar.RegisterProperty({"Common", "PlainRecord", "Plain"})};
    Properties props {&registrar};

    auto load {[&](ptr<const Property> prop, const AnyData::Value& value) { PropertiesSerializer::LoadPropertyFromValue(&props, prop, value, meta.Hashes, meta); }};

    auto make_record {[](string_view label, std::initializer_list<string_view> tags, string_view owner) {
        AnyData::Array tag_values {};

        for (string_view tag : tags) {
            tag_values.EmplaceBack(string(tag));
        }

        AnyData::Dict value {};
        value.Emplace("Label", AnyData::Value {string(label)});
        value.Emplace("Tags", AnyData::Value {std::move(tag_values)});
        value.Emplace("Owner", AnyData::Value {string(owner)});
        return AnyData::Value {std::move(value)};
    }};

    load(single.get(), AnyData::Value {string {"SingleHash"}});

    AnyData::Array many_values {};
    many_values.EmplaceBack(string {"FirstOfMany"});
    many_values.EmplaceBack(string {"SecondOfMany"});
    load(many.get(), AnyData::Value {std::move(many_values)});

    AnyData::Dict keyed_values {};
    keyed_values.Emplace("KeyHash", AnyData::Value {int64_t {5}});
    load(keyed.get(), AnyData::Value {std::move(keyed_values)});

    load(record.get(), make_record("not a hash", {"RecordTag"}, "RecordOwner"));

    AnyData::Array record_values {};
    record_values.EmplaceBack(make_record("first", {"ListTagA", "ListTagB"}, ""));
    record_values.EmplaceBack(make_record("second", {}, "ListOwner"));
    load(records.get(), AnyData::Value {std::move(record_values)});

    OutboundHashCollector collector {meta};

    auto collect {[&](ptr<const Property> prop) {
        vector<hstring> hashes {};
        collector.CollectPropertyHashes(prop, props.GetRawData(prop), hashes);
        return ToStrings(hashes);
    }};

    SECTION("FindsHashesInEveryPropertyShape")
    {
        CHECK(collect(single.get()) == set<string> {"SingleHash"});
        CHECK(collect(many.get()) == set<string> {"FirstOfMany", "SecondOfMany"});
        CHECK(collect(keyed.get()) == set<string> {"KeyHash"});
        CHECK(collect(record.get()) == set<string> {"RecordTag", "RecordOwner"});
        CHECK(collect(records.get()) == set<string> {"ListTagA", "ListTagB", "ListOwner"});
        CHECK(collect(plain.get()).empty());
    }

    SECTION("FindsHashesInRemoteCallArguments")
    {
        const BaseTypeDesc& hstring_type {meta.GetBaseType("hstring")};
        const BaseTypeDesc& int_type {meta.GetBaseType("int32")};
        const BaseTypeDesc& record_type {meta.GetBaseType("HashRecord")};
        const BaseTypeDesc& pair_type {meta.GetBaseType("HashPair")};

        RemoteCallDesc call {};
        call.Name = meta.Hashes.to_hashed_string("OutboundCall");
        call.Args.emplace_back(ArgDesc {.Name = "name", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = hstring_type}});
        call.Args.emplace_back(ArgDesc {.Name = "counts", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Dict, .BaseType = int_type, .KeyType = hstring_type}});
        call.Args.emplace_back(ArgDesc {.Name = "record", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = record_type}});
        call.Args.emplace_back(ArgDesc {.Name = "pair", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = pair_type}});

        auto record_raw {props.GetRawData(record.get())};

        vector<uint8_t> data {};
        data_writer writer {data};
        writer.write<hstring::hash_t>(meta.Hashes.to_hashed_string("ArgName").as_hash());
        writer.write<int32_t>(int32_t {1});
        writer.write<hstring::hash_t>(meta.Hashes.to_hashed_string("ArgKey").as_hash());
        writer.write<int32_t>(int32_t {9});
        writer.write<uint32_t>(numeric_cast<uint32_t>(record_raw.size()));
        writer.write_bytes({record_raw.data(), record_raw.size()});
        writer.write<hstring::hash_t>(meta.Hashes.to_hashed_string("PairHash").as_hash());
        writer.write<int64_t>(int64_t {3});

        vector<hstring> hashes {};
        collector.CollectRemoteCallHashes(call, data, hashes);
        CHECK(ToStrings(hashes) == set<string> {"ArgName", "ArgKey", "RecordTag", "RecordOwner", "PairHash"});
    }

    SECTION("KnowsTheNamesTheClientHashesItself")
    {
        CHECK(collector.GetClientKnownHashes());
        CHECK_FALSE(collector.GetClientKnownHashes()->contains(meta.Hashes.to_hashed_string("SingleHash").as_hash()));
    }
}

TEST_CASE("NetHashDelivery")
{
    hash_storage hashes {};
    hstring known {hashes.to_hashed_string("KnownByPeer")};
    hstring fresh {hashes.to_hashed_string("FreshHash")};
    auto known_hashes {safe_alloc::make_shared<unordered_set<hstring::hash_t>>()};
    known_hashes->emplace(known.as_hash());

    NetOutBuffer out_buf {64};
    out_buf.SetHashDelivery(safe_alloc::make_unique<NetHashDelivery>(known_hashes));

    auto read_messages {[&]() {
        NetInBuffer in_buf {64};
        in_buf.AddData(out_buf.GetData());
        vector<NetMessage> messages {};
        vector<string> delivered {};

        while (in_buf.NeedProcess()) {
            NetMessage msg {in_buf.ReadMsg()};
            messages.emplace_back(msg);

            if (msg == NetMessage::HashList) {
                uint32_t count {in_buf.Read<uint32_t>()};

                for (uint32_t i {0}; i < count; i++) {
                    delivered.emplace_back(in_buf.Read<string>());
                }
            }
            else {
                (void)in_buf.Read<hstring::hash_t>();
                (void)in_buf.Read<hstring::hash_t>();
            }

            in_buf.ShrinkReadBuf();
        }

        return pair {messages, delivered};
    }};

    SECTION("DeliversUnknownStringsAheadOfTheirMessageOnce")
    {
        for (int32_t i {0}; i < 2; i++) {
            out_buf.StartMsg(NetMessage::Ping);
            out_buf.Write(known);
            out_buf.Write(fresh);
            out_buf.EndMsg();
        }

        auto [messages, delivered] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::Ping, NetMessage::Ping});
        CHECK(delivered == vector<string> {"FreshHash"});
        CHECK(out_buf.GetHashDelivery()->IsKnownByPeer(fresh.as_hash()));
    }

    SECTION("ForgetsStringsOfAnAbortedMessage")
    {
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write(fresh);
        out_buf.AbortMsg();

        CHECK_FALSE(out_buf.GetHashDelivery()->IsKnownByPeer(fresh.as_hash()));
        CHECK(out_buf.IsEmpty());
    }
}

FO_END_NAMESPACE
