// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ClientDataValidation.h"
#include "DataSerialization.h"
#include "EngineBase.h"
#include "PropertiesSerializer.h"
#include "RemoteCallWire.h"

FO_BEGIN_NAMESPACE

static auto MakeSimpleArg(const BaseTypeDesc& type, string_view name = "value") -> ArgDesc
{
    return ArgDesc {.Name = string(name), .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = type}};
}

static auto MakeArrayArg(const BaseTypeDesc& type, string_view name = "values") -> ArgDesc
{
    return ArgDesc {.Name = string(name), .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Array, .BaseType = type}};
}

static auto MakeDictOfArrayArg(const BaseTypeDesc& key_type, const BaseTypeDesc& value_type, string_view name = "values") -> ArgDesc
{
    return ArgDesc {.Name = string(name), .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::DictOfArray, .BaseType = value_type, .KeyType = key_type}};
}

static auto MakeRemoteCall(EngineMetadata& meta, std::initializer_list<ArgDesc> args) -> RemoteCallDesc
{
    RemoteCallDesc call {};
    call.Name = meta.Hashes.to_hashed_string("TestCall");
    call.Args.assign(args.begin(), args.end());
    return call;
}

static auto MakeRefTypeRawData(EngineMetadata& meta, string_view ref_type_name, const AnyData::Value& value) -> vector<uint8_t>
{
    PropertyRegistrar registrar {"ClientDataValidationEntity", EngineSideKind::ServerSide, &meta.Hashes, &meta};
    auto prop {registrar.RegisterProperty({"Common", ref_type_name, "Value"})};
    Properties props {&registrar};
    PropertiesSerializer::LoadPropertyFromValue(&props, prop.get(), value, meta.Hashes, meta);

    auto raw_data {props.GetRawData(prop.get())};
    return {raw_data.begin(), raw_data.end()};
}

static void WriteRefTypePayload(data_writer& writer, const vector<uint8_t>& raw_data)
{
    writer.write<uint32_t>(numeric_cast<uint32_t>(raw_data.size()));

    if (!raw_data.empty()) {
        writer.write_bytes({raw_data.data(), raw_data.size()});
    }
}

TEST_CASE("ClientDataValidation")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterEnumGroup("TestEnum", "int32", {{"None", 0}, {"Value", 1}});
    meta.RegisterEnumGroup("TestEnumU16", "uint16", {{"None", 0}, {"Value", 1}, {"Top", 65535}});
    meta.RegisterEnumGroup("TestEnumU8", "uint8", {{"None", 0}, {"Value", 1}, {"Top", 255}});
    meta.RegisterValueType("TestStruct");
    meta.RegisterValueTypeLayout("TestStruct", {{"Number", "float32"}, {"Flag", "bool"}, {"Spare", "uint8"}, {"Tail", "uint16"}});
    meta.RegisterRefType("TestRefType");
    meta.RegisterRefTypeLayout("TestRefType", {{"Numbers", "int32[]"}, {"Label", "string"}, {"Mode", "TestEnum"}});
    meta.RegisterRefType("EnumRefType");
    meta.RegisterRefTypeLayout("EnumRefType", {{"State", "TestEnum"}});
    meta.RegisterRefType("NestedRefType");
    meta.RegisterRefTypeLayout("NestedRefType", {{"Inner", "TestRefType"}, {"Status", "EnumRefType"}, {"Label", "string"}});

    const BaseTypeDesc& string_type {meta.GetBaseType("string")};
    const BaseTypeDesc& enum_type {meta.GetBaseType("TestEnum")};
    const BaseTypeDesc& float_type {meta.GetBaseType("float32")};
    const BaseTypeDesc& hstring_type {meta.GetBaseType("hstring")};
    const BaseTypeDesc& int_type {meta.GetBaseType("int32")};
    const BaseTypeDesc& uint16_type {meta.GetBaseType("uint16")};
    const BaseTypeDesc& bool_type {meta.GetBaseType("bool")};
    const BaseTypeDesc& struct_type {meta.GetBaseType("TestStruct")};
    const BaseTypeDesc& ref_type {meta.GetBaseType("TestRefType")};
    const BaseTypeDesc& enum_ref_type {meta.GetBaseType("EnumRefType")};
    const BaseTypeDesc& nested_ref_type {meta.GetBaseType("NestedRefType")};
    hstring known_hash {meta.Hashes.to_hashed_string("KnownHash")};

    SECTION("Calculates minimum remote call wire sizes")
    {
        CHECK(GetRemoteCallSimpleValueMinWireSize(int_type) == sizeof(int32_t));
        CHECK(GetRemoteCallSimpleValueMinWireSize(string_type) == sizeof(uint32_t));
        CHECK(GetRemoteCallSimpleValueMinWireSize(hstring_type) == sizeof(hstring::hash_t));
        CHECK(GetRemoteCallSimpleValueMinWireSize(ref_type) == sizeof(uint32_t));
        CHECK(GetRemoteCallSimpleValueMinWireSize(struct_type) == sizeof(float32_t) + sizeof(uint8_t) + sizeof(uint8_t) + sizeof(uint16_t));
    }

    SECTION("Accepts valid nested payload")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(string_type, "text"), MakeSimpleArg(enum_type, "enum_value"), MakeSimpleArg(float_type, "float_value"), MakeSimpleArg(hstring_type, "hash_value"), MakeArrayArg(int_type, "numbers"), MakeDictOfArrayArg(hstring_type, uint16_type, "mapped_values"), MakeSimpleArg(struct_type, "packed_struct")})};

        vector<uint8_t> data {};
        data_writer writer {data};
        string text {"text"};
        uint16_t first_uint16 {7};
        uint16_t second_uint16 {8};
        uint8_t true_bool {1};

        writer.write<int32_t>(numeric_cast<int32_t>(text.length()));
        writer.write_string_bytes(text);
        writer.write<int32_t>(1);
        writer.write<float32_t>(42.0f);
        writer.write<hstring::hash_t>(known_hash.as_hash());
        writer.write<int32_t>(2);
        writer.write<int32_t>(10);
        writer.write<int32_t>(20);
        writer.write<int32_t>(1);
        writer.write<hstring::hash_t>(known_hash.as_hash());
        writer.write<int32_t>(2);
        writer.write<uint16_t>(first_uint16);
        writer.write<uint16_t>(second_uint16);
        writer.write<float32_t>(3.5f);
        writer.write<uint8_t>(true_bool);
        writer.write<uint8_t>(uint8_t {0});
        writer.write<uint16_t>(uint16_t {0});

        CHECK_NOTHROW(ValidateInboundRemoteCallData(call, data, meta));
    }

    SECTION("Rejects payload and collection above structural remote call limits")
    {
        RemoteCallDesc payload_limited_call {MakeRemoteCall(meta, {MakeSimpleArg(int_type)})};
        payload_limited_call.MaxPayloadSize = sizeof(int32_t) - 1;
        vector<uint8_t> scalar_data {};
        data_writer scalar_writer {scalar_data};
        scalar_writer.write<int32_t>(42);
        CHECK_THROWS_AS(ValidateInboundRemoteCallData(payload_limited_call, scalar_data, meta), ClientDataValidationException);

        RemoteCallDesc collection_limited_call {MakeRemoteCall(meta, {MakeArrayArg(int_type)})};
        collection_limited_call.MaxCollectionSize = 2;
        vector<uint8_t> array_data {};
        data_writer array_writer {array_data};
        array_writer.write<int32_t>(3);
        array_writer.write<int32_t>(1);
        array_writer.write<int32_t>(2);
        array_writer.write<int32_t>(3);
        CHECK_THROWS_AS(ValidateInboundRemoteCallData(collection_limited_call, array_data, meta), ClientDataValidationException);
    }

    SECTION("Rejects invalid UTF-8 strings")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(string_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        const uint8_t bytes[] {0xC3, 0x28};

        writer.write<int32_t>(2);
        writer.write_bytes({bytes, std::size(bytes)});

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects strings with embedded NUL")
    {
        // 'a','b','\0','c' is valid UTF-8 but an embedded NUL is never legitimate client text
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(string_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        const uint8_t bytes[] {'a', 'b', 0x00, 'c'};

        writer.write<int32_t>(4);
        writer.write_bytes({bytes, std::size(bytes)});

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects hostile remote call length and count prefixes")
    {
        int32_t hostile_size {std::numeric_limits<int32_t>::max()};

        {
            RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(string_type)})};
            vector<uint8_t> data {};
            data_writer writer {data};
            writer.write<int32_t>(hostile_size);

            CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
        }

        {
            RemoteCallDesc call {MakeRemoteCall(meta, {MakeArrayArg(int_type)})};
            vector<uint8_t> data {};
            data_writer writer {data};
            writer.write<int32_t>(hostile_size);

            CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
        }

        {
            StructLayoutDesc empty_layout {};
            BaseTypeDesc empty_struct_type {.Name = "EmptyStruct", .IsStruct = true, .StructLayout = &empty_layout};
            RemoteCallDesc call {MakeRemoteCall(meta, {MakeArrayArg(empty_struct_type)})};
            vector<uint8_t> data {};
            data_writer writer {data};
            writer.write<int32_t>(hostile_size);

            CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
        }

        {
            ArgDesc dict_arg {.Name = "values", .Type = ComplexTypeDesc {.Kind = ComplexTypeKind::Dict, .BaseType = int_type, .KeyType = int_type}};
            RemoteCallDesc call {MakeRemoteCall(meta, {dict_arg})};
            vector<uint8_t> data {};
            data_writer writer {data};
            writer.write<int32_t>(hostile_size);

            CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
        }

        {
            RemoteCallDesc call {MakeRemoteCall(meta, {MakeDictOfArrayArg(int_type, int_type)})};
            vector<uint8_t> data {};
            data_writer writer {data};
            writer.write<int32_t>(1);
            writer.write<int32_t>(10);
            writer.write<int32_t>(hostile_size);

            CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
        }
    }

    SECTION("Rejects invalid enum values")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(enum_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<int32_t>(77);

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Accepts enum payloads sized to underlying type")
    {
        const BaseTypeDesc& enum_u16 {meta.GetBaseType("TestEnumU16")};
        const BaseTypeDesc& enum_u8 {meta.GetBaseType("TestEnumU8")};

        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(enum_u16, "u16"), MakeSimpleArg(enum_u8, "u8")})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<uint16_t>(uint16_t {65535});
        writer.write<uint8_t>(uint8_t {255});

        CHECK_NOTHROW(ValidateInboundRemoteCallData(call, data, meta));
    }

    SECTION("Rejects invalid uint16 enum value at underlying size")
    {
        const BaseTypeDesc& enum_u16 {meta.GetBaseType("TestEnumU16")};
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(enum_u16)})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<uint16_t>(uint16_t {7777});

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects truncated uint16 enum payload")
    {
        const BaseTypeDesc& enum_u16 {meta.GetBaseType("TestEnumU16")};
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(enum_u16)})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<uint8_t>(uint8_t {0});

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects non finite floats inside arrays")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeArrayArg(float_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<int32_t>(2);
        writer.write<float32_t>(1.0f);
        writer.write<float32_t>(std::numeric_limits<float32_t>::infinity());

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects unknown hashed strings")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(hstring_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        hstring::hash_t unknown_hash {hashing::detail::hash_bytes("MissingHash", 11)};

        writer.write<hstring::hash_t>(unknown_hash);

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects invalid bool values")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(bool_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        uint8_t invalid_bool {2};

        writer.write<uint8_t>(invalid_bool);

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects truncated nested collections")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeDictOfArrayArg(hstring_type, uint16_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        uint16_t first_uint16 {7};

        writer.write<int32_t>(1);
        writer.write<hstring::hash_t>(known_hash.as_hash());
        writer.write<int32_t>(2);
        writer.write<uint16_t>(first_uint16);

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Accepts valid ref type payloads and collections")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(ref_type, "snapshot"), MakeArrayArg(ref_type, "history"), MakeDictOfArrayArg(int_type, ref_type, "groups")})};

        auto make_full_snapshot {[] {
            AnyData::Array numbers {};
            numbers.EmplaceBack(int64_t {10});
            numbers.EmplaceBack(int64_t {20});

            AnyData::Dict snapshot {};
            snapshot.Emplace("Numbers", AnyData::Value {std::move(numbers)});
            snapshot.Emplace("Label", AnyData::Value {string {"alpha"}});
            snapshot.Emplace("Mode", AnyData::Value {string {"Value"}});
            return AnyData::Value {std::move(snapshot)};
        }};

        auto make_sparse_snapshot {[] {
            AnyData::Dict snapshot {};
            snapshot.Emplace("Label", AnyData::Value {string {"tail"}});
            return AnyData::Value {std::move(snapshot)};
        }};

        auto full_raw {MakeRefTypeRawData(meta, "TestRefType", make_full_snapshot())};
        auto sparse_raw {MakeRefTypeRawData(meta, "TestRefType", make_sparse_snapshot())};

        vector<uint8_t> data {};
        data_writer writer {data};

        WriteRefTypePayload(writer, full_raw);

        writer.write<int32_t>(2);
        WriteRefTypePayload(writer, full_raw);
        WriteRefTypePayload(writer, sparse_raw);

        writer.write<int32_t>(1);
        writer.write<int32_t>(7);
        writer.write<int32_t>(2);
        WriteRefTypePayload(writer, sparse_raw);
        WriteRefTypePayload(writer, full_raw);

        CHECK_NOTHROW(ValidateInboundRemoteCallData(call, data, meta));
    }

    SECTION("Accepts nested ref type payloads and collections")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(nested_ref_type, "snapshot"), MakeArrayArg(nested_ref_type, "history"), MakeDictOfArrayArg(int_type, nested_ref_type, "groups")})};

        auto make_inner_snapshot {[] {
            AnyData::Array numbers {};
            numbers.EmplaceBack(int64_t {10});
            numbers.EmplaceBack(int64_t {20});

            AnyData::Dict snapshot {};
            snapshot.Emplace("Numbers", AnyData::Value {std::move(numbers)});
            snapshot.Emplace("Label", AnyData::Value {string {"alpha"}});
            snapshot.Emplace("Mode", AnyData::Value {string {"Value"}});
            return AnyData::Value {std::move(snapshot)};
        }};

        auto make_status {[] {
            AnyData::Dict status {};
            status.Emplace("State", AnyData::Value {string {"Value"}});
            return AnyData::Value {std::move(status)};
        }};

        auto make_full_snapshot {[&] {
            AnyData::Dict snapshot {};
            snapshot.Emplace("Inner", make_inner_snapshot());
            snapshot.Emplace("Status", make_status());
            snapshot.Emplace("Label", AnyData::Value {string {"outer"}});
            return AnyData::Value {std::move(snapshot)};
        }};

        auto make_sparse_snapshot {[] {
            AnyData::Dict snapshot {};
            snapshot.Emplace("Label", AnyData::Value {string {"tail"}});
            return AnyData::Value {std::move(snapshot)};
        }};

        auto full_raw {MakeRefTypeRawData(meta, "NestedRefType", make_full_snapshot())};
        auto sparse_raw {MakeRefTypeRawData(meta, "NestedRefType", make_sparse_snapshot())};

        vector<uint8_t> data {};
        data_writer writer {data};

        WriteRefTypePayload(writer, full_raw);

        writer.write<int32_t>(2);
        WriteRefTypePayload(writer, full_raw);
        WriteRefTypePayload(writer, sparse_raw);

        writer.write<int32_t>(1);
        writer.write<int32_t>(7);
        writer.write<int32_t>(2);
        WriteRefTypePayload(writer, sparse_raw);
        WriteRefTypePayload(writer, full_raw);

        CHECK_NOTHROW(ValidateInboundRemoteCallData(call, data, meta));
    }

    SECTION("Accepts empty ref type collections")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeArrayArg(ref_type, "history"), MakeDictOfArrayArg(int_type, ref_type, "groups")})};
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<int32_t>(0);
        writer.write<int32_t>(0);

        CHECK_NOTHROW(ValidateInboundRemoteCallData(call, data, meta));
    }

    SECTION("Rejects invalid ref type field payloads")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(enum_ref_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        uint32_t raw_size {sizeof(uint32_t) + sizeof(int32_t)};
        uint32_t field_size {sizeof(int32_t)};
        int32_t invalid_enum {77};

        writer.write<uint32_t>(raw_size);
        writer.write<uint32_t>(field_size);
        writer.write<int32_t>(invalid_enum);

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }

    SECTION("Rejects truncated ref type payloads inside arrays")
    {
        RemoteCallDesc call {MakeRemoteCall(meta, {MakeArrayArg(ref_type)})};
        vector<uint8_t> data {};
        data_writer writer {data};
        AnyData::Dict snapshot {};
        snapshot.Emplace("Label", AnyData::Value {string {"one"}});
        auto full_raw {MakeRefTypeRawData(meta, "TestRefType", AnyData::Value {std::move(snapshot)})};

        writer.write<int32_t>(2);
        WriteRefTypePayload(writer, full_raw);
        writer.write<uint32_t>(numeric_cast<uint32_t>(full_raw.size()));
        writer.write_bytes({full_raw.data(), full_raw.size() - 1});

        CHECK_THROWS_AS(ValidateInboundRemoteCallData(call, data, meta), ClientDataValidationException);
    }
}

TEST_CASE("ClientDataValidationPropertyBlobPadding")
{
    // Property raw blobs keep interior items aligned with zero padding; the inbound validator must
    // accept well-formed aligned blobs and reject untrusted payloads with non-zero padding bytes
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);

    PropertyRegistrar registrar {"PropertyBlobEntity", EngineSideKind::ServerSide, &meta.Hashes, &meta};
    auto str_arr_prop {registrar.RegisterProperty({"Common", "string[]", "StrArr", "Mutable", "PublicSync"})};
    auto wide_dict_prop {registrar.RegisterProperty({"Common", "uint8=>int64", "WideDict", "Mutable", "PublicSync"})};

    Properties props {&registrar};

    // string[] {"a", "bc"}: count@0, len@4, 'a'@8, zero padding 9..12, len@12, "bc"@16..18
    props.SetValue(str_arr_prop.get(), vector<string> {"a", "bc"});

    vector<uint8_t> str_arr_data {};
    {
        auto raw_data {props.GetRawData(str_arr_prop.get())};
        REQUIRE(raw_data.size() == 18);
        str_arr_data.assign(raw_data.begin(), raw_data.end());
    }

    CHECK_NOTHROW(ValidateInboundPropertyData(str_arr_prop.get(), str_arr_data, meta));

    str_arr_data[9] = 0xFF;
    CHECK_THROWS_AS(ValidateInboundPropertyData(str_arr_prop.get(), str_arr_data, meta), ClientDataValidationException);

    // dict<uint8, int64>: key@0, zero padding 1..8, value@8..16
    auto wide_dict_value {[]() {
        AnyData::Dict dict {};
        dict.Emplace("1", int64_t {0x1111111111111111});
        return AnyData::Value {std::move(dict)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, wide_dict_prop.get(), wide_dict_value, meta.Hashes, meta);

    vector<uint8_t> wide_dict_data {};
    {
        auto raw_data {props.GetRawData(wide_dict_prop.get())};
        REQUIRE(raw_data.size() == 16);
        wide_dict_data.assign(raw_data.begin(), raw_data.end());
    }

    CHECK_NOTHROW(ValidateInboundPropertyData(wide_dict_prop.get(), wide_dict_data, meta));

    wide_dict_data[3] = 1;
    CHECK_THROWS_AS(ValidateInboundPropertyData(wide_dict_prop.get(), wide_dict_data, meta), ClientDataValidationException);
}

TEST_CASE("ClientDataValidationFuzz")
{
    // However the wire is mangled, the validator must accept or throw a known exception, never read out of bounds
    // or hang; a deterministic generator keeps the run reproducible
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterEnumGroup("TestEnum", "int32", {{"None", 0}, {"Value", 1}});
    meta.RegisterValueType("TestStruct");
    meta.RegisterValueTypeLayout("TestStruct", {{"Number", "float32"}, {"Flag", "bool"}, {"Spare", "uint8"}, {"Tail", "uint16"}});
    meta.RegisterRefType("TestRefType");
    meta.RegisterRefTypeLayout("TestRefType", {{"Numbers", "int32[]"}, {"Label", "string"}, {"Mode", "TestEnum"}});

    const BaseTypeDesc& string_type {meta.GetBaseType("string")};
    const BaseTypeDesc& enum_type {meta.GetBaseType("TestEnum")};
    const BaseTypeDesc& int_type {meta.GetBaseType("int32")};
    const BaseTypeDesc& struct_type {meta.GetBaseType("TestStruct")};
    const BaseTypeDesc& ref_type {meta.GetBaseType("TestRefType")};

    RemoteCallDesc call {MakeRemoteCall(meta, {MakeSimpleArg(string_type, "text"), MakeArrayArg(int_type, "numbers"), MakeSimpleArg(enum_type, "mode"), MakeSimpleArg(struct_type, "packed"), MakeSimpleArg(ref_type, "snapshot")})};

    auto build_valid {[&]() {
        AnyData::Array numbers {};
        numbers.EmplaceBack(int64_t {10});
        numbers.EmplaceBack(int64_t {20});
        AnyData::Dict snapshot {};
        snapshot.Emplace("Numbers", AnyData::Value {std::move(numbers)});
        snapshot.Emplace("Label", AnyData::Value {string {"alpha"}});
        snapshot.Emplace("Mode", AnyData::Value {string {"Value"}});
        auto ref_raw {MakeRefTypeRawData(meta, "TestRefType", AnyData::Value {std::move(snapshot)})};

        vector<uint8_t> data {};
        data_writer writer {data};
        string text {"hello"};
        writer.write<int32_t>(numeric_cast<int32_t>(text.length()));
        writer.write_string_bytes(text);
        writer.write<int32_t>(3); // int array element count
        writer.write<int32_t>(1);
        writer.write<int32_t>(2);
        writer.write<int32_t>(3);
        writer.write<int32_t>(1); // enum value "Value"
        writer.write<float32_t>(2.5f); // struct Number
        writer.write<uint8_t>(uint8_t {1}); // struct Flag
        writer.write<uint8_t>(uint8_t {0}); // struct Spare
        writer.write<uint16_t>(uint16_t {0}); // struct Tail
        WriteRefTypePayload(writer, ref_raw);
        return data;
    }};

    auto valid {build_valid()};
    CHECK_NOTHROW(ValidateInboundRemoteCallData(call, valid, meta));

    uint32_t rng {0xABCDEF01};
    auto next {[&rng]() {
        rng = rng * 1664525U + 1013904223U;
        return rng;
    }};

    constexpr int iterations {4000};
    int accepted {0};
    int rejected {0};

    for (int iter {0}; iter < iterations; iter++) {
        vector<uint8_t> data {valid};

        if (iter % 5 == 0 && !data.empty()) {
            data.resize(next() % data.size()); // truncate
        }
        if (!data.empty()) {
            int32_t flips {static_cast<int32_t>(next() % 3) + 1};

            for (int f {0}; f < flips; f++) {
                data[next() % data.size()] ^= static_cast<uint8_t>(1U << (next() % 8));
            }
        }

        try {
            ValidateInboundRemoteCallData(call, data, meta);
            accepted++;
        }
        catch (const std::exception&) {
            rejected++;
        }
    }

    CHECK(rejected > 0); // corruption is actually detected
    CHECK(accepted + rejected == iterations);
}

TEST_CASE("RemoteCallStructFieldStorage", "[network]")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterValueType("HashWrapper");
    meta.RegisterValueTypeLayout("HashWrapper", {{"Value", "hstring"}});
    meta.RegisterValueType("NestedHashes");
    meta.RegisterValueTypeLayout("NestedHashes", {{"First", "HashWrapper"}, {"Second", "hstring"}});
    const BaseTypeDesc& type {meta.GetBaseType("NestedHashes")};
    hstring first {meta.Hashes.to_hashed_string("First")};
    hstring second {meta.Hashes.to_hashed_string("Second")};
    vector<uint8_t> wire {};
    data_writer writer {wire};
    writer.write<hstring::hash_t>(first.as_hash());
    writer.write<hstring::hash_t>(second.as_hash());
    RemoteCallReadStorage storage {};
    data_reader reader {wire};
    ptr<uint8_t> fields {ReadRemoteCallSimple(reader, type, meta.Hashes, storage, {}).reinterpret_as<uint8_t>()};
    reader.verify_end();
    CHECK(fields.as_uintptr() % alignof(std::max_align_t) == 0);

    for (size_t i {0}; i < 100; i++) {
        data_reader another_reader {wire};
        ReadRemoteCallSimple(another_reader, type, meta.Hashes, storage, {});
    }

    CHECK(*fields.reinterpret_as<hstring>() == first);
    CHECK(*fields.offset(sizeof(hstring)).reinterpret_as<hstring>() == second);
    wire.pop_back();
    data_reader truncated_reader {wire};
    CHECK_THROWS(ReadRemoteCallSimple(truncated_reader, type, meta.Hashes, storage, {}));
    CHECK(*fields.reinterpret_as<hstring>() == first);
}

TEST_CASE("InboundMovementValuesAreRefusedAsMalformedFrames")
{
    // Each refusal is a NetBufferException, which the player jobs drop with the connection instead of reporting
    SECTION("SenderStamp")
    {
        CHECK_NOTHROW(ValidateInboundSenderStamp(0));
        CHECK_NOTHROW(ValidateInboundSenderStamp(-1));
        CHECK_NOTHROW(ValidateInboundSenderStamp(nanotime::now().milliseconds()));
        CHECK_THROWS_AS(ValidateInboundSenderStamp(std::numeric_limits<int64_t>::min()), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundSenderStamp(std::numeric_limits<int64_t>::max()), NetBufferException);
    }

    SECTION("MoveLease")
    {
        CHECK_NOTHROW(ValidateInboundMoveLease(5.0f, false));
        CHECK_NOTHROW(ValidateInboundMoveLease(0.0f, true));
        CHECK_THROWS_AS(ValidateInboundMoveLease(0.0f, false), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMoveLease(-1.0f, true), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMoveLease(std::numeric_limits<float32_t>::quiet_NaN(), true), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMoveLease(std::numeric_limits<float32_t>::infinity(), true), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMoveLease(1.0e30f, true), ClientDataValidationException);
    }

    SECTION("Dir")
    {
        CHECK_NOTHROW(ValidateInboundDir(mdir {0}));
        CHECK_NOTHROW(ValidateInboundDir(mdir {359}));
        CHECK_NOTHROW(ValidateInboundDir(mdir {-1}));

        // The wire carries the raw angle, which a constructor would have normalized
        uint16_t raw_angle {1000};
        mdir forged {};
        memory::copy(&forged, &raw_angle, sizeof(forged));
        CHECK_THROWS_AS(ValidateInboundDir(forged), ClientDataValidationException);
    }

    SECTION("MovePlan")
    {
        msize map_size {50, 50};
        mpos start_hex {20, 20};
        vector<mdir> steps {mdir {hdir {0}}, mdir {hdir {0}}};

        CHECK_NOTHROW(ValidateInboundMovePlan(map_size, start_hex, steps, {2}));
        CHECK_NOTHROW(ValidateInboundMovePlan(map_size, start_hex, steps, {1, 2}));
        CHECK_NOTHROW(ValidateInboundMovePlan(map_size, start_hex, steps, {1, 1, 2}));
        CHECK_NOTHROW(ValidateInboundMovePlan(map_size, start_hex, {}, {}));
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, start_hex, steps, {}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, start_hex, steps, {1}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, start_hex, steps, {3}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, start_hex, steps, {2, 1, 2}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, start_hex, {}, {1}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, mpos {-1, 20}, steps, {2}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, mpos {50, 20}, steps, {2}), ClientDataValidationException);
        CHECK_THROWS_AS(ValidateInboundMovePlan(map_size, mpos {0, 0}, vector<mdir>(3, mdir {hdir {0}}), {3}), ClientDataValidationException);
    }
}

FO_END_NAMESPACE
