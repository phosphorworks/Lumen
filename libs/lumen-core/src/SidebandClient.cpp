// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/SidebandClient.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>

#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace LumenCore {

namespace {

constexpr std::uint32_t kMinRingSlots = 2;
constexpr std::uint32_t kMaxRingSlots = 8;

bool isWouldBlock(int err) noexcept
{
#if defined(EWOULDBLOCK) && (EWOULDBLOCK != EAGAIN)
    return err == EAGAIN || err == EWOULDBLOCK;
#else
    return err == EAGAIN;
#endif
}

std::string errnoString(const char* prefix, int err)
{
    return std::string(prefix) + ": " + std::strerror(err);
}

bool isCompressedImageCodec(Protocol::Codec codec) noexcept
{
    return codec == Protocol::Codec::Png || codec == Protocol::Codec::Jpeg || codec == Protocol::Codec::Webp;
}

} // namespace

VideoRingPool::~VideoRingPool()
{
    destroy();
}

bool VideoRingPool::create(std::uint32_t poolId, std::uint32_t widthPx, std::uint32_t heightPx, std::uint32_t slotCount,
                           std::string& error)
{
    destroy();
    if (poolId == 0 || widthPx == 0 || heightPx == 0 || widthPx > Protocol::kDefaultMaxDimPx
        || heightPx > Protocol::kDefaultMaxDimPx) {
        error = "invalid ring pool dimensions or id";
        return false;
    }
    if (slotCount < kMinRingSlots || slotCount > kMaxRingSlots) {
        error = "ring pool slot count must be between 2 and 8";
        return false;
    }
    const std::uint64_t stride64 = static_cast<std::uint64_t>(widthPx) * 4u;
    const std::uint64_t frame64 = stride64 * static_cast<std::uint64_t>(heightPx);
    if (stride64 > std::numeric_limits<std::uint32_t>::max() || frame64 > std::numeric_limits<std::uint32_t>::max()) {
        error = "frame byte size overflows 32-bit range";
        return false;
    }
    const std::uint64_t pageSize = static_cast<std::uint64_t>(std::max<long>(4096L, ::sysconf(_SC_PAGESIZE)));
    const std::uint64_t alignedSlotBytes = ((frame64 + pageSize - 1u) / pageSize) * pageSize;
    if (alignedSlotBytes > std::numeric_limits<std::uint64_t>::max() / slotCount) {
        error = "total ring pool size overflow";
        return false;
    }
    const std::uint64_t totalBytes = alignedSlotBytes * slotCount;
    if (totalBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())
        || totalBytes > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
        error = "total ring pool size exceeds addressable limits";
        return false;
    }
    const int fd = Protocol::createReusablePoolMemfd("lumen-video-pool", static_cast<std::size_t>(totalBytes));
    if (fd < 0) {
        error = errnoString("memfd_create/seal failed", errno);
        return false;
    }
    void* mem = ::mmap(nullptr, static_cast<std::size_t>(totalBytes), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        const int err = errno;
        ::close(fd);
        error = errnoString("mmap ring pool failed", err);
        return false;
    }

    m_fd = fd;
    m_mapping = static_cast<std::uint8_t*>(mem);
    m_poolId = poolId;
    m_widthPx = widthPx;
    m_heightPx = heightPx;
    m_strideBytes = static_cast<std::uint32_t>(stride64);
    m_frameBytes = static_cast<std::uint32_t>(frame64);
    m_totalBytes = totalBytes;
    m_slots.clear();
    m_slots.reserve(slotCount);
    for (std::uint32_t i = 0; i < slotCount; ++i) {
        m_slots.push_back(RingSlotInfo{i, alignedSlotBytes * i, RingSlotState::Free, 0});
    }
    return true;
}

void VideoRingPool::destroy()
{
    if (m_mapping != nullptr) {
        ::munmap(m_mapping, static_cast<std::size_t>(m_totalBytes));
        m_mapping = nullptr;
    }
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_poolId = 0;
    m_widthPx = 0;
    m_heightPx = 0;
    m_strideBytes = 0;
    m_frameBytes = 0;
    m_totalBytes = 0;
    m_slots.clear();
}

int VideoRingPool::acquireWriteSlot()
{
    for (auto& slot : m_slots) {
        if (slot.state == RingSlotState::Free) {
            slot.state = RingSlotState::Writing;
            slot.frameId = 0;
            return static_cast<int>(slot.index);
        }
    }
    return -1;
}

std::uint8_t* VideoRingPool::slotData(int slotIndex) noexcept
{
    if (!m_mapping || slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) {
        return nullptr;
    }
    return m_mapping + m_slots[static_cast<std::size_t>(slotIndex)].offset;
}

std::uint64_t VideoRingPool::slotOffset(int slotIndex) const noexcept
{
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) {
        return 0;
    }
    return m_slots[static_cast<std::size_t>(slotIndex)].offset;
}

void VideoRingPool::markInFlight(int slotIndex, std::uint64_t frameId)
{
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) {
        return;
    }
    auto& slot = m_slots[static_cast<std::size_t>(slotIndex)];
    slot.state = RingSlotState::InFlight;
    slot.frameId = frameId;
}

void VideoRingPool::abortWrite(int slotIndex)
{
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) {
        return;
    }
    auto& slot = m_slots[static_cast<std::size_t>(slotIndex)];
    slot.state = RingSlotState::Free;
    slot.frameId = 0;
}

bool VideoRingPool::releaseByFrameId(std::uint64_t frameId)
{
    for (auto& slot : m_slots) {
        if (slot.state == RingSlotState::InFlight && slot.frameId == frameId) {
            slot.state = RingSlotState::Free;
            slot.frameId = 0;
            return true;
        }
    }
    return false;
}

std::vector<RingSlotInfo> VideoRingPool::slotStates() const
{
    return m_slots;
}

SidebandClient::~SidebandClient()
{
    close();
}

void SidebandClient::close()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_reader.reset(false);
    m_pendingEvents.clear();
    m_caps = Protocol::Capabilities{};
    m_seq = 1;
}

bool SidebandClient::waitFd(short events, Clock::time_point deadline, std::string& error)
{
    while (true) {
        if (m_stop && m_stop()) {
            error = "interrupted";
            return false;
        }
        const auto now = Clock::now();
        if (now >= deadline) {
            error = "sideband socket timed out";
            return false;
        }
        const auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int pollMs = static_cast<int>(std::clamp<std::int64_t>(remainMs, 1, 100));
        struct pollfd pfd{};
        pfd.fd = m_fd;
        pfd.events = events;
        const int rc = ::poll(&pfd, 1, pollMs);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = errnoString("poll failed", errno);
            return false;
        }
        if (rc == 0) {
            continue;
        }
        if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) {
            error = "sideband socket error";
            return false;
        }
        return true;
    }
}

bool SidebandClient::writeAll(const void* data, std::size_t size, Clock::time_point deadline, std::string& error)
{
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    std::size_t off = 0;
    while (off < size) {
        if (!waitFd(POLLOUT, deadline, error)) {
            close();
            return false;
        }
        const ssize_t n = ::send(m_fd, ptr + off, size - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || isWouldBlock(errno)) {
                continue;
            }
            error = errnoString("send failed", errno);
            close();
            return false;
        }
        if (n == 0) {
            error = "sideband peer closed during send";
            close();
            return false;
        }
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool SidebandClient::sendFrameWithFd(const std::vector<std::uint8_t>& frameBytes, int fd, Clock::time_point deadline,
                                     std::string& error)
{
    if (frameBytes.empty() || fd < 0) {
        error = "invalid frame or file descriptor";
        return false;
    }
    if (!waitFd(POLLOUT, deadline, error)) {
        close();
        return false;
    }
    struct iovec iov{};
    iov.iov_base = const_cast<std::uint8_t*>(frameBytes.data());
    iov.iov_len = frameBytes.size();

    alignas(struct cmsghdr) char cmsgBuf[CMSG_SPACE(sizeof(int))] = {};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsgBuf;
    msg.msg_controllen = sizeof(cmsgBuf);

    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(cmsg), &fd, sizeof(int));

    ssize_t n = -1;
    while (true) {
        n = ::sendmsg(m_fd, &msg, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && isWouldBlock(errno)) {
            if (!waitFd(POLLOUT, deadline, error)) {
                close();
                return false;
            }
            continue;
        }
        break;
    }
    if (n <= 0) {
        error = (n < 0) ? errnoString("sendmsg SCM_RIGHTS failed", errno) : "sideband peer closed during sendmsg";
        close();
        return false;
    }
    if (static_cast<std::size_t>(n) < frameBytes.size()) {
        return writeAll(frameBytes.data() + n, frameBytes.size() - static_cast<std::size_t>(n), deadline, error);
    }
    return true;
}

bool SidebandClient::readFrame(Protocol::Frame& out, Clock::time_point deadline, std::string& error)
{
    while (true) {
        const auto status = m_reader.next(out);
        if (status == Protocol::FrameReader::Status::FrameReady) {
            return true;
        }
        if (status == Protocol::FrameReader::Status::ProtocolError) {
            error = "sideband protocol error";
            close();
            return false;
        }
        if (!waitFd(POLLIN, deadline, error)) {
            close();
            return false;
        }
        std::array<std::uint8_t, 8192> buf{};
        const ssize_t n = ::recv(m_fd, buf.data(), buf.size(), 0);
        if (n < 0) {
            if (errno == EINTR || isWouldBlock(errno)) {
                continue;
            }
            error = errnoString("recv failed", errno);
            close();
            return false;
        }
        if (n == 0) {
            error = "sideband peer closed connection";
            close();
            return false;
        }
        m_reader.feed(buf.data(), static_cast<std::size_t>(n));
    }
}

bool SidebandClient::decodeEvent(const Protocol::Frame& frame, StreamEvent& out, std::string& error)
{
    out = StreamEvent{};
    out.streamId = frame.header.streamId;
    if (frame.header.type == Protocol::MessageType::Ack) {
        const auto ack = Protocol::decodeAck(frame.payload.data(), frame.payload.size());
        if (!ack.has_value()) {
            error = "invalid MEDIA_ACK payload";
            return false;
        }
        if (ack->releasedFrameId.has_value()) {
            out.kind = StreamEvent::Kind::FrameReleased;
            out.releasedFrameId = *ack->releasedFrameId;
        }
        return true;
    }
    if (frame.header.type == Protocol::MessageType::Control) {
        const auto ctrl = Protocol::decodeControl(frame.payload.data(), frame.payload.size());
        if (!ctrl.has_value()) {
            error = "invalid MEDIA_CONTROL payload";
            return false;
        }
        out.kind = StreamEvent::Kind::VisibilityChanged;
        out.visible = (ctrl->value != static_cast<std::uint32_t>(Protocol::VisibilityState::Hidden));
        return true;
    }
    if (frame.header.type == Protocol::MessageType::Close) {
        if (!Protocol::decodeClose(frame.payload.data(), frame.payload.size()).has_value()) {
            error = "invalid MEDIA_CLOSE payload";
            return false;
        }
        out.kind = StreamEvent::Kind::StreamClosed;
        return true;
    }
    if (frame.header.type == Protocol::MessageType::Error) {
        const auto err = Protocol::decodeError(frame.payload.data(), frame.payload.size());
        if (!err.has_value()) {
            error = "invalid MEDIA_ERROR payload";
            return false;
        }
        out.kind = StreamEvent::Kind::ServerError;
        out.errorMessage = err->message;
        return true;
    }
    return true;
}

bool SidebandClient::connect(const std::string& socketPath, const Protocol::Token& token, int timeoutMs,
                             std::string& error)
{
    close();
    if (socketPath.empty() || socketPath.size() >= sizeof(sockaddr_un::sun_path)
        || socketPath.find('\0') != std::string::npos) {
        error = "invalid sideband socket path";
        return false;
    }
    m_timeoutMs = std::max(100, timeoutMs);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        error = errnoString("socket failed", errno);
        return false;
    }
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.data(), socketPath.size());

    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        if (errno != EINPROGRESS) {
            const int err = errno;
            ::close(fd);
            error = errnoString("connect failed", err);
            return false;
        }
        m_fd = fd;
        if (!waitFd(POLLOUT, deadline, error)) {
            close();
            return false;
        }
        int soErr = 0;
        socklen_t soLen = sizeof(soErr);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) != 0 || soErr != 0) {
            const int err = (soErr != 0) ? soErr : errno;
            close();
            error = errnoString("connect failed", err);
            return false;
        }
    } else {
        m_fd = fd;
    }

    if (!writeAll(Protocol::kPreface.data(), Protocol::kPreface.size(), deadline, error)) {
        return false;
    }
    const Protocol::Hello hello{Protocol::kProtocolVersion, token};
    const auto helloFrame =
        Protocol::encodeFrame(Protocol::MessageType::Hello, Protocol::FrameFlag::kNone, 0, m_seq++, encodeHello(hello));
    if (!writeAll(helloFrame.data(), helloFrame.size(), deadline, error)) {
        return false;
    }

    Protocol::Frame reply;
    if (!readFrame(reply, deadline, error)) {
        return false;
    }
    if (reply.header.type == Protocol::MessageType::Error) {
        const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
        error = err.has_value() ? err->message : "server rejected HELLO";
        close();
        return false;
    }
    if (reply.header.type != Protocol::MessageType::Capabilities) {
        error = "expected MEDIA_CAPABILITIES";
        close();
        return false;
    }
    const auto caps = Protocol::decodeCapabilities(reply.payload.data(), reply.payload.size());
    if (!caps.has_value() || caps->protocolVersion != Protocol::kProtocolVersion) {
        error = "unsupported or invalid MEDIA_CAPABILITIES";
        close();
        return false;
    }
    m_caps = *caps;
    return true;
}

bool SidebandClient::uploadImage(Protocol::Codec codec, std::uint32_t widthPx, std::uint32_t heightPx,
                                 const std::uint8_t* data, std::size_t size, std::uint32_t& outImageId,
                                 std::string& error)
{
    if (!isOpen() || !data || size == 0) {
        error = "client not connected or empty image";
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const std::uint32_t openSeq = m_seq++;
    Protocol::Open openMsg;
    openMsg.kind = Protocol::MediaKind::Image;
    openMsg.codec = codec;
    openMsg.flags = Protocol::OpenFlag::kNone;
    openMsg.widthPx = widthPx;
    openMsg.heightPx = heightPx;
    const auto openFrame = Protocol::encodeFrame(Protocol::MessageType::Open, Protocol::FrameFlag::kNone, 0, openSeq,
                                                 Protocol::encodeOpen(openMsg));
    if (!writeAll(openFrame.data(), openFrame.size(), deadline, error)) {
        return false;
    }

    Protocol::OpenOk ok;
    while (true) {
        Protocol::Frame reply;
        if (!readFrame(reply, deadline, error)) {
            return false;
        }
        if (reply.header.type == Protocol::MessageType::OpenOk && reply.header.seq == openSeq) {
            auto parsed = Protocol::decodeOpenOk(reply.payload.data(), reply.payload.size());
            if (!parsed.has_value()) {
                error = "invalid MEDIA_OPEN_OK";
                close();
                return false;
            }
            ok = *parsed;
            break;
        }
        if (reply.header.type == Protocol::MessageType::Error) {
            const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
            if (err.has_value() && err->refSeq == openSeq) {
                error = err->message;
                return false;
            }
        }
        StreamEvent ev;
        if (!decodeEvent(reply, ev, error)) {
            close();
            return false;
        }
        if (ev.kind != StreamEvent::Kind::None) {
            m_pendingEvents.push_back(std::move(ev));
        }
    }

    const bool useMemfd = (m_caps.transportFlags & Protocol::TransportFlag::kMemfd) != 0;
    if (useMemfd) {
        const int fd = Protocol::createImmutableSealedMemfd("lumen-thumb", data, size);
        if (fd < 0) {
            error = errnoString("failed to create sealed memfd", errno);
            return false;
        }
        const Protocol::MemfdSlice slice{0, static_cast<std::uint64_t>(size)};
        const auto dataFrame = Protocol::encodeFrame(Protocol::MessageType::Data, Protocol::FrameFlag::kHasFds,
                                                     ok.streamId, m_seq++, Protocol::encodeMemfdSlice(slice));
        const bool sent = sendFrameWithFd(dataFrame, fd, deadline, error);
        ::close(fd);
        if (!sent) {
            return false;
        }
    } else {
        // Inline upload honoring server byte credit and 0-byte EOF framing for compressed codecs.
        std::uint64_t credit = ok.byteCredit;
        const std::size_t maxInline = std::max<std::size_t>(
            1u, m_caps.maxInlineBytes > 0 ? m_caps.maxInlineBytes : Protocol::kDefaultMaxInlineBytes);
        std::size_t offset = 0;
        bool alreadyCommitted = false;

        auto waitForStreamAck = [&]() -> bool {
            while (true) {
                Protocol::Frame ackFrame;
                if (!readFrame(ackFrame, deadline, error)) {
                    return false;
                }
                if (ackFrame.header.streamId == ok.streamId && ackFrame.header.type == Protocol::MessageType::Ack) {
                    const auto ack = Protocol::decodeAck(ackFrame.payload.data(), ackFrame.payload.size());
                    if (!ack.has_value()) {
                        error = "invalid MEDIA_ACK";
                        close();
                        return false;
                    }
                    credit = std::min<std::uint64_t>(std::numeric_limits<std::uint64_t>::max() - ack->byteCreditDelta,
                                                     credit)
                        + ack->byteCreditDelta;
                    if (ack->committed) {
                        alreadyCommitted = true;
                    }
                    return true;
                }
                if (ackFrame.header.streamId == ok.streamId && ackFrame.header.type == Protocol::MessageType::Close) {
                    error = "server closed image stream during upload";
                    return false;
                }
                if (ackFrame.header.type == Protocol::MessageType::Error) {
                    const auto err = Protocol::decodeError(ackFrame.payload.data(), ackFrame.payload.size());
                    if (ackFrame.header.streamId == ok.streamId) {
                        error = err.has_value() ? err->message : "MEDIA_DATA failed";
                        return false;
                    }
                }
                StreamEvent ev;
                if (!decodeEvent(ackFrame, ev, error)) {
                    close();
                    return false;
                }
                if (ev.kind != StreamEvent::Kind::None) {
                    m_pendingEvents.push_back(std::move(ev));
                }
            }
        };

        while (offset < size && !alreadyCommitted) {
            while (credit == 0 && !alreadyCommitted) {
                if (!waitForStreamAck()) {
                    return false;
                }
            }
            if (alreadyCommitted) {
                break;
            }
            const std::size_t budget =
                static_cast<std::size_t>(std::min<std::uint64_t>(credit, static_cast<std::uint64_t>(maxInline)));
            const std::size_t chunk = std::max<std::size_t>(1u, std::min(budget, size - offset));
            const auto dataFrame = Protocol::encodeFrame(Protocol::MessageType::Data, Protocol::FrameFlag::kNone,
                                                         ok.streamId, m_seq++, data + offset, chunk);
            if (!writeAll(dataFrame.data(), dataFrame.size(), deadline, error)) {
                return false;
            }
            offset += chunk;
            credit = (chunk <= credit) ? (credit - chunk) : 0;
        }
        // Compressed inline images require a 0-byte MEDIA_DATA EOF frame to trigger async decode + commit.
        if (isCompressedImageCodec(codec) && !alreadyCommitted) {
            const auto eofFrame = Protocol::encodeFrame(Protocol::MessageType::Data, Protocol::FrameFlag::kNone,
                                                        ok.streamId, m_seq++, nullptr, 0);
            if (!writeAll(eofFrame.data(), eofFrame.size(), deadline, error)) {
                return false;
            }
        }
        if (alreadyCommitted) {
            outImageId = ok.imageId;
            return true;
        }
    }

    // Wait for server commit ACK on ok.streamId without sending premature MEDIA_CLOSE.
    while (true) {
        Protocol::Frame reply;
        if (!readFrame(reply, deadline, error)) {
            return false;
        }
        if (reply.header.streamId == ok.streamId && reply.header.type == Protocol::MessageType::Ack) {
            const auto ack = Protocol::decodeAck(reply.payload.data(), reply.payload.size());
            if (!ack.has_value()) {
                error = "invalid MEDIA_ACK";
                close();
                return false;
            }
            if (ack->committed) {
                outImageId = ok.imageId;
                return true;
            }
            continue;
        }
        if (reply.header.streamId == ok.streamId && reply.header.type == Protocol::MessageType::Close) {
            error = "server closed image stream before commit";
            return false;
        }
        if (reply.header.type == Protocol::MessageType::Error) {
            const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
            if (reply.header.streamId == ok.streamId || reply.header.streamId == 0) {
                error = err.has_value() ? err->message : "image commit failed";
                return false;
            }
        }
        StreamEvent ev;
        if (!decodeEvent(reply, ev, error)) {
            close();
            return false;
        }
        if (ev.kind != StreamEvent::Kind::None) {
            m_pendingEvents.push_back(std::move(ev));
        }
    }
}

bool SidebandClient::openVideoStream(std::uint32_t widthPx, std::uint32_t heightPx, std::uint32_t& outStreamId,
                                     std::uint32_t& outImageId, std::string& error)
{
    if (!isOpen() || widthPx == 0 || heightPx == 0) {
        error = "client not connected or invalid video dimensions";
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const std::uint32_t reqSeq = m_seq++;
    Protocol::Open openMsg;
    openMsg.kind = Protocol::MediaKind::Video;
    openMsg.codec = Protocol::Codec::Rgba8;
    openMsg.flags = Protocol::OpenFlag::kNone;
    openMsg.widthPx = widthPx;
    openMsg.heightPx = heightPx;
    const auto frame = Protocol::encodeFrame(Protocol::MessageType::Open, Protocol::FrameFlag::kNone, 0, reqSeq,
                                             Protocol::encodeOpen(openMsg));
    if (!writeAll(frame.data(), frame.size(), deadline, error)) {
        return false;
    }

    while (true) {
        Protocol::Frame reply;
        if (!readFrame(reply, deadline, error)) {
            return false;
        }
        if (reply.header.type == Protocol::MessageType::OpenOk && reply.header.seq == reqSeq) {
            const auto ok = Protocol::decodeOpenOk(reply.payload.data(), reply.payload.size());
            if (!ok.has_value()) {
                error = "invalid MEDIA_OPEN_OK";
                close();
                return false;
            }
            outStreamId = ok->streamId;
            outImageId = ok->imageId;
            return true;
        }
        if (reply.header.type == Protocol::MessageType::Error) {
            const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
            if (err.has_value() && err->refSeq == reqSeq) {
                error = err->message;
                return false;
            }
        }
        StreamEvent ev;
        if (!decodeEvent(reply, ev, error)) {
            close();
            return false;
        }
        if (ev.kind != StreamEvent::Kind::None) {
            m_pendingEvents.push_back(std::move(ev));
        }
    }
}

bool SidebandClient::createPool(std::uint32_t poolId, int memfd, std::uint64_t sizeBytes, std::string& error)
{
    if (!isOpen() || poolId == 0 || memfd < 0 || sizeBytes == 0) {
        error = "invalid pool parameters";
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const std::uint32_t reqSeq = m_seq++;
    const Protocol::PoolCreate msg{poolId, sizeBytes};
    const auto frame = Protocol::encodeFrame(Protocol::MessageType::PoolCreate, Protocol::FrameFlag::kHasFds, 0, reqSeq,
                                             Protocol::encodePoolCreate(msg));
    if (!sendFrameWithFd(frame, memfd, deadline, error)) {
        return false;
    }
    while (true) {
        Protocol::Frame reply;
        if (!readFrame(reply, deadline, error)) {
            return false;
        }
        if (reply.header.type == Protocol::MessageType::Ack && reply.header.streamId == 0
            && reply.header.seq == reqSeq) {
            const auto ack = Protocol::decodeAck(reply.payload.data(), reply.payload.size());
            if (!ack.has_value()) {
                error = "invalid MEDIA_ACK";
                close();
                return false;
            }
            if (ack->committed) {
                return true;
            }
        }
        if (reply.header.type == Protocol::MessageType::Error) {
            const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
            if (err.has_value() && err->refSeq == reqSeq) {
                error = err->message;
                return false;
            }
        }
        StreamEvent ev;
        if (!decodeEvent(reply, ev, error)) {
            close();
            return false;
        }
        if (ev.kind != StreamEvent::Kind::None) {
            m_pendingEvents.push_back(std::move(ev));
        }
    }
}

bool SidebandClient::destroyPool(std::uint32_t poolId, std::string& error)
{
    if (!isOpen() || poolId == 0) {
        return true;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const std::uint32_t reqSeq = m_seq++;
    const auto frame = Protocol::encodeFrame(Protocol::MessageType::PoolDestroy, Protocol::FrameFlag::kNone, 0, reqSeq,
                                             Protocol::encodePoolDestroy(Protocol::PoolDestroy{poolId}));
    if (!writeAll(frame.data(), frame.size(), deadline, error)) {
        return false;
    }
    // Consume the matching MEDIA_ACK so subsequent createPool calls never read a stale ACK.
    while (true) {
        Protocol::Frame reply;
        if (!readFrame(reply, deadline, error)) {
            return false;
        }
        if (reply.header.type == Protocol::MessageType::Ack && reply.header.streamId == 0
            && reply.header.seq == reqSeq) {
            return true;
        }
        if (reply.header.type == Protocol::MessageType::Error) {
            const auto err = Protocol::decodeError(reply.payload.data(), reply.payload.size());
            if (err.has_value() && err->refSeq == reqSeq) {
                error = err->message;
                return false;
            }
        }
        StreamEvent ev;
        if (!decodeEvent(reply, ev, error)) {
            close();
            return false;
        }
        if (ev.kind != StreamEvent::Kind::None) {
            m_pendingEvents.push_back(std::move(ev));
        }
    }
}

bool SidebandClient::sendVideoFrame(std::uint32_t streamId, const Protocol::VideoFrame& frame, std::string& error)
{
    if (!isOpen() || streamId == 0) {
        error = "invalid video stream";
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const auto bytes = Protocol::encodeFrame(Protocol::MessageType::Frame, Protocol::FrameFlag::kNone, streamId,
                                             m_seq++, Protocol::encodeVideoFrame(frame));
    return writeAll(bytes.data(), bytes.size(), deadline, error);
}

bool SidebandClient::closeStream(std::uint32_t streamId, Protocol::CloseReason reason, std::string& error)
{
    if (!isOpen() || streamId == 0) {
        return true;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_timeoutMs);
    const auto bytes = Protocol::encodeFrame(Protocol::MessageType::Close, Protocol::FrameFlag::kNone, streamId,
                                             m_seq++, Protocol::encodeClose(Protocol::Close{reason}));
    return writeAll(bytes.data(), bytes.size(), deadline, error);
}

bool SidebandClient::pollEvent(int timeoutMs, StreamEvent& out, std::string& error)
{
    out = StreamEvent{};
    if (!m_pendingEvents.empty()) {
        out = std::move(m_pendingEvents.front());
        m_pendingEvents.pop_front();
        return true;
    }
    if (!isOpen()) {
        return true;
    }
    auto drainBuffered = [&]() -> int {
        while (true) {
            Protocol::Frame frame;
            const auto st = m_reader.next(frame);
            if (st == Protocol::FrameReader::Status::NeedMore) {
                return 0;
            }
            if (st == Protocol::FrameReader::Status::ProtocolError) {
                error = "sideband protocol error";
                close();
                return -1;
            }
            if (!decodeEvent(frame, out, error)) {
                close();
                return -1;
            }
            if (out.kind != StreamEvent::Kind::None) {
                return 1;
            }
        }
    };

    const int pre = drainBuffered();
    if (pre < 0) {
        return false;
    }
    if (pre > 0) {
        return true;
    }

    struct pollfd pfd{};
    pfd.fd = m_fd;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, std::max(0, timeoutMs));
    if (rc < 0) {
        if (errno == EINTR) {
            return true;
        }
        error = errnoString("poll failed", errno);
        close();
        return false;
    }
    if (rc == 0) {
        return true;
    }
    std::array<std::uint8_t, 4096> buf{};
    const ssize_t n = ::recv(m_fd, buf.data(), buf.size(), 0);
    if (n < 0) {
        if (errno == EINTR || isWouldBlock(errno)) {
            return true;
        }
        error = errnoString("recv failed", errno);
        close();
        return false;
    }
    if (n == 0) {
        close();
        out.kind = StreamEvent::Kind::StreamClosed;
        out.streamId = 0;
        return true;
    }
    m_reader.feed(buf.data(), static_cast<std::size_t>(n));
    return drainBuffered() >= 0;
}

} // namespace LumenCore
