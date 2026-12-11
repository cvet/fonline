// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "FileSystem.h"

FO_BEGIN_NAMESPACE

// Content the profile leaves out of the bake (Baking.ExcludeContent) across every resource pack: the prototypes its
// files declare by type and name, and the files themselves, each with its pack-qualified source path
struct ExcludedContent
{
    map<pair<string, string>, string> Protos {};
    set<string> ProtoNames {};
    map<string, string> Files {};
    uint64_t MaxWriteTime {};
};

// Adds the excluded files of one pack; a prototype file names its prototypes by `[Proto<Type>]` or fixed-type sections
void CollectExcludedContent(ExcludedContent& content, string_view pack_name, const_span<FileHeader> files, const_span<string> proto_extensions);
auto IsProtoExcluded(const ExcludedContent& content, string_view type_name, string_view proto_name) -> bool;
// A text keyed by its owner's name alone cannot tell the owner's type, so a name excluded under any type matches
auto IsProtoNameExcluded(const ExcludedContent& content, string_view proto_name) -> bool;

FO_END_NAMESPACE
