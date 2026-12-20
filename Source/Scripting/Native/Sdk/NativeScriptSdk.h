// FOnline Engine
// SPDX-License-Identifier: MIT

// Library side of the native script C boundary, which the generated NativeApi module builds on. It depends only on
// NativeScriptAbi.h and the standard library, so a script library never sees an engine layout

#pragma once

// The generated module defines FO_NATIVE_SDK_EXPORT as `export` and includes the dependencies itself
#ifndef FO_NATIVE_SDK_EXPORT
#include "NativeScriptSdkDeps.h"
#define FO_NATIVE_SDK_EXPORT
#endif

FO_NATIVE_SDK_EXPORT namespace NativeApi
{
    // Every failure inside the library and every failed host call surfaces as this exception
    class ScriptError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    // The event enumerations mirror the engine exports of the same names, which the baker checks and leaves out of
    // the generated API. A handler returning EventResult decides whether lower-priority handlers still run
    enum class EventResult : int32_t
    {
        ContinueChain = 0,
        StopChain = 1,
    };

    enum class EventPriority : int32_t
    {
        Lowest = 0,
        Low = 1000000,
        Normal = 2000000,
        High = 3000000,
        Highest = 4000000,
    };

    class Entity;
    class RefObject;
    template<typename Signature>
    class ScriptFunc;

    class HString
    {
    public:
        constexpr HString() noexcept = default;
        constexpr explicit HString(uint64_t hash) noexcept :
            _hash {hash}
        {
        }

        [[nodiscard]] constexpr auto GetHash() const noexcept -> uint64_t { return _hash; }
        [[nodiscard]] constexpr auto IsEmpty() const noexcept -> bool { return _hash == 0; }
        constexpr explicit operator bool() const noexcept { return _hash != 0; }

        friend constexpr auto operator<=>(const HString& left, const HString& right) noexcept = default;

    private:
        uint64_t _hash {};
    };

    // Grid geometry of the engine build the API comes from, with the arithmetic of the engine GeometryHelper. The
    // generated module defines FO_NATIVE_SDK_SQUARE_GEOMETRY for a square grid; a hex grid is the default
    namespace Geometry
    {
        // Steps between two cells
        constexpr auto GetDistance(int32_t x1, int32_t y1, int32_t x2, int32_t y2) noexcept -> int32_t
        {
#ifdef FO_NATIVE_SDK_SQUARE_GEOMETRY
            int32_t dx {x2 > x1 ? x2 - x1 : x1 - x2};
            int32_t dy {y2 > y1 ? y2 - y1 : y1 - y2};

            return dx > dy ? dx : dy;
#else
            int32_t dx {x1 > x2 ? x1 - x2 : x2 - x1};

            if ((x1 % 2) == 0) {
                int32_t rx {y2 <= y1 ? y1 - y2 - dx / 2 : y2 - y1 - (dx + 1) / 2};

                return dx + (rx > 0 ? rx : 0);
            }

            int32_t rx {y2 >= y1 ? y2 - y1 - dx / 2 : y1 - y2 - (dx + 1) / 2};

            return dx + (rx > 0 ? rx : 0);
#endif
        }

        template<typename Hex>
            requires requires(const Hex& hex) {
                hex.x;
                hex.y;
            }
        constexpr auto GetDistance(const Hex& from, const Hex& to) noexcept -> int32_t
        {
            return GetDistance(from.x, from.y, to.x, to.y);
        }

        // Direction from the first cell to the second in degrees within [0, 360), measured as a facing angle
        inline auto GetDirAngle(int32_t x1, int32_t y1, int32_t x2, int32_t y2) noexcept -> float
        {
            constexpr float sqrt3 {std::numbers::sqrt3_v<float>};
            constexpr float sqrt3_x2 {std::numbers::sqrt3_v<float> * 2.0f};
            constexpr float rad_to_deg {180.0f / std::numbers::pi_v<float>};

            float hx {static_cast<float>(x1)};
            float hy {static_cast<float>(y1)};
            float tx {static_cast<float>(x2)};
            float ty {static_cast<float>(y2)};
            float nx {3 * (tx - hx)};
            float ny {(ty - hy) * sqrt3_x2 - (static_cast<float>(std::abs(x2 % 2)) - static_cast<float>(std::abs(x1 % 2))) * sqrt3};
            float r {-(180.0f + rad_to_deg * std::atan2(ny, nx)) + 60.0f};

            if (r < 0.0f) {
                r += 360.0f;
            }
            if (r >= 360.0f) {
                r -= 360.0f;
            }

            return r;
        }

        template<typename Hex>
            requires requires(const Hex& hex) {
                hex.x;
                hex.y;
            }
        auto GetDirAngle(const Hex& from, const Hex& to) noexcept -> float
        {
            return GetDirAngle(from.x, from.y, to.x, to.y);
        }

        // Unsigned difference of two angles in degrees within [0, 180]
        inline auto GetDirAngleDiff(float a1, float a2) noexcept -> float
        {
            return 180.0f - std::abs(std::abs(a1 - a2) - 180.0f);
        }
    }

    namespace Detail
    {
        static_assert(std::endian::native == std::endian::little, "Native script values travel little-endian");
        static_assert(sizeof(uintptr_t) <= sizeof(uint64_t), "Native script handles travel as 64-bit values");

        template<typename T>
        struct TypeTag
        {
        };

        // Selects the signature from the callable passed to a script function factory
        struct DeduceSignature
        {
        };

        class InstanceState;
        class EntityAccess;
        class RefObjectAccess;

        // Bytes of one value: a typical call fits the inline storage, a larger value moves to the heap
        class ByteBuffer
        {
        public:
            static constexpr size_t InlineSize {128};

            ByteBuffer() noexcept = default;
            ByteBuffer(const ByteBuffer&) = delete;
            ByteBuffer(ByteBuffer&&) = delete;
            auto operator=(const ByteBuffer&) -> ByteBuffer& = delete;
            auto operator=(ByteBuffer&&) -> ByteBuffer& = delete;
            ~ByteBuffer() = default;

            [[nodiscard]] auto GetData() const noexcept -> std::span<const uint8_t> { return {_onHeap ? _heap.data() : _local.data(), _size}; }

            // Changes the size keeping the bytes already there and returns the start of the storage
            auto Resize(size_t size) -> uint8_t*
            {
                if (!_onHeap && size > _local.size()) {
                    _heap.assign(_local.data(), _local.data() + _size);
                    _onHeap = true;
                }
                if (_onHeap) {
                    _heap.resize(size);
                }

                _size = size;
                return _onHeap ? _heap.data() : _local.data();
            }

            auto Append(size_t size) -> uint8_t*
            {
                size_t offset {_size};

                if (size > SIZE_MAX - offset) {
                    throw ScriptError("Native script value is too large");
                }

                return Resize(offset + size) + offset;
            }

        private:
            std::array<uint8_t, InlineSize> _local {};
            std::vector<uint8_t> _heap {};
            size_t _size {};
            bool _onHeap {};
        };

        class Writer
        {
        public:
            [[nodiscard]] auto GetData() const noexcept -> std::span<const uint8_t> { return _data.GetData(); }

            [[nodiscard]] auto GetBuffer() const noexcept -> FONativeBuffer
            {
                std::span<const uint8_t> data {_data.GetData()};
                return FONativeBuffer {data.data(), static_cast<uint64_t>(data.size())};
            }

            void WriteBytes(const void* data, size_t size)
            {
                if (size != 0) {
                    std::memcpy(_data.Append(size), data, size);
                }
            }

            template<typename T>
            void WritePod(T value)
            {
                static_assert(std::is_trivially_copyable_v<T>);
                WriteBytes(&value, sizeof(T));
            }

            void WriteCount(size_t count)
            {
                if (count > static_cast<size_t>(INT32_MAX)) {
                    throw ScriptError("Native script collection is too large");
                }

                WritePod<int32_t>(static_cast<int32_t>(count));
            }

        private:
            ByteBuffer _data {};
        };

        // Reads one encoded value list; entity handles in host results carry a reference the reader adopts,
        // handles in callback arguments are only lent
        class Reader
        {
        public:
            Reader(InstanceState* instance, const uint8_t* data, size_t size, bool adopt_entities) noexcept :
                _instance {instance},
                _data {data},
                _size {size},
                _adoptEntities {adopt_entities}
            {
            }

            [[nodiscard]] auto GetInstance() const noexcept -> InstanceState* { return _instance; }
            [[nodiscard]] auto AdoptsEntities() const noexcept -> bool { return _adoptEntities; }

            void ReadBytes(void* destination, size_t size)
            {
                if (size > _size - _pos) {
                    throw ScriptError("Native script value is truncated");
                }

                if (size != 0) {
                    std::memcpy(destination, _data + _pos, size);
                    _pos += size;
                }
            }

            template<typename T>
            auto ReadPod() -> T
            {
                static_assert(std::is_trivially_copyable_v<T>);
                T value {};
                ReadBytes(&value, sizeof(T));
                return value;
            }

            auto ReadCount() -> size_t
            {
                int32_t count {ReadPod<int32_t>()};

                // Every encoded element takes at least one byte, so a count beyond the rest is malformed
                if (count < 0 || static_cast<size_t>(count) > _size - _pos) {
                    throw ScriptError("Native script collection length is invalid");
                }

                return static_cast<size_t>(count);
            }

            auto ReadText(size_t size) -> std::string
            {
                if (size > _size - _pos) {
                    throw ScriptError("Native script text is truncated");
                }

                std::string text(reinterpret_cast<const char*>(_data + _pos), size);
                _pos += size;
                return text;
            }

            void VerifyEnd() const
            {
                if (_pos != _size) {
                    throw ScriptError("Native script value has trailing data");
                }
            }

        private:
            InstanceState* _instance;
            const uint8_t* _data;
            size_t _size;
            size_t _pos {};
            bool _adoptEntities;
        };

        // Caller-owned storage for one host result
        class BufferSink
        {
        public:
            BufferSink() noexcept
            {
                _sink.Context = this;
                _sink.Reserve = &Reserve;
            }

            BufferSink(const BufferSink&) = delete;
            BufferSink(BufferSink&&) = delete;
            auto operator=(const BufferSink&) -> BufferSink& = delete;
            auto operator=(BufferSink&&) -> BufferSink& = delete;
            ~BufferSink() = default;

            [[nodiscard]] auto Get() noexcept -> FONativeSink* { return &_sink; }
            [[nodiscard]] auto GetData() const noexcept -> std::span<const uint8_t> { return _data.GetData(); }

            [[nodiscard]] auto GetText() const -> std::string
            {
                std::span<const uint8_t> data {_data.GetData()};
                return std::string(reinterpret_cast<const char*>(data.data()), data.size());
            }

        private:
            static auto Reserve(void* context, uint64_t size) noexcept -> uint8_t*
            {
                try {
                    BufferSink* self {static_cast<BufferSink*>(context)};
                    return self->_data.Resize(static_cast<size_t>(size));
                }
                catch (...) {
                    return nullptr;
                }
            }

            FONativeSink _sink {};
            ByteBuffer _data {};
        };

        inline auto ToBuffer(std::string_view text) noexcept -> FONativeBuffer
        {
            return FONativeBuffer {reinterpret_cast<const uint8_t*>(text.data()), static_cast<uint64_t>(text.size())};
        }

        inline void WriteSink(FONativeSink* sink, const void* data, size_t size)
        {
            if (sink == nullptr || sink->Reserve == nullptr) {
                if (size == 0) {
                    return;
                }

                throw ScriptError("Native script result has no sink");
            }

            uint8_t* destination {sink->Reserve(sink->Context, static_cast<uint64_t>(size))};

            if (size != 0) {
                if (destination == nullptr) {
                    throw ScriptError("Native script result sink returned no storage");
                }

                std::memcpy(destination, data, size);
            }
        }

        inline void WriteSinkText(FONativeSink* sink, std::string_view text) noexcept
        {
            try {
                WriteSink(sink, text.data(), text.size());
            }
            catch (...) {
                // The host reports a failure without a message when even the message cannot be stored
                (void)0;
            }
        }

        [[noreturn]] inline void ThrowHostError(const FONativeScriptHostApi* host)
        {
            BufferSink message {};

            if (host->GetLastError(host->Host, message.Get()) == FO_NATIVE_SCRIPT_OK && !message.GetData().empty()) {
                throw ScriptError(message.GetText());
            }

            throw ScriptError("Native script host call failed");
        }

        inline void CheckHost(const FONativeScriptHostApi* host, int32_t status)
        {
            if (status != FO_NATIVE_SCRIPT_OK) {
                ThrowHostError(host);
            }
        }

        using CallbackFunc = std::function<void(Reader&, Writer&)>;

        // Address identity of a module state type within the library
        template<typename T>
        inline constexpr char ModuleStateKey {};

        struct CallbackShell
        {
            std::shared_ptr<InstanceState> Owner {};
            CallbackFunc Func {};
        };

        // A hook takes its arguments straight from the host call: entity handles the host lends and plain values
        using HookFunc = std::function<int64_t(InstanceState*, const FONativeHookArgs&)>;

        struct HookShell
        {
            std::shared_ptr<InstanceState> Owner {};
            HookFunc Func {};
        };

        // State of one engine the library serves. Host-held callback shells outlive Shutdown, which drops their
        // captures and the module states while the host can still take back references
        class InstanceState final : public std::enable_shared_from_this<InstanceState>
        {
        public:
            explicit InstanceState(const FONativeScriptHostApi* host) noexcept :
                _host {host}
            {
            }

            InstanceState(const InstanceState&) = delete;
            InstanceState(InstanceState&&) = delete;
            auto operator=(const InstanceState&) -> InstanceState& = delete;
            auto operator=(InstanceState&&) -> InstanceState& = delete;
            ~InstanceState() = default;

            [[nodiscard]] auto GetHost() const noexcept -> const FONativeScriptHostApi* { return _host; }

            // The host owns the returned shell once a call receives it and gives it back through ReleaseShell
            auto MakeShell(CallbackFunc func) -> CallbackShell*
            {
                auto shell {std::make_unique<CallbackShell>()};
                shell->Owner = shared_from_this();
                shell->Func = std::move(func);

                std::scoped_lock locker {_locker};

                if (!_alive) {
                    throw ScriptError("Native script library instance is shut down");
                }

                _shells.emplace(shell.get());
                return shell.release();
            }

            void ForgetShell(CallbackShell* shell) noexcept
            {
                std::scoped_lock locker {_locker};
                _shells.erase(shell);
            }

            // The host owns the returned shell once a call receives it and gives it back through ReleaseHookShell
            auto MakeHookShell(HookFunc func) -> HookShell*
            {
                auto shell {std::make_unique<HookShell>()};
                shell->Owner = shared_from_this();
                shell->Func = std::move(func);

                std::scoped_lock locker {_locker};

                if (!_alive) {
                    throw ScriptError("Native script library instance is shut down");
                }

                _hookShells.emplace(shell.get());
                return shell.release();
            }

            void ForgetHookShell(HookShell* shell) noexcept
            {
                std::scoped_lock locker {_locker};
                _hookShells.erase(shell);
            }

            // Created on first request; the reference stays valid until Shutdown
            template<typename T>
            auto GetModuleState() -> T&
            {
                std::scoped_lock locker {_locker};

                if (!_alive) {
                    throw ScriptError("Native script library instance is shut down");
                }

                std::shared_ptr<void>& state {_moduleStates[&ModuleStateKey<T>]};

                if (!state) {
                    state = std::make_shared<T>();
                }

                return *std::static_pointer_cast<T>(state);
            }

            // Settings are read-only configuration, so each is read and parsed once per engine
            template<typename T, typename Load>
            auto GetCachedSetting(int32_t setting_id, Load load) -> T
            {
                {
                    std::shared_lock locker {_settingsLocker};
                    auto it {_settings.find(setting_id)};

                    if (it != _settings.end()) {
                        return std::any_cast<const T&>(it->second);
                    }
                }

                T value = load();
                std::unique_lock locker {_settingsLocker};
                auto it {_settings.try_emplace(setting_id, std::move(value)).first};
                return std::any_cast<const T&>(it->second);
            }

            void Shutdown() noexcept
            {
                std::vector<CallbackFunc> funcs {};
                std::vector<HookFunc> hook_funcs {};
                std::unordered_map<const void*, std::shared_ptr<void>> module_states {};

                {
                    std::scoped_lock locker {_locker};
                    _alive = false;
                    funcs.reserve(_shells.size());
                    hook_funcs.reserve(_hookShells.size());

                    for (CallbackShell* shell : _shells) {
                        funcs.emplace_back(std::move(shell->Func));
                        shell->Func = nullptr;
                    }
                    for (HookShell* shell : _hookShells) {
                        hook_funcs.emplace_back(std::move(shell->Func));
                        shell->Func = nullptr;
                    }

                    module_states.swap(_moduleStates);
                }

                // Captured entities return their references here, while the host still accepts them
                funcs.clear();
                hook_funcs.clear();
                module_states.clear();
            }

        private:
            const FONativeScriptHostApi* _host;
            std::mutex _locker {};
            std::unordered_set<CallbackShell*> _shells {};
            std::unordered_set<HookShell*> _hookShells {};
            std::unordered_map<const void*, std::shared_ptr<void>> _moduleStates {};
            std::shared_mutex _settingsLocker {};
            std::unordered_map<int32_t, std::any> _settings {};
            bool _alive {true};
        };

        inline auto InvokeShell(void* context, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t
        {
            CallbackShell* shell {static_cast<CallbackShell*>(context)};

            try {
                if (!shell->Func) {
                    throw ScriptError("Native script callback runs after its library instance shut down");
                }

                Reader reader {shell->Owner.get(), args.Data, static_cast<size_t>(args.Size), false};
                Writer writer {};
                shell->Func(reader, writer);
                WriteSink(result, writer.GetData().data(), writer.GetData().size());
                return FO_NATIVE_SCRIPT_OK;
            }
            catch (const std::exception& ex) {
                WriteSinkText(result, ex.what());
                return FO_NATIVE_SCRIPT_ERROR;
            }
            catch (...) {
                WriteSinkText(result, "Native script callback threw a non-standard exception");
                return FO_NATIVE_SCRIPT_ERROR;
            }
        }

        inline void ReleaseShell(void* context) noexcept
        {
            CallbackShell* shell {static_cast<CallbackShell*>(context)};
            std::shared_ptr<InstanceState> owner {std::move(shell->Owner)};
            owner->ForgetShell(shell);
            delete shell;
        }

        inline auto InvokeHookShell(void* context, const FONativeHookArgs* args, int64_t* result, FONativeSink* error) noexcept -> int32_t
        {
            HookShell* shell {static_cast<HookShell*>(context)};

            try {
                if (!shell->Func) {
                    throw ScriptError("Native script hook runs after its library instance shut down");
                }

                *result = shell->Func(shell->Owner.get(), *args);
                return FO_NATIVE_SCRIPT_OK;
            }
            catch (const std::exception& ex) {
                WriteSinkText(error, ex.what());
                return FO_NATIVE_SCRIPT_ERROR;
            }
            catch (...) {
                WriteSinkText(error, "Native script hook threw a non-standard exception");
                return FO_NATIVE_SCRIPT_ERROR;
            }
        }

        inline void ReleaseHookShell(void* context) noexcept
        {
            HookShell* shell {static_cast<HookShell*>(context)};
            std::shared_ptr<InstanceState> owner {std::move(shell->Owner)};
            owner->ForgetHookShell(shell);
            delete shell;
        }

        inline auto GetHostOf(InstanceState* instance) -> const FONativeScriptHostApi*
        {
            if (instance == nullptr) {
                throw ScriptError("Native script value is not bound to a library instance");
            }

            return instance->GetHost();
        }
    }

    constexpr auto NativeTypeName(Detail::TypeTag<EventResult> /*tag*/) noexcept -> std::string_view
    {
        return "EventResult";
    }

    constexpr auto NativeTypeName(Detail::TypeTag<EventPriority> /*tag*/) noexcept -> std::string_view
    {
        return "EventPriority";
    }

    // Engine entity reference kept in locals and callback captures, never in static storage. Every member name beside
    // the identity queries below belongs to the generated API, so reference plumbing lives in Detail::EntityAccess
    class Entity
    {
    public:
        Entity() noexcept = default;

        Entity(const Entity& other) noexcept :
            _instance {other._instance},
            _handle {other._handle}
        {
            AddRef();
        }

        Entity(Entity&& other) noexcept :
            _instance {std::exchange(other._instance, nullptr)},
            _handle {std::exchange(other._handle, nullptr)}
        {
        }

        auto operator=(const Entity& other) noexcept -> Entity&
        {
            Entity copy {other};
            Swap(copy);
            return *this;
        }

        auto operator=(Entity&& other) noexcept -> Entity&
        {
            Entity moved {std::move(other)};
            Swap(moved);
            return *this;
        }

        ~Entity() { Release(); }

        explicit operator bool() const noexcept { return _handle != nullptr; }

        [[nodiscard]] auto GetId() const -> uint64_t { return GetInfo().Id; }
        [[nodiscard]] auto GetProtoId() const -> HString { return HString {GetInfo().ProtoId}; }
        [[nodiscard]] auto GetTypeName() const -> HString { return HString {GetInfo().TypeName}; }
        [[nodiscard]] auto IsDestroying() const -> bool { return GetInfo().IsDestroying != 0; }
        [[nodiscard]] auto IsDestroyed() const -> bool { return GetInfo().IsDestroyed != 0; }

        // The engine name of the entity, as its logs print it
        [[nodiscard]] auto GetName() const -> std::string
        {
            const FONativeScriptHostApi* host {GetHost()};
            Detail::BufferSink sink {};
            Detail::CheckHost(host, host->GetEntityName(host->Host, _handle, sink.Get()));
            return sink.GetText();
        }

        friend auto operator==(const Entity& left, const Entity& right) noexcept -> bool { return left._handle == right._handle; }

    private:
        friend class Detail::EntityAccess;

        [[nodiscard]] auto GetHost() const -> const FONativeScriptHostApi*
        {
            if (_handle == nullptr) {
                throw ScriptError("Native script entity is null");
            }

            return Detail::GetHostOf(_instance);
        }

        [[nodiscard]] auto GetInfo() const -> FONativeEntityInfo
        {
            const FONativeScriptHostApi* host {GetHost()};
            FONativeEntityInfo info {};
            Detail::CheckHost(host, host->GetEntityInfo(host->Host, _handle, &info));
            return info;
        }

        void AddRef() const noexcept
        {
            if (_handle != nullptr && _instance != nullptr) {
                const FONativeScriptHostApi* host {_instance->GetHost()};
                host->AddEntityRef(host->Host, _handle);
            }
        }

        void Release() noexcept
        {
            if (_handle != nullptr && _instance != nullptr) {
                const FONativeScriptHostApi* host {_instance->GetHost()};
                host->ReleaseEntityRef(host->Host, _handle);
            }

            _instance = nullptr;
            _handle = nullptr;
        }

        void Swap(Entity& other) noexcept
        {
            std::swap(_instance, other._instance);
            std::swap(_handle, other._handle);
        }

        Detail::InstanceState* _instance {};
        FONativeEntity _handle {};
    };

    namespace Detail
    {
        // Reference plumbing of entity wrappers for the SDK and the generated API
        class EntityAccess final
        {
        public:
            // Takes over the reference the host handed out together with the handle
            static auto Adopt(InstanceState* instance, FONativeEntity handle) noexcept -> Entity
            {
                Entity entity {};

                if (handle != nullptr) {
                    entity._instance = instance;
                    entity._handle = handle;
                }

                return entity;
            }

            // Adds an own reference to a handle the host only lends
            static auto Borrow(InstanceState* instance, FONativeEntity handle) noexcept -> Entity
            {
                Entity entity {Adopt(instance, handle)};
                entity.AddRef();
                return entity;
            }

            // Forgets the handle without giving a reference back, for a wrapper over a lent handle
            static void Disown(Entity& entity) noexcept
            {
                entity._instance = nullptr;
                entity._handle = nullptr;
            }

            [[nodiscard]] static auto GetHandle(const Entity& entity) noexcept -> FONativeEntity { return entity._handle; }
            [[nodiscard]] static auto GetInstance(const Entity& entity) noexcept -> InstanceState* { return entity._instance; }
            [[nodiscard]] static auto GetHost(const Entity& entity) -> const FONativeScriptHostApi* { return entity.GetHost(); }
        };

        // Wrapper over a handle the host lends for one call, which takes no reference and gives none back; a copy the
        // library keeps takes its own reference
        template<typename T>
        class LentEntity final
        {
        public:
            LentEntity(InstanceState* instance, FONativeEntity handle) noexcept :
                _entity {EntityAccess::Adopt(instance, handle)}
            {
            }

            LentEntity(const LentEntity&) = delete;
            LentEntity(LentEntity&&) = delete;
            auto operator=(const LentEntity&) -> LentEntity& = delete;
            auto operator=(LentEntity&&) -> LentEntity& = delete;
            ~LentEntity() { EntityAccess::Disown(_entity); }

            [[nodiscard]] auto Get() const noexcept -> const T& { return _entity; }

        private:
            T _entity;
        };
    }

    // Object of an engine RefType, held through reference counting like an entity reference and kept in locals,
    // module state and callback captures. The generated class of each RefType carries its exported methods
    class RefObject
    {
    public:
        RefObject() noexcept = default;

        RefObject(const RefObject& other) noexcept :
            _instance {other._instance},
            _handle {other._handle},
            _refTypeId {other._refTypeId}
        {
            AddRef();
        }

        RefObject(RefObject&& other) noexcept :
            _instance {std::exchange(other._instance, nullptr)},
            _handle {std::exchange(other._handle, nullptr)},
            _refTypeId {other._refTypeId}
        {
        }

        auto operator=(const RefObject& other) noexcept -> RefObject&
        {
            RefObject copy {other};
            Swap(copy);
            return *this;
        }

        auto operator=(RefObject&& other) noexcept -> RefObject&
        {
            RefObject moved {std::move(other)};
            Swap(moved);
            return *this;
        }

        ~RefObject() { Release(); }

        explicit operator bool() const noexcept { return _handle != nullptr; }

        friend auto operator==(const RefObject& left, const RefObject& right) noexcept -> bool { return left._handle == right._handle; }

    private:
        friend class Detail::RefObjectAccess;

        void AddRef() const noexcept
        {
            if (_handle != nullptr && _instance != nullptr) {
                const FONativeScriptHostApi* host {_instance->GetHost()};
                host->AddRefObjectRef(host->Host, _refTypeId, _handle);
            }
        }

        void Release() noexcept
        {
            if (_handle != nullptr && _instance != nullptr) {
                const FONativeScriptHostApi* host {_instance->GetHost()};
                host->ReleaseRefObjectRef(host->Host, _refTypeId, _handle);
            }

            _instance = nullptr;
            _handle = nullptr;
        }

        void Swap(RefObject& other) noexcept
        {
            std::swap(_instance, other._instance);
            std::swap(_handle, other._handle);
            std::swap(_refTypeId, other._refTypeId);
        }

        Detail::InstanceState* _instance {};
        FONativeRefObject _handle {};
        int32_t _refTypeId {};
    };

    namespace Detail
    {
        // Reference plumbing of RefType object wrappers for the SDK and the generated API
        class RefObjectAccess final
        {
        public:
            // Takes over the reference the host handed out together with the handle
            static auto Adopt(InstanceState* instance, int32_t ref_type_id, FONativeRefObject handle) noexcept -> RefObject
            {
                RefObject object {};

                if (handle != nullptr) {
                    object._instance = instance;
                    object._handle = handle;
                    object._refTypeId = ref_type_id;
                }

                return object;
            }

            // Adds an own reference to a handle the host only lends
            static auto Borrow(InstanceState* instance, int32_t ref_type_id, FONativeRefObject handle) noexcept -> RefObject
            {
                RefObject object {Adopt(instance, ref_type_id, handle)};
                object.AddRef();
                return object;
            }

            [[nodiscard]] static auto GetHandle(const RefObject& object) noexcept -> FONativeRefObject { return object._handle; }
            [[nodiscard]] static auto GetInstance(const RefObject& object) noexcept -> InstanceState* { return object._instance; }

            [[nodiscard]] static auto GetHost(const RefObject& object) -> const FONativeScriptHostApi*
            {
                if (object._handle == nullptr) {
                    throw ScriptError("Native script RefType object is null");
                }

                return GetHostOf(object._instance);
            }
        };

        template<typename T>
        struct IsVector : std::false_type
        {
        };

        template<typename T, typename Alloc>
        struct IsVector<std::vector<T, Alloc>> : std::true_type
        {
        };

        template<typename T>
        struct IsMap : std::false_type
        {
        };

        template<typename K, typename V, typename Compare, typename Alloc>
        struct IsMap<std::map<K, V, Compare, Alloc>> : std::true_type
        {
        };

        template<typename T>
        struct IsScriptFunc : std::false_type
        {
        };

        template<typename Signature>
        struct IsScriptFunc<ScriptFunc<Signature>> : std::true_type
        {
        };

        template<typename T>
        void Encode(Writer& writer, const T& value);

        template<typename T>
        void Decode(Reader& reader, T& value);

        template<typename T>
        auto Read(Reader& reader) -> T
        {
            T value {};
            Decode(reader, value);
            return value;
        }

        inline auto HandleToWire(const void* handle) noexcept -> uint64_t
        {
            return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle));
        }

        template<typename Handle>
        auto WireToHandle(uint64_t value) -> Handle
        {
            if (value > static_cast<uint64_t>(UINTPTR_MAX)) {
                throw ScriptError("Native script handle does not fit this process");
            }

            return reinterpret_cast<Handle>(static_cast<uintptr_t>(value));
        }

        template<typename T>
        void Encode(Writer& writer, const T& value)
        {
            if constexpr (std::is_same_v<T, bool>) {
                writer.WritePod<uint8_t>(static_cast<uint8_t>(value ? 1 : 0));
            }
            else if constexpr (std::is_enum_v<T>) {
                writer.WritePod(static_cast<std::underlying_type_t<T>>(value));
            }
            else if constexpr (std::is_arithmetic_v<T>) {
                writer.WritePod(value);
            }
            else if constexpr (std::is_same_v<T, std::string>) {
                writer.WriteCount(value.size());
                writer.WriteBytes(value.data(), value.size());
            }
            else if constexpr (std::is_same_v<T, HString>) {
                writer.WritePod<uint64_t>(value.GetHash());
            }
            else if constexpr (std::is_base_of_v<Entity, T>) {
                writer.WritePod<uint64_t>(HandleToWire(EntityAccess::GetHandle(value)));
            }
            else if constexpr (std::is_base_of_v<RefObject, T>) {
                writer.WritePod<uint64_t>(HandleToWire(RefObjectAccess::GetHandle(value)));
            }
            else if constexpr (IsScriptFunc<T>::value) {
                writer.WritePod<uint64_t>(HandleToWire(value.GetHandle()));
            }
            else if constexpr (IsVector<T>::value) {
                writer.WriteCount(value.size());

                for (const auto& element : value) {
                    Encode<typename T::value_type>(writer, element);
                }
            }
            else if constexpr (IsMap<T>::value) {
                writer.WriteCount(value.size());

                for (const auto& [key, mapped] : value) {
                    Encode(writer, key);
                    Encode(writer, mapped);
                }
            }
            else {
                // Generated value types
                EncodeValue(writer, value);
            }
        }

        template<typename T>
        void Decode(Reader& reader, T& value)
        {
            if constexpr (std::is_same_v<T, bool>) {
                value = reader.ReadPod<uint8_t>() != 0;
            }
            else if constexpr (std::is_enum_v<T>) {
                value = static_cast<T>(reader.ReadPod<std::underlying_type_t<T>>());
            }
            else if constexpr (std::is_arithmetic_v<T>) {
                value = reader.ReadPod<T>();
            }
            else if constexpr (std::is_same_v<T, std::string>) {
                size_t size {reader.ReadCount()};
                value = reader.ReadText(size);
            }
            else if constexpr (std::is_same_v<T, HString>) {
                value = HString {reader.ReadPod<uint64_t>()};
            }
            else if constexpr (std::is_base_of_v<Entity, T>) {
                auto handle {WireToHandle<FONativeEntity>(reader.ReadPod<uint64_t>())};
                Entity entity {reader.AdoptsEntities() ? EntityAccess::Adopt(reader.GetInstance(), handle) : EntityAccess::Borrow(reader.GetInstance(), handle)};
                value = T {std::move(entity)};
            }
            else if constexpr (std::is_base_of_v<RefObject, T>) {
                // Objects follow the reference rule of entities in the same value list
                auto handle {WireToHandle<FONativeRefObject>(reader.ReadPod<uint64_t>())};
                RefObject object {reader.AdoptsEntities() ? RefObjectAccess::Adopt(reader.GetInstance(), T::RefTypeId, handle) : RefObjectAccess::Borrow(reader.GetInstance(), T::RefTypeId, handle)};
                value = T {std::move(object)};
            }
            else if constexpr (IsScriptFunc<T>::value) {
                value = T {reader.GetInstance(), WireToHandle<FONativeScriptFunc>(reader.ReadPod<uint64_t>())};
            }
            else if constexpr (IsVector<T>::value) {
                size_t count {reader.ReadCount()};
                value.clear();
                value.reserve(count);

                for (size_t i = 0; i < count; i++) {
                    value.emplace_back(Read<typename T::value_type>(reader));
                }
            }
            else if constexpr (IsMap<T>::value) {
                size_t count {reader.ReadCount()};
                value.clear();

                for (size_t i = 0; i < count; i++) {
                    auto key = Read<typename T::key_type>(reader);
                    auto mapped = Read<typename T::mapped_type>(reader);
                    value.insert_or_assign(std::move(key), std::move(mapped));
                }
            }
            else {
                DecodeValue(reader, value);
            }
        }

        // Metadata spelling of a type, as script function signatures name it
        template<typename T>
        auto TypeSignature() -> std::string
        {
            if constexpr (std::is_same_v<T, bool>) {
                return "bool";
            }
            else if constexpr (std::is_same_v<T, int8_t>) {
                return "int8";
            }
            else if constexpr (std::is_same_v<T, int16_t>) {
                return "int16";
            }
            else if constexpr (std::is_same_v<T, int32_t>) {
                return "int32";
            }
            else if constexpr (std::is_same_v<T, int64_t>) {
                return "int64";
            }
            else if constexpr (std::is_same_v<T, uint8_t>) {
                return "uint8";
            }
            else if constexpr (std::is_same_v<T, uint16_t>) {
                return "uint16";
            }
            else if constexpr (std::is_same_v<T, uint32_t>) {
                return "uint32";
            }
            else if constexpr (std::is_same_v<T, uint64_t>) {
                return "uint64";
            }
            else if constexpr (std::is_same_v<T, float>) {
                return "float32";
            }
            else if constexpr (std::is_same_v<T, double>) {
                return "float64";
            }
            else if constexpr (std::is_same_v<T, std::string>) {
                return "string";
            }
            else if constexpr (std::is_same_v<T, HString>) {
                return "hstring";
            }
            else if constexpr (IsVector<T>::value) {
                return TypeSignature<typename T::value_type>() + "[]";
            }
            else if constexpr (IsMap<T>::value) {
                return TypeSignature<typename T::key_type>() + "=>" + TypeSignature<typename T::mapped_type>();
            }
            else {
                // Generated entities, RefType objects, enums and value types
                return std::string(NativeTypeName(TypeTag<T> {}));
            }
        }

        template<typename R, typename... Args>
        auto CallbackSignature() -> std::string
        {
            std::string signature {"callback("};

            if constexpr (std::is_void_v<R>) {
                signature += "void";
            }
            else {
                signature += TypeSignature<R>();
            }

            ((signature += ",", signature += TypeSignature<Args>()), ...);
            signature += ")";
            return signature;
        }

        template<typename T>
        struct FunctionTraits : FunctionTraits<decltype(&T::operator())>
        {
        };

        template<typename R, typename... Args>
        struct FunctionTraits<R (*)(Args...)>
        {
            using Signature = R(std::remove_cvref_t<Args>...);
        };

        template<typename C, typename R, typename... Args>
        struct FunctionTraits<R (C::*)(Args...)>
        {
            using Signature = R(std::remove_cvref_t<Args>...);
        };

        template<typename C, typename R, typename... Args>
        struct FunctionTraits<R (C::*)(Args...) const>
        {
            using Signature = R(std::remove_cvref_t<Args>...);
        };

        template<typename C, typename R, typename... Args>
        struct FunctionTraits<R (C::*)(Args...) noexcept>
        {
            using Signature = R(std::remove_cvref_t<Args>...);
        };

        template<typename C, typename R, typename... Args>
        struct FunctionTraits<R (C::*)(Args...) const noexcept>
        {
            using Signature = R(std::remove_cvref_t<Args>...);
        };

        // Calls `fn` with the arguments decoded in declaration order; the braced list keeps that order
        template<typename... Args, typename Fn>
        auto ApplyDecoded(Reader& reader, Fn& fn) -> decltype(auto)
        {
            std::tuple<Args...> args {Read<Args>(reader)...};
            reader.VerifyEnd();
            return std::apply(fn, std::move(args));
        }

        // An event argument declared as a non-const lvalue reference is mutable: handlers change it in place and the
        // firing code reads it back
        template<typename T>
        inline constexpr bool IsMutableArg {std::is_lvalue_reference_v<T> && !std::is_const_v<std::remove_reference_t<T>>};

        template<typename T, typename V>
        void WriteBackArg(Writer& writer, const V& value)
        {
            if constexpr (IsMutableArg<T>) {
                Encode(writer, value);
            }
            else {
                (void)writer;
                (void)value;
            }
        }

        template<typename T, typename V>
        void ReadBackArg(Reader& reader, V& value)
        {
            if constexpr (IsMutableArg<T>) {
                Decode(reader, value);
            }
            else {
                (void)reader;
                (void)value;
            }
        }

        template<typename... Args, size_t... Indices>
        void WriteBackArgs(Writer& writer, const std::tuple<std::remove_cvref_t<Args>...>& args, std::index_sequence<Indices...> indices)
        {
            (void)indices;
            (WriteBackArg<Args>(writer, std::get<Indices>(args)), ...);
        }
    }

    namespace Detail
    {
        // Library reference to a function it created; the last copy of a ScriptFunc gives it back to the host
        class ScriptFuncOwner final
        {
        public:
            ScriptFuncOwner(const FONativeScriptHostApi* host, FONativeScriptFunc func) noexcept :
                _host {host},
                _func {func}
            {
            }

            ScriptFuncOwner(const ScriptFuncOwner&) = delete;
            ScriptFuncOwner(ScriptFuncOwner&&) = delete;
            auto operator=(const ScriptFuncOwner&) -> ScriptFuncOwner& = delete;
            auto operator=(ScriptFuncOwner&&) -> ScriptFuncOwner& = delete;
            ~ScriptFuncOwner() { _host->ReleaseScriptFunc(_host->Host, _func); }

        private:
            const FONativeScriptHostApi* _host;
            FONativeScriptFunc _func;
        };
    }

    // Engine script function: a created one lives while a copy does or the engine keeps it, a found one until engine
    // shutdown, a received one for that call. Copies stay in locals, captures and module states, not static storage
    template<typename R, typename... Args>
    class ScriptFunc<R(Args...)>
    {
    public:
        ScriptFunc() noexcept = default;

        ScriptFunc(Detail::InstanceState* instance, FONativeScriptFunc func) noexcept :
            _instance {instance},
            _func {func}
        {
        }

        ScriptFunc(Detail::InstanceState* instance, FONativeScriptFunc func, std::shared_ptr<Detail::ScriptFuncOwner> owner) noexcept :
            _instance {instance},
            _func {func},
            _owner {std::move(owner)}
        {
        }

        explicit operator bool() const noexcept { return _func != nullptr; }
        [[nodiscard]] auto GetHandle() const noexcept -> FONativeScriptFunc { return _func; }

        static auto GetSignature() -> std::string { return Detail::CallbackSignature<R, std::remove_cvref_t<Args>...>(); }

        auto operator()(const std::remove_cvref_t<Args>&... args) const -> R
        {
            // A callback may clear its last stored copy. Keep the descriptor and decoding context through the call
            ScriptFunc active {*this};
            if (active._func == nullptr) {
                throw ScriptError("Native script function is null");
            }

            const FONativeScriptHostApi* host {Detail::GetHostOf(active._instance)};
            Detail::Writer writer {};
            (Detail::Encode(writer, args), ...);

            Detail::BufferSink sink {};
            Detail::CheckHost(host, host->CallScriptFunc(host->Host, active._func, writer.GetBuffer(), sink.Get()));

            if constexpr (!std::is_void_v<R>) {
                Detail::Reader reader {active._instance, sink.GetData().data(), sink.GetData().size(), true};
                R result = Detail::Read<R>(reader);
                reader.VerifyEnd();
                return result;
            }
        }

    private:
        Detail::InstanceState* _instance {};
        FONativeScriptFunc _func {};
        std::shared_ptr<Detail::ScriptFuncOwner> _owner {};
    };

    namespace Detail
    {
        template<typename T>
        void EncodeArg(Writer& writer, const T& value)
        {
            Encode(writer, value);
        }

        template<typename T>
        void EncodeArg(Writer& writer, const std::reference_wrapper<T>& value)
        {
            Encode(writer, value.get());
        }

        template<typename T>
        void DecodeMutable(Reader& reader, const T& value) noexcept
        {
            (void)reader;
            (void)value;
        }

        template<typename T>
        void DecodeMutable(Reader& reader, const std::reference_wrapper<T>& value)
        {
            Decode(reader, value.get());
        }

        template<typename T>
        auto GetProperty(const Entity& entity, int32_t property_id) -> T
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(entity)};
            BufferSink sink {};
            CheckHost(host, host->GetProperty(host->Host, EntityAccess::GetHandle(entity), property_id, sink.Get()));

            Reader reader {EntityAccess::GetInstance(entity), sink.GetData().data(), sink.GetData().size(), true};
            T value = Read<T>(reader);
            reader.VerifyEnd();
            return value;
        }

        template<typename T>
        void SetProperty(const Entity& entity, int32_t property_id, const T& value)
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(entity)};
            Writer writer {};
            Encode(writer, value);
            CheckHost(host, host->SetProperty(host->Host, EntityAccess::GetHandle(entity), property_id, writer.GetBuffer()));
        }

        // A plain property holds the bytes of its value: a bool as one byte, an enumeration as its underlying integer,
        // a hashed name as its hash and a value type as its fields, which the engine packs without padding
        template<typename T>
        inline constexpr bool IsPlainValue {std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_same_v<T, HString> || (std::is_class_v<T> && std::is_trivially_copyable_v<T>)};

        template<typename T>
        auto GetPlainProperty(const Entity& entity, int32_t property_id) -> T
        {
            static_assert(IsPlainValue<T>, "Native script plain property type");

            const FONativeScriptHostApi* host {EntityAccess::GetHost(entity)};

            if constexpr (std::is_same_v<T, bool>) {
                uint8_t value {};
                CheckHost(host, host->GetPlainProperty(host->Host, EntityAccess::GetHandle(entity), property_id, &value, sizeof(value)));
                return value != 0;
            }
            else {
                T value {};
                CheckHost(host, host->GetPlainProperty(host->Host, EntityAccess::GetHandle(entity), property_id, &value, sizeof(value)));
                return value;
            }
        }

        template<typename T>
        void SetPlainProperty(const Entity& entity, int32_t property_id, const T& value)
        {
            static_assert(IsPlainValue<T>, "Native script plain property type");

            const FONativeScriptHostApi* host {EntityAccess::GetHost(entity)};

            if constexpr (std::is_same_v<T, bool>) {
                uint8_t byte {static_cast<uint8_t>(value ? 1 : 0)};
                CheckHost(host, host->SetPlainProperty(host->Host, EntityAccess::GetHandle(entity), property_id, &byte, sizeof(byte)));
            }
            else {
                CheckHost(host, host->SetPlainProperty(host->Host, EntityAccess::GetHandle(entity), property_id, &value, sizeof(value)));
            }
        }

        // Bytes a plain value takes in a batch read: a bool takes one, as the engine stores it
        template<typename T>
        inline constexpr size_t PlainSizeOf {std::is_same_v<T, bool> ? 1 : sizeof(T)};

        template<typename T>
        auto ReadPlainAt(const uint8_t* data, size_t& offset) -> T
        {
            T value {};

            if constexpr (std::is_same_v<T, bool>) {
                value = data[offset] != 0;
            }
            else {
                std::memcpy(&value, data + offset, sizeof(T));
            }

            offset += PlainSizeOf<T>;
            return value;
        }

        // A braced list evaluates in order, so the values come out in the order the host packed them
        template<typename... Ts>
        auto UnpackPlainValues(const uint8_t* data) -> std::tuple<Ts...>
        {
            size_t offset {};
            return std::tuple<Ts...> {ReadPlainAt<Ts>(data, offset)...};
        }

        // Mutable arguments arrive as std::reference_wrapper and receive the values the engine wrote back
        template<typename R, typename... Args>
        auto CallMethod(const Entity& self, int32_t method_id, const Args&... args) -> R
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(self)};
            Writer writer {};
            (EncodeArg(writer, args), ...);

            BufferSink sink {};
            CheckHost(host, host->CallMethod(host->Host, method_id, EntityAccess::GetHandle(self), writer.GetBuffer(), sink.Get()));

            Reader reader {EntityAccess::GetInstance(self), sink.GetData().data(), sink.GetData().size(), true};

            if constexpr (std::is_void_v<R>) {
                (DecodeMutable(reader, args), ...);
                reader.VerifyEnd();
            }
            else {
                R result = Read<R>(reader);
                (DecodeMutable(reader, args), ...);
                reader.VerifyEnd();
                return result;
            }
        }

        // Results and mutable arguments come back as CallMethod returns them
        template<typename R, typename... Args>
        auto CallRefObjectMethod(const RefObject& self, int32_t method_id, const Args&... args) -> R
        {
            const FONativeScriptHostApi* host {RefObjectAccess::GetHost(self)};
            Writer writer {};
            (EncodeArg(writer, args), ...);

            BufferSink sink {};
            CheckHost(host, host->CallRefObjectMethod(host->Host, method_id, RefObjectAccess::GetHandle(self), writer.GetBuffer(), sink.Get()));

            Reader reader {RefObjectAccess::GetInstance(self), sink.GetData().data(), sink.GetData().size(), true};

            if constexpr (std::is_void_v<R>) {
                (DecodeMutable(reader, args), ...);
                reader.VerifyEnd();
            }
            else {
                R result = Read<R>(reader);
                (DecodeMutable(reader, args), ...);
                reader.VerifyEnd();
                return result;
            }
        }

        template<typename T>
        auto ReadAdoptedEntities(const Entity& anchor, const BufferSink& sink) -> std::vector<T>
        {
            Reader reader {EntityAccess::GetInstance(anchor), sink.GetData().data(), sink.GetData().size(), true};
            std::vector<T> entities {Read<std::vector<T>>(reader)};
            reader.VerifyEnd();
            return entities;
        }

        // A prototype or fixed-type entry by name, null when there is none; `anchor` names the library instance
        template<typename T>
        auto FindProto(const Entity& anchor, int32_t entity_type_id, const HString& pid) -> T
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(anchor)};
            FONativeEntity handle {};
            CheckHost(host, host->GetProto(host->Host, entity_type_id, pid.GetHash(), &handle));
            return T {EntityAccess::Adopt(EntityAccess::GetInstance(anchor), handle)};
        }

        template<typename T>
        auto GetProto(const Entity& anchor, int32_t entity_type_id, const HString& pid) -> T
        {
            T proto {FindProto<T>(anchor, entity_type_id, pid)};

            if (!proto) {
                throw ScriptError("Native script prototype is not found (check it with the Check accessor first)");
            }

            return proto;
        }

        template<typename T>
        auto GetProtos(const Entity& anchor, int32_t entity_type_id) -> std::vector<T>
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(anchor)};
            BufferSink sink {};
            CheckHost(host, host->GetProtos(host->Host, entity_type_id, sink.Get()));
            return ReadAdoptedEntities<T>(anchor, sink);
        }

        template<typename T>
        auto GetInnerEntities(const Entity& holder, int32_t holder_entry_id) -> std::vector<T>
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(holder)};
            BufferSink sink {};
            CheckHost(host, host->GetInnerEntities(host->Host, EntityAccess::GetHandle(holder), holder_entry_id, sink.Get()));
            return ReadAdoptedEntities<T>(holder, sink);
        }

        template<typename T>
        auto GetInnerEntity(const Entity& holder, int32_t holder_entry_id, int64_t id) -> T
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(holder)};
            FONativeEntity handle {};
            CheckHost(host, host->GetInnerEntity(host->Host, EntityAccess::GetHandle(holder), holder_entry_id, static_cast<uint64_t>(id), &handle));
            return T {EntityAccess::Adopt(EntityAccess::GetInstance(holder), handle)};
        }

        template<typename T>
        auto CreateInnerEntity(const Entity& holder, int32_t holder_entry_id, const HString& pid) -> T
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(holder)};
            FONativeEntity handle {};
            CheckHost(host, host->CreateInnerEntity(host->Host, EntityAccess::GetHandle(holder), holder_entry_id, pid.GetHash(), &handle));
            return T {EntityAccess::Adopt(EntityAccess::GetInstance(holder), handle)};
        }

        template<typename... HandlerArgs, typename Fn>
        auto SubscribeEvent(const Entity& owner, int32_t event_id, EventPriority priority, Fn fn) -> uint64_t
        {
            using Result = std::invoke_result_t<Fn&, HandlerArgs...>;
            static_assert(std::is_void_v<Result> || std::is_same_v<Result, EventResult>, "Native event handlers return void or EventResult");

            const FONativeScriptHostApi* host {EntityAccess::GetHost(owner)};
            CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                if constexpr ((IsMutableArg<HandlerArgs> || ...)) {
                    // The handler changes mutable arguments in place; they travel back after the chain result
                    std::tuple<std::remove_cvref_t<HandlerArgs>...> args {Read<std::remove_cvref_t<HandlerArgs>>(reader)...};
                    reader.VerifyEnd();

                    if constexpr (std::is_void_v<Result>) {
                        std::apply(fn, args);
                    }
                    else {
                        writer.WritePod<int32_t>(static_cast<int32_t>(std::apply(fn, args)));
                    }

                    WriteBackArgs<HandlerArgs...>(writer, args, std::index_sequence_for<HandlerArgs...> {});
                }
                else if constexpr (std::is_void_v<Result>) {
                    (void)writer;
                    ApplyDecoded<HandlerArgs...>(reader, fn);
                }
                else {
                    writer.WritePod<int32_t>(static_cast<int32_t>(ApplyDecoded<HandlerArgs...>(reader, fn)));
                }
            }};

            CallbackShell* shell {EntityAccess::GetInstance(owner)->MakeShell(std::move(func))};
            uint64_t subscription {0};
            int32_t has_result {std::is_void_v<Result> ? 0 : 1};
            CheckHost(host, host->SubscribeEvent(host->Host, EntityAccess::GetHandle(owner), event_id, static_cast<int32_t>(priority), has_result, &InvokeShell, shell, &ReleaseShell, &subscription));
            return subscription;
        }

        // `Args` keep the declared reference of a mutable argument, which receives the value the handlers left
        template<typename... Args>
        auto FireEvent(const Entity& owner, int32_t event_id, const Args&... args) -> bool
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(owner)};
            Writer writer {};
            (Encode(writer, args), ...);

            int32_t stopped {0};
            BufferSink mutable_args {};
            CheckHost(host, host->FireEvent(host->Host, EntityAccess::GetHandle(owner), event_id, writer.GetBuffer(), &stopped, mutable_args.Get()));

            Reader reader {EntityAccess::GetInstance(owner), mutable_args.GetData().data(), mutable_args.GetData().size(), true};
            (ReadBackArg<Args>(reader, args), ...);
            reader.VerifyEnd();
            return stopped != 0;
        }

        inline void UnsubscribeEvent(const Entity& owner, int32_t event_id, uint64_t subscription)
        {
            const FONativeScriptHostApi* host {EntityAccess::GetHost(owner)};
            CheckHost(host, host->UnsubscribeEvent(host->Host, EntityAccess::GetHandle(owner), event_id, subscription));
        }

        // Generated `<Owner>Props::<Property>` aliases name a property for its callbacks
        template<typename OwnerType, typename ValueType, int32_t PropertyId, bool Virtual, bool EngineProperty>
        struct PropertyTag
        {
            using Owner = OwnerType;
            using Value = ValueType;

            static constexpr int32_t Id {PropertyId};
            static constexpr bool IsVirtual {Virtual};
            // The engine commits its own properties together with derived state, so scripts react after the store
            static constexpr bool IsEngineProperty {EngineProperty};
        };

        // `fn(const Owner&) -> Value` computes the value of a virtual property on every read
        template<typename Owner, typename Value, typename Fn>
        void BindPropertyGetter(InstanceState* instance, int32_t property_id, Fn fn)
        {
            static_assert(std::is_convertible_v<std::invoke_result_t<Fn&, const Owner&>, Value>, "Native property getters return the property value");

            const FONativeScriptHostApi* host {GetHostOf(instance)};
            CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                Owner owner = Read<Owner>(reader);
                reader.VerifyEnd();

                Value value = fn(std::as_const(owner));
                Encode(writer, value);
            }};

            CallbackShell* shell {instance->MakeShell(std::move(func))};
            CheckHost(host, host->SetPropertyGetter(host->Host, property_id, &InvokeShell, shell, &ReleaseShell));
        }

        // `fn(const Owner&, Value&)` may change the incoming value before the engine stores it
        template<typename Owner, typename Value, typename Fn>
        void BindPropertySetter(InstanceState* instance, int32_t property_id, Fn fn)
        {
            static_assert(std::is_invocable_v<Fn&, const Owner&, Value&>, "Native property setters take the entity and the incoming value");

            const FONativeScriptHostApi* host {GetHostOf(instance)};
            CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                Owner owner = Read<Owner>(reader);
                Value value = Read<Value>(reader);
                reader.VerifyEnd();

                fn(std::as_const(owner), value);
                Encode(writer, value);
            }};

            CallbackShell* shell {instance->MakeShell(std::move(func))};
            CheckHost(host, host->AddPropertySetter(host->Host, property_id, &InvokeShell, shell, &ReleaseShell));
        }

        // `fn(const Owner&)` reacts once the engine has stored the value
        template<typename Owner, typename Fn>
        void BindPropertyPostSetter(InstanceState* instance, int32_t property_id, Fn fn)
        {
            static_assert(std::is_invocable_v<Fn&, const Owner&>, "Native property post-setters take the entity");

            const FONativeScriptHostApi* host {GetHostOf(instance)};
            CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                (void)writer;

                Owner owner = Read<Owner>(reader);
                reader.VerifyEnd();

                fn(std::as_const(owner));
            }};

            CallbackShell* shell {instance->MakeShell(std::move(func))};
            CheckHost(host, host->AddPropertyPostSetter(host->Host, property_id, &InvokeShell, shell, &ReleaseShell));
        }

        inline auto GetSettingText(InstanceState* instance, int32_t setting_id) -> std::string
        {
            const FONativeScriptHostApi* host {GetHostOf(instance)};
            BufferSink sink {};
            CheckHost(host, host->GetSetting(host->Host, setting_id, sink.Get()));
            return sink.GetText();
        }

        // Settings travel as their configuration text
        template<typename T>
        auto ParseSetting(const std::string& text) -> T
        {
            if constexpr (std::is_same_v<T, std::string>) {
                return text;
            }
            else if constexpr (std::is_same_v<T, bool>) {
                if (text == "True" || text == "true" || text == "1") {
                    return true;
                }
                if (text == "False" || text == "false" || text == "0" || text.empty()) {
                    return false;
                }

                throw ScriptError("Native script setting is not a boolean: " + text);
            }
            else {
                static_assert(std::is_arithmetic_v<T>);

                try {
                    size_t parsed {0};
                    T value {};

                    if constexpr (std::is_floating_point_v<T>) {
                        value = static_cast<T>(std::stod(text, &parsed));
                    }
                    else if constexpr (std::is_signed_v<T>) {
                        long long number {std::stoll(text, &parsed)};

                        if (number < static_cast<long long>(std::numeric_limits<T>::min()) || number > static_cast<long long>(std::numeric_limits<T>::max())) {
                            throw ScriptError("Native script setting is out of range: " + text);
                        }

                        value = static_cast<T>(number);
                    }
                    else {
                        unsigned long long number {std::stoull(text, &parsed)};

                        if (number > static_cast<unsigned long long>(std::numeric_limits<T>::max())) {
                            throw ScriptError("Native script setting is out of range: " + text);
                        }

                        value = static_cast<T>(number);
                    }

                    if (parsed != text.size()) {
                        throw ScriptError("Native script setting has trailing text: " + text);
                    }

                    return value;
                }
                catch (const std::logic_error&) {
                    throw ScriptError("Native script setting is not a number: " + text);
                }
            }
        }

        template<typename T>
        auto GetSetting(InstanceState* instance, int32_t setting_id) -> T
        {
            if (instance == nullptr) {
                throw ScriptError("Native script value is not bound to a library instance");
            }

            return instance->GetCachedSetting<T>(setting_id, [&] { return ParseSetting<T>(GetSettingText(instance, setting_id)); });
        }
    }

    // Plain properties of one entity in one host call, as a tuple in the order of their `<Owner>Props::<Name>` tags.
    // A hot path that reads several properties of an entity takes them this way rather than through one getter each
    template<typename... Props, typename Owner>
    auto ReadProperties(const Owner& entity) -> std::tuple<typename Props::Value...>
    {
        static_assert(sizeof...(Props) != 0, "ReadProperties needs at least one property");
        static_assert((std::is_base_of_v<typename Props::Owner, Owner> && ...), "ReadProperties reads properties of the entity type");
        static_assert((Detail::IsPlainValue<typename Props::Value> && ...), "ReadProperties reads plain properties");

        constexpr std::array<int32_t, sizeof...(Props)> ids {Props::Id...};
        std::array<uint8_t, (Detail::PlainSizeOf<typename Props::Value> + ...)> data {};
        const FONativeScriptHostApi* host {Detail::EntityAccess::GetHost(entity)};
        Detail::CheckHost(host, host->GetPlainProperties(host->Host, Detail::EntityAccess::GetHandle(entity), ids.data(), static_cast<int32_t>(ids.size()), data.data(), data.size()));

        return Detail::UnpackPlainValues<typename Props::Value...>(data.data());
    }

    // Event of the global entity; handlers receive the declared arguments
    template<typename... Args>
    class GlobalEvent
    {
    public:
        GlobalEvent(Entity owner, int32_t event_id) noexcept :
            _owner {std::move(owner)},
            _eventId {event_id}
        {
        }

        template<typename Fn>
        auto Subscribe(Fn fn, EventPriority priority = EventPriority::Normal) const -> uint64_t
        {
            return Detail::SubscribeEvent<Args...>(_owner, _eventId, priority, std::move(fn));
        }

        void Unsubscribe(uint64_t subscription) const { Detail::UnsubscribeEvent(_owner, _eventId, subscription); }

        // Returns whether a handler stopped the chain; a mutable argument receives the value the handlers left
        auto Fire(const Args&... args) const -> bool { return Detail::FireEvent<Args...>(_owner, _eventId, args...); }

    private:
        Entity _owner;
        int32_t _eventId;
    };

    // Event of one entity; handlers receive the entity first, then the declared arguments
    template<typename Owner, typename... Args>
    class EntityEvent
    {
    public:
        EntityEvent(Entity owner, int32_t event_id) noexcept :
            _owner {std::move(owner)},
            _eventId {event_id}
        {
        }

        template<typename Fn>
        auto Subscribe(Fn fn, EventPriority priority = EventPriority::Normal) const -> uint64_t
        {
            return Detail::SubscribeEvent<Owner, Args...>(_owner, _eventId, priority, std::move(fn));
        }

        void Unsubscribe(uint64_t subscription) const { Detail::UnsubscribeEvent(_owner, _eventId, subscription); }

        auto Fire(const Args&... args) const -> bool { return Detail::FireEvent<Args...>(_owner, _eventId, args...); }

    private:
        Entity _owner;
        int32_t _eventId;
    };

    namespace Detail
    {
        // Services every role shares; the generated ModuleContext adds the role surface
        class ContextBase
        {
        public:
            explicit ContextBase(std::shared_ptr<InstanceState> state) noexcept :
                _state {std::move(state)}
            {
            }

            [[nodiscard]] auto GetInstance() const noexcept -> InstanceState* { return _state.get(); }
            [[nodiscard]] auto GetHost() const noexcept -> const FONativeScriptHostApi* { return _state->GetHost(); }

            // Per-engine state of a module. One library serves every engine of the process, so a module keeps its
            // mutable state, entity wrappers, script functions and hashed constants here rather than in static storage
            template<typename T>
            auto GetModuleState() const -> T&
            {
                return _state->GetModuleState<T>();
            }

            void Log(std::string_view message) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                host->Log(host->Host, ToBuffer(message));
            }

            auto Hash(std::string_view text) const -> HString
            {
                const FONativeScriptHostApi* host {GetHost()};
                return HString {host->ToHash(host->Host, ToBuffer(text))};
            }

            auto ResolveHash(HString hash) const -> std::string
            {
                const FONativeScriptHostApi* host {GetHost()};
                BufferSink sink {};
                CheckHost(host, host->ResolveHash(host->Host, hash.GetHash(), sink.Get()));
                return sink.GetText();
            }

            // Engine-owned function that calls `fn`; the signature comes from `fn` unless given explicitly
            template<typename Signature = DeduceSignature, typename Fn>
            auto MakeScriptFunc(std::string_view name, Fn fn) const
            {
                return CreateScriptFunc<Signature>(name, std::move(fn), false);
            }

            // Same, also registered by name so scripts of every backend can find and call it
            template<typename Signature = DeduceSignature, typename Fn>
            auto MakeGlobalScriptFunc(std::string_view name, Fn fn) const
            {
                return CreateScriptFunc<Signature>(name, std::move(fn), true);
            }

            // Runs `fn` among the module initializers of every backend in ascending `priority`, where the Managed
            // `Initialize` with its [ModuleInit] methods takes 0; only a module initializer of the library adds one
            template<typename Fn>
            void AddInitFunc(std::string_view name, int32_t priority, Fn fn) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                ScriptFunc<void()> func {CreateScriptFunc<void()>(name, std::move(fn), false)};
                CheckHost(host, host->AddInitFunc(host->Host, func.GetHandle(), priority));
            }

            // Null when no script function of that name and signature is registered
            template<typename Signature>
            auto FindScriptFunc(std::string_view name) const -> ScriptFunc<Signature>
            {
                const FONativeScriptHostApi* host {GetHost()};
                std::string signature {ScriptFunc<Signature>::GetSignature()};
                FONativeScriptFunc func {};
                CheckHost(host, host->FindScriptFunc(host->Host, ToBuffer(name), ToBuffer(signature), &func));
                return ScriptFunc<Signature> {_state.get(), func};
            }

            // Property callbacks name the property by its generated tag `<Owner>Props::<Property>` and join the engine
            // only from a module initializer. They run inside the property access that triggers them
            template<typename Prop, typename Fn>
            void SetPropertyGetter(Fn fn) const
            {
                static_assert(Prop::IsVirtual, "A property getter serves a virtual property");
                BindPropertyGetter<typename Prop::Owner, typename Prop::Value>(_state.get(), Prop::Id, std::move(fn));
            }

            template<typename Prop, typename Fn>
            void AddPropertySetter(Fn fn) const
            {
                static_assert(!Prop::IsEngineProperty, "An engine property accepts post-setters only");
                BindPropertySetter<typename Prop::Owner, typename Prop::Value>(_state.get(), Prop::Id, std::move(fn));
            }

            template<typename Prop, typename Fn>
            void AddPropertyPostSetter(Fn fn) const
            {
                BindPropertyPostSetter<typename Prop::Owner>(_state.get(), Prop::Id, std::move(fn));
            }

        protected:
            // The generated members name a remote call by its manifest identifier. An inbound handler `fn` receives
            // the nullable caller entity, then the declared arguments
            template<typename... Args, typename Fn>
            void BindRemoteCall(int32_t remote_call_id, Fn fn) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                    (void)writer;
                    ApplyDecoded<Entity, Args...>(reader, fn);
                }};

                CallbackShell* shell {_state->MakeShell(std::move(func))};
                CheckHost(host, host->BindRemoteCall(host->Host, remote_call_id, &InvokeShell, shell, &ReleaseShell));
            }

            template<typename... Args>
            void SendRemoteCall(int32_t remote_call_id, int32_t audience, const Entity& caller, const Args&... args) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                Writer writer {};
                (Encode(writer, args), ...);
                CheckHost(host, host->SendRemoteCall(host->Host, remote_call_id, EntityAccess::GetHandle(caller), writer.GetBuffer(), audience));
            }

            // Runs the bound handler of an inbound call in-process, as if the network delivered it
            template<typename... Args>
            void LoopbackRemoteCall(int32_t remote_call_id, const Entity& caller, const Args&... args) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                Writer writer {};
                (Encode(writer, args), ...);
                CheckHost(host, host->LoopbackRemoteCall(host->Host, remote_call_id, EntityAccess::GetHandle(caller), writer.GetBuffer()));
            }

            // The generated hook setters claim an FO_NATIVE_HOOK_* hook with a function over the raw call arguments
            void BindHook(int32_t hook_id, HookFunc func) const
            {
                const FONativeScriptHostApi* host {GetHost()};
                HookShell* shell {_state->MakeHookShell(std::move(func))};
                CheckHost(host, host->SetHook(host->Host, hook_id, &InvokeHookShell, shell, &ReleaseHookShell));
            }

            auto AcquireGlobalEntity() const -> Entity
            {
                const FONativeScriptHostApi* host {GetHost()};
                FONativeEntity handle {};
                CheckHost(host, host->GetGlobalEntity(host->Host, &handle));
                return EntityAccess::Adopt(_state.get(), handle);
            }

            auto CreateRefObject(int32_t ref_type_id) const -> RefObject
            {
                const FONativeScriptHostApi* host {GetHost()};
                FONativeRefObject handle {};
                CheckHost(host, host->CreateRefObject(host->Host, ref_type_id, &handle));
                return RefObjectAccess::Adopt(_state.get(), ref_type_id, handle);
            }

        private:
            template<typename Signature, typename Fn>
            auto CreateScriptFunc(std::string_view name, Fn fn, bool register_globally) const
            {
                if constexpr (std::is_same_v<Signature, DeduceSignature>) {
                    return CreateScriptFunc<typename FunctionTraits<Fn>::Signature>(name, std::move(fn), register_globally);
                }
                else {
                    return CreateTypedScriptFunc(TypeTag<Signature> {}, name, std::move(fn), register_globally);
                }
            }

            template<typename R, typename... Args, typename Fn>
            auto CreateTypedScriptFunc(TypeTag<R(Args...)> tag, std::string_view name, Fn fn, bool register_globally) const -> ScriptFunc<R(Args...)>
            {
                (void)tag;

                const FONativeScriptHostApi* host {GetHost()};
                CallbackFunc func {[fn = std::move(fn)](Reader& reader, Writer& writer) mutable {
                    if constexpr (std::is_void_v<R>) {
                        (void)writer;
                        ApplyDecoded<std::remove_cvref_t<Args>...>(reader, fn);
                    }
                    else {
                        R result = ApplyDecoded<std::remove_cvref_t<Args>...>(reader, fn);
                        Encode(writer, result);
                    }
                }};

                std::string signature {ScriptFunc<R(Args...)>::GetSignature()};
                CallbackShell* shell {_state->MakeShell(std::move(func))};
                FONativeScriptFunc handle {};
                CheckHost(host, host->CreateScriptFunc(host->Host, ToBuffer(name), ToBuffer(signature), register_globally ? 1 : 0, &InvokeShell, shell, &ReleaseShell, &handle));

                try {
                    return ScriptFunc<R(Args...)> {_state.get(), handle, std::make_shared<ScriptFuncOwner>(host, handle)};
                }
                catch (...) {
                    host->ReleaseScriptFunc(host->Host, handle);
                    throw;
                }
            }

            std::shared_ptr<InstanceState> _state;
        };

        struct InstanceHandle
        {
            std::shared_ptr<InstanceState> State {};
        };

        // Entry glue of the generated library: validates the host table, then runs every module initializer
        template<typename Context, typename InitFn>
        auto InitInstance(const FONativeScriptHostApi* host, void** instance, FONativeSink* error, InitFn init) noexcept -> int32_t
        {
            InstanceHandle* handle {nullptr};

            try {
                if (host == nullptr || instance == nullptr) {
                    throw ScriptError("Native script library init received no host");
                }
                if (host->AbiVersion != FO_NATIVE_SCRIPT_ABI_VERSION || host->StructSize < sizeof(FONativeScriptHostApi)) {
                    throw ScriptError("Native script host uses another ABI version");
                }

                handle = new InstanceHandle {std::make_shared<InstanceState>(host)};
                Context context {handle->State};
                init(context);
                *instance = handle;
                return FO_NATIVE_SCRIPT_OK;
            }
            catch (const std::exception& ex) {
                WriteSinkText(error, ex.what());
            }
            catch (...) {
                WriteSinkText(error, "Native script library init threw a non-standard exception");
            }

            if (handle != nullptr) {
                handle->State->Shutdown();
                delete handle;
            }

            return FO_NATIVE_SCRIPT_ERROR;
        }

        inline void ShutdownInstance(void* instance) noexcept
        {
            InstanceHandle* handle {static_cast<InstanceHandle*>(instance)};

            if (handle != nullptr) {
                handle->State->Shutdown();
                delete handle;
            }
        }
    }
}

// Hashed containers key a hashed string by its hash and an entity or object wrapper by its handle, as equality
// compares them
template<>
struct std::hash<NativeApi::HString>
{
    auto operator()(const NativeApi::HString& value) const noexcept -> size_t { return std::hash<uint64_t> {}(value.GetHash()); }
};

template<std::derived_from<NativeApi::Entity> T>
struct std::hash<T>
{
    auto operator()(const T& entity) const noexcept -> size_t { return std::hash<FONativeEntity> {}(NativeApi::Detail::EntityAccess::GetHandle(entity)); }
};

template<std::derived_from<NativeApi::RefObject> T>
struct std::hash<T>
{
    auto operator()(const T& object) const noexcept -> size_t { return std::hash<FONativeRefObject> {}(NativeApi::Detail::RefObjectAccess::GetHandle(object)); }
};
