// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetBuffer.h"

FO_BEGIN_NAMESPACE

NetBuffer::NetBuffer(size_t buf_len)
{
    _defaultBufLen = buf_len;
    _bufData.resize(buf_len);
}

auto NetBuffer::GetData() noexcept -> const_span<uint8_t>
{
    if (_bufEndPos == 0) {
        return {};
    }

    auto data {make_ptr(_bufData.data())};
    return {data.get(), _bufEndPos};
}

void NetBuffer::ResetBuf() noexcept
{
    _bufEndPos = 0;

    if (_bufData.size() > _defaultBufLen) {
        _bufData.resize(_defaultBufLen);
        _bufData.shrink_to_fit();
    }
}

void NetBuffer::GrowBuf(size_t len)
{
    size_t required_len {checked_add(_bufEndPos, len)};

    if (required_len <= _bufData.size()) {
        return;
    }

    size_t new_len {std::max<size_t>(_bufData.size(), size_t {1})};

    while (new_len < required_len) {
        new_len = checked_mul(new_len, size_t {2});
    }

    _bufData.resize(new_len);
}

NetHashDelivery::NetHashDelivery(shared_ptr<const unordered_set<hstring::hash_t>> known_hashes) :
    _knownHashes {std::move(known_hashes)}
{
    FO_VERIFY_AND_THROW(_knownHashes, "Hash delivery requires the set of hashes the peer resolves by itself");
}

auto NetHashDelivery::IsKnownByPeer(hstring::hash_t hash) const noexcept -> bool
{
    return _knownHashes->contains(hash) || _deliveredHashes.contains(hash);
}

void NetHashDelivery::Note(hstring value)
{
    hstring::hash_t hash {value.as_hash()};

    if (IsKnownByPeer(hash) || !_pendingHashes.emplace(hash).second) {
        return;
    }

    _pendingStrings.emplace_back(value);
}

auto NetHashDelivery::GetPending() const -> vector<string>
{
    vector<string> hash_strings {};
    hash_strings.reserve(_pendingStrings.size());

    for (hstring value : _pendingStrings) {
        hash_strings.emplace_back(value.as_str());
    }

    return hash_strings;
}

void NetHashDelivery::MarkPendingDelivered()
{
    for (hstring value : _pendingStrings) {
        _deliveredHashes.emplace(value.as_hash());
    }

    DiscardPending();
}

void NetHashDelivery::DiscardPending() noexcept
{
    _pendingHashes.clear();
    _pendingStrings.clear();
}

NetTextDelivery::NetTextDelivery(shared_ptr<const TextPack> texts) :
    _texts {std::move(texts)}
{
    FO_VERIFY_AND_THROW(_texts, "Text delivery requires the texts of the peer's language");
}

void NetTextDelivery::Note(TextPackKey key)
{
    if (_deliveredKeys.contains(key) || !_pendingKeys.emplace(key).second) {
        return;
    }

    _pendingOrder.emplace_back(key);
}

void NetTextDelivery::MarkPendingDelivered()
{
    for (TextPackKey key : _pendingOrder) {
        _deliveredKeys.emplace(key);
    }

    DiscardPending();
}

void NetTextDelivery::DiscardPending() noexcept
{
    _pendingKeys.clear();
    _pendingOrder.clear();
}

auto NetTextDelivery::ChangeTexts(shared_ptr<const TextPack> texts) -> vector<TextPackKey>
{
    FO_VERIFY_AND_THROW(texts, "Text delivery requires the texts of the peer's language");
    FO_VERIFY_AND_THROW(_pendingOrder.empty(), "Text language changed while a network message has pending texts", _pendingOrder.size());

    if (texts == _texts) {
        return {};
    }

    vector<TextPackKey> keys {};
    keys.reserve(_deliveredKeys.size());
    keys.insert(keys.end(), _deliveredKeys.begin(), _deliveredKeys.end());

    _texts = std::move(texts);
    return keys;
}

void NetOutBuffer::NoteHash(hstring value)
{
    FO_VERIFY_AND_THROW(_msgStarted, "Hash noted outside of a network message", value);

    if (_hashDelivery && value) {
        _hashDelivery->Note(value);
    }
}

void NetOutBuffer::NoteText(TextPackKey key)
{
    FO_VERIFY_AND_THROW(_msgStarted, "Text key noted outside of a network message", key);

    if (_textDelivery) {
        _textDelivery->Note(key);
    }
}

// Every entry the peer holds is written again from the texts of its new language, as one TextList replacing them
void NetOutBuffer::ChangeTexts(shared_ptr<const TextPack> texts)
{
    FO_VERIFY_AND_THROW(_textDelivery, "Text language changed on a buffer without text delivery");
    FO_VERIFY_AND_THROW(!_msgStarted, "Text language changed inside a network message");

    vector<TextPackKey> keys {_textDelivery->ChangeTexts(std::move(texts))};

    if (keys.empty()) {
        return;
    }

    StartMsg(NetMessage::TextList);

    try {
        WriteTextList(keys, true);
        EndMsg();
    }
    catch (...) {
        AbortMsg();
        throw;
    }
}

void NetOutBuffer::ResetBuf() noexcept
{
    NetBuffer::ResetBuf();

    if (_hashDelivery) {
        _hashDelivery->DiscardPending();
    }

    if (_textDelivery) {
        _textDelivery->DiscardPending();
    }

    _msgStarted = false;
    _startedBufPos = 0;
}

void NetOutBuffer::Push(nptr<const void> buf, size_t len)
{
    if (len == 0) {
        return;
    }

    FO_VERIFY_AND_THROW(buf, "Network buffer push received a null source for a non-empty write");

    ValidateWriteSize(len);
    GrowBuf(len);
    auto target {make_ptr(_bufData.data()).offset(_bufEndPos)};
    memory::copy(target, buf, len);
    _bufEndPos += len;
}

void NetOutBuffer::Push(const_span<uint8_t> buf)
{
    if (buf.empty()) {
        return;
    }

    ValidateWriteSize(buf.size());
    GrowBuf(buf.size());
    auto target {make_ptr(_bufData.data()).offset(_bufEndPos)};
    memory::copy(target, buf.data(), buf.size());
    _bufEndPos += buf.size();
}

void NetOutBuffer::ValidateWriteSize(size_t len) const
{
    if (_maxBufLen != 0 && (len > _maxBufLen || _bufEndPos > _maxBufLen - len)) {
        throw NetBufferException("Network send buffer exceeds maximum", _bufEndPos, len, _maxBufLen);
    }
}

void NetOutBuffer::DiscardWriteBuf(size_t len)
{
    if (len == 0) {
        return;
    }

    if (len > _bufEndPos) {
        size_t buf_end_pos {_bufEndPos};
        ResetBuf();
        throw NetBufferException("Invalid discard length", len, buf_end_pos);
    }

    size_t move_len {_bufEndPos - len};

    if (move_len != 0) {
        auto target {make_ptr(_bufData.data())};
        auto source {make_ptr(_bufData.data()).offset(len)};
        memory::move(target, source, move_len);
    }

    _bufEndPos -= len;
}

void NetOutBuffer::WritePropsData(const vector<nptr<const uint8_t>>& props_data, const vector<uint32_t>& props_data_sizes)
{
    FO_VERIFY_AND_THROW(props_data.size() == props_data_sizes.size(), "Property payload pointer list and size list have different lengths", props_data.size(), props_data_sizes.size());
    FO_VERIFY_AND_THROW(props_data.size() <= 0xFFFF, "Property payload list is too large for uint16 network encoding", props_data.size(), 0xFFFF);
    Write<uint16_t>(numeric_cast<uint16_t>(props_data.size()));

    for (size_t i {0}; i < props_data.size(); i++) {
        uint32_t data_size {numeric_cast<uint32_t>(props_data_sizes.at(i))};
        Write<uint32_t>(data_size);
        Push(props_data.at(i), data_size);
    }
}

void NetOutBuffer::StartMsg(NetMessage msg)
{
    FO_VERIFY_AND_THROW(!_msgStarted, "Msg started is already set");

    _msgStarted = true;
    _startedBufPos = _bufEndPos;
    auto abort_on_error {scope_fail([this]() noexcept { AbortMsg(); })};

    Write(NETMSG_SIGNATURE);

    // Will be overwrited in message finalization
    constexpr uint32_t msg_len {0};
    Write(msg_len);

    Write(msg);
}

void NetOutBuffer::EndMsg()
{
    FinishMsgLength();

    // A list that the size limit refuses takes its message along, and the peer has received nothing of either
    auto drop_message {scope_fail([this]() noexcept {
        _msgStarted = true;
        AbortMsg();
    })};

    // The TextList goes right before the message and the HashList before both, since the list writes key hashes too
    if (_textDelivery) {
        vector<TextPackKey> text_keys {_textDelivery->GetPending()};

        if (!text_keys.empty()) {
            PrependTextList(text_keys);
        }
    }

    if (_hashDelivery) {
        vector<string> hash_strings {_hashDelivery->GetPending()};

        if (!hash_strings.empty()) {
            PrependHashList(hash_strings);
        }

        _hashDelivery->MarkPendingDelivered();
    }

    if (_textDelivery) {
        _textDelivery->MarkPendingDelivered();
    }
}

void NetOutBuffer::AbortMsg() noexcept
{
    if (!_msgStarted) {
        return;
    }

    if (_hashDelivery) {
        _hashDelivery->DiscardPending();
    }

    if (_textDelivery) {
        _textDelivery->DiscardPending();
    }

    FO_STRONG_ASSERT(_startedBufPos <= _bufEndPos, "Outgoing message starts beyond the buffered output", _startedBufPos, _bufEndPos);

    _bufEndPos = _startedBufPos;
    _msgStarted = false;
}

void NetOutBuffer::WriteHashedString(hstring value)
{
    if (_msgStarted) {
        NoteHash(value);
    }

    auto hash {value.as_hash()};
    auto hash_bytes {make_ptr(&hash).reinterpret_as<uint8_t>()};
    Push(hash_bytes, sizeof(hash));
}

void NetOutBuffer::FinishMsgLength()
{
    FO_VERIFY_AND_THROW(_msgStarted, "Network message stream is not started");
    FO_VERIFY_AND_THROW(_bufEndPos > _startedBufPos, "Network message ended without any payload after its start marker", _startedBufPos, _bufEndPos);

    auto msg_len {numeric_cast<uint32_t>(_bufEndPos - _startedBufPos)};

    uint32_t msg_signature {};
    auto msg_signature_source {make_ptr(_bufData.data()).offset(_startedBufPos)};
    memory::copy(&msg_signature, msg_signature_source, sizeof(msg_signature));
    FO_STRONG_ASSERT(msg_signature == NETMSG_SIGNATURE, "Outgoing network message signature was corrupted before finalizing length", msg_signature, NETMSG_SIGNATURE, _startedBufPos, _bufEndPos);

    auto msg_len_target {make_ptr(_bufData.data()).offset(_startedBufPos + sizeof(msg_signature))};
    memory::copy(msg_len_target, &msg_len, sizeof(msg_len));

    _msgStarted = false;
}

// The finished message moves behind a TextList carrying the entries it needs, so the peer holds them first
void NetOutBuffer::PrependTextList(const vector<TextPackKey>& keys)
{
    size_t msg_start {_startedBufPos};
    vector<uint8_t> msg_data {_bufData.begin() + numeric_cast<ptrdiff_t>(msg_start), _bufData.begin() + numeric_cast<ptrdiff_t>(_bufEndPos)};
    _bufEndPos = msg_start;

    StartMsg(NetMessage::TextList);
    WriteTextList(keys, false);
    FinishMsgLength();
    Push(msg_data);
}

// The finished message moves behind a HashList carrying the strings it needs, so the peer learns them first
void NetOutBuffer::PrependHashList(const vector<string>& hash_strings)
{
    size_t msg_start {_startedBufPos};
    vector<uint8_t> msg_data {_bufData.begin() + numeric_cast<ptrdiff_t>(msg_start), _bufData.begin() + numeric_cast<ptrdiff_t>(_bufEndPos)};
    _bufEndPos = msg_start;

    StartMsg(NetMessage::HashList);
    Write(numeric_cast<uint32_t>(hash_strings.size()));

    for (const string& hash_string : hash_strings) {
        Write(hash_string);
    }

    FinishMsgLength();
    Push(msg_data);
}

// An entry is its key, written as four hashes so the peer learns their strings, and every variant of its text; an
// entry without text in this language carries none
void NetOutBuffer::WriteTextList(const vector<TextPackKey>& keys, bool replace)
{
    const TextPack& texts {_textDelivery->GetTexts()};

    Write(replace);
    Write(numeric_cast<uint32_t>(keys.size()));

    for (TextPackKey key : keys) {
        size_t text_count {texts.GetTextCount(key)};

        Write(key.Collection.underlying_value());
        Write(key.Key1);
        Write(key.Key2);
        Write(key.Key3);
        Write(numeric_cast<uint32_t>(text_count));

        for (size_t i {0}; i < text_count; i++) {
            Write(texts.GetText(key, i));
        }
    }
}

void NetInBuffer::ResetBuf() noexcept
{
    NetBuffer::ResetBuf();

    _bufReadPos = 0;
    _msgEndPos = 0;
    _pingScanPos = 0;
}

void NetInBuffer::AddData(const_span<uint8_t> buf)
{
    if (buf.empty()) {
        return;
    }

    size_t buffered_unread {GetBufferedUnreadSize()};

    if (_maxBufLen != 0 && (buf.size() > _maxBufLen || buffered_unread > _maxBufLen - buf.size())) {
        ResetBuf();
        throw NetBufferException("Network receive buffer exceeds maximum", buffered_unread, buf.size(), _maxBufLen);
    }

    GrowBuf(buf.size());
    auto target {make_ptr(_bufData.data()).offset(_bufEndPos)};
    memory::copy(target, buf.data(), buf.size());
    _bufEndPos += buf.size();
}

void NetInBuffer::SetEndPos(size_t pos)
{
    if (pos > _bufData.size() || (_msgEndPos != 0 && pos < _msgEndPos)) {
        throw NetBufferException("Invalid set end pos", pos, _bufData.size(), _bufEndPos);
    }

    _bufEndPos = pos;
    _pingScanPos = 0;
}

void NetInBuffer::Pop(nptr<void> buf, size_t len)
{
    if (len == 0) {
        return;
    }

    size_t read_limit {GetReadLimit()};

    if (_bufReadPos > read_limit || len > read_limit - _bufReadPos) {
        size_t read_pos {_bufReadPos};
        size_t buf_end_pos {_bufEndPos};
        ResetBuf();
        throw NetBufferException("Invalid read length", len, read_pos, read_limit, buf_end_pos);
    }

    FO_VERIFY_AND_THROW(buf, "Network buffer pop received a null destination for a non-empty read");

    auto source {make_ptr(_bufData.data()).offset(_bufReadPos)};
    memory::copy(buf, source, len);
    _bufReadPos += len;
}

void NetInBuffer::ShrinkReadBuf()
{
    FinishMessageRead();

    if (_bufReadPos > _bufEndPos) {
        size_t read_pos {_bufReadPos};
        size_t buf_end_pos {_bufEndPos};
        ResetBuf();
        throw NetBufferException("Invalid shrink pos", read_pos, buf_end_pos);
    }

    if (_bufReadPos >= _bufEndPos) {
        if (_bufReadPos != 0) {
            ResetBuf();
        }
    }
    else if (_bufReadPos != 0) {
        size_t move_len {_bufEndPos - _bufReadPos};

        auto target {make_ptr(_bufData.data())};
        auto source {make_ptr(_bufData.data()).offset(_bufReadPos)};
        memory::move(target, source, move_len);

        _bufEndPos -= _bufReadPos;
        _pingScanPos = std::max(_pingScanPos, _bufReadPos) - _bufReadPos;
        _bufReadPos = 0;
    }
}

void NetInBuffer::ReadPropsData(vector<vector<uint8_t>>& props_data)
{
    auto data_count {Read<uint16_t>()};

    // Each entry carries at least its uint32 size prefix, so the count can never exceed unread/4; reject before allocating
    size_t unread_total {GetUnreadSize()};

    if (data_count > unread_total / sizeof(uint32_t)) {
        ResetBuf();
        throw NetBufferException("Property data count exceeds remaining buffer", data_count, unread_total);
    }

    props_data.resize(data_count);

    for (uint16_t i {0}; i < data_count; i++) {
        auto data_size {Read<uint32_t>()};

        // A declared block can never be longer than the bytes still buffered; reject before allocating
        size_t unread {GetUnreadSize()};

        if (data_size > unread) {
            ResetBuf();
            throw NetBufferException("Property data size exceeds remaining buffer", data_size, unread);
        }

        props_data[i].resize(data_size);
        Pop(props_data[i].data(), data_size);
    }
}

auto NetInBuffer::ReadMsg() -> NetMessage
{
    FO_VERIFY_AND_THROW(_msgEndPos == 0, "Network message read started before the previous frame was completed", _bufReadPos, _msgEndPos, _bufEndPos);

    constexpr size_t header_size {sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage)};

    if (_bufReadPos > _bufEndPos || header_size > _bufEndPos - _bufReadPos) {
        throw NetBufferException("Invalid msg read length", _bufReadPos, _bufEndPos);
    }

    size_t msg_start_pos {_bufReadPos};

    uint32_t msg_signature {};
    auto msg_signature_source {make_ptr(_bufData.data()).offset(_bufReadPos)};
    memory::copy(&msg_signature, msg_signature_source, sizeof(msg_signature));
    _bufReadPos += sizeof(msg_signature);
    FO_VERIFY_AND_THROW(msg_signature == NETMSG_SIGNATURE, "Incoming network message signature does not match protocol marker", msg_signature, NETMSG_SIGNATURE, _bufReadPos, _bufEndPos);

    uint32_t msg_len {};
    auto msg_len_source {make_ptr(_bufData.data()).offset(_bufReadPos)};
    memory::copy(&msg_len, msg_len_source, sizeof(msg_len));
    _bufReadPos += sizeof(msg_len);
    FO_VERIFY_AND_THROW(msg_len >= sizeof(NetMessage) + sizeof(msg_signature) + sizeof(msg_len), "Incoming network message length is smaller than the protocol header", msg_len, sizeof(NetMessage) + sizeof(msg_signature) + sizeof(msg_len));

    if (msg_len > _bufEndPos - msg_start_pos) {
        size_t buf_end_pos {_bufEndPos};
        ResetBuf();
        throw NetBufferException("Incoming network message extends past buffered data", msg_len, msg_start_pos, buf_end_pos);
    }

    _msgEndPos = msg_start_pos + msg_len;

    NetMessage msg {};
    auto msg_source {make_ptr(_bufData.data()).offset(_bufReadPos)};
    memory::copy(&msg, msg_source, sizeof(msg));
    _bufReadPos += sizeof(NetMessage);

    return msg;
}

auto NetInBuffer::ReadHashedString(const hash_resolver& hashes) -> hstring
{
    auto hash {Read<hstring::hash_t>()};

    bool failed {false};
    hstring result {hashes.resolve_hash(hash, &failed)};

    if (failed) {
        ResetBuf();
        throw NetBufferException("Can't resolve received hash", hash);
    }

    return result;
}

auto NetInBuffer::PeekFrame(size_t begin) const -> optional<pair<NetMessage, size_t>>
{
    constexpr size_t header_size {sizeof(uint32_t) * 2 + sizeof(NetMessage)};

    if (begin > _bufEndPos || _bufEndPos - begin < header_size) {
        return {};
    }

    uint32_t signature {};
    uint32_t length {};
    NetMessage message {};
    auto header {make_ptr(_bufData.data()).offset(begin)};
    memory::copy(&signature, header, sizeof(signature));
    memory::copy(&length, header.offset(sizeof(signature)), sizeof(length));
    memory::copy(&message, header.offset(sizeof(signature) + sizeof(length)), sizeof(message));

    // Leave malformed input to the ordinary reader. Never search inside a partial frame
    if (signature != NETMSG_SIGNATURE || length < header_size || (_maxMsgLen != 0 && length > _maxMsgLen) || length > _bufEndPos - begin) {
        return {};
    }

    return pair<NetMessage, size_t> {message, length};
}

auto NetInBuffer::PeekQueuedMessage() const -> optional<QueuedMessage>
{
    size_t begin {_msgEndPos != 0 ? _msgEndPos : _bufReadPos};
    auto frame {PeekFrame(begin)};

    if (!frame) {
        return {};
    }

    auto [message, length] {frame.value()};
    constexpr size_t header_size {sizeof(uint32_t) * 2 + sizeof(NetMessage)};
    QueuedMessage result {.PrefixBytes = begin - _bufReadPos + length};

    if (message == NetMessage::RemoteCall && length >= header_size + sizeof(hstring::hash_t)) {
        auto header {make_ptr(_bufData.data()).offset(begin)};
        memory::copy(&result.RemoteCallHash, header.offset(header_size), sizeof(result.RemoteCallHash));
    }

    return result;
}

auto NetInBuffer::PromoteQueuedPing() -> bool
{
    FinishMessageRead();

    // Resume at the first unexamined frame even when an arrival holds the same queue for many ticks
    _pingScanPos = std::max(_pingScanPos, _bufReadPos);

    while (auto frame {PeekFrame(_pingScanPos)}) {
        auto [message, length] {frame.value()};
        size_t begin {_pingScanPos};
        _pingScanPos += length;

        if (message == NetMessage::Ping) {
            // Only the ping overtakes the queue. The regular reader still checks and consumes its entire payload
            if (begin != _bufReadPos) {
                auto first {_bufData.begin() + numeric_cast<ptrdiff_t>(_bufReadPos)};
                auto middle {_bufData.begin() + numeric_cast<ptrdiff_t>(begin)};
                auto last {_bufData.begin() + numeric_cast<ptrdiff_t>(_pingScanPos)};
                std::rotate(first, middle, last);
            }

            return true;
        }
    }

    return false;
}

auto NetInBuffer::NeedProcess() -> bool
{
    FinishMessageRead();

    // Check signature
    if (_bufReadPos + sizeof(uint32_t) > _bufEndPos) {
        return false;
    }

    uint32_t msg_signature {};
    auto msg_signature_source {make_ptr(_bufData.data()).offset(_bufReadPos)};
    memory::copy(&msg_signature, msg_signature_source, sizeof(msg_signature));

    if (msg_signature != NETMSG_SIGNATURE) {
        ResetBuf();
        throw UnknownMessageException("Invalid message signature", msg_signature);
    }

    // Check length
    if (_bufReadPos + sizeof(uint32_t) + sizeof(uint32_t) > _bufEndPos) {
        return false;
    }

    uint32_t msg_len {};
    auto msg_len_source {make_ptr(_bufData.data()).offset(_bufReadPos + sizeof(msg_signature))};
    memory::copy(&msg_len, msg_len_source, sizeof(msg_len));

    if (msg_len < sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage)) {
        ResetBuf();
        throw UnknownMessageException("Invalid message length", msg_len);
    }

    // Reject an oversized message at the header so the receive buffer never accumulates the whole payload
    if (_maxMsgLen != 0 && msg_len > _maxMsgLen) {
        ResetBuf();
        throw UnknownMessageException("Message length exceeds maximum", msg_len, _maxMsgLen);
    }

    return msg_len <= _bufEndPos - _bufReadPos;
}

void NetInBuffer::FinishMessageRead()
{
    if (_msgEndPos == 0) {
        return;
    }

    if (_bufReadPos != _msgEndPos) {
        size_t read_pos {_bufReadPos};
        size_t msg_end_pos {_msgEndPos};
        size_t buf_end_pos {_bufEndPos};
        ResetBuf();
        throw NetBufferException("Network message payload was not consumed exactly", read_pos, msg_end_pos, buf_end_pos);
    }

    _msgEndPos = 0;
}

auto ReadTextList(NetInBuffer& in_buf, const hash_resolver& hashes, TextPack& texts) -> bool
{
    bool replace {in_buf.Read<bool>()};
    uint32_t count {in_buf.Read<uint32_t>()};

    for (uint32_t i {0}; i < count; i++) {
        hstring collection {in_buf.Read<hstring>(hashes)};
        hstring key1 {in_buf.Read<hstring>(hashes)};
        hstring key2 {in_buf.Read<hstring>(hashes)};
        hstring key3 {in_buf.Read<hstring>(hashes)};
        TextPackKey key {TextPackName {collection}, key1, key2, key3};
        uint32_t text_count {in_buf.Read<uint32_t>()};

        for (uint32_t j {0}; j < text_count; j++) {
            texts.AddStr(key, in_buf.Read<string>());
        }
    }

    return replace;
}

FO_END_NAMESPACE
