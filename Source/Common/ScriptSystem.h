// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Properties.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ScriptSystemException);
FO_DECLARE_EXCEPTION(ScriptException);
FO_DECLARE_EXCEPTION(ScriptCoreException);
FO_DECLARE_EXCEPTION(ScriptCallException);
FO_DECLARE_EXCEPTION(ScriptCompilerException);

enum class ScriptEnum_uint8 : uint8_t
{
};
enum class ScriptEnum_uint16 : uint16_t
{
};
enum class ScriptEnum_int32 : int32_t
{
};
enum class ScriptEnum_uint32 : uint32_t
{
};

using GameProperty = ScriptEnum_uint16;
using PlayerProperty = ScriptEnum_uint16;
using ItemProperty = ScriptEnum_uint16;
using CritterProperty = ScriptEnum_uint16;
using MapProperty = ScriptEnum_uint16;
using LocationProperty = ScriptEnum_uint16;

class ScriptSystem;
class FileSystem;

class Property;
class PropertyRawData;
class PropertyRegistrar;

class EngineMetadata;
class BaseEngine;

class Entity;
using AbstractItem = Entity;
using ScriptSelfEntity = Entity;

class DynamicRefTypeInstance final : public refcounted<DynamicRefTypeInstance>
{
public:
    explicit DynamicRefTypeInstance(ptr<const PropertyRegistrar> registrar) noexcept;
    DynamicRefTypeInstance(const DynamicRefTypeInstance&) = delete;
    DynamicRefTypeInstance(DynamicRefTypeInstance&&) = delete;
    auto operator=(const DynamicRefTypeInstance&) -> DynamicRefTypeInstance& = delete;
    auto operator=(DynamicRefTypeInstance&&) -> DynamicRefTypeInstance& = delete;
    ~DynamicRefTypeInstance() noexcept;

    [[nodiscard]] auto GetRawData(ptr<const Property> prop) const -> span<const uint8_t>;
    [[nodiscard]] auto GetSerializedRawData(const BaseTypeDesc& base_type) -> const_span<uint8_t>;

    void LoadFromRawData(const BaseTypeDesc& base_type, span<const uint8_t> raw_data);
    void SetValue(ptr<const Property> prop, PropertyRawData& prop_data);

private:
    auto GetProps() noexcept -> ptr<Properties>;
    auto GetProps() const noexcept -> ptr<const Properties>;

    ptr<const PropertyRegistrar> _registrar;
    optional<Properties> _props {};
    vector<uint8_t> _cachedRawData {};
    bool _cachedRawDataDirty {};
};

template<typename T>
using readonly_vector = const vector<T>&;
template<typename K, typename V>
using readonly_map = const map<K, V>&;

// Both manifests use the metadata spelling, including mutable slots, nullable arguments and nested callbacks
auto MakeScriptTypeSignature(const ComplexTypeDesc& type) -> string;
auto MakeScriptArgsSignature(const_span<ArgDesc> args) -> string;

struct ScriptFuncDesc;

class DataAccessor
{
public:
    [[nodiscard]] virtual auto GetBackendIndex() const noexcept -> int32_t = 0;
    [[nodiscard]] virtual auto GetArraySize(ptr<void> /*data*/) const -> size_t { throw InvalidCallException(FO_LINE_STR); }
    [[nodiscard]] virtual auto GetArrayElement(ptr<void> /*data*/, size_t /*index*/) const -> ptr<void> { throw InvalidCallException(FO_LINE_STR); }
    [[nodiscard]] virtual auto GetDictSize(ptr<void> /*data*/) const -> size_t { throw InvalidCallException(FO_LINE_STR); }
    [[nodiscard]] virtual auto GetDictElement(ptr<void> /*data*/, size_t /*index*/) const -> pair<ptr<void>, ptr<void>> { throw InvalidCallException(FO_LINE_STR); }
    [[nodiscard]] virtual auto GetCallback(ptr<void> /*data*/) const -> unique_del_nptr<const ScriptFuncDesc> { throw InvalidCallException(FO_LINE_STR); }
    virtual void ClearArray(ptr<void> /*data*/) const { throw InvalidCallException(FO_LINE_STR); }
    FO_LTA_RUNS_SCRIPTS virtual void AddArrayElement(ptr<void> /*data*/, ptr<void> /*value*/) const { throw InvalidCallException(FO_LINE_STR); }
    virtual void ClearDict(ptr<void> /*data*/) const { throw InvalidCallException(FO_LINE_STR); }
    FO_LTA_RUNS_SCRIPTS virtual void AddDictElement(ptr<void> /*data*/, ptr<void> /*key*/, ptr<void> /*value*/) const { throw InvalidCallException(FO_LINE_STR); }
    virtual auto ReadArrayRaw(ptr<void> /*data*/, span<uint8_t> /*dest*/) const -> bool { return false; }
    virtual auto WriteArrayRaw(ptr<void> /*data*/, const_span<uint8_t> /*src*/) const -> bool { return false; }
    virtual ~DataAccessor() = default;
};

class ScriptCallReturnValueOwner final
{
public:
    ScriptCallReturnValueOwner() noexcept = default;
    explicit ScriptCallReturnValueOwner(FO_LTA_NO_SCRIPTS function<void()>&& cleanup) noexcept :
        _cleanup {std::move(cleanup)}
    {
    }

    ScriptCallReturnValueOwner(const ScriptCallReturnValueOwner&) = delete;
    auto operator=(const ScriptCallReturnValueOwner&) -> ScriptCallReturnValueOwner& = delete;

    ScriptCallReturnValueOwner(ScriptCallReturnValueOwner&& other) noexcept :
        _cleanup {std::move(other._cleanup)}
    {
        other._cleanup = {};
    }

    auto operator=(ScriptCallReturnValueOwner&& other) noexcept -> ScriptCallReturnValueOwner&
    {
        if (this != &other) {
            Reset(std::move(other._cleanup));
            other._cleanup = {};
        }

        return *this;
    }

    ~ScriptCallReturnValueOwner() noexcept { Reset(); }

    void Reset(FO_LTA_NO_SCRIPTS function<void()>&& cleanup = {}) noexcept
    {
        FO_LTA_NO_SCRIPTS function<void()> previous {std::move(_cleanup)};
        _cleanup = std::move(cleanup);

        if (previous) {
            previous();
        }
    }

private:
    FO_LTA_NO_SCRIPTS function<void()> _cleanup {};
};

// Detached RPC accounting token; captured by the backend-independent completion callback
class ScriptCallCompletion final
{
public:
    explicit ScriptCallCompletion(FO_LTA_NO_SCRIPTS function<void()> cleanup) :
        _cleanup {std::move(cleanup)}
    {
        FO_VERIFY_AND_THROW(_cleanup, "Script call completion requires cleanup");
    }
    ScriptCallCompletion(const ScriptCallCompletion&) = delete;
    auto operator=(const ScriptCallCompletion&) -> ScriptCallCompletion& = delete;
    ~ScriptCallCompletion() noexcept { _cleanup(); }

private:
    FO_LTA_NO_SCRIPTS function<void()> _cleanup;
};

struct FuncCallData
{
    ptr<const DataAccessor> Accessor;
    const_span<ptr<void>> ArgsData {};
    nptr<void> RetData {};
    ScriptCallReturnValueOwner RetValueOwner {};
    // A backend takes ownership when script execution outlives the native call
    function<void(bool)> Completion {};
    // Permission for detached callbacks only; default completion retains the script context
    bool CompletionOnAnyThread {};
};

namespace NativeDataProvider
{
    // Shows one argument of a call, whose list belongs to whoever waits for the call
    class ArrayDataProxy
    {
    public:
        // Mutable array
        template<typename T>
            requires(vector_collection<T>)
        explicit ArrayDataProxy(T& cont) noexcept :
            _cont {make_ptr(&cont).void_cast()},
            _size {&SizeOf<T>},
            _get {&GetFrom<T>},
            _clear {&ClearAll<T>},
            _add {&AddTo<T>}
        {
        }

        // Const array
        template<typename T>
            requires(vector_collection<T>)
        explicit ArrayDataProxy(const T& cont) noexcept :
            _cont {make_ptr(&cont).void_cast()},
            _size {&SizeOf<T>},
            _get {&GetFrom<const T>}
        {
        }

        [[nodiscard]] auto Size() const noexcept -> size_t { return _size(_cont); }
        [[nodiscard]] auto Get(size_t index) const noexcept -> ptr<void> { return _get(_cont, index); }

        void Add(ptr<void> value)
        {
            if (_add == nullptr) {
                throw InvalidCallException(FO_LINE_STR);
            }

            _add(_cont, value);
        }

        void Clear()
        {
            if (_clear == nullptr) {
                throw InvalidCallException(FO_LINE_STR);
            }

            _clear(_cont);
        }

    private:
        template<typename T>
        static auto SizeOf(ptr<void> cont) noexcept -> size_t
        {
            return cast_from_void<const T*>(cont.get())->size();
        }

        template<typename T>
        static auto GetFrom(ptr<void> cont, size_t index) noexcept -> ptr<void>
        {
            return make_ptr(&(*cast_from_void<T*>(cont.get()))[index]).void_cast();
        }

        template<typename T>
        static void ClearAll(ptr<void> cont)
        {
            cast_from_void<T*>(cont.get())->clear();
        }

        template<typename T>
        static void AddTo(ptr<void> cont, ptr<void> value)
        {
            cast_from_void<T*>(cont.get())->emplace_back(*cast_from_void<typename T::value_type*>(value.get()));
        }

        ptr<void> _cont;
        FO_LTA_NO_SCRIPTS size_t (*_size)(ptr<void>) noexcept;
        FO_LTA_NO_SCRIPTS ptr<void> (*_get)(ptr<void>, size_t) noexcept;
        FO_LTA_NO_SCRIPTS void (*_clear)(ptr<void>) {};
        FO_LTA_NO_SCRIPTS void (*_add)(ptr<void>, ptr<void>) {};
    };

    class DictDataProxy
    {
    public:
        // Mutable dict
        template<typename T>
            requires(map_collection<T>)
        explicit DictDataProxy(T& cont)
        {
            _refreshCallback = [&](vector<pair<ptr<void>, ptr<void>>>& entries) {
                entries.clear();
                entries.reserve(cont.size());

                for (auto&& entry : cont) {
                    entries.emplace_back(make_ptr(&entry.first).void_cast(), make_ptr(&entry.second).void_cast());
                }
            };

            _clearCallback = [&]() FO_DEFERRED { cont.clear(); };
            _addCallback = [&](ptr<void> key, ptr<void> value) FO_DEFERRED { cont.emplace(*cast_from_void<const typename T::key_type*>(key.get()), *cast_from_void<typename T::mapped_type*>(value.get())); };
        }

        // Const dict
        template<typename T>
            requires(map_collection<T>)
        explicit DictDataProxy(const T& cont)
        {
            _refreshCallback = [&](vector<pair<ptr<void>, ptr<void>>>& entries) {
                entries.clear();
                entries.reserve(cont.size());

                for (auto&& entry : cont) {
                    entries.emplace_back(make_ptr(&entry.first).void_cast(), make_ptr(&entry.second).void_cast());
                }
            };

            _clearCallback = []() FO_DEFERRED { throw InvalidCallException(FO_LINE_STR); };
            _addCallback = [](ptr<void> /*key*/, ptr<void> /*value*/) FO_DEFERRED { throw InvalidCallException(FO_LINE_STR); };
        }

        [[nodiscard]] auto Size() const -> size_t
        {
            Refresh();
            return _ptrs.size();
        }

        [[nodiscard]] auto Get(size_t index) const -> pair<ptr<void>, ptr<void>>
        {
            if (_dirty) {
                Refresh();
            }

            return _ptrs[index];
        }

        void Add(ptr<void> key, ptr<void> value)
        {
            _addCallback(key, value);
            _dirty = true;
        }

        void Clear()
        {
            _clearCallback();
            _ptrs.clear();
            _dirty = true;
        }

    private:
        void Refresh() const
        {
            _refreshCallback(_ptrs);
            _dirty = false;
        }

        mutable vector<pair<ptr<void>, ptr<void>>> _ptrs {};
        mutable bool _dirty {true};
        FO_LTA_NO_SCRIPTS function<void(vector<pair<ptr<void>, ptr<void>>>&)> _refreshCallback {};
        FO_LTA_NO_SCRIPTS function<void()> _clearCallback {};
        FO_LTA_NO_SCRIPTS function<void(ptr<void>, ptr<void>)> _addCallback {};
    };

    using StorageEntryType = variant<int32_t, ArrayDataProxy, DictDataProxy, nptr<Entity>>;

    class NativeDataAccessor final : public DataAccessor
    {
    public:
        [[nodiscard]] auto GetBackendIndex() const noexcept -> int32_t override { return -1; }
        [[nodiscard]] auto GetArraySize(ptr<void> data) const -> size_t override { return cast_from_void<ArrayDataProxy*>(data.get())->Size(); }
        [[nodiscard]] auto GetArrayElement(ptr<void> data, size_t index) const -> ptr<void> override { return cast_from_void<ArrayDataProxy*>(data.get())->Get(index); }
        [[nodiscard]] auto GetDictSize(ptr<void> data) const -> size_t override { return cast_from_void<DictDataProxy*>(data.get())->Size(); }
        [[nodiscard]] auto GetDictElement(ptr<void> data, size_t index) const -> pair<ptr<void>, ptr<void>> override { return cast_from_void<DictDataProxy*>(data.get())->Get(index); }
        [[nodiscard]] auto GetCallback(ptr<void> /*data*/) const -> unique_del_nptr<const ScriptFuncDesc> override { throw NotSupportedException(FO_LINE_STR); }

        void ClearArray(ptr<void> data) const override { cast_from_void<ArrayDataProxy*>(data.get())->Clear(); }
        void AddArrayElement(ptr<void> data, ptr<void> value) const override { cast_from_void<ArrayDataProxy*>(data.get())->Add(value); }
        void ClearDict(ptr<void> data) const override { cast_from_void<DictDataProxy*>(data.get())->Clear(); }
        void AddDictElement(ptr<void> data, ptr<void> key, ptr<void> value) const override { cast_from_void<DictDataProxy*>(data.get())->Add(key, value); }
    };

    static constexpr NativeDataAccessor NATIVE_DATA_ACCESSOR {};

    template<class T>
    static auto NormalizeArg(FO_LTA_ACCEPTS_DESTROYED T&& arg, StorageEntryType& temp_storage) -> ptr<void> // NOLINT(cppcoreguidelines-missing-std-forward)
    {
        using raw_t = std::remove_cvref_t<T>;

        if constexpr (vector_collection<raw_t>) {
            return make_ptr(&temp_storage.emplace<ArrayDataProxy>(arg)).void_cast();
        }
        else if constexpr (map_collection<raw_t>) {
            return make_ptr(&temp_storage.emplace<DictDataProxy>(arg)).void_cast();
        }
        else if constexpr (is_borrow_pointer_wrapper_v<raw_t>) {
            using wrapped_t = std::remove_const_t<typename raw_t::element_type>;
            if constexpr (std::is_base_of_v<Entity, wrapped_t>) {
                ptr<nptr<Entity>> entity {&temp_storage.emplace<nptr<Entity>>(arg)};
                return make_ptr(entity->get_pp()).void_cast();
            }
            else {
                return make_ptr(&arg).void_cast();
            }
        }
        else if constexpr (std::is_pointer_v<raw_t>) {
            static_assert(always_false_v<T>, "Raw pointer native script ABI arguments are not supported; use ptr/nptr");
        }
        else {
            return make_ptr(&arg).void_cast();
        }
    }
}

// Threads share the description of a function without a lock, so it is complete before anybody else gets it and constant
// from then on
struct ScriptFuncDesc
{
    using CallType = function<void(FuncCallData&)>;
    using AttributeCheckerType = function<bool(string_view)>;
    using ReturnValueCleanerType = copyable_function<void(ptr<void>)>;

    hstring Name {};
    vector<ArgDesc> Args {};
    ComplexTypeDesc Ret {};
    CallType Call {};
    FO_LTA_NO_SCRIPTS AttributeCheckerType AttributeChecker {};
    FO_LTA_NO_SCRIPTS ReturnValueCleanerType ReturnValueCleaner {};
    uintptr_t DelegateObj {};
};

using ScriptFuncName = pair<hstring, uintptr_t>; // Name + Delegate object address

inline void IgnoreBorrowedScriptFuncDesc(ptr<const ScriptFuncDesc> func) noexcept
{
    ignore_unused(func);
}

inline auto MakeBorrowedScriptFuncDesc(ptr<const ScriptFuncDesc> func) -> unique_del_ptr<const ScriptFuncDesc>
{
    return make_unique_del_ptr(func, IgnoreBorrowedScriptFuncDesc);
}

template<typename TRet, typename... Args>
class ScriptFunc final
{
public:
    ScriptFunc() noexcept = default;

    explicit ScriptFunc(ptr<const ScriptFuncDesc> func) noexcept :
        _func {MakeBorrowedScriptFuncDesc(func)}
    {
        if constexpr (!std::is_same_v<TRet, void>) {
            _returnValueCleaner = func->ReturnValueCleaner;
        }
    }

    explicit ScriptFunc(unique_del_nptr<const ScriptFuncDesc> func) noexcept :
        _func {std::move(func)}
    {
        if constexpr (!std::is_same_v<TRet, void>) {
            _returnValueCleaner = _func ? _func->ReturnValueCleaner : ScriptFuncDesc::ReturnValueCleanerType {};
        }
    }

    ScriptFunc(const ScriptFunc&) = delete;
    ScriptFunc(ScriptFunc&& other) noexcept :
        _func {std::move(other._func)},
        _ret {std::move(other._ret)}
    {
        if constexpr (!std::is_same_v<TRet, void>) {
            _returnValueCleaner = std::move(other._returnValueCleaner);
            other._returnValueCleaner = {};
        }
    }

    auto operator=(const ScriptFunc&) = delete;

    auto operator=(ScriptFunc&& other) noexcept -> ScriptFunc&
    {
        if (this != std::addressof(other)) {
            ClearStoredReturn();
            _func = std::move(other._func);
            _ret = std::move(other._ret);

            if constexpr (!std::is_same_v<TRet, void>) {
                _returnValueCleaner = std::move(other._returnValueCleaner);
                other._returnValueCleaner = {};
            }
        }

        return *this;
    }
    ~ScriptFunc() { ClearStoredReturn(); }

    [[nodiscard]] explicit operator bool() const noexcept { return !!_func; }

    [[nodiscard]] auto IsDelegate() const noexcept -> bool
    {
        if (!_func) {
            return false;
        }

        FO_STRONG_ASSERT(_func, "Script function is null");
        return _func->DelegateObj != 0;
    }

    [[nodiscard]] auto GetName() const noexcept -> ScriptFuncName
    {
        if (_func) {
            FO_STRONG_ASSERT(_func, "Script function is null");
            return ScriptFuncName(_func->Name, _func->DelegateObj);
        }

        return ScriptFuncName();
    }

    [[nodiscard]] auto HasAttribute(string_view attribute) const noexcept -> bool
    {
        if (!_func) {
            return false;
        }

        FO_STRONG_ASSERT(_func, "Script function is null");
        return _func->AttributeChecker(attribute);
    }

    [[nodiscard]] auto GetResult() noexcept -> TRet
    {
        static_assert(!std::is_same_v<TRet, void> || always_false_v<TRet>);

        if constexpr (HANDLE_RETURN) {
            using elem_t = typename TRet::element_type;

            if constexpr (std::is_base_of_v<Entity, std::remove_const_t<elem_t>>) {
                nptr<Entity> base_entity {cast_from_void<Entity*>(_ret.get())};
                auto target_entity {base_entity.template dyn_cast<elem_t>()};
                FO_STRONG_ASSERT(!base_entity || target_entity, "Returned script entity type does not match native return type");
                return TRet {target_entity};
            }
            else if constexpr (std::is_void_v<elem_t>) {
                return TRet {_ret};
            }
            else {
                return TRet {cast_from_void<elem_t*>(_ret.get())};
            }
        }
        else {
            return _ret;
        }
    }

    // Without a result the call leaves the object as it is, so the script functions of shared content run through a const one.
    // A result stays in the object until GetResult() reads it
    FO_LTA_RUNS_SCRIPTS auto Call(FO_LTA_ACCEPTS_DESTROYED const Args&... args) const noexcept -> bool
        requires(std::is_void_v<TRet>)
    {
        return CallWithCompletion({}, args...);
    }

    FO_LTA_RUNS_SCRIPTS auto Call(FO_LTA_ACCEPTS_DESTROYED const Args&... args) noexcept -> bool
        requires(!std::is_void_v<TRet>)
    {
        return CallWithCompletion({}, args...);
    }

    FO_LTA_RUNS_SCRIPTS auto CallWithCompletion(function<void(bool)> completion, FO_LTA_ACCEPTS_DESTROYED const Args&... args) const noexcept -> bool
        requires(std::is_void_v<TRet>)
    {
        return Invoke(nullptr, std::move(completion), args...);
    }

    FO_LTA_RUNS_SCRIPTS auto CallWithCompletion(function<void(bool)> completion, FO_LTA_ACCEPTS_DESTROYED const Args&... args) noexcept -> bool
        requires(!std::is_void_v<TRet>)
    {
        return Invoke(&_ret, std::move(completion), args...);
    }

private:
    static constexpr bool HANDLE_RETURN {specialization_of<TRet, ptr> || specialization_of<TRet, nptr>};
    using ReturnStorage = std::conditional_t<HANDLE_RETURN, nptr<void>, std::conditional_t<std::is_same_v<TRet, void>, int32_t, TRet>>;
    using ReturnValueCleanerStorage = std::conditional_t<std::is_same_v<TRet, void>, std::nullptr_t, ScriptFuncDesc::ReturnValueCleanerType>;

    FO_LTA_RUNS_SCRIPTS auto Invoke([[maybe_unused]] nptr<ReturnStorage> ret, function<void(bool)> completion, FO_LTA_ACCEPTS_DESTROYED const Args&... args) const noexcept -> bool
    {
        if (!_func) {
            if (completion) {
                safe_call([&] { completion(false); });
            }

            return false;
        }

        array<NativeDataProvider::StorageEntryType, sizeof...(Args) + (std::is_same_v<TRet, void> ? 0 : 1)> temp_storage {};
        size_t storage_index {0};
        array<ptr<void>, sizeof...(Args)> args_data {([&] { return NativeDataProvider::NormalizeArg(args, temp_storage[storage_index++]); }())...};
        auto accessor {make_ptr(&NativeDataProvider::NATIVE_DATA_ACCESSOR)};
        FuncCallData call {.Accessor = accessor};
        call.ArgsData = args_data;

        call.Completion = std::move(completion);
        bool call_result {false};
        auto complete {scope_exit([&]() noexcept {
            if (call.Completion) {
                safe_call([&] { call.Completion(call_result); });
            }
        })};

        if constexpr (HANDLE_RETURN) {
            // Argument normalization would redirect the returned handle into temporary storage
            call.RetData = make_ptr(ret->get_pp()).void_cast();
        }
        else if constexpr (!std::is_same_v<TRet, void>) {
            call.RetData = NativeDataProvider::NormalizeArg(*ret, temp_storage[storage_index]);
        }

        try {
            _func->Call(call);
            call_result = true;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }

        return call_result;
    }

    void ClearStoredReturn() noexcept
    {
        if constexpr (!std::is_same_v<TRet, void>) {
            if (_returnValueCleaner) {
                if constexpr (HANDLE_RETURN) {
                    safe_call([this] { _returnValueCleaner(make_ptr(_ret.get_pp()).void_cast()); });
                }
                else {
                    safe_call([this] { _returnValueCleaner(make_ptr(&_ret).void_cast()); });
                }
            }
        }
    }

    unique_del_nptr<const ScriptFuncDesc> _func {};
    FO_LTA_NO_SCRIPTS FO_NO_UNIQUE_ADDRESS ReturnValueCleanerStorage _returnValueCleaner {};
    ReturnStorage _ret {};
};

namespace NativeDataProvider
{
    inline auto GetHandleSlot(ptr<void> slot) noexcept -> ptr<void*>
    {
        return slot.reinterpret_as<void*>();
    }

    inline auto ReadIndirectHandleSlotPointer(ptr<void> slot_address) noexcept -> ptr<void*>
    {
        return *slot_address.reinterpret_as<void**>();
    }

    template<typename T>
    inline auto ReadTypedHandleSlot(ptr<void> slot) noexcept -> nptr<T>
    {
        if constexpr (std::is_void_v<T>) {
            return *GetHandleSlot(slot);
        }
        else {
            return *slot.reinterpret_as<T*>();
        }
    }

    template<typename T>
    inline auto ReadConstTypedHandleSlot(nptr<const void> slot) noexcept -> nptr<const T>
    {
        if (!slot) {
            return nullptr;
        }

        if constexpr (std::is_void_v<T>) {
            return *slot.reinterpret_as<const void*>();
        }
        else {
            return *slot.reinterpret_as<const T*>();
        }
    }

    template<typename T>
    inline void WriteTypedHandleSlot(ptr<void> slot, nptr<T> value) noexcept
    {
        if constexpr (std::is_void_v<T>) {
            *GetHandleSlot(slot) = value.get();
        }
        else {
            *slot.reinterpret_as<T*>() = value.get();
        }
    }

    inline auto ReadHandleSlot(ptr<const void> slot) noexcept -> nptr<void>
    {
        return *slot.reinterpret_as<void*>();
    }

    inline auto ReadIndirectHandleSlot(ptr<void> slot_address) noexcept -> nptr<void>
    {
        return *ReadIndirectHandleSlotPointer(slot_address);
    }

    inline void WriteHandleSlot(ptr<void> slot, nptr<void> value) noexcept
    {
        *GetHandleSlot(slot) = value.get();
    }

    inline void CheckArgNotNull(const FuncCallData& call, size_t arg_index, string_view method_name, string_view arg_name, string_view type_name)
    {
        auto arg_object {ReadHandleSlot(call.ArgsData[arg_index])};

        if (!arg_object) {
            throw ScriptException("Null passed to non-nullable parameter", method_name, arg_name, type_name);
        }
    }

    inline void CheckReturnNotNull(const FuncCallData& call, string_view method_name, string_view type_name)
    {
        FO_VERIFY_AND_THROW(call.RetData, "Script call has no return value storage");

        auto ret_object {ReadHandleSlot(call.RetData)};

        if (!ret_object) {
            throw ScriptException("Non-nullable method returned null", method_name, type_name);
        }
    }
}

// Defined where Entity is complete: this header only forward-declares it
[[noreturn]] void ThrowScriptEntityTypeMismatch(ptr<Entity> entity);

namespace NativeDataCaller
{
    template<typename Fn>
    class NativeCallTraits;

    template<typename R, typename... Args>
    class NativeCallTraits<R (*)(Args...)>
    {
    public:
        using return_type = R;
        using args_tuple = tuple<Args...>;
        static constexpr size_t arity {sizeof...(Args)};
    };

    // Conjunction in a concept short-circuits, so `element_type` is only looked up on an actual handle;
    // spelling this as `if constexpr (... && ...)` instead would substitute it for every argument type
    template<typename T>
    concept entity_handle_arg = (specialization_of<T, ptr> || specialization_of<T, nptr>) && std::is_base_of_v<Entity, std::remove_const_t<typename T::element_type>>;

    // A collection of entity handles. The conjunction short-circuits, so `value_type` is only looked up on
    // an actual collection
    template<typename T>
    concept entity_handle_collection = vector_collection<T> && entity_handle_arg<typename T::value_type>;

    // A dictionary with entity handles as its values
    template<typename T>
    concept entity_handle_dict = map_collection<T> && entity_handle_arg<typename T::mapped_type>;

    // Plain numbers have one layout in every backend, so an array of them can be copied as bytes
    template<typename T>
    concept raw_array_value = std::is_arithmetic_v<T> && !std::is_same_v<T, bool>;

    // A collection slot holds the script Entity handle whatever the declared element type says, so it is
    // promoted here rather than reinterpreted, which would let a prototype through and kill the callee
    template<typename ElemT>
    auto NarrowEntityCollectionSlot(ptr<void> slot) -> ElemT
    {
        using target_t = std::remove_const_t<typename ElemT::element_type>;

        nptr<Entity> base_entity {NativeDataProvider::ReadTypedHandleSlot<Entity>(slot)};
        nptr<target_t> target_entity {base_entity.template dyn_cast<target_t>()};

        if (base_entity && !target_entity) {
            ThrowScriptEntityTypeMismatch(base_entity);
        }

        return ElemT {target_entity};
    }

    // AllowDestroyedEntityArgs exists for the synchronization primitives, which answer "is this entity still
    // reachable": rejecting the argument would make their recoverable-false contract impossible to honour
    template<typename T, typename U, bool AllowDestroyedEntityArgs = false>
    FO_LTA_RUNS_SCRIPTS FO_LTA_TRUSTED(ScriptsGiveLiving, "c2dc3459") auto ConvertArg(ptr<void> data, const DataAccessor& accessor, U& temp) -> T
    {
        using raw_t = std::remove_cvref_t<T>;

        if constexpr (vector_collection<raw_t>) {
            using value_t = typename raw_t::value_type;
            auto& v {temp.emplace()};
            size_t size {accessor.GetArraySize(data)};

            if constexpr (raw_array_value<value_t>) {
                v.resize(size);

                if (size == 0 || accessor.ReadArrayRaw(data, make_span(v))) {
                    return v;
                }

                v.clear();
            }

            v.reserve(size);

            for (size_t i {0}; i < size; i++) {
                ptr<void> element {accessor.GetArrayElement(data, i)};

                // Destroyed elements stay: an array may outlive entities the caller checked, and its callees
                // drop them themselves, so rejecting one here would break their recoverable contract
                if constexpr (entity_handle_arg<value_t>) {
                    v.emplace_back(NarrowEntityCollectionSlot<value_t>(element));
                }
                else {
                    v.emplace_back(*cast_from_void<const value_t*>(element.get()));
                }
            }

            return v;
        }
        else if constexpr (map_collection<raw_t>) {
            using key_t = typename raw_t::key_type;
            using mapped_t = typename raw_t::mapped_type;

            // A dict key is a script value type, and a nested collection slot is a whole array object rather
            // than a handle, so neither reaches the promotion below
            static_assert(!entity_handle_arg<key_t> && !entity_handle_collection<key_t>, "Entity handles are not supported as script dict keys");
            static_assert(!entity_handle_collection<mapped_t>, "Arrays of entity handles in a script dict value are not narrowed yet");

            auto& m {temp.emplace()};
            size_t size {accessor.GetDictSize(data)};

            for (size_t i {0}; i < size; i++) {
                auto kv {accessor.GetDictElement(data, i)};

                if constexpr (entity_handle_arg<mapped_t>) {
                    m.emplace(*cast_from_void<const key_t*>(kv.first.get()), NarrowEntityCollectionSlot<mapped_t>(kv.second));
                }
                else {
                    m.emplace(*cast_from_void<const key_t*>(kv.first.get()), *cast_from_void<const mapped_t*>(kv.second.get()));
                }
            }

            return m;
        }
        else if constexpr (specialization_of<T, ScriptFunc>) {
            auto callback {accessor.GetCallback(data)};
            return T(std::move(callback));
        }
        else if constexpr (std::is_same_v<raw_t, string_view>) {
            return temp.emplace(*cast_from_void<string*>(data.get()));
        }
        else if constexpr (specialization_of<raw_t, ptr> || specialization_of<raw_t, nptr>) {
            using elem_t = typename raw_t::element_type;
            if constexpr (std::is_base_of_v<Entity, std::remove_const_t<elem_t>>) {
                nptr<Entity> base_entity {NativeDataProvider::ReadTypedHandleSlot<Entity>(data)};
                nptr<std::remove_const_t<elem_t>> target_entity {base_entity.template dyn_cast<std::remove_const_t<elem_t>>()};

                // A method declared on the script Entity is promoted to the target entity here. The handle
                // reaches native code as the base, so a prototype passed to one is rejected at the call
                if (base_entity && !target_entity) {
                    ThrowScriptEntityTypeMismatch(base_entity);
                }

                if constexpr (!AllowDestroyedEntityArgs) {
                    if (target_entity && target_entity->IsDestroyed()) {
                        // Validation runs first because missing cover is the cause and a destroyed argument
                        // only the symptom: a caller holding valid cover cannot have the entity die under it
                        target_entity->ValidateAccess();

                        FO_VERIFY_AND_THROW(false, "Target entity lookup returned destroyed entity");
                    }
                }

                return raw_t {target_entity};
            }
            else {
                return raw_t {*cast_from_void<elem_t**>(data.get())};
            }
        }
        else if constexpr (std::is_pointer_v<raw_t>) {
            static_assert(always_false_v<T>, "Raw pointer native script ABI arguments are not supported; use ptr/nptr");
        }
        else if constexpr (std::is_lvalue_reference_v<T> && !std::is_const_v<std::remove_reference_t<T>>) {
            // Mutable slot is the address of the caller's variable, so bind the reference to it directly:
            // the native callee mutates the caller's storage in place and no write-back is needed
            return *cast_from_void<raw_t*>(data.get());
        }
        else if constexpr (std::is_reference_v<T>) {
            return **cast_from_void<raw_t**>(data.get());
        }
        else {
            return *cast_from_void<raw_t*>(data.get());
        }
    }

    // Owners of the entities in a collection argument, or nothing for any other argument
    template<typename T>
    auto HoldCollectionEntities(const T& arg)
    {
        if constexpr (entity_handle_collection<T>) {
            using entity_t = typename T::value_type::element_type;
            vector<refcount_nptr<entity_t>> owners {};
            owners.reserve(arg.size());

            for (nptr<entity_t> entity : arg) {
                owners.emplace_back(entity.try_hold_ref());
            }

            return owners;
        }
        else if constexpr (entity_handle_dict<T>) {
            using entity_t = typename T::mapped_type::element_type;
            vector<refcount_nptr<entity_t>> owners {};
            owners.reserve(arg.size());

            for (const auto& entry : arg) {
                nptr<entity_t> entity {entry.second};
                owners.emplace_back(entity.try_hold_ref());
            }

            return owners;
        }
        else {
            ignore_unused(arg);
            return std::monostate {};
        }
    }

    // Passes a converted argument on after its entities have got their owners
    template<typename T, typename OwnersT>
    auto HoldCallArg(T&& arg, OwnersT& owners) -> T
    {
        owners = HoldCollectionEntities(arg);
        return std::forward<T>(arg);
    }

    // The entities of a collection live as long as the call: a script that it runs may take them out of its own collection
    template<typename T, bool AllowDestroyedEntityArgs, typename U, typename OwnersT>
    FO_LTA_RUNS_SCRIPTS auto ConvertCallArg(ptr<void> data, const DataAccessor& accessor, U& temp, OwnersT& owners) -> T
    {
        if constexpr (std::is_same_v<OwnersT, std::monostate>) {
            ignore_unused(owners);
            return ConvertArg<T, U, AllowDestroyedEntityArgs>(data, accessor, temp);
        }
        else {
            return HoldCallArg<T>(ConvertArg<T, U, AllowDestroyedEntityArgs>(data, accessor, temp), owners);
        }
    }

    template<typename T, typename U>
    FO_LTA_RUNS_SCRIPTS void ReturnArg(ptr<void> data, const DataAccessor& accessor, U& temp)
    {
        using raw_t = std::remove_cvref_t<T>;

        // Copy back mutable collections or return value
        if constexpr (std::is_lvalue_reference_v<T> && !std::is_const_v<std::remove_reference_t<T>>) {
            if constexpr (vector_collection<raw_t>) {
                auto& v {temp.value()};

                if constexpr (raw_array_value<typename raw_t::value_type>) {
                    if (accessor.WriteArrayRaw(data, make_const_span(v))) {
                        return;
                    }
                }

                accessor.ClearArray(data);

                for (auto& e : v) {
                    if constexpr (specialization_of<typename raw_t::value_type, refcount_ptr>) {
                        static_assert(std::is_base_of_v<Entity, typename raw_t::value_type::element_type>, "Owning script result vectors require entity elements");

                        // The native vector retains every owner while the backend copies a borrowed entity slot
                        nptr<Entity> element {e.get()};
                        accessor.AddArrayElement(data, make_ptr(&element).void_cast());
                    }
                    else {
                        accessor.AddArrayElement(data, make_nptr(&e).void_cast());
                    }
                }
            }
            else if constexpr (map_collection<raw_t>) {
                auto& v {temp.value()};
                accessor.ClearDict(data);

                for (auto& e : v) {
                    accessor.AddDictElement(data, make_nptr(&e.first).void_cast(), make_nptr(&e.second).void_cast());
                }
            }
            else if constexpr (specialization_of<raw_t, ptr> || specialization_of<raw_t, nptr>) {
                using elem_t = typename raw_t::element_type;
                FO_VERIFY_AND_THROW(temp.has_value(), "Optional value is not set");
                if constexpr (std::is_base_of_v<Entity, std::remove_const_t<elem_t>>) {
                    nptr<elem_t> target_entity {temp.value()};
                    NativeDataProvider::WriteTypedHandleSlot<Entity>(data, target_entity);
                }
                else {
                    *cast_from_void<elem_t**>(data.get()) = temp.value().get();
                }
            }
            else if constexpr (std::is_pointer_v<raw_t>) {
                static_assert(always_false_v<T>, "Raw pointer native script ABI arguments are not supported; use ptr/nptr");
            }
            else {
                if (temp.has_value()) {
                    *cast_from_void<raw_t*>(data.get()) = std::move(temp.value());
                }
            }
        }
    }

    template<bool AllowDestroyedEntityArgs, typename R, typename... Args, size_t... I>
    FO_LTA_RUNS_SCRIPTS auto NativeCallImpl(R (*fn)(Args...), FuncCallData& call, std::index_sequence<I...> /**/)
    {
        tuple<optional<std::remove_cvref_t<Args>>...> temp_data {};
        tuple<decltype(HoldCollectionEntities(std::declval<const std::remove_cvref_t<Args>&>()))...> entity_owners {};
        ptr<const DataAccessor> accessor {call.Accessor};

        if constexpr (!std::is_void_v<R>) {
            R&& r {fn(ConvertCallArg<Args, AllowDestroyedEntityArgs>(call.ArgsData[I], *accessor, std::get<I>(temp_data), std::get<I>(entity_owners))...)};
            optional<std::remove_cvref_t<R>> temp_r {std::move(r)};
            ReturnArg<std::add_lvalue_reference_t<R>>(call.RetData, *accessor, temp_r);
        }
        else {
            fn(ConvertCallArg<Args, AllowDestroyedEntityArgs>(call.ArgsData[I], *accessor, std::get<I>(temp_data), std::get<I>(entity_owners))...);
        }

        (void)std::initializer_list<int> {(ReturnArg<Args>(call.ArgsData[I], *accessor, std::get<I>(temp_data)), 0)...};
    }

    template<auto Fn, bool AllowDestroyedEntityArgs = false>
    void NativeCall(FuncCallData& call)
    {
        using Traits = NativeCallTraits<decltype(Fn)>;

        static_assert(Traits::arity <= MAX_CALL_ARGS, "Native script export declares more arguments than the call bridge holds; reduce the parameters or raise FO_MAX_CALL_ARGS");

        FO_VERIFY_AND_THROW(call.ArgsData.size() == Traits::arity, "Native script call argument storage does not match native function arity", call.ArgsData.size(), Traits::arity);
        FO_VERIFY_AND_THROW(!!call.RetData == !std::is_void_v<typename Traits::return_type>, "Native script call return storage does not match native function return type", !!call.RetData, !std::is_void_v<typename Traits::return_type>);

        NativeCallImpl<AllowDestroyedEntityArgs>(Fn, call, std::make_index_sequence<Traits::arity> {});
    }
}

class ScriptSystemBackend
{
public:
    static constexpr int32_t ANGELSCRIPT_BACKEND_INDEX {0};
    static constexpr int32_t MANAGED_BACKEND_INDEX {1};
    static constexpr int32_t NATIVE_BACKEND_INDEX {2};
    virtual ~ScriptSystemBackend() = default;

    FO_LTA_RUNS_SCRIPTS virtual void Process() { }
};

namespace ScriptTypeIndex
{
    template<typename T>
    struct MutableArg
    {
    };
}

class ScriptSystem
{
public:
    ScriptSystem() = default;
    ScriptSystem(const ScriptSystem&) = delete;
    ScriptSystem(ScriptSystem&&) noexcept = delete;
    auto operator=(const ScriptSystem&) = delete;
    auto operator=(ScriptSystem&&) noexcept = delete;
    virtual ~ScriptSystem() = default;

    [[nodiscard]] auto IsGlobalVarsFrozen() const noexcept -> bool { return _globalVarsFrozen.load(std::memory_order_acquire); }

    template<typename T>
        requires(std::is_base_of_v<ScriptSystemBackend, T>)
    [[nodiscard]] auto GetBackend(size_t index) noexcept -> nptr<T>
    {
        auto it {_backends.find(index)};
        if (it == _backends.end()) {
            return nullptr;
        }

        return ptr<ScriptSystemBackend> {it->second}.template dyn_cast<T>();
    }

    template<typename T>
        requires(std::is_base_of_v<ScriptSystemBackend, T>)
    [[nodiscard]] auto GetBackend(size_t index) const noexcept -> nptr<const T>
    {
        auto it {_backends.find(index)};
        if (it == _backends.end()) {
            return nullptr;
        }

        return ptr<const ScriptSystemBackend> {it->second}.template dyn_cast<T>();
    }

    template<typename TRet, typename... Args>
    [[nodiscard]] auto FindFunc(hstring func_name) noexcept -> ScriptFunc<TRet, Args...>
    {
        auto range {_globalFuncMap.equal_range(func_name)};
        array<size_t, sizeof...(Args)> args_arr {ArgMapTypeIndex<Args>()...};

        for (auto it {range.first}; it != range.second; ++it) {
            if (ValidateArgs(it->second, args_arr, ArgMapTypeIndex<TRet>())) {
                return ScriptFunc<TRet, Args...>(it->second);
            }
        }

        return {};
    }

    [[nodiscard]] auto FindFunc(hstring func_name, const_span<size_t> arg_types) noexcept -> nptr<const ScriptFuncDesc>;
    [[nodiscard]] auto FindFunc(hstring func_name, span<const ComplexTypeDesc> arg_types) noexcept -> nptr<const ScriptFuncDesc>;
    [[nodiscard]] auto FindFunc(hstring func_name, span<const ComplexTypeDesc> arg_types, const ComplexTypeDesc& ret_type) noexcept -> nptr<const ScriptFuncDesc>;
    [[nodiscard]] auto FindFuncCandidates(hstring func_name) noexcept -> vector<ptr<const ScriptFuncDesc>>;

    template<typename TRet, typename... Args>
    [[nodiscard]] auto CheckFunc(hstring func_name) const noexcept -> bool
    {
        auto range {_globalFuncMap.equal_range(func_name)};
        array<size_t, sizeof...(Args)> args_arr {ArgMapTypeIndex<Args>()...};

        for (auto it {range.first}; it != range.second; ++it) {
            if (ValidateArgs(it->second, args_arr, ArgMapTypeIndex<TRet>())) {
                return true;
            }
        }

        return false;
    }

    // Exact comparison, mutability included, so a function accepted here is one FindFunc<TRet, Args...> finds
    [[nodiscard]] auto CheckFunc(hstring func_name, const ComplexTypeDesc& callback_type) const -> bool;

    void MapScriptTypes(ptr<EngineMetadata> meta);
    FO_LTA_RUNS_SCRIPTS void InitModules();
    void FreezeGlobalVars() noexcept { _globalVarsFrozen.store(true, std::memory_order_release); }
    void UnfreezeGlobalVars() noexcept { _globalVarsFrozen.store(false, std::memory_order_release); }

    void RegisterBackend(size_t index, unique_ptr<ScriptSystemBackend> backend);
    void ShutdownBackends();
    FO_LTA_RUNS_SCRIPTS void ProcessBackends();

    template<typename TRet, typename... Args>
        requires(!std::is_void_v<TRet>)
    auto CallFunc(hstring func_name, const Args&... args, TRet& ret) noexcept -> bool
    {
        auto func {FindFunc<TRet, Args...>(func_name)};

        if (func && func.Call(args...)) {
            ret = func.GetResult();
            return true;
        }

        return false;
    }

    template<typename TRet = void, typename... Args>
        requires(std::is_void_v<TRet>)
    auto CallFunc(hstring func_name, const Args&... args) noexcept -> bool
    {
        auto func {FindFunc<void, Args...>(func_name)};
        return func && func.Call(args...);
    }

    template<typename TRet = void, typename... Args>
        requires(std::is_void_v<TRet>)
    auto CallAdminFunc(hstring func_name, const Args&... args) noexcept -> bool
    {
        auto range {_globalFuncMap.equal_range(func_name)};
        array<size_t, sizeof...(Args)> args_arr {ArgMapTypeIndex<Args>()...};

        for (auto it {range.first}; it != range.second; ++it) {
            if (!it->second->AttributeChecker("AdminRemoteCall") || !ValidateArgs(it->second, args_arr, ArgMapTypeIndex<void>())) {
                continue;
            }

            auto func {ScriptFunc<void, Args...>(it->second)};
            return func && func.Call(args...);
        }

        return false;
    }

    auto ValidateArgs(ptr<const ScriptFuncDesc> func, const_span<size_t> arg_types, size_t ret_type) const noexcept -> bool;

    void AddGlobalScriptFunc(ptr<const ScriptFuncDesc> func);
    void AddInitFunc(ScriptFunc<void> func, int32_t priority);

    template<typename T>
        requires(!std::is_pointer_v<T>)
    void MapEngineType(const BaseTypeDesc& type)
    {
        using raw_t = std::remove_cvref_t<T>;

        ComplexTypeDesc simple_type {.Kind = ComplexTypeKind::Simple, .BaseType = type};
        ComplexTypeDesc mutable_simple_type {.Kind = ComplexTypeKind::Simple, .BaseType = type, .IsMutable = true};

        _engineTypes.emplace(typeid(raw_t).hash_code(), simple_type);
        _engineTypes.emplace(typeid(ptr<raw_t>).hash_code(), simple_type);
        _engineTypes.emplace(typeid(nptr<raw_t>).hash_code(), simple_type);
        _engineTypes.emplace(typeid(ptr<const raw_t>).hash_code(), simple_type);
        _engineTypes.emplace(typeid(nptr<const raw_t>).hash_code(), simple_type);
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<raw_t>).hash_code(), mutable_simple_type);
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<ptr<raw_t>>).hash_code(), mutable_simple_type);
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<nptr<raw_t>>).hash_code(), mutable_simple_type);
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<ptr<const raw_t>>).hash_code(), mutable_simple_type);
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<nptr<const raw_t>>).hash_code(), mutable_simple_type);

        // Skip vector of bool due to temporary address of indexed element
        if constexpr (!std::is_same_v<T, bool>) {
            ComplexTypeDesc array_type {.Kind = ComplexTypeKind::Array, .BaseType = type};
            ComplexTypeDesc mutable_array_type {.Kind = ComplexTypeKind::Array, .BaseType = type, .IsMutable = true};

            _engineTypes.emplace(typeid(vector<raw_t>).hash_code(), array_type);
            _engineTypes.emplace(typeid(vector<ptr<raw_t>>).hash_code(), array_type);
            _engineTypes.emplace(typeid(vector<nptr<raw_t>>).hash_code(), array_type);
            _engineTypes.emplace(typeid(vector<ptr<const raw_t>>).hash_code(), array_type);
            _engineTypes.emplace(typeid(vector<nptr<const raw_t>>).hash_code(), array_type);
            _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<vector<raw_t>>).hash_code(), mutable_array_type);
            _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<vector<ptr<raw_t>>>).hash_code(), mutable_array_type);
            _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<vector<nptr<raw_t>>>).hash_code(), mutable_array_type);
            _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<vector<ptr<const raw_t>>>).hash_code(), mutable_array_type);
            _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<vector<nptr<const raw_t>>>).hash_code(), mutable_array_type);
        }
    }

    template<typename TKey, typename TValue>
        requires(!std::is_pointer_v<TKey> && !std::is_pointer_v<TValue>)
    void MapEngineDictType(const BaseTypeDesc& key_type, const BaseTypeDesc& value_type)
    {
        using raw_key_t = std::remove_cvref_t<TKey>;
        using raw_value_t = std::remove_cvref_t<TValue>;

        _engineTypes.emplace(typeid(map<raw_key_t, raw_value_t>).hash_code(), ComplexTypeDesc {.Kind = ComplexTypeKind::Dict, .BaseType = value_type, .KeyType = key_type});
        _engineTypes.emplace(typeid(ScriptTypeIndex::MutableArg<map<raw_key_t, raw_value_t>>).hash_code(), ComplexTypeDesc {.Kind = ComplexTypeKind::Dict, .BaseType = value_type, .KeyType = key_type, .IsMutable = true});
    }

private:
    template<typename T>
    static constexpr auto ArgMapTypeIndex() -> size_t
    {
        using arg_t = std::remove_reference_t<T>;
        using raw_t = std::remove_cvref_t<T>;

        static_assert(!std::is_pointer_v<arg_t>, "Raw pointer script signatures are not supported; use ptr/nptr");

        if constexpr (std::is_lvalue_reference_v<T> && !std::is_const_v<arg_t>) {
            return typeid(ScriptTypeIndex::MutableArg<raw_t>).hash_code();
        }
        else {
            return typeid(raw_t).hash_code();
        }
    }

    static auto AreComplexScriptTypesCompatible(const ComplexTypeDesc& func_type, const ComplexTypeDesc& caller_type) noexcept -> bool;

    unordered_map<size_t, unique_ptr<ScriptSystemBackend>> _backends {};
    unordered_map<size_t, ComplexTypeDesc> _engineTypes {};
    unordered_multimap<hstring, ptr<const ScriptFuncDesc>> _globalFuncMap {};
    vector<pair<ScriptFunc<void>, int32_t>> _initFunc {};
    std::atomic_bool _globalVarsFrozen {};
};

namespace ScriptHelpers
{
    auto GetIntConvertibleEntityProperty(ptr<const BaseEngine> engine, string_view type_name, int32_t prop_index) -> ptr<const Property>;

    template<typename T, typename U>
    auto GetIntConvertibleEntityProperty(ptr<const BaseEngine> engine, U prop_index) -> ptr<const Property>
    {
        return GetIntConvertibleEntityProperty(engine, T::ENTITY_TYPE_NAME, static_cast<int32_t>(prop_index));
    }

    // Returns false only when the init function itself threw; that exception is already reported by ScriptFunc::Call.
    // An unresolvable init function is a hard error and throws, so it can never degrade into a silent no-op
    template<typename T>
    FO_LTA_RUNS_SCRIPTS auto CallInitScript(ptr<ScriptSystem> script_sys, ptr<T> entity, hstring init_script, bool first_time) -> bool
    {
        if (init_script) {
            auto init_func {script_sys->FindFunc<void, ptr<T>, bool>(init_script)};

            if (!init_func) {
                throw ScriptException("Init function not found or has a mismatched signature", init_script, T::ENTITY_TYPE_NAME);
            }

            if (!init_func.Call(entity, first_time)) {
                return false;
            }
        }

        return true;
    }
}

template<typename T, typename TContainer, typename TResolver>
auto MakeScriptHandleVectorWith(const TContainer& entries, FO_LTA_NO_SCRIPTS TResolver&& resolver)
{
    vector<ptr<T>> result {};
    result.reserve(entries.size());

    for (auto&& entry : entries) {
        auto entry_ptr {resolver(entry)};
        result.emplace_back(entry_ptr);
    }

    return result;
}

template<typename T, typename TContainer>
auto MakeScriptHandleVector(const TContainer& entries)
{
    return MakeScriptHandleVectorWith<T>(entries, [](const auto& entry) noexcept -> ptr<T> { return entry.get_no_const(); });
}

template<typename T, typename TContainer>
auto MakeMutableScriptHandleVector(const TContainer& entries)
{
    return MakeScriptHandleVectorWith<T>(entries, [](const auto& entry) noexcept -> ptr<T> { return make_ptr(const_cast<T*>(std::addressof(*entry))); });
}

template<typename T, typename U, typename TContainer>
auto MakeScriptHandleVectorAs(const TContainer& entries)
{
    return MakeScriptHandleVectorWith<T>(entries, [](const auto& entry) noexcept -> ptr<U> { return entry.get_no_const(); });
}

FO_END_NAMESPACE
