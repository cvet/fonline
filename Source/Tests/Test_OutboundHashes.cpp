// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "OutboundHashes.h"
#include "Properties.h"
#include "PropertiesSerializer.h"
#include "TextPack.h"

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

    OutboundHashCollector collector {meta, vector<string> {}};

    auto collect {[&](ptr<const Property> prop) {
        OutboundRefs refs {};
        collector.CollectPropertyRefs(prop, props.GetRawData(prop), refs);
        CHECK(refs.TextKeys.empty());
        return ToStrings(refs.Hashes);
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

        OutboundRefs refs {};
        collector.CollectRemoteCallRefs(call, data, refs);
        CHECK(ToStrings(refs.Hashes) == set<string> {"ArgName", "ArgKey", "RecordTag", "RecordOwner", "PairHash"});
    }

    SECTION("KnowsTheNamesTheClientHashesItself")
    {
        CHECK(collector.GetClientKnownHashes());
        CHECK_FALSE(collector.GetClientKnownHashes()->contains(meta.Hashes.to_hashed_string("SingleHash").as_hash()));
    }
}

TEST_CASE("OutboundHashCollectorFindsServerTextKeys")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterValueType("TextPackName");
    meta.RegisterValueTypeLayout("TextPackName", {{"Name", "hstring"}});
    meta.RegisterValueType("TextPackKey");
    meta.RegisterValueTypeLayout("TextPackKey", {{"Collection", "TextPackName"}, {"Key1", "hstring"}, {"Key2", "hstring"}, {"Key3", "hstring"}});

    PropertyRegistrar registrar {"OutboundTextEntity", EngineSideKind::ServerSide, &meta.Hashes, &meta};
    auto single {registrar.RegisterProperty({"Common", "TextPackKey", "Single"})};
    auto many {registrar.RegisterProperty({"Common", "TextPackKey[]", "Many"})};
    Properties props {&registrar};

    TextPackKey speech {TextPackKey::FromParts(meta.Hashes, "Dialogs", "Guard", "Speech 1")};
    TextPackKey answer {TextPackKey::FromParts(meta.Hashes, "Dialogs", "Guard", "Speech 1 Answer 2")};
    TextPackKey interface_text {TextPackKey::FromParts(meta.Hashes, "Game", "Inventory")};

    // A key is stored as its collection and three parts, one hash each in field order, the way a remote call writes it
    auto write_key {[](data_writer& writer, TextPackKey key) {
        writer.write<hstring::hash_t>(key.Collection.underlying_value().as_hash());
        writer.write<hstring::hash_t>(key.Key1.as_hash());
        writer.write<hstring::hash_t>(key.Key2.as_hash());
        writer.write<hstring::hash_t>(key.Key3.as_hash());
    }};

    vector<uint8_t> single_data {};
    data_writer single_writer {single_data};
    write_key(single_writer, speech);
    props.SetRawData(single.get(), single_data);

    vector<uint8_t> many_data {};
    data_writer many_writer {many_data};
    write_key(many_writer, interface_text);
    write_key(many_writer, answer);
    props.SetRawData(many.get(), many_data);

    OutboundHashCollector collector {meta, vector<string> {"Dialogs", "Quest"}};

    auto collect {[&](ptr<const Property> prop) {
        OutboundRefs refs {};
        collector.CollectPropertyRefs(prop, props.GetRawData(prop), refs);
        return refs;
    }};

    SECTION("FindsKeysOfServerCollectionsInProperties")
    {
        OutboundRefs single_refs {collect(single.get())};
        CHECK(single_refs.TextKeys == vector<TextPackKey> {speech});
        CHECK(ToStrings(single_refs.Hashes) == set<string> {"Dialogs", "Guard", "Speech 1"});

        OutboundRefs many_refs {collect(many.get())};
        CHECK(many_refs.TextKeys == vector<TextPackKey> {answer});
        CHECK(ToStrings(many_refs.Hashes) == set<string> {"Game", "Inventory", "Dialogs", "Guard", "Speech 1 Answer 2"});
    }

    SECTION("FindsKeysOfServerCollectionsInRemoteCallArguments")
    {
        RemoteCallDesc call {};
        call.Name = meta.Hashes.to_hashed_string("OutboundTextCall");
        call.Args.emplace_back(ArgDesc {.Name = "speech", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = meta.GetBaseType("TextPackKey")}});
        call.Args.emplace_back(ArgDesc {.Name = "answers", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Array, .BaseType = meta.GetBaseType("TextPackKey")}});

        vector<uint8_t> data {};
        data_writer writer {data};
        write_key(writer, speech);
        writer.write<int32_t>(int32_t {2});
        write_key(writer, answer);
        write_key(writer, interface_text);

        OutboundRefs refs {};
        collector.CollectRemoteCallRefs(call, data, refs);
        CHECK(refs.TextKeys == vector<TextPackKey> {speech, answer});
        CHECK(ToStrings(refs.Hashes) == set<string> {"Dialogs", "Guard", "Speech 1", "Speech 1 Answer 2", "Game", "Inventory"});
    }

    SECTION("WithoutServerCollectionsFindsNoKeys")
    {
        OutboundHashCollector plain_collector {meta, vector<string> {}};

        OutboundRefs refs {};
        plain_collector.CollectPropertyRefs(single.get(), props.GetRawData(single.get()), refs);
        CHECK(refs.TextKeys.empty());
        CHECK(ToStrings(refs.Hashes) == set<string> {"Dialogs", "Guard", "Speech 1"});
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
        bool reset_buffer {GENERATE(false, true)};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write(fresh);

        if (reset_buffer) {
            out_buf.ResetBuf();
        }
        else {
            out_buf.AbortMsg();
        }

        CHECK_FALSE(out_buf.GetHashDelivery()->IsKnownByPeer(fresh.as_hash()));
        CHECK(out_buf.IsEmpty());
    }

    SECTION("SendsStringsAgainAfterTheSizeLimitHasRefusedTheirMessage")
    {
        string long_name(64, 'F');
        hstring long_hash {hashes.to_hashed_string(long_name)};
        auto write_message {[&known, &long_hash](NetOutBuffer& buf, size_t size_limit) {
            buf.SetMaxBufLen(size_limit);
            buf.StartMsg(NetMessage::Ping);
            buf.Write(known);
            buf.Write(long_hash);
            buf.EndMsg();
        }};

        NetOutBuffer measured_buf {64};
        measured_buf.SetHashDelivery(safe_alloc::make_unique<NetHashDelivery>(known_hashes));
        write_message(measured_buf, 0);

        // The list has no room for its string, or it leaves too little for the message behind it
        size_t size_limit {GENERATE(false, true) ? measured_buf.GetDataSize() / 2 : measured_buf.GetDataSize() - 1};
        CHECK_THROWS_AS(write_message(out_buf, size_limit), NetBufferException);
        CHECK(out_buf.IsEmpty());
        CHECK_FALSE(out_buf.IsMsgStarted());
        CHECK_FALSE(out_buf.GetHashDelivery()->IsKnownByPeer(long_hash.as_hash()));

        write_message(out_buf, 0);

        auto [messages, delivered] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::Ping});
        CHECK(delivered == vector<string> {long_name});
        CHECK(out_buf.GetHashDelivery()->IsKnownByPeer(long_hash.as_hash()));
    }
}

TEST_CASE("NetTextDelivery")
{
    hash_storage server_hashes {};
    TextPackKey greeting {TextPackKey::FromParts(server_hashes, "Dialogs", "Guard", "Speech 1")};
    TextPackKey farewell {TextPackKey::FromParts(server_hashes, "Dialogs", "Guard", "Speech 2")};
    TextPackKey untranslated {TextPackKey::FromParts(server_hashes, "Dialogs", "Guard", "Speech 3")};

    auto make_texts {[&](string_view greeting_text, string_view farewell_text) {
        TextPack entries {&server_hashes};
        entries.AddStr(greeting, greeting_text);
        entries.AddStr(farewell, farewell_text);
        entries.AddStr(farewell, strex("{} again", farewell_text).str());

        auto texts {safe_alloc::make_shared<TextPack>(&server_hashes)};
        texts->Merge(entries);
        return shared_ptr<const TextPack> {std::move(texts)};
    }};

    shared_ptr<const TextPack> engl {make_texts("Halt", "Move along")};
    shared_ptr<const TextPack> russ {make_texts("Stoi", "Prohodi")};

    NetOutBuffer out_buf {64};
    out_buf.SetHashDelivery(safe_alloc::make_unique<NetHashDelivery>(safe_alloc::make_shared<unordered_set<hstring::hash_t>>()));
    out_buf.SetTextDelivery(safe_alloc::make_unique<NetTextDelivery>(engl));

    // The peer resolves hashes through its own storage, so a TextList read before its HashList fails
    hash_storage client_hashes {};
    TextPack client_texts {&client_hashes};
    TextPackKey client_greeting {TextPackKey::FromParts(client_hashes, "Dialogs", "Guard", "Speech 1")};
    TextPackKey client_farewell {TextPackKey::FromParts(client_hashes, "Dialogs", "Guard", "Speech 2")};

    auto send_ping {[&](std::initializer_list<TextPackKey> keys) {
        out_buf.StartMsg(NetMessage::Ping);

        for (TextPackKey key : keys) {
            out_buf.NoteText(key);
        }

        out_buf.Write(int32_t {7});
        out_buf.EndMsg();
    }};

    auto read_messages {[&]() {
        NetInBuffer in_buf {64};
        in_buf.AddData(out_buf.GetData());
        out_buf.ResetBuf();
        vector<NetMessage> messages {};
        vector<bool> replaces {};

        while (in_buf.NeedProcess()) {
            NetMessage msg {in_buf.ReadMsg()};
            messages.emplace_back(msg);

            if (msg == NetMessage::HashList) {
                uint32_t count {in_buf.Read<uint32_t>()};

                for (uint32_t i {0}; i < count; i++) {
                    (void)client_hashes.to_hashed_string(in_buf.Read<string>());
                }
            }
            else if (msg == NetMessage::TextList) {
                TextPack texts {&client_hashes};
                bool replace {ReadTextList(in_buf, client_hashes, texts)};
                replaces.emplace_back(replace);

                if (replace) {
                    client_texts.Clear();
                }

                client_texts.Merge(texts);
            }
            else {
                CHECK(in_buf.Read<int32_t>() == 7);
            }

            in_buf.ShrinkReadBuf();
        }

        return pair {messages, replaces};
    }};

    SECTION("DeliversEntriesAheadOfTheirMessageOnce")
    {
        send_ping({greeting, farewell, greeting});
        send_ping({farewell});

        auto [messages, replaces] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::TextList, NetMessage::Ping, NetMessage::Ping});
        CHECK(replaces == vector<bool> {false});
        CHECK(client_texts.GetText(client_greeting, 0) == "Halt");
        CHECK(client_texts.GetTextCount(client_farewell) == 2);
        CHECK(client_texts.GetText(client_farewell, 1) == "Move along again");
    }

    SECTION("AnEntryWithoutTextTravelsEmpty")
    {
        send_ping({untranslated});

        auto [messages, replaces] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::TextList, NetMessage::Ping});
        CHECK(client_texts.GetSize() == 0);
    }

    SECTION("ForgetsEntriesOfAnAbortedMessage")
    {
        bool reset_buffer {GENERATE(false, true)};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.NoteText(farewell);

        if (reset_buffer) {
            out_buf.ResetBuf();
        }
        else {
            out_buf.AbortMsg();
        }

        CHECK(out_buf.IsEmpty());

        send_ping({greeting});

        auto [messages, replaces] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::TextList, NetMessage::Ping});
        CHECK(client_texts.GetText(client_greeting, 0) == "Halt");
        CHECK(client_texts.GetTextCount(client_farewell) == 0);
    }

    SECTION("SendsEntriesAgainAfterTheSizeLimitHasRefusedTheirMessage")
    {
        send_ping({greeting});
        size_t full_size {out_buf.GetDataSize()};
        out_buf.ResetBuf();
        out_buf.SetHashDelivery(safe_alloc::make_unique<NetHashDelivery>(safe_alloc::make_shared<unordered_set<hstring::hash_t>>()));
        out_buf.SetTextDelivery(safe_alloc::make_unique<NetTextDelivery>(engl));

        // The first limit has no room for the message behind its text, the second one none for both behind the hashes
        for (size_t size_limit : {full_size / 2, full_size - 1}) {
            out_buf.SetMaxBufLen(size_limit);
            CHECK_THROWS_AS(send_ping({greeting}), NetBufferException);
            CHECK(out_buf.IsEmpty());
            CHECK_FALSE(out_buf.IsMsgStarted());
        }

        out_buf.SetMaxBufLen(0);
        send_ping({greeting});

        auto [messages, replaces] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::HashList, NetMessage::TextList, NetMessage::Ping});
        CHECK(client_texts.GetText(client_greeting, 0) == "Halt");
    }

    SECTION("LanguageChangeReplacesEveryDeliveredEntry")
    {
        send_ping({greeting, farewell});
        (void)read_messages();

        out_buf.ChangeTexts(russ);
        auto [messages, replaces] {read_messages()};
        CHECK(messages == vector<NetMessage> {NetMessage::TextList});
        CHECK(replaces == vector<bool> {true});
        CHECK(client_texts.GetText(client_greeting, 0) == "Stoi");
        CHECK(client_texts.GetTextCount(client_farewell) == 2);
        CHECK(client_texts.GetText(client_farewell, 0) == "Prohodi");

        // Later entries come in the new language, and the same language changes nothing
        out_buf.ChangeTexts(russ);
        CHECK(out_buf.IsEmpty());
    }

    SECTION("LanguageChangeBeforeAnyDeliverySendsNothing")
    {
        out_buf.ChangeTexts(russ);
        CHECK(out_buf.IsEmpty());

        send_ping({greeting});
        (void)read_messages();
        CHECK(client_texts.GetText(client_greeting, 0) == "Stoi");
    }
}

FO_END_NAMESPACE
