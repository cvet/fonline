//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ `
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <cvet@tut.by>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#pragma once

// Base infrastructure shared by the generated per-role NativeApi modules.
// User code imports exactly one `NativeApi.<Role>` module

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

class NativeScriptBackend;
class DialogAnswer;
class DialogAnswerReq;
class DialogPack;
class DialogSpeech;
class MovingContext;

FO_END_NAMESPACE

namespace NativeScripts
{
    // Wrapper types are plain C++ in this namespace; generated headers add one class per engine entity (`Critter`, `Player`, ...), a thin
    // pointer-sized object whose method bodies forward only to the engine's `///@ ExportMethod` C++ functions, never to engine internals

    // Data passed from engine startup to the generated per-role dispatcher; each `NativeApi.<Role>` module derives its public
    // `ModuleInitContext` from it, adding the role-specific `GetGame()` type. The pointers live as long as the engine, so captured copies stay valid
    struct ModuleInitContextBase
    {
        FO_NAMESPACE BaseEngine* Engine;
        FO_NAMESPACE ScriptSystem* ScriptSys;
        FO_NAMESPACE EngineMetadata* Meta;

        // True inside the `BakerLib` context, where `Engine` is nullptr because `BakerServerEngine` is not a `BaseEngine`: `ctx.GetGame()`,
        // game setters and event subscriptions crash, so Common-target modules return from their init first when it is set
        bool IsBaker {};

        // Shortcut for `NativeScripts::MakeScriptFunc<Ret, Args...>(Engine, name, fn)`; the explicit form is required for a non-void `Ret`
        // and for generic or overloaded callables, while the deduced overload reads `Ret` / `Args...` off a concrete lambda's `operator()`
        template<typename Ret, typename... Args, typename Fn>
        [[nodiscard]] auto MakeScriptFunc(FO_NAMESPACE string_view name, Fn fn) const -> FO_NAMESPACE ScriptFunc<Ret, Args...>;

        template<typename Fn>
        [[nodiscard]] auto MakeScriptFunc(FO_NAMESPACE string_view name, Fn fn) const;

        // Shortcut for `NativeScripts::MakeGlobalScriptFunc<Ret, Args...>(Engine, name, fn)`: also registers the desc in the global func map
        // so `Invoke(name, args...)` and `FindFunc` reach it by name; plain `MakeScriptFunc` suffices for callbacks only this module fires
        template<typename Ret, typename... Args, typename Fn>
        [[nodiscard]] auto MakeGlobalScriptFunc(FO_NAMESPACE string_view name, Fn fn) const -> FO_NAMESPACE ScriptFunc<Ret, Args...>;

        template<typename Fn>
        [[nodiscard]] auto MakeGlobalScriptFunc(FO_NAMESPACE string_view name, Fn fn) const;

        // Shortcut for `NativeScripts::SendRemoteCall<Args...>(Engine, name, caller, args...)`, an outbound RemoteCall in the AS wire format;
        // the free function holds the caller and wire-format contract
        template<typename... Args>
        void SendRemoteCall(FO_NAMESPACE string_view name, FO_NAMESPACE ptr<FO_NAMESPACE Entity> caller, const Args&... args) const;

        // Shortcut for `NativeScripts::BindRemoteCall<Args...>(Engine, name, handler)`, required for every native-declared inbound call;
        // for an AngelScript-declared call it overrides the AS fallback handler, and a second native binding is an invariant failure
        template<typename... Args, typename Handler>
        void BindRemoteCall(FO_NAMESPACE string_view name, Handler handler) const;

        // Synth-generated `<Name>(caller, args...)` / `Bind_<Name>(handler)` member pair per native-declared `///@ RemoteCall`; the inline
        // bodies call the generic templates above, so this include must stay after them. The file always exists, even when empty
#include "NativeApi_ContextRpcMethods.h"
    };

    // Module init contract: a user `.cppm` exports `void <Name>(const ::NativeScripts::ModuleInitContext& ctx)`; synth pattern-matches that
    // exact signature under `FO_NATIVE_SCRIPTS_DIR/<Role>/`, requires names unique across the native tree and calls each once at startup
    using ModuleInitFn = void (*)(const ModuleInitContextBase&);

    namespace Detail
    {
        // Per-role module dispatcher; LF_NativeScriptSynth emits one per role into `NativeBindings-<Role>.cpp` with a deterministic list of
        // the module initializers under `FO_NATIVE_SCRIPTS_DIR`. Startup glue invokes the Common dispatcher plus the active target's one
        using RegisterModulesFn = void (*)(const ModuleInitContextBase&);
    }

    // Base for the entity wrappers emitted into `NativeApi.<Role>`; holds one engine borrow, so copy/move is trivial. Generated subclasses
    // add `ExportMethod` forwarders, `ExportProperty` Get/Set and `ExportEvent` proxies
    template<typename EngineEntityT>
    class EntityWrapper
    {
    public:
        // The wrapper's identity for the event proxies: a type with `native_type` is the wrapper for that engine entity, so no concrete
        // wrapper class needs enumerating
        using native_type = EngineEntityT;

        EntityWrapper() noexcept = default;
        // NOLINTNEXTLINE(google-explicit-constructor): wrappers behave like pointers
        EntityWrapper(FO_NAMESPACE nptr<EngineEntityT> self) noexcept :
            _self {self}
        {
        }

        [[nodiscard]] auto IsValid() const noexcept -> bool { return !!_self; }
        [[nodiscard]] explicit operator bool() const noexcept { return !!_self; }

        [[nodiscard]] auto Native() const noexcept -> FO_NAMESPACE nptr<EngineEntityT> { return _self; }

        friend auto operator==(EntityWrapper a, EntityWrapper b) noexcept -> bool { return a._self == b._self; }
        friend auto operator!=(EntityWrapper a, EntityWrapper b) noexcept -> bool { return a._self != b._self; }

    protected:
        FO_NAMESPACE nptr<EngineEntityT> _self {};
    };

    namespace Detail
    {
        // Packs one wrapper arg into the `ptr<void>` slot `NATIVE_DATA_ACCESSOR` expects: vectors and maps through their data proxies,
        // `ScriptFunc` through its released desc, anything else by address, since engine `NormalizeArg` needs complete ref types a user TU never sees
        template<typename T>
        [[nodiscard]] auto NormalizeWrapperArg(T& arg, FO_NAMESPACE NativeDataProvider::StorageEntryType& storage) -> FO_NAMESPACE ptr<void>
        {
            using raw_t = std::remove_cvref_t<T>;
            if constexpr (FO_NAMESPACE vector_collection<raw_t>) {
                return FO_NAMESPACE make_ptr(&storage.template emplace<FO_NAMESPACE NativeDataProvider::ArrayDataProxy>(arg)).void_cast();
            }
            else if constexpr (FO_NAMESPACE map_collection<raw_t>) {
                return FO_NAMESPACE make_ptr(&storage.template emplace<FO_NAMESPACE NativeDataProvider::DictDataProxy>(arg)).void_cast();
            }
            else if constexpr (FO_NAMESPACE specialization_of<raw_t, FO_NAMESPACE ScriptFunc>) {
                return FO_NAMESPACE make_ptr(&storage.template emplace<FO_NAMESPACE unique_del_nptr<FO_NAMESPACE ScriptFuncDesc>>(arg.ReleaseDesc())).void_cast();
            }
            else if constexpr (std::is_same_v<raw_t, FO_NAMESPACE string_view> || std::is_same_v<raw_t, FO_NAMESPACE string>) {
                // Engine `ConvertArg<string_view>` reads the slot as `string*`, so store a real `string`: `string_view` has a different
                // layout, and passing its address would be undefined behavior at `cast_from_void<string*>(data)`
                return FO_NAMESPACE make_ptr(&storage.template emplace<FO_NAMESPACE string>(arg)).void_cast();
            }
            else {
                return FO_NAMESPACE make_ptr(&arg).void_cast();
            }
        }

        // Packs the wrapper's `self` borrow into an `nptr<Entity>` slot through engine `NormalizeArg`: `Self` types (`ServerEngine`,
        // `Critter`, ...) are complete in the consuming TU, since the wrapper definitions are gated on `NATIVE_SCRIPTS_TARGET_*` macros
        template<typename Self>
        [[nodiscard]] auto NormalizeWrapperSelf(Self self, FO_NAMESPACE NativeDataProvider::StorageEntryType& storage) -> FO_NAMESPACE ptr<void>
        {
            return FO_NAMESPACE NativeDataProvider::NormalizeArg(FO_NAMESPACE nptr<FO_NAMESPACE Entity> {self}, storage);
        }

        // Wrapper method bodies call this instead of per-target externs: the engine-built `MethodDesc::Call` adapts `FuncCallData` to the
        // typed engine function, so every role shares one wrapper class. `Args...` are engine-side values, taken by reference so their slot addresses stay valid
        template<typename Self, typename... Args>
        void DispatchMethodVoid(FO_NAMESPACE ptr<const FO_NAMESPACE MethodDesc> method, Self self, Args&... args)
        {
            FO_STRONG_ASSERT(method->Call, "Native entity method has no call handler", method->Name);
            constexpr ::size_t arg_count = sizeof...(Args) + 1;
            static_assert(arg_count <= FO_NAMESPACE MAX_CALL_ARGS, "Too many wrapper args");
            FO_NAMESPACE vector<FO_NAMESPACE ptr<void>> args_data;
            args_data.reserve(arg_count);
            FO_NAMESPACE array<FO_NAMESPACE NativeDataProvider::StorageEntryType, arg_count> slot_storage {};
            args_data.emplace_back(NormalizeWrapperSelf(self, slot_storage[0]));
            ::size_t idx = 1;
            (void)std::initializer_list<int> {(args_data.emplace_back(NormalizeWrapperArg(args, slot_storage[idx])), ++idx, 0)...};
            FO_NAMESPACE FuncCallData call {
                .Accessor = &FO_NAMESPACE NativeDataProvider::NATIVE_DATA_ACCESSOR,
                .ArgsData = args_data,
                .RetData = nullptr,
            };
            method->Call(call);
        }

        // `RetData` slot contract of engine `NATIVE_DATA_ACCESSOR`: vector and map returns go through `ArrayDataProxy` / `DictDataProxy`
        // wrapping the local result, all other returns through a raw value slot; the proxy lives in `temp` until `method->Call` returns
        template<typename Ret>
        [[nodiscard]] auto NormalizeRetSlot(Ret& slot, FO_NAMESPACE NativeDataProvider::StorageEntryType& temp) -> FO_NAMESPACE ptr<void>
        {
            if constexpr (FO_NAMESPACE vector_collection<Ret>) {
                return FO_NAMESPACE make_ptr(&temp.template emplace<FO_NAMESPACE NativeDataProvider::ArrayDataProxy>(slot)).void_cast();
            }
            else if constexpr (FO_NAMESPACE map_collection<Ret>) {
                return FO_NAMESPACE make_ptr(&temp.template emplace<FO_NAMESPACE NativeDataProvider::DictDataProxy>(slot)).void_cast();
            }
            else {
                return FO_NAMESPACE make_ptr(&slot).void_cast();
            }
        }

        template<typename Ret, typename Self, typename... Args>
        [[nodiscard]] auto DispatchMethod(FO_NAMESPACE ptr<const FO_NAMESPACE MethodDesc> method, Self self, Args&... args) -> Ret
        {
            FO_STRONG_ASSERT(method->Call, "Native entity method has no call handler", method->Name);
            constexpr ::size_t arg_count = sizeof...(Args) + 1;
            static_assert(arg_count <= FO_NAMESPACE MAX_CALL_ARGS, "Too many wrapper args");
            FO_NAMESPACE vector<FO_NAMESPACE ptr<void>> args_data;
            args_data.reserve(arg_count);
            FO_NAMESPACE array<FO_NAMESPACE NativeDataProvider::StorageEntryType, arg_count> slot_storage {};
            args_data.emplace_back(NormalizeWrapperSelf(self, slot_storage[0]));
            ::size_t idx = 1;
            (void)std::initializer_list<int> {(args_data.emplace_back(NormalizeWrapperArg(args, slot_storage[idx])), ++idx, 0)...};
            Ret ret_slot {};
            FO_NAMESPACE NativeDataProvider::StorageEntryType ret_storage {};
            FO_NAMESPACE ptr<void> ret_data = NormalizeRetSlot(ret_slot, ret_storage);
            FO_NAMESPACE FuncCallData call {
                .Accessor = &FO_NAMESPACE NativeDataProvider::NATIVE_DATA_ACCESSOR,
                .ArgsData = args_data,
                .RetData = ret_data,
            };
            method->Call(call);
            return ret_slot;
        }

        // Finds a registered entity method by name; the returned pointer is stable because `Methods` belongs to `EngineMetadata`, which outlives any wrapper
        [[nodiscard]] inline auto LookupEntityMethod(FO_NAMESPACE ptr<const FO_NAMESPACE EngineMetadata> meta, FO_NAMESPACE string_view entity_name, FO_NAMESPACE string_view method_name) -> FO_NAMESPACE ptr<const FO_NAMESPACE MethodDesc>
        {
            const auto& type_desc = meta->GetEntityType(meta->Hashes.to_hashed_string(entity_name));
            for (const auto& m : type_desc.Methods) {
                if (m.Name == method_name) {
                    return &m;
                }
            }
            FO_STRONG_ASSERT(false, "Native entity method is not registered", entity_name, method_name);
            return &type_desc.Methods.front();
        }

        // Detects a NativeScripts entity wrapper, so the event proxies know which engine borrows to wrap before calling a user handler
        template<typename T>
        concept IsWrapperClass = requires { typename T::native_type; };

        // Reads one event argument out of a `FuncCallData` slot: wrapper types come from the engine `nptr<Entity>` handle that `NormalizeArg`
        // produced, downcast to `native_type`; everything else is read from the slot directly
        template<typename W>
        [[nodiscard]] auto NativeReadArg(FO_NAMESPACE ptr<void> data) noexcept -> W
        {
            if constexpr (IsWrapperClass<W>) {
                using EngineEnt = typename W::native_type;
                FO_NAMESPACE nptr<FO_NAMESPACE Entity> base = FO_NAMESPACE NativeDataProvider::ReadTypedHandleSlot<FO_NAMESPACE Entity>(data);
                // The engine downcasts via dynamic_cast; matching that keeps us
                // safe if the same callback is reused across mismatched types
                FO_NAMESPACE nptr<EngineEnt> target = base.template dyn_cast<EngineEnt>();
                return W {target};
            }
            else {
                return *data.template reinterpret_as<W>();
            }
        }

        // Reverse of `NativeReadArg` for the Fire path: wrappers are unwrapped to their engine borrow before `NormalizeArg`, which copies
        // that `nptr<Entity>` into its variant slot, while other args pass by address and stay alive as `Fire` parameters for the whole call
        template<typename T>
        [[nodiscard]] auto NormalizeFireArg(T& arg, FO_NAMESPACE NativeDataProvider::StorageEntryType& storage) -> FO_NAMESPACE ptr<void>
        {
            using bare = std::remove_cvref_t<T>;
            if constexpr (IsWrapperClass<bare>) {
                return FO_NAMESPACE NativeDataProvider::NormalizeArg(arg.Native(), storage);
            }
            else {
                return FO_NAMESPACE NativeDataProvider::NormalizeArg(arg, storage);
            }
        }
    }

    // Returned by a wrapper's `OnXxx()` accessor; subscribes like `EntityEventWrapper`, but handlers receive `NativeScripts::Xxx` wrappers for
    // the engine borrows in `WrapperArgs`. `IsGlobal` events keep their args from `ArgsData[0]`, entity events from `ArgsData[1]` after the self pointer
    template<bool IsGlobal, typename... WrapperArgs>
    class EventProxy
    {
    public:
        explicit EventProxy(FO_NAMESPACE ptr<FO_NAMESPACE EntityEvent> event) noexcept :
            _event {event}
        {
        }

        template<typename Handler>
        void Subscribe(Handler&& handler, FO_NAMESPACE Entity::EventPriority priority = FO_NAMESPACE Entity::EventPriority::Normal) const
        {
            _event.get_no_const()->Subscribe(MakeCallbackData(std::forward<Handler>(handler), priority, std::index_sequence_for<WrapperArgs...> {}));
        }

        void UnsubscribeAll() const noexcept { _event.get_no_const()->UnsubscribeAll(); }

    private:
        template<typename Handler, size_t... I>
        static auto MakeCallbackData(Handler handler, FO_NAMESPACE Entity::EventPriority priority, std::index_sequence<I...> /*ix*/) -> FO_NAMESPACE Entity::EventCallbackData
        {
            constexpr size_t arg_offset = IsGlobal ? size_t {0} : size_t {1};
            return FO_NAMESPACE Entity::EventCallbackData {
                .Callback = [handler = std::move(handler)](FO_NAMESPACE FuncCallData& call) noexcept -> FO_NAMESPACE Entity::EventResult {
                    // An event with no arguments never reads the call data
                    FO_NAMESPACE ignore_unused(call);
                    handler(Detail::NativeReadArg<WrapperArgs>(call.ArgsData[arg_offset + I])...);
                    return FO_NAMESPACE Entity::EventResult::ContinueChain;
                },
                .SubscriptionPtr = 0,
                .Priority = priority,
                .HasExplicitResult = false,
            };
        }

        FO_NAMESPACE ptr<FO_NAMESPACE EntityEvent> _event;
    };

    // Like `EventProxy`, but for `///@ Event <Target> <Entity> <Name>(args)` tags, which have no `EntityEventWrapper` member: subscribes by string
    // name through `Entity::SubscribeEvent` with the same `IsGlobal` self-arg offset, and `Fire` dispatches through `Entity::FireEvent`
    template<bool IsGlobal, typename... WrapperArgs>
    class DynamicEventProxy
    {
    public:
        DynamicEventProxy(FO_NAMESPACE ptr<FO_NAMESPACE Entity> entity, FO_NAMESPACE string_view event_name) noexcept :
            _entity {entity},
            _name {event_name}
        {
        }

        template<typename Handler>
        void Subscribe(Handler&& handler, FO_NAMESPACE Entity::EventPriority priority = FO_NAMESPACE Entity::EventPriority::Normal) const
        {
            _entity.get_no_const()->SubscribeEvent(_name, MakeCallbackData(std::forward<Handler>(handler), priority, std::index_sequence_for<WrapperArgs...> {}));
        }

        void UnsubscribeAll() const noexcept { _entity.get_no_const()->UnsubscribeAllEvent(_name); }

        // Fires the dynamic event with `args`: wrappers are unwrapped through `NormalizeFireArg`, and non-global events prepend `_entity`
        // as the implicit self arg to match the layout subscribers expect
        auto Fire(WrapperArgs... args) const -> FO_NAMESPACE Entity::EventResult
        {
            if constexpr (IsGlobal) {
                FO_NAMESPACE array<FO_NAMESPACE NativeDataProvider::StorageEntryType, sizeof...(WrapperArgs)> temp_storage {};
                size_t storage_index = 0;
                FO_NAMESPACE array<FO_NAMESPACE ptr<void>, sizeof...(WrapperArgs)> args_data {Detail::NormalizeFireArg(args, temp_storage[storage_index++])...};
                FO_NAMESPACE FuncCallData call {.Accessor = &FO_NAMESPACE NativeDataProvider::NATIVE_DATA_ACCESSOR};
                call.ArgsData = args_data;
                return _entity.get_no_const()->FireEvent(_name, call);
            }
            else {
                FO_NAMESPACE array<FO_NAMESPACE NativeDataProvider::StorageEntryType, sizeof...(WrapperArgs) + 1> temp_storage {};
                size_t storage_index = 1;
                FO_NAMESPACE array<FO_NAMESPACE ptr<void>, sizeof...(WrapperArgs) + 1> args_data {FO_NAMESPACE NativeDataProvider::NormalizeArg(_entity, temp_storage[0]), Detail::NormalizeFireArg(args, temp_storage[storage_index++])...};
                FO_NAMESPACE FuncCallData call {.Accessor = &FO_NAMESPACE NativeDataProvider::NATIVE_DATA_ACCESSOR};
                call.ArgsData = args_data;
                return _entity.get_no_const()->FireEvent(_name, call);
            }
        }

    private:
        template<typename Handler, size_t... I>
        static auto MakeCallbackData(Handler handler, FO_NAMESPACE Entity::EventPriority priority, std::index_sequence<I...> /*ix*/) -> FO_NAMESPACE Entity::EventCallbackData
        {
            constexpr size_t arg_offset = IsGlobal ? size_t {0} : size_t {1};
            return FO_NAMESPACE Entity::EventCallbackData {
                .Callback = [handler = std::move(handler)](FO_NAMESPACE FuncCallData& call) noexcept -> FO_NAMESPACE Entity::EventResult {
                    // An event with no arguments never reads the call data
                    FO_NAMESPACE ignore_unused(call);
                    handler(Detail::NativeReadArg<WrapperArgs>(call.ArgsData[arg_offset + I])...);
                    return FO_NAMESPACE Entity::EventResult::ContinueChain;
                },
                .SubscriptionPtr = 0,
                .Priority = priority,
                .HasExplicitResult = false,
            };
        }

        FO_NAMESPACE ptr<FO_NAMESPACE Entity> _entity;
        FO_NAMESPACE string_view _name;
    };

    namespace Detail
    {
        // Reads one positional `ScriptFunc` argument from a `FuncCallData` slot: entity borrows and primitives sit there as typed storage
        // for `reinterpret_as`, while vectors and maps arrive as data proxies to iterate and rebuild element by element
        template<typename T>
        [[nodiscard]] auto NativeReadFuncArg(FO_NAMESPACE ptr<void> data) -> T
        {
            using bare = std::remove_cvref_t<T>;
            if constexpr (FO_NAMESPACE vector_collection<bare>) {
                FO_NAMESPACE ptr<FO_NAMESPACE NativeDataProvider::ArrayDataProxy> proxy = data.template reinterpret_as<FO_NAMESPACE NativeDataProvider::ArrayDataProxy>();
                bare result;
                const size_t count = proxy->Size();
                result.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    result.push_back(NativeReadFuncArg<typename bare::value_type>(proxy->Get(i)));
                }
                return result;
            }
            else if constexpr (FO_NAMESPACE map_collection<bare>) {
                // `DictDataProxy::Get(i)` returns the raw key and value pointers, each in the same slot layout the scalar branch reads,
                // so both recurse through `NativeReadFuncArg`
                FO_NAMESPACE ptr<FO_NAMESPACE NativeDataProvider::DictDataProxy> proxy = data.template reinterpret_as<FO_NAMESPACE NativeDataProvider::DictDataProxy>();
                bare result;
                const size_t count = proxy->Size();
                for (size_t i = 0; i < count; ++i) {
                    auto [k_ptr, v_ptr] = proxy->Get(i);
                    auto key = NativeReadFuncArg<typename bare::key_type>(k_ptr);
                    auto val = NativeReadFuncArg<typename bare::mapped_type>(v_ptr);
                    result.emplace(std::move(key), std::move(val));
                }
                return result;
            }
            else if constexpr (FO_NAMESPACE is_borrow_pointer_wrapper_v<bare>) {
                using element_type = typename bare::element_type;
                return FO_NAMESPACE NativeDataProvider::ReadTypedHandleSlot<element_type>(data);
            }
            else {
                return *data.template reinterpret_as<bare>();
            }
        }

        template<typename Fn, typename... Args, size_t... I>
        auto NativeInvokeFn(const Fn& fn, FO_NAMESPACE FuncCallData& call, std::index_sequence<I...> /*ix*/)
        {
            return fn(NativeReadFuncArg<Args>(call.ArgsData[I])...);
        }

        // Resolves the per-engine `NativeScriptBackend` and emplaces a fresh `ScriptFuncDesc`; defined in the .cpp so template bodies here
        // never need the backend complete, which would form an include cycle with `NativeScriptBackend.h`
        [[nodiscard]] auto AllocateNativeScriptFunc(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine) -> FO_NAMESPACE ScriptFuncDesc&;
    }

    namespace Detail
    {
        // Implements both `MakeScriptFunc` and `MakeGlobalScriptFunc`; `register_globally` adds the desc to `ScriptSystem::_globalFuncMap` so
        // `FindFunc<...>(name)` and AS `Invoke(name, ...)` reach it by name — the public templates fix the flag for explicit opt-in
        template<typename Ret, typename... Args, typename Fn>
        auto MakeScriptFuncImpl(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, Fn fn, bool register_globally) -> FO_NAMESPACE ScriptFunc<Ret, Args...>;
    }

    // Builds a `fo::ScriptFunc<Ret, Args...>` whose `Call` invokes a native callable (`Game.StartTimeEvent(delay, func)` is the canonical use);
    // the desc lives in the engine's `NativeScriptBackend` deque and the handle is a non-owning pointer, so copies stay valid while the engine lives
    template<typename Ret, typename... Args, typename Fn>
    [[nodiscard]] auto MakeScriptFunc(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
    {
        return Detail::MakeScriptFuncImpl<Ret, Args...>(engine, name, std::move(fn),
            /*register_globally=*/false);
    }

    // Like `MakeScriptFunc`, but also registers the desc in `ScriptSystem::_globalFuncMap`, so the engine's `Invoke(name, ...)` and `FindFunc`
    // resolve it by name. The map is a multimap: a reused name leaves both entries, and `FindFunc` returns the first with a matching signature
    template<typename Ret, typename... Args, typename Fn>
    [[nodiscard]] auto MakeGlobalScriptFunc(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
    {
        return Detail::MakeScriptFuncImpl<Ret, Args...>(engine, name, std::move(fn),
            /*register_globally=*/true);
    }

    namespace Detail
    {
        template<typename Ret, typename... Args, typename Fn>
        auto MakeScriptFuncImpl(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, Fn fn, bool register_globally) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
        {
            FO_NAMESPACE function<Ret(Args...)> wrapped {std::move(fn)};
            auto& desc = Detail::AllocateNativeScriptFunc(engine);
            desc.Name = engine->Hashes.to_hashed_string(name);

            // Only a globally registered desc carries `Args` / `Ret` from the engine type registry, because `ScriptSystem::ValidateArgs` behind
            // `FindFunc` and AS `Invoke` rejects a signature mismatch; an unmapped type asserts here instead of becoming a later silent `FindFunc` miss
            if (register_globally) {
                if constexpr (sizeof...(Args) > 0) {
                    (([&] {
                        FO_NAMESPACE nptr<const FO_NAMESPACE ComplexTypeDesc> type = engine->template GetEngineType<Args>();
                        FO_STRONG_ASSERT(type, "Native script argument type is not registered");
                        desc.Args.emplace_back(FO_NAMESPACE ArgDesc {.Name = {}, .Type = *type});
                    }()),
                        ...);
                }
                if constexpr (!std::is_same_v<Ret, void>) {
                    FO_NAMESPACE nptr<const FO_NAMESPACE ComplexTypeDesc> ret_type = engine->template GetEngineType<Ret>();
                    FO_STRONG_ASSERT(ret_type, "Native script return type is not registered");
                    desc.Ret = *ret_type;
                }
            }
            desc.AttributeChecker = [](FO_NAMESPACE string_view) noexcept { return false; };
            desc.Call = [callable = std::move(wrapped)](FO_NAMESPACE FuncCallData& call) {
                if constexpr (std::is_same_v<Ret, void>) {
                    Detail::NativeInvokeFn<decltype(callable), Args...>(callable, call, std::index_sequence_for<Args...> {});
                }
                else {
                    // Non-void `Call` gets a `RetData` owned by the caller's storage variant: container returns point at a data proxy wrapping the
                    // caller's container and go back through the accessor, everything else is written straight through the `Ret` slot
                    auto result = Detail::NativeInvokeFn<decltype(callable), Args...>(callable, call, std::index_sequence_for<Args...> {});
                    FO_STRONG_ASSERT(call.RetData, "Native script call has no return value storage");
                    if constexpr (FO_NAMESPACE vector_collection<Ret>) {
                        call.Accessor->ClearArray(call.RetData);
                        for (auto& element : result) {
                            // `AddArrayElement` copies through the proxy's add callback, so the mutable `&element` only feeds the copy site; `result` dies right after
                            call.Accessor->AddArrayElement(call.RetData, &element);
                        }
                    }
                    else if constexpr (FO_NAMESPACE map_collection<Ret>) {
                        call.Accessor->ClearDict(call.RetData);
                        for (auto& kv : result) {
                            // Map iteration yields `pair<const K, V>`, so the key pointer already matches the `const key_type*` the proxy's add callback reads
                            call.Accessor->AddDictElement(call.RetData, const_cast<typename Ret::key_type*>(&kv.first), &kv.second);
                        }
                    }
                    else {
                        *call.RetData.template reinterpret_as<Ret>() = std::move(result);
                    }
                }
            };

            if (register_globally) {
                // `BaseEngine` is a `ScriptSystem`; this inserts the desc pointer into `_globalFuncMap` keyed by `desc.Name`. The desc keeps a
                // stable address in the backend deque for the engine's lifetime
                engine->AddGlobalScriptFunc(&desc);
            }

            return FO_NAMESPACE ScriptFunc<Ret, Args...> {&desc};
        }
    } // namespace Detail

    template<typename Ret, typename... Args, typename Fn>
    auto ModuleInitContextBase::MakeScriptFunc(FO_NAMESPACE string_view name, Fn fn) const -> FO_NAMESPACE ScriptFunc<Ret, Args...>
    {
        return NativeScripts::MakeScriptFunc<Ret, Args...>(Engine, name, std::move(fn));
    }

    namespace Detail
    {
        // Tag dispatch for the deduced `ctx.MakeScriptFunc(name, fn)` overload, indexed by the lambda's `operator()` pointer type; the four
        // specializations cover the cv / noexcept shapes of a non-generic lambda, while generic or overloaded callables need the explicit form
        template<typename T>
        struct ScriptFuncSig;

        template<typename C, typename Ret, typename... Args>
        struct ScriptFuncSig<Ret (C::*)(Args...) const>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct ScriptFuncSig<Ret (C::*)(Args...)>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct ScriptFuncSig<Ret (C::*)(Args...) const noexcept>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct ScriptFuncSig<Ret (C::*)(Args...) noexcept>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };
    }

    template<typename Fn>
    auto ModuleInitContextBase::MakeScriptFunc(FO_NAMESPACE string_view name, Fn fn) const
    {
        return Detail::ScriptFuncSig<decltype(&Fn::operator())>::Make(*this, name, std::move(fn));
    }

    template<typename Ret, typename... Args, typename Fn>
    auto ModuleInitContextBase::MakeGlobalScriptFunc(FO_NAMESPACE string_view name, Fn fn) const -> FO_NAMESPACE ScriptFunc<Ret, Args...>
    {
        return NativeScripts::MakeGlobalScriptFunc<Ret, Args...>(Engine, name, std::move(fn));
    }

    namespace Detail
    {
        // `ScriptFuncSig`'s counterpart for `ctx.MakeGlobalScriptFunc(name, fn)`: reads `Ret` / `Args...` off the lambda's `operator()` and forwards to the explicit form
        template<typename T>
        struct GlobalScriptFuncSig;

        template<typename C, typename Ret, typename... Args>
        struct GlobalScriptFuncSig<Ret (C::*)(Args...) const>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeGlobalScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct GlobalScriptFuncSig<Ret (C::*)(Args...)>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeGlobalScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct GlobalScriptFuncSig<Ret (C::*)(Args...) const noexcept>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeGlobalScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };

        template<typename C, typename Ret, typename... Args>
        struct GlobalScriptFuncSig<Ret (C::*)(Args...) noexcept>
        {
            template<typename Ctx, typename Fn>
            static auto Make(const Ctx& ctx, FO_NAMESPACE string_view name, Fn fn) -> FO_NAMESPACE ScriptFunc<Ret, Args...>
            {
                return ctx.template MakeGlobalScriptFunc<Ret, Args...>(name, std::move(fn));
            }
        };
    }

    template<typename Fn>
    auto ModuleInitContextBase::MakeGlobalScriptFunc(FO_NAMESPACE string_view name, Fn fn) const
    {
        return Detail::GlobalScriptFuncSig<decltype(&Fn::operator())>::Make(*this, name, std::move(fn));
    }

    namespace Detail
    {
        // Serializes one `SendRemoteCall` argument in the exact wire format of AS `OutboundRemoteCallFunc`: arithmetic types and `hstring` hashes
        // as raw bytes, strings as `int32_t` length + bytes with no terminator, containers as `int32_t` count + recursively encoded items; anything else fails to compile
        template<typename T>
        void WriteRemoteCallArg(FO_NAMESPACE data_writer& writer, const T& arg)
        {
            using bare = std::remove_cvref_t<T>;
            if constexpr (std::is_arithmetic_v<bare>) {
                writer.template write<bare>(arg);
            }
            else if constexpr (std::is_same_v<bare, FO_NAMESPACE hstring>) {
                writer.template write<FO_NAMESPACE hstring::hash_t>(arg.as_hash());
            }
            else if constexpr (FO_NAMESPACE vector_collection<bare>) {
                // AS array wire format: `int32_t` count followed by element-wise encodings, recursed so nested types reuse the per-type rules
                writer.template write<int32_t>(FO_NAMESPACE numeric_cast<int32_t>(arg.size()));
                for (const auto& elem : arg) {
                    WriteRemoteCallArg(writer, elem);
                }
            }
            else if constexpr (FO_NAMESPACE map_collection<bare>) {
                // AS dict wire format: `int32_t` count followed by (key + value) pairs, each encoded by the regular per-type rules
                writer.template write<int32_t>(FO_NAMESPACE numeric_cast<int32_t>(arg.size()));
                for (const auto& kv : arg) {
                    WriteRemoteCallArg(writer, kv.first);
                    WriteRemoteCallArg(writer, kv.second);
                }
            }
            else if constexpr (std::is_constructible_v<FO_NAMESPACE string_view, const bare&>) {
                // Catches `string`, `string_view`, `const char*` and string literals, all encoded like AS's `string`: `int32_t` length + bytes
                FO_NAMESPACE string_view sv {arg};
                writer.template write<int32_t>(FO_NAMESPACE numeric_cast<int32_t>(sv.length()));
                writer.write_string_bytes(sv);
            }
            else {
                static_assert(!std::is_same_v<bare, bare>,
                    "SendRemoteCall: unsupported argument type "
                    "(primitives, vector<T>, string-like, and hstring are bridged)");
            }
        }

        // Reverse of `WriteRemoteCallArg`, mirroring AS `InboundRemoteCallHandler` so packets from AS-side `Player.<Side>Call.<Name>(args...)`
        // decode identically for the synth-emitted `Bind_<Name>` handlers: same byte layout, same `hstring` hash resolution
        template<typename T>
        [[nodiscard]] auto ReadRemoteCallArg(FO_NAMESPACE data_reader& reader, FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine) -> T
        {
            using bare = std::remove_cvref_t<T>;
            if constexpr (std::is_arithmetic_v<bare>) {
                return reader.template read<bare>();
            }
            else if constexpr (std::is_same_v<bare, FO_NAMESPACE hstring>) {
                const auto hash = reader.template read<FO_NAMESPACE hstring::hash_t>();
                return engine->Hashes.resolve_hash(hash);
            }
            else if constexpr (std::is_same_v<bare, FO_NAMESPACE string>) {
                const auto len = reader.template read<int32_t>();
                FO_STRONG_ASSERT(len >= 0, "Remote call string length is negative", len);
                const size_t size = FO_NAMESPACE numeric_cast<size_t>(len);
                if (size == 0) {
                    return {};
                }
                const FO_NAMESPACE nptr<const char> bytes = reader.template read_ptr<char>(size);
                return FO_NAMESPACE string {bytes.get(), size};
            }
            else if constexpr (FO_NAMESPACE vector_collection<bare>) {
                // AS array wire format: `int32_t` count followed by element-wise encodings, decoded with the writer's recursion
                const auto count = reader.template read<int32_t>();
                FO_STRONG_ASSERT(count >= 0, "Remote call array length is negative", count);
                bare result;
                result.reserve(FO_NAMESPACE numeric_cast<size_t>(count));
                for (int32_t i = 0; i < count; ++i) {
                    result.push_back(ReadRemoteCallArg<typename bare::value_type>(reader, engine));
                }
                return result;
            }
            else if constexpr (FO_NAMESPACE map_collection<bare>) {
                // AS dict wire format: `int32_t` count followed by (key + value) pairs, decoded with the writer's recursion
                const auto count = reader.template read<int32_t>();
                FO_STRONG_ASSERT(count >= 0, "Remote call dictionary length is negative", count);
                bare result;
                for (int32_t i = 0; i < count; ++i) {
                    auto key = ReadRemoteCallArg<typename bare::key_type>(reader, engine);
                    auto val = ReadRemoteCallArg<typename bare::mapped_type>(reader, engine);
                    result.emplace(std::move(key), std::move(val));
                }
                return result;
            }
            else {
                static_assert(!std::is_same_v<bare, bare>,
                    "ReadRemoteCallArg: unsupported argument type "
                    "(primitives, vector<T>, map<K,V>, string, and hstring are bridged)");
            }
        }

        template<typename... Args>
        [[nodiscard]] auto ReadRemoteCallArgs(FO_NAMESPACE data_reader& reader, FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine) -> std::tuple<Args...>
        {
            std::tuple<Args...> args;
            [&]<size_t... Indexes>(std::index_sequence<Indexes...>) {
                // The comma fold guarantees packet-order reads; passing the reads to `std::tuple`'s constructor would not, since function
                // argument evaluation order is unspecified
                ((std::get<Indexes>(args) = ReadRemoteCallArg<std::tuple_element_t<Indexes, std::tuple<Args...>>>(reader, engine)), ...);
            }(std::index_sequence_for<Args...> {});
            return args;
        }
    }

    // Outbound RemoteCall in the AS wire format, so an inbound handler declared via `///@ RemoteCall` — in `.fos` or in a native module — decodes it
    // identically. `caller` follows the AS contract: a player or its critter on the server, the local `ptr<Player>` on the client
    template<typename... Args>
    void SendRemoteCall(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, FO_NAMESPACE ptr<FO_NAMESPACE Entity> caller, const Args&... args)
    {
        FO_NAMESPACE vector<uint8_t> data;
        FO_NAMESPACE data_writer writer {data};
        (Detail::WriteRemoteCallArg(writer, args), ...);
        engine->SendRemoteCall(engine->Hashes.to_hashed_string(name), caller, data);
    }

    template<typename... Args>
    void ModuleInitContextBase::SendRemoteCall(FO_NAMESPACE string_view name, FO_NAMESPACE ptr<FO_NAMESPACE Entity> caller, const Args&... args) const
    {
        NativeScripts::SendRemoteCall<Args...>(Engine, name, caller, args...);
    }

    // Binds the native handler of a `///@ RemoteCall` declared in a native module; it MUST run once at module init for every such call, or
    // `VerifyBindedRemoteCalls()` asserts at startup. The handler gets the nullable `nptr<Entity>` caller first, then the decoded args
    template<typename... Args, typename Handler>
    void BindRemoteCall(FO_NAMESPACE ptr<FO_NAMESPACE BaseEngine> engine, FO_NAMESPACE string_view name, Handler handler)
    {
        FO_NAMESPACE hstring hashed = engine->Hashes.to_hashed_string(name);
        engine->SetRemoteCallHandler(
            hashed,
            [engine, handler = std::move(handler)](FO_NAMESPACE hstring, FO_NAMESPACE nptr<FO_NAMESPACE Entity> caller, FO_NAMESPACE span<uint8_t> data, FO_NAMESPACE shared_ptr<FO_NAMESPACE ScriptCallCompletion> completion) FO_DEFERRED {
                // The completion token keeps the detached call accounted until the handler returns
                FO_NAMESPACE ignore_unused(completion);

                FO_NAMESPACE data_reader reader {data};
                std::tuple<Args...> args = Detail::ReadRemoteCallArgs<Args...>(reader, engine);
                reader.verify_end();
                std::apply([&](auto&&... a) { handler(caller, std::forward<decltype(a)>(a)...); }, std::move(args));
            },
            FO_NAMESPACE BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    template<typename... Args, typename Handler>
    void ModuleInitContextBase::BindRemoteCall(FO_NAMESPACE string_view name, Handler handler) const
    {
        NativeScripts::BindRemoteCall<Args...>(Engine, name, std::move(handler));
    }
}

#endif
