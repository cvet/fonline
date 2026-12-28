// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBase-Memory.h"

#include "ImGuiStuff.h"

FO_BEGIN_NAMESPACE

// Outlives the engine that has created it, so collections are named by plain strings instead of engine hashes
struct MemoryStorage
{
    mutable mutex Locker {};
    unordered_map<string, DataBaseCollection> Collections FO_TSA_GUARDED_BY(Locker) {};
    shared_ptr<DataBaseMemory::WriteHook> Hook FO_TSA_GUARDED_BY(Locker) {}; // Shared with those who are asking it
    shared_ptr<DataBaseMemory::ReadHook> HookOfReads FO_TSA_GUARDED_BY(Locker) {};
};

// Process-wide on purpose: a named storage stands in for a database server that several engines connect to
struct NamedMemoryStoragesData
{
    mutex Locker {};
    unordered_map<string, weak_ptr<MemoryStorage>> Storages FO_TSA_GUARDED_BY(Locker) {};
};
FO_GLOBAL_DATA(NamedMemoryStoragesData, NamedMemoryStorages);

static auto OpenMemoryStorage(string_view storage_name) -> shared_ptr<MemoryStorage>;
static auto FindOpenMemoryStorage(string_view storage_name) -> shared_ptr<MemoryStorage>;

class DbMemory final : public DataBaseImpl
{
public:
    explicit DbMemory(ptr<DataBaseSettings> db_settings, string_view storage_name, DataBasePanicCallback panic_callback) :
        DataBaseImpl(db_settings, std::move(panic_callback)),
        _writer {db_settings},
        _storage {OpenMemoryStorage(storage_name)},
        _shared {!storage_name.empty()}
    {
        StartCommitThread();
    }

    DbMemory(const DbMemory&) = delete;
    DbMemory(DbMemory&&) noexcept = delete;
    auto operator=(const DbMemory&) = delete;
    auto operator=(DbMemory&&) noexcept = delete;
    ~DbMemory() override { StopCommitThread(); }

    [[nodiscard]] auto IsShared() const noexcept -> bool override { return _shared; }

protected:
    auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return DataBaseStringKeyEscaping::Raw; }

    void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
    {
        ignore_unused(key_type);

        scoped_lock locker {_storage->Locker};

        _storage->Collections.try_emplace(string(collection_name));
    }

    auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storage->Locker};

        const auto& collection {_storage->Collections.at(collection_name.as_str())};

        vector<DataBaseKey> ids {};
        ids.reserve(collection.size());

        for (const auto& key : collection | std::views::keys) {
            ids.emplace_back(key);
        }

        return ids;
    }

    auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
    {
        FO_TRACE_ZONE(Database);

        CallReadHook(collection_name, ids);

        scoped_lock locker {_storage->Locker};

        const auto& collection {_storage->Collections.at(collection_name.as_str())};
        vector<AnyData::Document> docs {};
        docs.reserve(ids.size());

        for (const auto& id : ids) {
            auto it {collection.find(id)};
            docs.emplace_back(it != collection.end() ? it->second.Copy() : AnyData::Document());
        }

        return docs;
    }

    auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult override
    {
        FO_TRACE_ZONE(Database);

        return ChangeStorage(writes, DataBaseWriteResult {.Applied = writes.size()}, [&]() -> DataBaseWriteResult {
            DataBaseWriteResult result {};

            scoped_lock locker {_storage->Locker};

            for (const auto& write : writes) {
                auto& collection {_storage->Collections.at(write.CollectionName.as_str())};
                auto it {collection.try_emplace(write.RecordId).first};
                bool applied {ApplyWrite(it->second, write, writer_number, result)};

                if (it->second.Empty()) {
                    collection.erase(it);
                }
                if (!applied) {
                    break;
                }
            }

            return result;
        });
    }

    auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult override
    {
        FO_TRACE_ZONE(Database);

        return ChangeStorage(make_span(make_ptr(&write), 1), DataBaseConditionResult::Applied, [&]() -> DataBaseConditionResult {
            scoped_lock locker {_storage->Locker};

            auto& collection {_storage->Collections.at(write.CollectionName.as_str())};
            auto it {collection.try_emplace(write.RecordId).first};
            auto result {ApplyWriteIf(it->second, write, expected, writer_number)};

            if (it->second.Empty()) {
                collection.erase(it);
            }

            return result;
        });
    }

    void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) override
    {
        FO_TRACE_ZONE(Database);

        vector<DataBaseWrite> writes {vec_transform(ids, [&](const DataBaseKey& id) -> DataBaseWrite { return DataBaseWrite {.Type = DataBaseChangeType::Update, .CollectionName = collection_name, .RecordId = id, .KnownMark = mark}; })};

        (void)ChangeStorage(writes, true, [&]() -> bool {
            scoped_lock locker {_storage->Locker};

            auto& collection {_storage->Collections.at(collection_name.as_str())};

            for (const auto& id : ids) {
                if (auto it {collection.find(id)}; it != collection.end()) {
                    (void)RaiseDocumentMark(it->second, mark);
                }
            }

            return true;
        });
    }

    auto TryReconnect() -> bool override
    {
        auto fate {AskWriteHook({})};
        return fate == DataBaseMemory::WriteFate::Apply || fate == DataBaseMemory::WriteFate::Vanish;
    }

    void DrawGui() override
    {
        FO_TRACE_ZONE(Gui);

        DataBaseImpl::DrawGui();

        constexpr ImGuiTableFlags TABLE_FLAGS {ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingStretchProp};

        auto info_row {[](string_view key, string_view value) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGuiTextUnformatted(key);
            ImGui::TableSetColumnIndex(1);
            ImGuiTextUnformatted(value);
        }};

        scoped_lock locker {_storage->Locker};

        // The data model is built before any ImGui push, so every recoverable throw happens while ImGui's ID, tree
        // and table stacks are still balanced
        struct FieldRow
        {
            string key {};
            string value {};
        };
        struct DocEntry
        {
            string label {};
            const void* id {};
            vector<FieldRow> fields {};
        };
        struct CollEntry
        {
            string label {};
            const void* id {};
            vector<DocEntry> docs {};
        };

        string memory_docs_label {strex("Memory documents ({} collections)###MemoryDocs", _storage->Collections.size()).str()};

        vector<CollEntry> model {};
        model.reserve(_storage->Collections.size());

        for (auto&& [collection_name, collection] : _storage->Collections) {
            CollEntry coll_entry {};
            coll_entry.label = strex("{} ({})", collection_name, collection.size()).str();
            coll_entry.id = static_cast<const void*>(&collection);
            coll_entry.docs.reserve(collection.size());

            for (auto&& [id, doc] : collection) {
                DocEntry doc_entry {};
                doc_entry.label = strex("{} ({} keys)", id, doc.Size()).str();
                doc_entry.id = static_cast<const void*>(&doc);
                doc_entry.fields.reserve(doc.Size());

                for (auto&& [doc_key, doc_value] : doc) {
                    doc_entry.fields.emplace_back(FieldRow {doc_key, AnyData::ValueToString(doc_value)});
                }

                coll_entry.docs.emplace_back(std::move(doc_entry));
            }

            model.emplace_back(std::move(coll_entry));
        }

        auto memory_docs_label_cstr {make_ptr(memory_docs_label.c_str())};

        if (ImGui::TreeNode(memory_docs_label_cstr.get())) {
            if (model.empty()) {
                ImGui::TextUnformatted("No memory collections");
            }

            for (const auto& coll : model) {
                ImGui::PushID(coll.id);

                auto collection_label_cstr {make_ptr(coll.label.c_str())};

                if (ImGui::TreeNode(collection_label_cstr.get())) {
                    for (const auto& doc_entry : coll.docs) {
                        ImGui::PushID(doc_entry.id);

                        auto doc_label_cstr {make_ptr(doc_entry.label.c_str())};

                        if (ImGui::TreeNode(doc_label_cstr.get())) {
                            if (ImGui::BeginTable("##DocFields", 2, TABLE_FLAGS)) {
                                ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 220.0f);
                                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                                for (const auto& field : doc_entry.fields) {
                                    info_row(field.key, field.value);
                                }

                                ImGui::EndTable();
                            }

                            ImGui::TreePop();
                        }

                        ImGui::PopID();
                    }

                    ImGui::TreePop();
                }

                ImGui::PopID();
            }

            ImGui::TreePop();
        }
    }

private:
    // Does to the change what a test wants. `believed` is the answer to a writer whose change has vanished
    template<typename Result, typename Change>
    auto ChangeStorage(const_span<DataBaseWrite> writes, Result believed, const Change& change) -> Result
    {
        switch (AskWriteHook(writes)) {
        case DataBaseMemory::WriteFate::Apply:
            return change();
        case DataBaseMemory::WriteFate::Fail:
            break;
        case DataBaseMemory::WriteFate::LoseAnswer:
            (void)change();
            break;
        case DataBaseMemory::WriteFate::Vanish:
            return believed;
        }

        throw DataBaseException("Memory storage gives no answer", writes.size());
    }

    // Without the lock of the storage, because the hook may hold this writer while the others go on
    auto AskWriteHook(const_span<DataBaseWrite> writes) const -> DataBaseMemory::WriteFate
    {
        shared_ptr<DataBaseMemory::WriteHook> hook {};

        {
            scoped_lock locker {_storage->Locker};

            hook = _storage->Hook;
        }

        return hook ? (*hook)(_writer, writes) : DataBaseMemory::WriteFate::Apply;
    }

    void CallReadHook(string_view collection_name, const_span<DataBaseKey> ids) const
    {
        shared_ptr<DataBaseMemory::ReadHook> hook {};

        {
            scoped_lock locker {_storage->Locker};

            hook = _storage->HookOfReads;
        }

        if (hook) {
            (*hook)(_writer, collection_name, ids);
        }
    }

    ptr<const DataBaseSettings> _writer;
    shared_ptr<MemoryStorage> _storage;
    bool _shared {};
};

auto DataBaseMemory::Create(ptr<DataBaseSettings> db_settings, string_view storage_name, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>
{
    return safe_alloc::make_unique<DbMemory>(db_settings, storage_name, std::move(panic_callback));
}

void DataBaseMemory::SetWriteHook(string_view storage_name, WriteHook hook)
{
    auto storage {FindOpenMemoryStorage(storage_name)};
    shared_ptr<WriteHook> replaced_hook {};

    if (hook) {
        replaced_hook = safe_alloc::make_shared<WriteHook>(std::move(hook));
    }

    // The former hook is destroyed after the lock, or later by the last one who is asking it
    scoped_lock locker {storage->Locker};

    std::swap(storage->Hook, replaced_hook);
}

void DataBaseMemory::SetReadHook(string_view storage_name, ReadHook hook)
{
    auto storage {FindOpenMemoryStorage(storage_name)};
    shared_ptr<ReadHook> replaced_hook {};

    if (hook) {
        replaced_hook = safe_alloc::make_shared<ReadHook>(std::move(hook));
    }

    scoped_lock locker {storage->Locker};

    std::swap(storage->HookOfReads, replaced_hook);
}

static auto OpenMemoryStorage(string_view storage_name) -> shared_ptr<MemoryStorage>
{
    if (storage_name.empty()) {
        return safe_alloc::make_shared<MemoryStorage>();
    }

    scoped_lock locker {NamedMemoryStorages->Locker};

    auto& known_storage {NamedMemoryStorages->Storages[string(storage_name)]};
    auto storage {known_storage.lock()};

    if (!storage) {
        storage = safe_alloc::make_shared<MemoryStorage>();
        known_storage = storage;
    }

    return storage;
}

static auto FindOpenMemoryStorage(string_view storage_name) -> shared_ptr<MemoryStorage>
{
    shared_ptr<MemoryStorage> storage {};

    {
        scoped_lock locker {NamedMemoryStorages->Locker};

        if (auto it {NamedMemoryStorages->Storages.find(storage_name)}; it != NamedMemoryStorages->Storages.end()) {
            storage = it->second.lock();
        }
    }

    if (!storage) {
        throw DataBaseException("Memory storage is not open", storage_name);
    }

    return storage;
}

FO_END_NAMESPACE
