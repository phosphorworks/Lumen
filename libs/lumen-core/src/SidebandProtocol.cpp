// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/SidebandProtocol.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <limits>
#include <set>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace LumenCore::Protocol {

namespace {

constexpr std::string_view kOscPrefix = "24569;";
constexpr std::size_t kMaxOscPayloadBytes = 256;
constexpr int kMaxOscGridCells = 16384;

void putU16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

void putU32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
}

void putU64(std::vector<std::uint8_t>& out, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

std::uint16_t getU16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t getU32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t getU64(const std::uint8_t* p) noexcept
{
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<std::uint64_t>(p[i]) << (i * 8));
    }
    return v;
}

bool validMessageType(std::uint8_t raw) noexcept
{
    return raw >= static_cast<std::uint8_t>(MessageType::Hello)
        && raw <= static_cast<std::uint8_t>(MessageType::Control);
}

bool validCodec(std::uint8_t raw) noexcept
{
    return raw >= static_cast<std::uint8_t>(Codec::Rgba8) && raw <= static_cast<std::uint8_t>(Codec::Webp);
}

bool validMediaKind(std::uint8_t raw) noexcept
{
    return raw == static_cast<std::uint8_t>(MediaKind::Image) || raw == static_cast<std::uint8_t>(MediaKind::Video);
}

bool validCloseReason(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(CloseReason::Error);
}

bool validErrorCode(std::uint16_t raw) noexcept
{
    return raw >= static_cast<std::uint16_t>(ErrorCode::Einval)
        && raw <= static_cast<std::uint16_t>(ErrorCode::Edecode);
}

template<typename Int>
bool parseIntStrict(std::string_view sv, Int& out) noexcept
{
    if (sv.empty()) {
        return false;
    }
    Int value = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return false;
    }
    out = value;
    return true;
}

std::string_view stripOscPrefix(std::string_view payload) noexcept
{
    if (payload.starts_with(kOscPrefix)) {
        return payload.substr(kOscPrefix.size());
    }
    return payload;
}

bool validAbsolutePath(std::string_view p) noexcept
{
    if (p.empty() || p.size() > kMaxOscPayloadBytes || p[0] != '/') {
        return false;
    }
    for (char ch : p) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

} // namespace

std::array<std::uint8_t, kHeaderBytes> encodeHeader(const Header& header)
{
    std::array<std::uint8_t, kHeaderBytes> out{};
    out[0] = static_cast<std::uint8_t>(header.type);
    out[1] = header.flags;
    out[2] = static_cast<std::uint8_t>(header.reserved & 0xFFu);
    out[3] = static_cast<std::uint8_t>((header.reserved >> 8) & 0xFFu);
    for (int i = 0; i < 4; ++i) {
        out[4 + i] = static_cast<std::uint8_t>((header.streamId >> (i * 8)) & 0xFFu);
        out[8 + i] = static_cast<std::uint8_t>((header.payloadLen >> (i * 8)) & 0xFFu);
        out[12 + i] = static_cast<std::uint8_t>((header.seq >> (i * 8)) & 0xFFu);
    }
    return out;
}

std::optional<Header> decodeHeader(const std::uint8_t* bytes, std::size_t size, std::size_t maxPayloadBytes)
{
    if (!bytes || size < kHeaderBytes) {
        return std::nullopt;
    }
    if (!validMessageType(bytes[0])) {
        return std::nullopt;
    }
    if ((bytes[1] & ~FrameFlag::kValidMask) != 0) {
        return std::nullopt;
    }
    const std::uint16_t reserved = getU16(bytes + 2);
    if (reserved != 0) {
        return std::nullopt;
    }
    const std::uint32_t payloadLen = getU32(bytes + 8);
    if (payloadLen > maxPayloadBytes) {
        return std::nullopt;
    }
    Header h;
    h.type = static_cast<MessageType>(bytes[0]);
    h.flags = bytes[1];
    h.reserved = reserved;
    h.streamId = getU32(bytes + 4);
    h.payloadLen = payloadLen;
    h.seq = getU32(bytes + 12);
    return h;
}

std::vector<std::uint8_t> encodeHello(const Hello& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(4 + kTokenBytes);
    putU32(out, msg.protocolVersion);
    out.insert(out.end(), msg.paneToken.begin(), msg.paneToken.end());
    return out;
}

std::optional<Hello> decodeHello(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 4 + kTokenBytes) {
        return std::nullopt;
    }
    Hello msg;
    msg.protocolVersion = getU32(bytes);
    std::memcpy(msg.paneToken.data(), bytes + 4, kTokenBytes);
    return msg;
}

std::vector<std::uint8_t> encodeCapabilities(const Capabilities& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(24);
    putU32(out, msg.protocolVersion);
    putU32(out, msg.transportFlags);
    putU32(out, msg.maxInlineBytes);
    putU32(out, msg.maxDimPx);
    putU32(out, msg.supportedCodecs);
    putU16(out, msg.cellWidthPx);
    putU16(out, msg.cellHeightPx);
    return out;
}

std::optional<Capabilities> decodeCapabilities(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 24) {
        return std::nullopt;
    }
    const std::uint32_t transportFlags = getU32(bytes + 4);
    if ((transportFlags & ~TransportFlag::kValidMask) != 0) {
        return std::nullopt;
    }
    Capabilities msg;
    msg.protocolVersion = getU32(bytes);
    msg.transportFlags = transportFlags;
    msg.maxInlineBytes = getU32(bytes + 8);
    msg.maxDimPx = getU32(bytes + 12);
    msg.supportedCodecs = getU32(bytes + 16);
    msg.cellWidthPx = getU16(bytes + 20);
    msg.cellHeightPx = getU16(bytes + 22);
    return msg;
}

std::vector<std::uint8_t> encodeOpen(const Open& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(12);
    out.push_back(static_cast<std::uint8_t>(msg.kind));
    out.push_back(static_cast<std::uint8_t>(msg.codec));
    putU16(out, msg.flags);
    putU32(out, msg.widthPx);
    putU32(out, msg.heightPx);
    return out;
}

std::optional<Open> decodeOpen(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 12) {
        return std::nullopt;
    }
    if (!validMediaKind(bytes[0]) || !validCodec(bytes[1])) {
        return std::nullopt;
    }
    const std::uint16_t flags = getU16(bytes + 2);
    if ((flags & ~OpenFlag::kValidMask) != 0) {
        return std::nullopt;
    }
    Open msg;
    msg.kind = static_cast<MediaKind>(bytes[0]);
    msg.codec = static_cast<Codec>(bytes[1]);
    msg.flags = flags;
    msg.widthPx = getU32(bytes + 4);
    msg.heightPx = getU32(bytes + 8);
    return msg;
}

std::vector<std::uint8_t> encodeOpenOk(const OpenOk& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(12);
    putU32(out, msg.streamId);
    putU32(out, msg.imageId);
    putU32(out, msg.byteCredit);
    return out;
}

std::optional<OpenOk> decodeOpenOk(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 12) {
        return std::nullopt;
    }
    OpenOk msg;
    msg.streamId = getU32(bytes);
    msg.imageId = getU32(bytes + 4);
    msg.byteCredit = getU32(bytes + 8);
    if (msg.streamId == 0 || msg.imageId == 0) {
        return std::nullopt;
    }
    return msg;
}

std::vector<std::uint8_t> encodeMemfdSlice(const MemfdSlice& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(16);
    putU64(out, msg.offset);
    putU64(out, msg.length);
    return out;
}

std::optional<MemfdSlice> decodeMemfdSlice(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 16) {
        return std::nullopt;
    }
    MemfdSlice msg;
    msg.offset = getU64(bytes);
    msg.length = getU64(bytes + 8);
    return msg;
}

std::vector<std::uint8_t> encodeAck(const Ack& msg)
{
    const bool hasRelease = msg.releasedFrameId.has_value() && *msg.releasedFrameId != 0;
    std::vector<std::uint8_t> out;
    out.reserve(hasRelease ? 16 : 8);
    putU32(out, msg.byteCreditDelta);
    out.push_back(msg.committed ? 1u : 0u);
    // Byte 5 matches AfterglowProto::Media: 1 when 8-byte releasedFrameId trailer is present.
    out.push_back(hasRelease ? 1u : 0u);
    out.push_back(0u);
    out.push_back(0u);
    if (hasRelease) {
        putU64(out, *msg.releasedFrameId);
    }
    return out;
}

std::optional<Ack> decodeAck(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || (size != 8 && size != 16)) {
        return std::nullopt;
    }
    if (bytes[4] > 1u || bytes[6] != 0u || bytes[7] != 0u) {
        return std::nullopt;
    }
    Ack msg;
    msg.byteCreditDelta = getU32(bytes);
    msg.committed = (bytes[4] == 1u);
    if (size == 8) {
        if (bytes[5] != 0u) {
            return std::nullopt;
        }
        return msg;
    }
    if (bytes[5] != 1u) {
        return std::nullopt;
    }
    const std::uint64_t frameId = getU64(bytes + 8);
    if (frameId == 0) {
        return std::nullopt;
    }
    msg.releasedFrameId = frameId;
    return msg;
}

std::vector<std::uint8_t> encodeClose(const Close& msg)
{
    return {static_cast<std::uint8_t>(msg.reason), 0u, 0u, 0u};
}

std::optional<Close> decodeClose(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 4 || !validCloseReason(bytes[0]) || bytes[1] != 0u || bytes[2] != 0u || bytes[3] != 0u) {
        return std::nullopt;
    }
    return Close{static_cast<CloseReason>(bytes[0])};
}

std::vector<std::uint8_t> encodeError(const ErrorMessage& msg)
{
    std::size_t len = std::min(msg.message.size(), kMaxErrorMessageBytes);
    if (len < msg.message.size()) {
        while (len > 0 && (static_cast<std::uint8_t>(msg.message[len]) & 0xC0u) == 0x80u) {
            --len;
        }
    }
    std::vector<std::uint8_t> out;
    out.reserve(8 + len);
    putU32(out, msg.refSeq);
    putU16(out, static_cast<std::uint16_t>(msg.code));
    putU16(out, static_cast<std::uint16_t>(len));
    out.insert(out.end(), msg.message.begin(), msg.message.begin() + static_cast<std::ptrdiff_t>(len));
    return out;
}

std::optional<ErrorMessage> decodeError(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size < 8) {
        return std::nullopt;
    }
    const std::uint16_t code = getU16(bytes + 4);
    const std::uint16_t msgLen = getU16(bytes + 6);
    if (!validErrorCode(code) || msgLen > kMaxErrorMessageBytes || size != 8u + msgLen) {
        return std::nullopt;
    }
    ErrorMessage out;
    out.refSeq = getU32(bytes);
    out.code = static_cast<ErrorCode>(code);
    out.message.assign(reinterpret_cast<const char*>(bytes + 8), msgLen);
    return out;
}

std::vector<std::uint8_t> encodePoolCreate(const PoolCreate& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(12);
    putU32(out, msg.poolId);
    putU64(out, msg.sizeBytes);
    return out;
}

std::optional<PoolCreate> decodePoolCreate(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 12) {
        return std::nullopt;
    }
    PoolCreate msg;
    msg.poolId = getU32(bytes);
    msg.sizeBytes = getU64(bytes + 4);
    if (msg.poolId == 0 || msg.sizeBytes == 0) {
        return std::nullopt;
    }
    return msg;
}

std::vector<std::uint8_t> encodePoolDestroy(const PoolDestroy& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(4);
    putU32(out, msg.poolId);
    return out;
}

std::optional<PoolDestroy> decodePoolDestroy(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 4) {
        return std::nullopt;
    }
    const std::uint32_t poolId = getU32(bytes);
    if (poolId == 0) {
        return std::nullopt;
    }
    return PoolDestroy{poolId};
}

std::vector<std::uint8_t> encodeVideoFrame(const VideoFrame& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(36);
    putU32(out, msg.poolId);
    putU64(out, msg.offset);
    putU32(out, msg.stride);
    putU32(out, msg.size);
    putU64(out, msg.frameId);
    putU64(out, msg.ptsNs);
    return out;
}

std::optional<VideoFrame> decodeVideoFrame(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 36) {
        return std::nullopt;
    }
    VideoFrame msg;
    msg.poolId = getU32(bytes);
    msg.offset = getU64(bytes + 4);
    msg.stride = getU32(bytes + 12);
    msg.size = getU32(bytes + 16);
    msg.frameId = getU64(bytes + 20);
    msg.ptsNs = getU64(bytes + 28);
    if (msg.poolId == 0 || msg.stride == 0 || msg.size == 0 || msg.frameId == 0) {
        return std::nullopt;
    }
    return msg;
}

std::vector<std::uint8_t> encodeControl(const ControlMessage& msg)
{
    std::vector<std::uint8_t> out;
    out.reserve(8);
    out.push_back(static_cast<std::uint8_t>(msg.kind));
    out.push_back(0u);
    out.push_back(0u);
    out.push_back(0u);
    putU32(out, msg.value);
    return out;
}

std::optional<ControlMessage> decodeControl(const std::uint8_t* bytes, std::size_t size)
{
    if (!bytes || size != 8 || bytes[0] != static_cast<std::uint8_t>(ControlKind::Visibility) || bytes[1] != 0u
        || bytes[2] != 0u || bytes[3] != 0u) {
        return std::nullopt;
    }
    const std::uint32_t value = getU32(bytes + 4);
    if (value > static_cast<std::uint32_t>(VisibilityState::Visible)) {
        return std::nullopt;
    }
    ControlMessage msg;
    msg.kind = ControlKind::Visibility;
    msg.value = value;
    return msg;
}

std::vector<std::uint8_t> encodeFrame(MessageType type, std::uint8_t flags, std::uint32_t streamId, std::uint32_t seq,
                                      const std::uint8_t* payload, std::size_t payloadLen)
{
    if (payloadLen > std::numeric_limits<std::uint32_t>::max() || (payloadLen > 0 && !payload)) {
        return {};
    }
    Header h;
    h.type = type;
    h.flags = flags;
    h.streamId = streamId;
    h.payloadLen = static_cast<std::uint32_t>(payloadLen);
    h.seq = seq;
    const auto hdrBytes = encodeHeader(h);
    std::vector<std::uint8_t> out;
    out.reserve(kHeaderBytes + payloadLen);
    out.insert(out.end(), hdrBytes.begin(), hdrBytes.end());
    if (payloadLen > 0) {
        out.insert(out.end(), payload, payload + payloadLen);
    }
    return out;
}

std::vector<std::uint8_t> encodeFrame(MessageType type, std::uint8_t flags, std::uint32_t streamId, std::uint32_t seq,
                                      const std::vector<std::uint8_t>& payload)
{
    return encodeFrame(type, flags, streamId, seq, payload.data(), payload.size());
}

FrameReader::FrameReader(bool expectPreface, std::size_t maxPayloadBytes)
    : m_maxPayload(maxPayloadBytes)
    , m_needPreface(expectPreface)
{
}

void FrameReader::feed(const std::uint8_t* data, std::size_t size)
{
    if (!data || size == 0 || m_failed) {
        return;
    }
    if (m_offset > 0 && m_offset == m_buf.size()) {
        m_buf.clear();
        m_offset = 0;
    } else if (m_offset > 65536u && m_offset * 2 >= m_buf.size()) {
        m_buf.erase(m_buf.begin(), m_buf.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    m_buf.insert(m_buf.end(), data, data + size);
}

FrameReader::Status FrameReader::next(Frame& out)
{
    if (m_failed) {
        return Status::ProtocolError;
    }
    if (m_needPreface) {
        if (m_buf.size() - m_offset < kPreface.size()) {
            return Status::NeedMore;
        }
        if (std::memcmp(m_buf.data() + m_offset, kPreface.data(), kPreface.size()) != 0) {
            m_failed = true;
            return Status::ProtocolError;
        }
        m_offset += kPreface.size();
        m_needPreface = false;
    }
    if (!m_header.has_value()) {
        if (m_buf.size() - m_offset < kHeaderBytes) {
            return Status::NeedMore;
        }
        auto parsed = decodeHeader(m_buf.data() + m_offset, kHeaderBytes, m_maxPayload);
        if (!parsed.has_value()) {
            m_failed = true;
            return Status::ProtocolError;
        }
        m_offset += kHeaderBytes;
        m_header = *parsed;
    }
    const std::size_t need = m_header->payloadLen;
    if (m_buf.size() - m_offset < need) {
        return Status::NeedMore;
    }
    out.header = *m_header;
    out.payload.assign(m_buf.begin() + static_cast<std::ptrdiff_t>(m_offset),
                       m_buf.begin() + static_cast<std::ptrdiff_t>(m_offset + need));
    m_offset += need;
    m_header.reset();
    if (m_offset == m_buf.size()) {
        m_buf.clear();
        m_offset = 0;
    }
    return Status::FrameReady;
}

void FrameReader::reset(bool expectPreface)
{
    m_buf.clear();
    m_offset = 0;
    m_needPreface = expectPreface;
    m_failed = false;
    m_header.reset();
}

bool validTokenHex(std::string_view hex) noexcept
{
    if (hex.size() != kTokenHexChars) {
        return false;
    }
    for (char c : hex) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::string tokenToHex(const Token& token)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(kTokenHexChars);
    for (std::uint8_t b : token) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

std::optional<Token> tokenFromHex(std::string_view hex)
{
    if (!validTokenHex(hex)) {
        return std::nullopt;
    }
    auto nibble = [](char c) -> std::uint8_t {
        if (c >= '0' && c <= '9') {
            return static_cast<std::uint8_t>(c - '0');
        }
        if (c >= 'a' && c <= 'f') {
            return static_cast<std::uint8_t>(10 + (c - 'a'));
        }
        return static_cast<std::uint8_t>(10 + (c - 'A'));
    };
    Token out{};
    for (std::size_t i = 0; i < kTokenBytes; ++i) {
        out[i] = static_cast<std::uint8_t>((nibble(hex[i * 2]) << 4) | nibble(hex[i * 2 + 1]));
    }
    return out;
}

bool checkedBufferBounds(std::uint64_t fileSize, std::uint64_t offset, std::uint64_t stride, std::uint64_t height,
                         std::uint64_t* outEnd) noexcept
{
    if (stride == 0 || height == 0) {
        return false;
    }
    if (stride > std::numeric_limits<std::uint64_t>::max() / height) {
        return false;
    }
    const std::uint64_t span = stride * height;
    if (offset > std::numeric_limits<std::uint64_t>::max() - span) {
        return false;
    }
    const std::uint64_t end = offset + span;
    if (end > fileSize) {
        return false;
    }
    if (outEnd) {
        *outEnd = end;
    }
    return true;
}

int createImmutableSealedMemfd(std::string_view name, const void* data, std::size_t size)
{
    if (size == 0 || !data || size > static_cast<std::size_t>(std::numeric_limits<off_t>::max())) {
        return -1;
    }
    std::string cName(name.empty() ? "lumen-img" : name);
    const int fd = ::memfd_create(cName.c_str(), MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) {
        return -1;
    }
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    std::size_t written = 0;
    while (written < size) {
        const ssize_t n = ::write(fd, ptr + written, size - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return -1;
        }
        if (n == 0) {
            ::close(fd);
            return -1;
        }
        written += static_cast<std::size_t>(n);
    }
    if (::lseek(fd, 0, SEEK_SET) != 0) {
        ::close(fd);
        return -1;
    }
    const int seals = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL;
    if (::fcntl(fd, F_ADD_SEALS, seals) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool verifyImmutableSealedMemfd(int fd, std::uint64_t* outSize)
{
    if (fd < 0) {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return false;
    }
    const int seals = ::fcntl(fd, F_GET_SEALS);
    const int required = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL;
    if (seals < 0 || (seals & required) != required) {
        return false;
    }
    if (outSize) {
        *outSize = static_cast<std::uint64_t>(st.st_size);
    }
    return true;
}

int createReusablePoolMemfd(std::string_view name, std::size_t size)
{
    if (size == 0 || size > static_cast<std::size_t>(std::numeric_limits<off_t>::max())) {
        return -1;
    }
    std::string cName(name.empty() ? "lumen-pool" : name);
    const int fd = ::memfd_create(cName.c_str(), MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) {
        return -1;
    }
    while (::ftruncate(fd, static_cast<off_t>(size)) != 0) {
        if (errno == EINTR) {
            continue;
        }
        ::close(fd);
        return -1;
    }
    const int seals = F_SEAL_SHRINK | F_SEAL_SEAL;
    if (::fcntl(fd, F_ADD_SEALS, seals) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool verifyReusablePoolMemfd(int fd, std::uint64_t* outSize)
{
    if (fd < 0) {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return false;
    }
    const int seals = ::fcntl(fd, F_GET_SEALS);
    const int required = F_SEAL_SHRINK | F_SEAL_SEAL;
    if (seals < 0 || (seals & required) != required) {
        return false;
    }
    if (outSize) {
        *outSize = static_cast<std::uint64_t>(st.st_size);
    }
    return true;
}

std::string formatDiscoveryQuery()
{
    return "\x1b]24569;q=media\x1b\\";
}

std::optional<DiscoveryAnswer> parseDiscoveryReply(std::string_view payload)
{
    payload = stripOscPrefix(payload);
    if (payload.empty() || payload.size() > kMaxOscPayloadBytes) {
        return std::nullopt;
    }
    DiscoveryAnswer ans;
    if (payload.starts_with("merror=")) {
        const std::string_view reason = payload.substr(7);
        if (reason == "off") {
            ans.error = DiscoveryError::Off;
            return ans;
        }
        if (reason == "forward") {
            ans.error = DiscoveryError::Forward;
            return ans;
        }
        if (reason == "length") {
            ans.error = DiscoveryError::Length;
            return ans;
        }
        return std::nullopt;
    }
    bool sawMedia = false;
    bool sawTok = false;
    std::size_t pos = 0;
    while (pos <= payload.size()) {
        const std::size_t comma = payload.find(',', pos);
        const std::string_view part =
            (comma == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, comma - pos);
        if (part.starts_with("media=")) {
            if (sawMedia) {
                return std::nullopt;
            }
            const std::string_view path = part.substr(6);
            if (!validAbsolutePath(path)) {
                return std::nullopt;
            }
            ans.path = std::string(path);
            sawMedia = true;
        } else if (part.starts_with("tok=")) {
            if (sawTok) {
                return std::nullopt;
            }
            const std::string_view tok = part.substr(4);
            if (!validTokenHex(tok)) {
                return std::nullopt;
            }
            ans.token = std::string(tok);
            sawTok = true;
        } else {
            return std::nullopt;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }
    if (!sawMedia || !sawTok) {
        return std::nullopt;
    }
    return ans;
}

std::string formatPlace(const PlaceCommand& cmd, bool bel)
{
    std::string out = "\x1b]24569;a=place,m=" + std::to_string(cmd.imageId) + ",c=" + std::to_string(cmd.cols)
        + ",r=" + std::to_string(cmd.rows);
    if (cmd.placementId != 0) {
        out += ",p=" + std::to_string(cmd.placementId);
    }
    if (cmd.zIndex != 0) {
        out += ",z=" + std::to_string(cmd.zIndex);
    }
    if (!cmd.moveCursor) {
        out += ",cur=0";
    }
    out += bel ? "\x07" : "\x1b\\";
    return out;
}

std::string formatRemove(const RemoveCommand& cmd, bool bel)
{
    std::string out = "\x1b]24569;a=remove,m=" + std::to_string(cmd.imageId);
    if (cmd.placementId != 0) {
        out += ",p=" + std::to_string(cmd.placementId);
    }
    out += bel ? "\x07" : "\x1b\\";
    return out;
}

std::optional<OscCommand> parseOscCommand(std::string_view payload)
{
    payload = stripOscPrefix(payload);
    if (payload.empty() || payload.size() > kMaxOscPayloadBytes) {
        return std::nullopt;
    }
    std::string_view action;
    PlaceCommand place;
    place.moveCursor = true;
    RemoveCommand remove;
    bool hasImage = false;
    bool hasCols = false;
    bool hasRows = false;
    bool hasPlaceOnlyKey = false;
    std::set<std::string_view> seenKeys;

    std::size_t pos = 0;
    while (pos <= payload.size()) {
        const std::size_t comma = payload.find(',', pos);
        const std::string_view part =
            (comma == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, comma - pos);
        const std::size_t eq = part.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 >= part.size()) {
            return std::nullopt;
        }
        const std::string_view key = part.substr(0, eq);
        const std::string_view val = part.substr(eq + 1);
        if (!seenKeys.insert(key).second) {
            return std::nullopt;
        }
        if (key == "a") {
            action = val;
        } else if (key == "m") {
            std::uint32_t id = 0;
            if (!parseIntStrict(val, id) || id == 0) {
                return std::nullopt;
            }
            place.imageId = id;
            remove.imageId = id;
            hasImage = true;
        } else if (key == "c") {
            if (!parseIntStrict(val, place.cols) || place.cols <= 0 || place.cols > kMaxOscGridCells) {
                return std::nullopt;
            }
            hasCols = true;
            hasPlaceOnlyKey = true;
        } else if (key == "r") {
            if (!parseIntStrict(val, place.rows) || place.rows <= 0 || place.rows > kMaxOscGridCells) {
                return std::nullopt;
            }
            hasRows = true;
            hasPlaceOnlyKey = true;
        } else if (key == "p") {
            std::uint32_t pid = 0;
            if (!parseIntStrict(val, pid)) {
                return std::nullopt;
            }
            place.placementId = pid;
            remove.placementId = pid;
        } else if (key == "z") {
            if (!parseIntStrict(val, place.zIndex)) {
                return std::nullopt;
            }
            hasPlaceOnlyKey = true;
        } else if (key == "cur") {
            if (val == "0") {
                place.moveCursor = false;
            } else if (val == "1") {
                place.moveCursor = true;
            } else {
                return std::nullopt;
            }
            hasPlaceOnlyKey = true;
        } else {
            return std::nullopt;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }

    if (action == "place" && hasImage && hasCols && hasRows) {
        return place;
    }
    if (action == "remove" && hasImage && !hasPlaceOnlyKey) {
        return remove;
    }
    return std::nullopt;
}

} // namespace LumenCore::Protocol
