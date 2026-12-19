// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "RemoteCall.h"

FO_BEGIN_NAMESPACE

TEST_CASE("RemoteCallLimitsAndWireSizes")
{
    auto make_primitive {[](string_view name, size_t size) {
        BaseTypeDesc type {};
        type.Name = string {name};
        type.Size = size;
        type.IsPrimitive = true;
        return type;
    }};

    SECTION("PlainAndReferenceTypesReportTheirMinimumSize")
    {
        CHECK(RemoteCall::GetSimpleValueMinWireSize(make_primitive("int32", sizeof(int32_t))) == sizeof(int32_t));
        CHECK(RemoteCall::GetSimpleValueMinWireSize(make_primitive("int64", sizeof(int64_t))) == sizeof(int64_t));

        BaseTypeDesc enum_type {};
        enum_type.Name = "TestEnum";
        enum_type.Size = sizeof(uint16_t);
        enum_type.IsEnum = true;
        CHECK(RemoteCall::GetSimpleValueMinWireSize(enum_type) == sizeof(uint16_t));

        // A string only has to carry its length prefix to be well formed
        BaseTypeDesc string_type {};
        string_type.Name = "string";
        string_type.IsString = true;
        CHECK(RemoteCall::GetSimpleValueMinWireSize(string_type) == sizeof(uint32_t));

        BaseTypeDesc hash_type {};
        hash_type.Name = "hstring";
        hash_type.IsHashedString = true;
        CHECK(RemoteCall::GetSimpleValueMinWireSize(hash_type) == sizeof(hstring::hash_t));
    }

    SECTION("StructSizesAreTheSumOfTheirFields")
    {
        auto layout {safe_alloc::make_shared<StructLayoutDesc>()};
        layout->Fields.emplace_back();
        layout->Fields.back().Type = make_primitive("int32", sizeof(int32_t));
        layout->Fields.emplace_back();
        layout->Fields.back().Type = make_primitive("int16", sizeof(int16_t));

        BaseTypeDesc struct_type {};
        struct_type.Name = "TestStruct";
        struct_type.IsStruct = true;
        struct_type.StructLayout = layout;

        CHECK(RemoteCall::GetSimpleValueMinWireSize(struct_type) == sizeof(int32_t) + sizeof(int16_t));
    }

    SECTION("UnsupportedAndMalformedTypesAreRejected")
    {
        BaseTypeDesc zero_sized {};
        zero_sized.Name = "BadPrimitive";
        zero_sized.IsPrimitive = true;
        CHECK_THROWS_AS(RemoteCall::GetSimpleValueMinWireSize(zero_sized), VerificationException);

        BaseTypeDesc no_layout {};
        no_layout.Name = "BadStruct";
        no_layout.IsStruct = true;
        CHECK_THROWS_AS(RemoteCall::GetSimpleValueMinWireSize(no_layout), VerificationException);

        BaseTypeDesc unsupported {};
        unsupported.Name = "Unsupported";
        CHECK_THROWS_AS(RemoteCall::GetSimpleValueMinWireSize(unsupported), NotSupportedException);
    }

    SECTION("ArgumentsAreBoundedByFixedSizeOrDeclaredLimits")
    {
        BaseTypeDesc string_type {};
        string_type.Name = "string";
        string_type.IsString = true;

        ComplexTypeDesc fixed_value {ComplexTypeKind::Simple, make_primitive("int32", sizeof(int32_t))};
        ComplexTypeDesc string_value {ComplexTypeKind::Simple, string_type};
        ComplexTypeDesc fixed_array {ComplexTypeKind::Array, make_primitive("int32", sizeof(int32_t))};
        ComplexTypeDesc string_array {ComplexTypeKind::Array, string_type};
        ComplexTypeDesc string_dict {ComplexTypeKind::Dict, string_type, make_primitive("int32", sizeof(int32_t))};
        ComplexTypeDesc string_groups {ComplexTypeKind::DictOfArray, string_type, string_type};

        RemoteCallArgLimits limits {};
        CHECK(RemoteCall::IsArgBounded(fixed_value, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_value, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(fixed_array, limits));

        limits.Arg.MaxBytes.Value = 64;
        CHECK(RemoteCall::IsArgBounded(string_value, limits));
        // A whole-argument size does not replace the count of a collection or the size of its items
        CHECK_FALSE(RemoteCall::IsArgBounded(fixed_array, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_array, limits));

        limits.Arg.MaxCount.SettingName = "Coverage.MaxCount";
        CHECK(RemoteCall::IsArgBounded(fixed_array, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_array, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_dict, limits));

        limits.Item.MaxBytes.Value = 16;
        CHECK(RemoteCall::IsArgBounded(string_array, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_dict, limits));

        limits.Value.MaxBytes.Value = 16;
        CHECK(RemoteCall::IsArgBounded(string_dict, limits));
        CHECK_FALSE(RemoteCall::IsArgBounded(string_groups, limits));

        limits.Key.MaxBytes.Value = 16;
        CHECK_FALSE(RemoteCall::IsArgBounded(string_groups, limits));

        limits.Value.MaxCount.Value = 4;
        CHECK(RemoteCall::IsArgBounded(string_groups, limits));
    }

    SECTION("LimitSelectorsNameOnlyNodesTheTypeHas")
    {
        BaseTypeDesc string_type {};
        string_type.Name = "string";
        string_type.IsString = true;

        BaseTypeDesc int_type {make_primitive("int32", sizeof(int32_t))};
        ComplexTypeDesc fixed_value {ComplexTypeKind::Simple, int_type};
        ComplexTypeDesc string_value {ComplexTypeKind::Simple, string_type};
        ComplexTypeDesc fixed_array {ComplexTypeKind::Array, int_type};
        ComplexTypeDesc string_array {ComplexTypeKind::Array, string_type};
        ComplexTypeDesc string_keyed_dict {ComplexTypeKind::Dict, int_type, string_type};
        ComplexTypeDesc string_groups {ComplexTypeKind::DictOfArray, string_type, string_type};

        RemoteCallArgLimits limits {};
        CHECK(RemoteCall::FindLimit(limits, string_value, "MaxBytes") == &limits.Arg.MaxBytes);
        CHECK_FALSE(RemoteCall::FindLimit(limits, fixed_value, "MaxBytes"));
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_value, "MaxCount"));

        // A whole collection of fixed-size items may still narrow its counted size
        CHECK(RemoteCall::FindLimit(limits, fixed_array, "MaxBytes") == &limits.Arg.MaxBytes);
        CHECK(RemoteCall::FindLimit(limits, fixed_array, "MaxCount") == &limits.Arg.MaxCount);
        CHECK_FALSE(RemoteCall::FindLimit(limits, fixed_array, "Item.MaxBytes"));
        CHECK(RemoteCall::FindLimit(limits, string_array, "Item.MaxBytes") == &limits.Item.MaxBytes);
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_array, "Value.MaxBytes"));
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_array, "Value.Item.MaxBytes"));

        CHECK(RemoteCall::FindLimit(limits, string_keyed_dict, "Key.MaxBytes") == &limits.Key.MaxBytes);
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_keyed_dict, "Value.MaxBytes"));
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_keyed_dict, "Value.MaxCount"));
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_keyed_dict, "Item.MaxBytes"));

        CHECK(RemoteCall::FindLimit(limits, string_groups, "Value.MaxBytes") == &limits.Value.MaxBytes);
        CHECK(RemoteCall::FindLimit(limits, string_groups, "Value.MaxCount") == &limits.Value.MaxCount);
        CHECK(RemoteCall::FindLimit(limits, string_groups, "Value.Item.MaxBytes") == &limits.Item.MaxBytes);
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_groups, "Item.MaxBytes"));
        CHECK_FALSE(RemoteCall::FindLimit(limits, string_groups, "MaxCollectionSize"));
    }
}

FO_END_NAMESPACE
