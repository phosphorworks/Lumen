// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "lumencore_export.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace LumenCore::Protocol {

inline constexpr std::uint32_t kProtocolVersion = 1;
inline constexpr std::string_view kPreface{"AGMEDIA\x01", 8};
inline constexpr std::size_t kHeaderBytes = 16;
inline constexpr std::size_t kTokenBytes = 16;
inline constexpr std::size_t kTokenHexChars = kTokenBytes * 2;
inline constexpr std::size_t kMaxErrorMessageBytes = 512;
inline constexpr std::size_t kDefaultMaxInlineBytes = 4u * 1024u * 1024u;
inline constexpr std::uint32_t kDefaultMaxDimPx = 16384u;
inline constexpr int kMediaOscNumber = 24569;

using Token = std::array<std::uint8_t, kTokenBytes>;

enum class MessageType : std::uint8_t {
    Hello = 0x01,
    Capabilities = 0x02,
    Open = 0x03,
    OpenOk = 0x04,
    Data = 0x05,
    Ack = 0x06,
    Close = 0x07,
    Error = 0x08,
    PoolCreate = 0x09,
    PoolDestroy = 0x0A,
    Frame = 0x0B,
    Control = 0x0C,
};

namespace FrameFlag {
inline constexpr std::uint8_t kNone = 0x00;
inline constexpr std::uint8_t kHasFds = 0x01;
inline constexpr std::uint8_t kValidMask = kHasFds;
} // namespace FrameFlag

namespace TransportFlag {
inline constexpr std::uint32_t kInline = 0x01;
inline constexpr std::uint32_t kMemfd = 0x02;
inline constexpr std::uint32_t kPool = 0x04;
inline constexpr std::uint32_t kValidMask = kInline | kMemfd | kPool;
} // namespace TransportFlag

namespace CodecBit {
inline constexpr std::uint32_t kRgba8 = 0x01;
inline constexpr std::uint32_t kPng = 0x02;
inline constexpr std::uint32_t kJpeg = 0x04;
inline constexpr std::uint32_t kWebp = 0x08;
inline constexpr std::uint32_t kAllV1 = kRgba8 | kPng | kJpeg | kWebp;
} // namespace CodecBit

enum class MediaKind : std::uint8_t {
    Image = 1,
    Video = 2,
};

enum class ControlKind : std::uint8_t {
    Visibility = 1,
};

enum class VisibilityState : std::uint32_t {
    Hidden = 0,
    Visible = 1,
};

enum class Codec : std::uint8_t {
    Rgba8 = 1,
    Png = 2,
    Jpeg = 3,
    Webp = 4,
};

namespace OpenFlag {
inline constexpr std::uint16_t kNone = 0x00;
inline constexpr std::uint16_t kPersistOnClose = 0x01;
inline constexpr std::uint16_t kValidMask = kPersistOnClose;
} // namespace OpenFlag

enum class CloseReason : std::uint8_t {
    Normal = 0,
    PaneClosed = 1,
    ScreenCleared = 2,
    QuotaEvicted = 3,
    Error = 4,
};

enum class ErrorCode : std::uint16_t {
    Einval = 1,
    Eperm = 2,
    Enoent = 3,
    Enospc = 4,
    Efbig = 5,
    Ebusy = 6,
    Eunsup = 7,
    Eproto = 8,
    Edecode = 9,
};

struct Header
{
    MessageType type = MessageType::Hello;
    std::uint8_t flags = 0;
    std::uint16_t reserved = 0;
    std::uint32_t streamId = 0;
    std::uint32_t payloadLen = 0;
    std::uint32_t seq = 0;
    bool operator==(const Header&) const = default;
};

struct Hello
{
    std::uint32_t protocolVersion = kProtocolVersion;
    Token paneToken{};
    bool operator==(const Hello&) const = default;
};

struct Capabilities
{
    std::uint32_t protocolVersion = kProtocolVersion;
    std::uint32_t transportFlags = TransportFlag::kInline;
    std::uint32_t maxInlineBytes = static_cast<std::uint32_t>(kDefaultMaxInlineBytes);
    std::uint32_t maxDimPx = kDefaultMaxDimPx;
    std::uint32_t supportedCodecs = CodecBit::kAllV1;
    std::uint16_t cellWidthPx = 0;
    std::uint16_t cellHeightPx = 0;
    bool operator==(const Capabilities&) const = default;
};

struct Open
{
    MediaKind kind = MediaKind::Image;
    Codec codec = Codec::Png;
    std::uint16_t flags = OpenFlag::kNone;
    std::uint32_t widthPx = 0;
    std::uint32_t heightPx = 0;
    bool operator==(const Open&) const = default;
};

struct OpenOk
{
    std::uint32_t streamId = 0;
    std::uint32_t imageId = 0;
    std::uint32_t byteCredit = 0;
    bool operator==(const OpenOk&) const = default;
};

struct MemfdSlice
{
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    bool operator==(const MemfdSlice&) const = default;
};

struct Ack
{
    std::uint32_t byteCreditDelta = 0;
    bool committed = false;
    std::optional<std::uint64_t> releasedFrameId;
    bool operator==(const Ack&) const = default;
};

struct PoolCreate
{
    std::uint32_t poolId = 0;
    std::uint64_t sizeBytes = 0;
    bool operator==(const PoolCreate&) const = default;
};

struct PoolDestroy
{
    std::uint32_t poolId = 0;
    bool operator==(const PoolDestroy&) const = default;
};

struct VideoFrame
{
    std::uint32_t poolId = 0;
    std::uint64_t offset = 0;
    std::uint32_t stride = 0;
    std::uint32_t size = 0;
    std::uint64_t frameId = 0;
    std::uint64_t ptsNs = 0;
    bool operator==(const VideoFrame&) const = default;
};

struct ControlMessage
{
    ControlKind kind = ControlKind::Visibility;
    std::uint32_t value = 0;
    bool operator==(const ControlMessage&) const = default;
};

struct Close
{
    CloseReason reason = CloseReason::Normal;
    bool operator==(const Close&) const = default;
};

struct ErrorMessage
{
    std::uint32_t refSeq = 0;
    ErrorCode code = ErrorCode::Einval;
    std::string message;
    bool operator==(const ErrorMessage&) const = default;
};

struct Frame
{
    Header header;
    std::vector<std::uint8_t> payload;
    bool operator==(const Frame&) const = default;
};

LUMENCORE_EXPORT std::array<std::uint8_t, kHeaderBytes> encodeHeader(const Header& header);
LUMENCORE_EXPORT std::optional<Header> decodeHeader(const std::uint8_t* bytes, std::size_t size,
                                                    std::size_t maxPayloadBytes = kDefaultMaxInlineBytes);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeHello(const Hello& msg);
LUMENCORE_EXPORT std::optional<Hello> decodeHello(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeCapabilities(const Capabilities& msg);
LUMENCORE_EXPORT std::optional<Capabilities> decodeCapabilities(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeOpen(const Open& msg);
LUMENCORE_EXPORT std::optional<Open> decodeOpen(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeOpenOk(const OpenOk& msg);
LUMENCORE_EXPORT std::optional<OpenOk> decodeOpenOk(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeMemfdSlice(const MemfdSlice& msg);
LUMENCORE_EXPORT std::optional<MemfdSlice> decodeMemfdSlice(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeAck(const Ack& msg);
LUMENCORE_EXPORT std::optional<Ack> decodeAck(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeClose(const Close& msg);
LUMENCORE_EXPORT std::optional<Close> decodeClose(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeError(const ErrorMessage& msg);
LUMENCORE_EXPORT std::optional<ErrorMessage> decodeError(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodePoolCreate(const PoolCreate& msg);
LUMENCORE_EXPORT std::optional<PoolCreate> decodePoolCreate(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodePoolDestroy(const PoolDestroy& msg);
LUMENCORE_EXPORT std::optional<PoolDestroy> decodePoolDestroy(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeVideoFrame(const VideoFrame& msg);
LUMENCORE_EXPORT std::optional<VideoFrame> decodeVideoFrame(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeControl(const ControlMessage& msg);
LUMENCORE_EXPORT std::optional<ControlMessage> decodeControl(const std::uint8_t* bytes, std::size_t size);

LUMENCORE_EXPORT std::vector<std::uint8_t> encodeFrame(MessageType type, std::uint8_t flags, std::uint32_t streamId,
                                                       std::uint32_t seq, const std::uint8_t* payload,
                                                       std::size_t payloadLen);
LUMENCORE_EXPORT std::vector<std::uint8_t> encodeFrame(MessageType type, std::uint8_t flags, std::uint32_t streamId,
                                                       std::uint32_t seq, const std::vector<std::uint8_t>& payload);

/// Incremental stream frame reader for the sideband media wire protocol.
class LUMENCORE_EXPORT FrameReader
{
public:
    explicit FrameReader(bool expectPreface = true, std::size_t maxPayloadBytes = kDefaultMaxInlineBytes);

    enum class Status {
        NeedMore,
        FrameReady,
        ProtocolError,
    };

    void feed(const std::uint8_t* data, std::size_t size);
    [[nodiscard]] Status next(Frame& out);
    [[nodiscard]] bool prefaceVerified() const noexcept
    {
        return !m_needPreface;
    }
    void reset(bool expectPreface = true);

private:
    std::vector<std::uint8_t> m_buf;
    std::size_t m_offset = 0;
    std::size_t m_maxPayload = kDefaultMaxInlineBytes;
    bool m_needPreface = true;
    bool m_failed = false;
    std::optional<Header> m_header;
};

LUMENCORE_EXPORT bool validTokenHex(std::string_view hex) noexcept;
LUMENCORE_EXPORT std::string tokenToHex(const Token& token);
LUMENCORE_EXPORT std::optional<Token> tokenFromHex(std::string_view hex);

LUMENCORE_EXPORT bool checkedBufferBounds(std::uint64_t fileSize, std::uint64_t offset, std::uint64_t stride,
                                          std::uint64_t height, std::uint64_t* outEnd = nullptr) noexcept;

/// Creates an immutable memfd sealed with F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL.
LUMENCORE_EXPORT int createImmutableSealedMemfd(std::string_view name, const void* data, std::size_t size);
LUMENCORE_EXPORT bool verifyImmutableSealedMemfd(int fd, std::uint64_t* outSize = nullptr);

/// Creates a reusable memfd sealed with F_SEAL_SHRINK | F_SEAL_SEAL for v2 ring pools.
LUMENCORE_EXPORT int createReusablePoolMemfd(std::string_view name, std::size_t size);
LUMENCORE_EXPORT bool verifyReusablePoolMemfd(int fd, std::uint64_t* outSize = nullptr);

enum class DiscoveryError {
    Off,
    Forward,
    Length,
};

struct DiscoveryAnswer
{
    std::string path;
    std::string token;
    DiscoveryError error = DiscoveryError::Off;
    bool operator==(const DiscoveryAnswer&) const = default;
};

struct PlaceCommand
{
    std::uint32_t imageId = 0;
    int cols = 0;
    int rows = 0;
    std::uint32_t placementId = 0;
    std::int32_t zIndex = 0;
    bool moveCursor = false;
    bool operator==(const PlaceCommand&) const = default;
};

struct RemoveCommand
{
    std::uint32_t imageId = 0;
    std::uint32_t placementId = 0;
    bool operator==(const RemoveCommand&) const = default;
};

using OscCommand = std::variant<PlaceCommand, RemoveCommand>;

LUMENCORE_EXPORT std::string formatDiscoveryQuery();
LUMENCORE_EXPORT std::optional<DiscoveryAnswer> parseDiscoveryReply(std::string_view payload);
LUMENCORE_EXPORT std::string formatPlace(const PlaceCommand& cmd, bool bel = false);
LUMENCORE_EXPORT std::string formatRemove(const RemoveCommand& cmd, bool bel = false);
LUMENCORE_EXPORT std::optional<OscCommand> parseOscCommand(std::string_view payload);

} // namespace LumenCore::Protocol
