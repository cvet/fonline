// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Mapper.h"

#if FO_HAVE_AGENT_MAPPER

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

static constexpr size_t AGENT_MAX_LISTED_SELECTION {500};
static constexpr string_view AGENT_MAPS_SCHEMA {R"({"type":"object","properties":{"includeFiles":{"type":"boolean"}},"additionalProperties":false})"};
static constexpr string_view AGENT_OPEN_SCHEMA {R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})"};
static constexpr string_view AGENT_SAVE_SCHEMA {R"({"type":"object","properties":{"name":{"type":"string"}},"additionalProperties":false})"};
static constexpr string_view AGENT_EXPORT_SCHEMA {R"({"type":"object","properties":{"path":{"type":"string","minLength":1}},"required":["path"],"additionalProperties":false})"};
static constexpr string_view AGENT_SELECT_SCHEMA {R"({"type":"object","properties":{"mode":{"type":"string","enum":["set","add","remove","clear"]},"ids":{"type":"array","items":{"type":"integer","minimum":1}}},"required":["mode"],"additionalProperties":false})"};
static constexpr string_view AGENT_PLACE_SCHEMA {R"({"type":"object","properties":{"kind":{"type":"string","enum":["item","critter","tile"]},"proto":{"type":"string"},"x":{"type":"integer","minimum":0},"y":{"type":"integer","minimum":0},"layer":{"type":"integer","minimum":0,"maximum":4},"roof":{"type":"boolean"}},"required":["kind","proto","x","y"],"additionalProperties":false})"};
static constexpr string_view AGENT_DELETE_SCHEMA {R"({"type":"object","properties":{"ids":{"type":"array","items":{"type":"integer","minimum":1}},"selected":{"type":"boolean"}},"additionalProperties":false})"};

static auto BuildMapperStateJson(ptr<MapperEngine> mapper, bool include_files) -> nlohmann::json;
static auto FindEntities(ptr<MapperEngine> mapper, ptr<MapView> map, const nlohmann::json& ids, vector<ptr<ClientEntity>>& entities) -> string;
static auto MakeToolDesc(string_view name, string_view title, string_view description, string_view schema, AgentScope scope) -> AgentToolDesc;
static auto ParseArguments(const AgentCall& call) -> nlohmann::json;
static auto MakeFailure(string_view error) -> AgentToolResult;
static auto MakeSuccess(const nlohmann::json& result) -> AgentToolResult;

void MapperEngine::RegisterAgentTools()
{
    FO_TRACE_ZONE(Editor);

    auto host {GetAgentHost()};

    if (!host) {
        return;
    }

    AgentToolDesc maps_desc {MakeToolDesc("mapper.maps", "Mapper maps", "Loaded maps with their size and unsaved state, the shown map and the selected entity ids; includeFiles adds every map declared under the maps root", AGENT_MAPS_SCHEMA, AgentScope::Observe)};
    maps_desc.ReadOnly = true;
    maps_desc.Idempotent = true;

    host->RegisterTool(std::move(maps_desc), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        return MakeSuccess(BuildMapperStateJson(this, args.value("includeFiles", false)));
    });

    // Editing tools act like the editor's user and leave undo history; only writing map files needs develop
    if (!IsAgentScopeSubset(AgentScope::Control, host->GetBuildScopeCap())) {
        return;
    }

    AgentToolDesc open_desc {MakeToolDesc("mapper.open", "Open map", "Shows the loaded map of this name or loads it from the maps root and shows it", AGENT_OPEN_SCHEMA, AgentScope::Control)};
    open_desc.Idempotent = true;

    host->RegisterTool(std::move(open_desc), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        string name {args["name"].get<string>()};
        nptr<MapView> map {};

        for (refcount_ptr<MapView>& loaded_map : LoadedMaps) {
            if (loaded_map->GetProto()->GetName() == name) {
                map = loaded_map.as_nptr();
                break;
            }
        }

        if (!map) {
            map = LoadMap(name);
        }

        if (!map) {
            return MakeFailure(strex("Map {} is not found under the maps root or failed to load", name).str());
        }

        ShowMap(map.get());

        return MakeSuccess(BuildMapperStateJson(this, false));
    });

    host->RegisterTool(MakeToolDesc("mapper.select", "Select entities", "Sets, extends, reduces or clears the selection of the shown map by entity ids", AGENT_SELECT_SCHEMA, AgentScope::Control), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        string mode {args["mode"].get<string>()};
        auto map {GetCurMap()};

        if (!map) {
            return MakeFailure("No map is shown");
        }

        vector<ptr<ClientEntity>> entities {};

        if (mode != "clear") {
            if (string error {FindEntities(this, map.get(), args.value("ids", nlohmann::json::array()), entities)}; !error.empty()) {
                return MakeFailure(error);
            }
        }

        RunSelectionBatch([&] {
            if (mode == "set" || mode == "clear") {
                SelectClear();
            }

            for (ptr<ClientEntity> entity : entities) {
                if (mode == "remove") {
                    SelectRemove(entity);
                }
                else {
                    SelectAdd(entity);
                }
            }
        });

        return MakeSuccess(BuildMapperStateJson(this, false));
    });

    host->RegisterTool(MakeToolDesc("mapper.place", "Place entity", "Creates an item, critter or tile (layer 0-4, roof) from a prototype on a hex of the shown map and returns its id", AGENT_PLACE_SCHEMA, AgentScope::Control), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        string kind {args["kind"].get<string>()};
        string proto_name {args["proto"].get<string>()};
        int32_t x {args["x"].get<int32_t>()};
        int32_t y {args["y"].get<int32_t>()};
        auto map {GetCurMap()};

        if (!map) {
            return MakeFailure("No map is shown");
        }

        if (!map->GetSize().is_valid_pos(x, y)) {
            return MakeFailure(strex("Hex {} {} is outside the shown map", x, y).str());
        }

        hstring pid {Hashes.to_hashed_string(proto_name)};
        mpos hex {numeric_cast<mcoord_t>(x), numeric_cast<mcoord_t>(y)};
        nptr<ClientEntity> entity {};

        if (kind == "critter") {
            if (!GetProtoCritter(pid)) {
                return MakeFailure(strex("Critter prototype {} is unknown", proto_name).str());
            }

            entity = CreateCritter(pid, hex);
        }
        else {
            if (!GetProtoItem(pid)) {
                return MakeFailure(strex("Item prototype {} is unknown", proto_name).str());
            }

            if (kind == "tile") {
                entity = map->AddMapperTile(pid, hex, numeric_cast<uint8_t>(args.value("layer", 0)), args.value("roof", false));
            }
            else {
                entity = CreateItem(pid, hex, nullptr);
            }
        }

        FO_VERIFY_AND_THROW(entity, "Mapper placement returned no entity", kind, proto_name);

        nlohmann::json result {};
        result["id"] = entity->GetId().underlying_value();

        return MakeSuccess(result);
    });

    AgentToolDesc delete_desc {MakeToolDesc("mapper.delete", "Delete entities", "Deletes entities of the shown map by ids, or the current selection when selected is true", AGENT_DELETE_SCHEMA, AgentScope::Control)};
    delete_desc.Destructive = true;

    host->RegisterTool(std::move(delete_desc), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        auto map {GetCurMap()};

        if (!map) {
            return MakeFailure("No map is shown");
        }

        size_t deleted {};

        if (args.value("selected", false)) {
            deleted = SelectedEntities.size();
            SelectDelete();
        }
        else {
            vector<ptr<ClientEntity>> entities {};

            if (string error {FindEntities(this, map.get(), args.value("ids", nlohmann::json::array()), entities)}; !error.empty()) {
                return MakeFailure(error);
            }

            for (ptr<ClientEntity> entity : entities) {
                DeleteEntity(entity);
            }

            deleted = entities.size();
        }

        nlohmann::json result {};
        result["deleted"] = deleted;

        return MakeSuccess(result);
    });

    if (!IsAgentScopeSubset(AgentScope::Develop, host->GetBuildScopeCap())) {
        return;
    }

    host->RegisterTool(MakeToolDesc("mapper.save", "Save map", "Writes the shown map to its map file under the maps root, or under name as a new map", AGENT_SAVE_SCHEMA, AgentScope::Develop), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        string name {args.value("name", string {})};
        auto map {GetCurMap()};

        if (!map) {
            return MakeFailure("No map is shown");
        }

        if (name.find_first_of("/\\") != string::npos || name.find("..") != string::npos) {
            return MakeFailure("Map name must not contain path separators or parent references");
        }

        SaveMap(map.get(), name);

        return MakeSuccess(BuildMapperStateJson(this, false));
    });

    // An export is a copy for checking and comparison: the map keeps its file, name and unsaved state
    host->RegisterTool(MakeToolDesc("mapper.export", "Export map", "Writes the text of the shown map, normalized as a save writes it, to a relative path with a map file extension under Common.UserWritablePath; the map keeps its file, name and unsaved state", AGENT_EXPORT_SCHEMA, AgentScope::Develop), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseArguments(call);
        string path {args["path"].get<string>()};
        auto map {GetCurMap()};

        if (!map) {
            return MakeFailure("No map is shown");
        }

        if (!fs::is_contained_relative_path(path) || !IsProtoFileExtension(path)) {
            return MakeFailure("Export path must be a relative path with a map file extension and without parent references");
        }

        MergeItemsToMultihexMeshes(map.get());

        string map_name {map->GetProto()->GetName()};
        string content {map->SaveToText(map_name)};
        string full_path {fs::make_writable_path(Settings->Common.UserWritablePath, strex(path).format_path())};
        string dir {strex(full_path).extract_dir().str()};

        if (!dir.empty() && !fs::create_directories(dir)) {
            return MakeFailure(strex("Can't create the export directory {}", dir).str());
        }

        if (!fs::write_file(full_path, content)) {
            return MakeFailure(strex("Can't write the map export {}", full_path).str());
        }

        nlohmann::json result {};
        result["name"] = map_name;
        result["path"] = full_path;
        result["bytes"] = content.size();

        return MakeSuccess(result);
    });
}

static auto BuildMapperStateJson(ptr<MapperEngine> mapper, bool include_files) -> nlohmann::json
{
    auto cur_map {mapper->GetCurMap()};
    nlohmann::json maps {};
    maps = nlohmann::json::array();

    for (refcount_ptr<MapView>& loaded_map : mapper->LoadedMaps) {
        msize size {loaded_map->GetSize()};

        nlohmann::json map_json {};
        map_json["name"] = loaded_map->GetProto()->GetName();
        map_json["width"] = size.width;
        map_json["height"] = size.height;
        map_json["shown"] = cur_map && loaded_map.as_nptr() == cur_map;
        map_json["unsaved"] = mapper->IsMapDirty(loaded_map.as_nptr());
        maps.emplace_back(std::move(map_json));
    }

    nlohmann::json selection {};
    selection = nlohmann::json::array();

    for (const refcount_ptr<ClientEntity>& entity : mapper->SelectedEntities) {
        if (selection.size() >= AGENT_MAX_LISTED_SELECTION) {
            break;
        }

        selection.emplace_back(entity->GetId().underlying_value());
    }

    nlohmann::json result {};
    result["maps"] = std::move(maps);
    result["shown"] = cur_map ? nlohmann::json(cur_map->GetProto()->GetName()) : nlohmann::json();
    result["selection"] = std::move(selection);
    result["selectionCount"] = mapper->SelectedEntities.size();

    if (include_files) {
        nlohmann::json files {};
        files = nlohmann::json::array();

        for (const auto& map_file_header : mapper->MapsFileSys.FilterFiles("", "", true)) {
            if (!mapper->IsProtoFileExtension(map_file_header.GetPath())) {
                continue;
            }

            File map_file {File::Load(map_file_header)};

            for (string& declared_map : MapLoader::EnumerateMaps(map_file.GetPath(), map_file.GetStr())) {
                files.emplace_back(std::move(declared_map));
            }
        }

        result["files"] = std::move(files);
    }

    return result;
}

static auto FindEntities(ptr<MapperEngine> mapper, ptr<MapView> map, const nlohmann::json& ids, vector<ptr<ClientEntity>>& entities) -> string
{
    for (const nlohmann::json& id_json : ids) {
        ident_t id {id_json.get<ident_t::underlying_type>()};
        auto entity {mapper->FindEntityById(map, id)};

        if (!entity) {
            return strex("Entity {} is not on the shown map", id.underlying_value()).str();
        }

        entities.emplace_back(entity);
    }

    return {};
}

static auto MakeToolDesc(string_view name, string_view title, string_view description, string_view schema, AgentScope scope) -> AgentToolDesc
{
    AgentToolDesc desc {};
    desc.Name = string {name};
    desc.Title = string {title};
    desc.Description = string {description};
    desc.Group = "mapper";
    desc.InputSchemaJson = string {schema};
    desc.Scope = scope;
    desc.Execution = AgentExecution::MainLoop;

    return desc;
}

static auto ParseArguments(const AgentCall& call) -> nlohmann::json
{
    return nlohmann::json::parse(call.ArgumentsJson.empty() ? string_view {"{}"} : string_view {call.ArgumentsJson});
}

static auto MakeFailure(string_view error) -> AgentToolResult
{
    return AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {error}};
}

static auto MakeSuccess(const nlohmann::json& result) -> AgentToolResult
{
    return AgentToolResult {.Success = true, .ResultJson = string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)}, .Error = {}};
}

FO_END_NAMESPACE

#endif
