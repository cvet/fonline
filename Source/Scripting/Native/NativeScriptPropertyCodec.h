// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "NativeScriptValues.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

// Native wire of a property value: plain data, strings and plain arrays map onto it directly, the rest goes through
// AnyData. A script RefType value is its fields in registrar order, each in the encoding of its own property
void WriteNativeScriptPropertyValue(data_writer& writer, ptr<const Property> prop, const_span<uint8_t> raw_data, hash_resolver& hashes, NameResolver& names);
auto ReadNativeScriptPropertyValue(data_reader& reader, ptr<const Property> prop, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>;

// A null value goes out with default fields, the only value the library type can hold
void WriteNativeScriptRefTypeValue(data_writer& writer, const BaseTypeDesc& type, nptr<const DynamicRefTypeInstance> value, hash_resolver& hashes, NameResolver& names);
auto ReadNativeScriptRefTypeValue(data_reader& reader, const BaseTypeDesc& type, hash_resolver& hashes, NameResolver& names) -> refcount_ptr<DynamicRefTypeInstance>;

// The name of a hash the library sent; zero is the empty name
auto ResolveNativeScriptHash(const hash_resolver& hashes, hstring::hash_t hash) -> string;
// Every name a plain value holds by hash has to be registered
void VerifyNativeScriptPlainHashes(const_span<uint8_t> data, const BaseTypeDesc& type, const hash_resolver& hashes);

FO_END_NAMESPACE

#endif
