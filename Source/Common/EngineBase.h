// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AnimationInfo.h"
#include "EntityProperties.h"
#include "Geometry.h"
#include "Properties.h"
#include "ProtoManager.h"
#include "RemoteCall.h"
#include "ScriptSystem.h"
#include "Settings.h"
#include "SpriteGeometry.h"
#include "TimeEvents.h"
#include "Timer.h"

FO_BEGIN_NAMESPACE

class ScriptImGui;

class EngineMetadata : public NameResolver
{
public:
    using MetadataRegistrar = function<void()>;

    struct ProtoMigrator
    {
        string Name {};
        function<optional<hstring>(hstring, const AnyData::Document&)> Callback {};
    };

    explicit EngineMetadata(const MetadataRegistrar& registrar);
    EngineMetadata(const EngineMetadata&) = delete;
    EngineMetadata(EngineMetadata&&) noexcept = delete;
    auto operator=(const EngineMetadata&) = delete;
    auto operator=(EngineMetadata&&) noexcept = delete;
    ~EngineMetadata() override = default;

    [[nodiscard]] auto GetSide() const noexcept -> EngineSideKind { return _side; }
    [[nodiscard]] auto GetMetadataVersion() const noexcept -> string_view { return _metadataVersion; }
    // Whether the bake of this metadata built a native script library for the role, which then cannot start without it
    [[nodiscard]] auto HasNativeScriptLibrary(string_view role) const noexcept -> bool;
    [[nodiscard]] auto GetPropertyRegistrar(hstring type_name) const noexcept -> nptr<const PropertyRegistrar>;
    [[nodiscard]] auto GetPropertyRegistrar(string_view type_name) const noexcept -> nptr<const PropertyRegistrar>;
    [[nodiscard]] auto GetPropertyRegistrarForEdit(string_view type_name) -> ptr<PropertyRegistrar>;
    [[nodiscard]] auto IsValidBaseType(string_view type_str) const noexcept -> bool;
    [[nodiscard]] auto GetBaseType(string_view type_str) const -> const BaseTypeDesc& override;
    [[nodiscard]] auto GetBaseTypes() const -> const auto& { return _baseTypes; }
    [[nodiscard]] auto ResolveComplexType(string_view type_str) const -> ComplexTypeDesc override;
    [[nodiscard]] auto ResolveComplexType(span<const string_view> tokens) const -> pair<ComplexTypeDesc, size_t>;
    [[nodiscard]] auto ResolveEnumValue(string_view enum_value_name, nptr<bool> failed = nullptr) const -> int32_t override;
    [[nodiscard]] auto ResolveEnumValue(string_view enum_name, string_view value_name, nptr<bool> failed = nullptr) const -> int32_t override;
    [[nodiscard]] auto ResolveEnumValueName(string_view enum_name, int32_t value, nptr<bool> failed = nullptr) const -> string_view override;
    [[nodiscard]] auto IsValidEntityType(hstring type_name) const noexcept -> bool;
    [[nodiscard]] auto IsValidEntityType(string_view type_name) const noexcept -> bool;
    [[nodiscard]] auto GetEntityType(hstring type_name) const -> const EntityTypeDesc&;
    [[nodiscard]] auto GetEntityTypes() const noexcept -> const map<hstring, EntityTypeDesc>&;
    [[nodiscard]] auto IsFixedType(hstring type_name) const noexcept -> bool;
    [[nodiscard]] auto IsFixedType(string_view type_name) const noexcept -> bool;
    [[nodiscard]] auto GetFixedType(hstring type_name) const -> const EntityTypeDesc&;
    [[nodiscard]] auto GetFixedTypes() const noexcept -> const map<hstring, EntityTypeDesc>&;
    [[nodiscard]] auto GetEntityHolderIdsProp(ptr<const Entity> holder, hstring entry) const -> ptr<const Property>;
    [[nodiscard]] auto GetAllEnums() const noexcept -> const auto& { return _enums; }
    [[nodiscard]] auto GetEnumUnderlyingType(string_view name) const noexcept -> nptr<const BaseTypeDesc>;
    [[nodiscard]] auto GetOutboundRemoteCalls() const noexcept -> ptr<const unordered_map<hstring, RemoteCallDesc>> { return &_outboundRemoteCalls; }
    [[nodiscard]] auto GetInboundRemoteCalls() const noexcept -> ptr<const unordered_map<hstring, RemoteCallDesc>> { return &_inboundRemoteCalls; }
    [[nodiscard]] auto GetGameSetting(string_view name) const -> const BaseTypeDesc&;
    [[nodiscard]] auto GetGameSettings() const noexcept -> const auto& { return _gameSettings; }
    [[nodiscard]] auto CheckMigrationRule(hstring rule_name, hstring extra_info, hstring target) const noexcept -> optional<hstring> override;
    [[nodiscard]] auto GetStructLayouts() const noexcept -> const auto& { return _structLayouts; }
    [[nodiscard]] auto GetRefTypes() const noexcept -> const auto& { return _refTypes; }
    [[nodiscard]] auto GetAllProtos() const noexcept -> const auto& { return _protoMngr.GetAllProtos(); }
    [[nodiscard]] auto GetProtoItems() const noexcept -> const auto& { return _protoMngr.GetProtoItems(); }
    [[nodiscard]] auto GetProtoCritters() const noexcept -> const auto& { return _protoMngr.GetProtoCritters(); }
    [[nodiscard]] auto GetProtoMaps() const noexcept -> const auto& { return _protoMngr.GetProtoMaps(); }
    [[nodiscard]] auto GetProtoLocations() const noexcept -> const auto& { return _protoMngr.GetProtoLocations(); }
    [[nodiscard]] auto GetProtoItem(hstring proto_id) const noexcept -> nptr<const ProtoItem>;
    [[nodiscard]] auto GetProtoCritter(hstring proto_id) const noexcept -> nptr<const ProtoCritter>;
    [[nodiscard]] auto GetProtoMap(hstring proto_id) const noexcept -> nptr<const ProtoMap>;
    [[nodiscard]] auto GetProtoLocation(hstring proto_id) const noexcept -> nptr<const ProtoLocation>;
    [[nodiscard]] auto GetProtoEntity(hstring type_name, hstring proto_id) const noexcept -> nptr<const ProtoEntity> override;
    [[nodiscard]] auto GetProtoEntities(hstring type_name) const noexcept -> const unordered_map<hstring, refcount_ptr<ProtoEntity>>&;
    [[nodiscard]] auto GetAnimationInfo(hstring resource_name) const noexcept -> nptr<const AnimationInfo>;
    [[nodiscard]] auto GetSpriteGeometry(hstring resource_name) const noexcept -> nptr<const SpriteGeometry>;
    [[nodiscard]] auto GetSpriteGeometries() const -> vector<pair<hstring, ptr<const SpriteGeometry>>>;
    [[nodiscard]] auto GetProtoMigrators() const noexcept -> const auto& { return _protoMigrators; }
    [[nodiscard]] auto ResolveDocumentProto(hstring owner, hstring target, const AnyData::Document& document) const -> hstring;
    void VerifyDocumentMigrators() const;
    // Refuses entities held by Game while the role of their entry belongs to another server
    void ValidateHolderEntryAvailable(ptr<const Entity> holder, hstring entry) const;

    void RegisterSide(EngineSideKind side);
    void RegisterMetadataVersion(string_view version);
    void RegisterNativeScriptLibrary(string_view role);
    auto RegisterEntityType(string_view name, bool exported, bool is_global, bool has_protos, bool has_statics, bool has_abstract) -> ptr<PropertyRegistrar>;
    auto RegisterFixedType(string_view name, bool exported) -> ptr<PropertyRegistrar>;
    void RegsiterEntityHolderEntry(string_view holder_type, string_view target_type, string_view entry, EntityHolderEntrySync sync, bool persistent, string_view scope);
    auto RegisterEntityHolderIdsProperty(string_view holder_type, string_view entry, bool persistent, string_view scope) -> ptr<const Property>;
    void RegisterEnumGroup(string_view name, string_view underlying_type, unordered_map<string, int32_t>&& key_values);
    void RegisterEnumEntry(string_view name, string_view entry_name, int32_t entry_value);
    void RegisterValueType(string_view name);
    void RegisterValueType(string_view name, size_t native_size);
    void RegisterValueTypeLayout(string_view name, const vector<pair<string_view, string_view>>& layout);
    void RegisterRefType(string_view name);
    void RegisterRefTypeLayout(string_view name, const vector<vector<string_view>>& layout);
    void RegisterRefTypeMethods(string_view name, vector<MethodDesc>&& methods);
    void RegisterRefTypeMethod(string_view name, MethodDesc&& method);
    void RegisterEntityMethods(string_view entity_name, vector<MethodDesc>&& methods);
    void RegisterEntityMethod(string_view entity_name, MethodDesc&& method);
    void RegisterEntityEvents(string_view entity_name, vector<EntityEventDesc>&& events);
    void RegisterEntityEvent(string_view entity_name, EntityEventDesc&& event);
    void RegisterOutboundRemoteCall(RemoteCallDesc&& remote_call);
    void RegisterInboundRemoteCall(RemoteCallDesc&& remote_call);
    void RegisterGameSetting(string_view name, const BaseTypeDesc& type);
    void RegisterMigrationRules(unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>>&& migration_rules);
    void RegisterMigrationRule(string_view rule_name, string_view extra_info, string_view target, string_view replacement);
    void RegisterPropertyMigrationRule(string_view owner, string_view action, string_view target, string_view replacement = {});
    void RegisterProtoMigrationRule(string_view owner, string_view action, string_view target, string_view replacement = {});
    void BindProtoMigrator(hstring owner, hstring target, function<optional<hstring>(hstring, const AnyData::Document&)> callback);
    void RegisterProtos(const FileSystem& resources);
    void RegisterAnimationInfo(const FileSystem& resources);
    void RegisterSpriteGeometry(const FileSystem& resources);
    void RegisterProto(hstring type_name, refcount_ptr<ProtoEntity> proto);
    void FinalizeRegistration();

    mutable hash_storage Hashes {};

private:
    auto RegisterBaseType(string_view type_str) -> ptr<BaseTypeDesc>;

    EngineSideKind _side {};
    string _metadataVersion {};
    vector<string> _nativeScriptLibraries {};
    bool _registrationFinalized {};
    map<hstring, EntityTypeDesc> _entityTypes {};
    map<hstring, EntityTypeDesc> _fixedTypes {};
    unordered_map<string, ptr<EntityTypeDesc>> _entityRelatives {};
    unordered_map<string_view, ptr<EntityTypeDesc>> _entityTypesByStr {};
    unordered_map<string_view, ptr<EntityTypeDesc>> _fixedTypesByStr {};
    ProtoManager _protoMngr;
    unordered_map<hstring, AnimationInfo> _animationInfos {};
    unordered_map<hstring, SpriteGeometry> _spriteGeometries {};
    unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>> _entityEntries {};
    unordered_map<string, unordered_map<string, int32_t>> _enums {};
    unordered_map<string, unordered_map<int32_t, string>> _enumsRev {};
    unordered_map<string, int32_t> _enumsFullName {};
    unordered_map<string, ptr<const BaseTypeDesc>> _enumsUnderlyingType {};
    unordered_map<string, StructLayoutDesc> _structLayouts {};
    unordered_map<string, RefTypeDesc> _refTypes {};
    unordered_map<string, unique_ptr<PropertyRegistrar>> _dynamicRefTypeRegistrars {};
    unordered_map<string, BaseTypeDesc> _baseTypes {};
    unordered_map<hstring, RemoteCallDesc> _outboundRemoteCalls {};
    unordered_map<hstring, RemoteCallDesc> _inboundRemoteCalls {};
    unordered_map<string, ptr<const BaseTypeDesc>> _gameSettings {};
    unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>> _migrationRules {};
    map<hstring, map<hstring, ProtoMigrator>> _protoMigrators {};
    string _emptyStr {};
};

// One script entry that ran past the responsiveness budget, aggregated per entry so a repeatedly stalling
// call arrives as a single record carrying its worst measurements
struct ScriptOverrunRecord
{
    string Entry {};
    timespan MaxExecution {};
    timespan MaxLockWait {};
    int32_t Count {};
};

// Repeats of one overrunning script entry that wait for its next summary line, with the worst of them kept
struct ScriptOverrunLogRecord
{
    string Entry {};
    timespan MaxExecution {};
    timespan MaxLockWait {};
    timespan MaxTotal {};
    int32_t Repeats {};
    int32_t ExecutionOverruns {};
    int32_t LockWaitOverruns {};
    int32_t WindowTicks {1};
    int32_t TicksLeft {1};
};

class BaseEngine : public EngineMetadata, public ScriptSystem, public Entity, public GameProperties
{
public:
    using RemoteCallHandler = function<void(hstring, nptr<Entity>, span<uint8_t>, shared_ptr<ScriptCallCompletion>)>;

    enum class RemoteCallHandlerMode : uint8_t
    {
        // Reject any existing handler
        Strict,
        // Register a handler that a later authoritative backend may replace
        Fallback,
        // Replace only a fallback; reject duplicate authoritative handlers
        OverrideFallback,
    };

    BaseEngine(const BaseEngine&) = delete;
    BaseEngine(BaseEngine&&) noexcept = delete;
    auto operator=(const BaseEngine&) = delete;
    auto operator=(BaseEngine&&) noexcept = delete;

    [[nodiscard]] auto GetName() const noexcept -> string_view override { return "Engine"; }
    [[nodiscard]] auto IsGlobal() const noexcept -> bool override { return true; }
    [[nodiscard]] auto GetImGui() noexcept -> ptr<ScriptImGui> { return _imgui; }
    [[nodiscard]] auto IsStartingUp() const noexcept -> bool { return _startingUp; }
    [[nodiscard]] auto GetCurLangName() const noexcept -> const string& { return _curLangName; }
    [[nodiscard]] auto HasRemoteCallHandler(hstring name) const -> bool;

    // Scripts run single-threaded while the engine comes up and hold nobody back, so the responsiveness
    // budget that reports an overrunning call does not apply to them until it is serving
    void FinishStartingUp();
    void SetCurLangName(string_view lang_name) { _curLangName = lang_name; }
    auto Random(int32_t min_value, int32_t max_value) const -> int32_t;
    auto CaptureRandomState() const -> random_generator::state_data;
    void RestoreRandomState(const random_generator::state_data& state);
    void FrameAdvance(bool process_backends = true);

    virtual void Shutdown() { }
    virtual void ScheduleDelayedCallback(timespan delay, function<void()> body);
    virtual auto RunScriptContext(const function<void()>& callback) -> timespan;

    // The script backends measure an overrun and log it; this keeps it for whoever reports it onwards, since a
    // player machine's log never reaches us. Distinct entries are capped, so nothing grows while nobody drains
    void RegisterScriptOverrun(string_view entry, timespan execution, timespan lock_wait);
    auto TakeScriptOverruns() -> vector<ScriptOverrunRecord>;

    // The first overrun of an entry is one line per kind at once; its repeats are counted and become one summary
    // line when their window closes, so an entry that overruns every frame cannot bury the lines around it
    void ReportScriptOverrun(string_view entry, timespan execution, timespan lock_wait, timespan total, timespan report_time);
    void FlushScriptOverrunLog();

    void SendRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience);
    void SetRemoteCallHandler(hstring name, RemoteCallHandler handler, RemoteCallHandlerMode mode = RemoteCallHandlerMode::Strict);
    void VerifyBindedRemoteCalls() const noexcept(false);
    void VerifyInboundRemoteCallLimits() const;
    void HandleInboundRemoteCall(hstring name, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion> completion = {});
    virtual void ReportRemoteCallHandlerFault(hstring name, nptr<Entity> caller, const std::exception& ex) const noexcept;

    ptr<GlobalSettings> Settings;
    FileSystem Resources;
    GameTimer GameTime;
    TimeEventManager TimeEventMngr;
    unique_del_nptr<uint8_t> UserData {};

protected:
    explicit BaseEngine(ptr<GlobalSettings> settings, FileSystem&& resources, const MetadataRegistrar& registrar);
    ~BaseEngine() override;

    virtual void HandleOutboundRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience) { ignore_unused(name, caller, data, audience); } // Managed by derived class

private:
    refcount_ptr<ScriptImGui> _imgui;
    string _curLangName {};
    std::atomic_bool _startingUp {true};
    mutex _scriptOverrunLocker {};
    vector<ScriptOverrunRecord> _scriptOverruns FO_TSA_GUARDED_BY(_scriptOverrunLocker) {};
    mutex _scriptOverrunLogLocker {};
    vector<ScriptOverrunLogRecord> _scriptOverrunLog FO_TSA_GUARDED_BY(_scriptOverrunLogLocker) {};
    time_meter _scriptOverrunLogTimer {};
    mutable mutex _randomGeneratorLocker {};
    mutable random_generator _randomGenerator FO_TSA_GUARDED_BY(_randomGeneratorLocker) {};
    unordered_map<hstring, RemoteCallHandler> _inboundRemoteCallHandlers {};
    unordered_set<hstring> _fallbackInboundRemoteCallHandlers {};
};

FO_END_NAMESPACE
