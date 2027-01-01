// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "TextPack.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NetBufferException);
FO_DECLARE_EXCEPTION_EXT(UnknownMessageException, NetBufferException);

class NetBuffer
{
public:
    static constexpr uint32_t NETMSG_SIGNATURE {0x011E9422};

    explicit NetBuffer(size_t buf_len);
    NetBuffer(const NetBuffer&) = delete;
    NetBuffer(NetBuffer&&) noexcept = default;
    auto operator=(const NetBuffer&) = delete;
    auto operator=(NetBuffer&&) noexcept -> NetBuffer& = default;
    virtual ~NetBuffer() = default;

    [[nodiscard]] auto GetData() noexcept -> const_span<uint8_t>;
    [[nodiscard]] auto GetDataSize() const noexcept -> size_t { return _bufEndPos; }

    virtual void ResetBuf() noexcept;
    void GrowBuf(size_t len);

protected:
    vector<uint8_t> _bufData {};
    size_t _defaultBufLen {};
    size_t _bufEndPos {};
};

// Strings a peer holds for the hashes it receives. A sender notes each hash it writes, and the hashes the peer can
// not resolve yet travel as a HashList message ahead of the message that carries them
class NetHashDelivery final
{
public:
    explicit NetHashDelivery(shared_ptr<const unordered_set<hstring::hash_t>> known_hashes);
    NetHashDelivery(const NetHashDelivery&) = delete;
    NetHashDelivery(NetHashDelivery&&) noexcept = delete;
    auto operator=(const NetHashDelivery&) = delete;
    auto operator=(NetHashDelivery&&) noexcept = delete;
    ~NetHashDelivery() = default;

    [[nodiscard]] auto IsKnownByPeer(hstring::hash_t hash) const noexcept -> bool;
    [[nodiscard]] auto GetPending() const -> vector<string>;

    void Note(hstring value);
    void MarkPendingDelivered();
    void DiscardPending() noexcept;

private:
    shared_ptr<const unordered_set<hstring::hash_t>> _knownHashes;
    unordered_set<hstring::hash_t> _deliveredHashes {};
    unordered_set<hstring::hash_t> _pendingHashes {};
    vector<hstring> _pendingStrings {};
};

// Entries of the text collections the server keeps to itself, delivered to one peer in its language. A sender notes
// each key a message carries, and the entries the peer has not received travel as a TextList ahead of the message
class NetTextDelivery final
{
public:
    explicit NetTextDelivery(shared_ptr<const TextPack> texts);
    NetTextDelivery(const NetTextDelivery&) = delete;
    NetTextDelivery(NetTextDelivery&&) noexcept = delete;
    auto operator=(const NetTextDelivery&) = delete;
    auto operator=(NetTextDelivery&&) noexcept = delete;
    ~NetTextDelivery() = default;

    [[nodiscard]] auto GetTexts() const noexcept -> const TextPack& { return *_texts; }
    [[nodiscard]] auto GetPending() const -> vector<TextPackKey> { return _pendingOrder; }

    void Note(TextPackKey key);
    void MarkPendingDelivered();
    void DiscardPending() noexcept;
    // Switches to the texts of another language and returns every key delivered so far, which the peer needs again;
    // nothing when the texts stay the same
    auto ChangeTexts(shared_ptr<const TextPack> texts) -> vector<TextPackKey>;

private:
    shared_ptr<const TextPack> _texts;
    unordered_set<TextPackKey> _deliveredKeys {};
    unordered_set<TextPackKey> _pendingKeys {};
    vector<TextPackKey> _pendingOrder {};
};

class NetOutBuffer final : public NetBuffer
{
public:
    explicit NetOutBuffer(size_t buf_len) :
        NetBuffer(buf_len)
    {
    }
    NetOutBuffer(const NetOutBuffer&) = delete;
    NetOutBuffer(NetOutBuffer&&) noexcept = default;
    auto operator=(const NetOutBuffer&) = delete;
    auto operator=(NetOutBuffer&&) noexcept -> NetOutBuffer& = default;
    ~NetOutBuffer() override = default;

    [[nodiscard]] auto IsEmpty() const noexcept -> bool { return _bufEndPos == 0; }
    [[nodiscard]] auto IsMsgStarted() const noexcept -> bool { return _msgStarted; }
    [[nodiscard]] auto GetHashDelivery() const noexcept -> nptr<const NetHashDelivery> { return _hashDelivery.get(); }
    [[nodiscard]] auto GetTextDelivery() const noexcept -> nptr<const NetTextDelivery> { return _textDelivery.get(); }

    void SetHashDelivery(unique_ptr<NetHashDelivery> hash_delivery) noexcept { _hashDelivery = std::move(hash_delivery); }
    void SetTextDelivery(unique_ptr<NetTextDelivery> text_delivery) noexcept { _textDelivery = std::move(text_delivery); }
    void NoteHash(hstring value);
    void NoteText(TextPackKey key);
    void ChangeTexts(shared_ptr<const TextPack> texts);

    void ResetBuf() noexcept override;
    void SetMaxBufLen(size_t len) noexcept { _maxBufLen = len; }
    void Push(const_span<uint8_t> buf);
    void Push(nptr<const void> buf, size_t len);
    void DiscardWriteBuf(size_t len);

    template<typename T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
    void Write(T value)
    {
        Push(&value, sizeof(T));
    }

    template<typename T>
        requires(std::same_as<T, string_view> || std::same_as<T, string>)
    void Write(const T& value)
    {
        auto len {numeric_cast<uint32_t>(value.length())};

        Push(&len, sizeof(len));
        Push(value.data(), len);
    }

    template<typename T>
        requires(std::same_as<T, hstring>)
    void Write(T value)
    {
        WriteHashedString(value);
    }

    void WritePropsData(const vector<nptr<const uint8_t>>& props_data, const vector<uint32_t>& props_data_sizes);

    void StartMsg(NetMessage msg);
    void EndMsg();
    void AbortMsg() noexcept;

private:
    void ValidateWriteSize(size_t len) const;
    void WriteHashedString(hstring value);
    void FinishMsgLength();
    void PrependTextList(const vector<TextPackKey>& keys);
    void PrependHashList(const vector<string>& hash_strings);
    void WriteTextList(const vector<TextPackKey>& keys, bool replace);

    bool _msgStarted {};
    size_t _startedBufPos {};
    size_t _maxBufLen {};
    unique_nptr<NetHashDelivery> _hashDelivery {};
    unique_nptr<NetTextDelivery> _textDelivery {};
};

class NetInBuffer final : public NetBuffer
{
public:
    struct QueuedMessage
    {
        size_t PrefixBytes {};
        hstring::hash_t RemoteCallHash {};
    };

    explicit NetInBuffer(size_t buf_len) :
        NetBuffer(buf_len)
    {
    }
    NetInBuffer(const NetInBuffer&) = delete;
    NetInBuffer(NetInBuffer&&) noexcept = default;
    auto operator=(const NetInBuffer&) = delete;
    auto operator=(NetInBuffer&&) noexcept -> NetInBuffer& = default;
    ~NetInBuffer() override = default;

    [[nodiscard]] auto GetReadPos() const noexcept -> size_t { return _bufReadPos; }
    [[nodiscard]] auto GetUnreadSize() const noexcept -> size_t { return GetReadLimit() - _bufReadPos; }
    [[nodiscard]] auto GetBufferedUnreadSize() const noexcept -> size_t { return _bufEndPos - _bufReadPos; }
    [[nodiscard]] auto NeedProcess() -> bool;
    [[nodiscard]] auto PeekQueuedMessage() const -> optional<QueuedMessage>;
    [[nodiscard]] auto PromoteQueuedPing() -> bool;

    void SetMaxMsgLen(size_t len) noexcept { _maxMsgLen = len; }
    void SetMaxBufLen(size_t len) noexcept { _maxBufLen = len; }
    void AddData(const_span<uint8_t> buf);
    void SetEndPos(size_t pos);
    void ShrinkReadBuf();
    void Pop(nptr<void> buf, size_t len);
    void ResetBuf() noexcept override;

    template<typename T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
    auto Read() -> T
    {
        if constexpr (std::same_as<T, bool>) {
            uint8_t value {Read<uint8_t>()};

            // A bool object holding any other byte is undefined behavior, so the peer's byte is checked before it becomes one
            if (value > 1) {
                ResetBuf();
                throw NetBufferException("Invalid bool value", value);
            }

            return value != 0;
        }
        else {
            T result {};
            Pop(&result, sizeof(T));
            return result;
        }
    }

    template<typename T>
        requires(std::same_as<T, string>)
    auto Read() -> string
    {
        string result {};
        uint32_t len {0};
        Pop(&len, sizeof(len));

        // A declared string can never be longer than the bytes still buffered; reject before allocating
        size_t unread {GetUnreadSize()};

        if (len > unread) {
            ResetBuf();
            throw NetBufferException("String length exceeds remaining buffer", len, unread);
        }

        result.resize(len);
        Pop(result.data(), len);
        return result;
    }

    template<typename T>
        requires(std::same_as<T, hstring>)
    auto Read(const hash_resolver& hashes) -> hstring
    {
        return ReadHashedString(hashes);
    }

    void ReadPropsData(vector<vector<uint8_t>>& props_data);

    auto ReadMsg() -> NetMessage;

private:
    auto PeekFrame(size_t begin) const -> optional<pair<NetMessage, size_t>>;
    auto ReadHashedString(const hash_resolver& hashes) -> hstring;
    auto GetReadLimit() const noexcept -> size_t { return _msgEndPos != 0 ? _msgEndPos : _bufEndPos; }
    void FinishMessageRead();

    size_t _bufReadPos {};
    size_t _msgEndPos {};
    size_t _pingScanPos {};
    size_t _maxMsgLen {};
    size_t _maxBufLen {};
};

// Reads the body of a TextList message, adding every variant of its entries to texts; returns whether the entries
// replace all the peer was delivered before
auto ReadTextList(NetInBuffer& in_buf, const hash_resolver& hashes, TextPack& texts) -> bool;

FO_END_NAMESPACE
