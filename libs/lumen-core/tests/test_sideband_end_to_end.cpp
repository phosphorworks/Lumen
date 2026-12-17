// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/PlaybackSession.h>
#include <LumenCore/SidebandClient.h>
#include <LumenCore/SidebandProtocol.h>

#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <cstring>
#include <deque>
#include <thread>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace LumenCore;
using namespace LumenCore::Protocol;

namespace {

class MockSidebandServer
{
public:
    MockSidebandServer(std::string path, Token expectedToken, std::uint32_t transportFlags)
        : m_path(std::move(path))
        , m_token(expectedToken)
        , m_transportFlags(transportFlags)
    {
    }

    ~MockSidebandServer()
    {
        stop();
    }

    bool start()
    {
        struct sockaddr_un addr{};
        if (m_path.empty() || m_path.size() >= sizeof(addr.sun_path)) {
            return false;
        }
        m_listenFd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (m_listenFd < 0) {
            return false;
        }
        ::unlink(m_path.c_str());
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, m_path.data(), m_path.size());
        if (::bind(m_listenFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0
            || ::listen(m_listenFd, 4) != 0) {
            ::close(m_listenFd);
            m_listenFd = -1;
            return false;
        }
        m_running.store(true);
        m_thread = std::thread([this]() {
            run();
        });
        return true;
    }

    void stop()
    {
        m_running.store(false);
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_listenFd >= 0) {
            ::close(m_listenFd);
            m_listenFd = -1;
        }
        ::unlink(m_path.c_str());
    }

    std::atomic<int> receivedFds{0};
    std::atomic<int> receivedSealedMemfds{0};
    std::atomic<int> receivedPoolMemfds{0};
    std::atomic<int> receivedFrames{0};
    std::atomic<int> receivedPools{0};
    std::atomic<int> destroyedPools{0};
    std::atomic<int> receivedInlineChunks{0};
    std::atomic<bool> sendVisibilityToggleAfterFirstFrame{false};

private:
    static bool sendAll(int fd, const std::vector<std::uint8_t>& data)
    {
        std::size_t off = 0;
        while (off < data.size()) {
            const ssize_t n = ::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
            if (n <= 0) {
                return false;
            }
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

    void run()
    {
        while (m_running.load()) {
            struct pollfd pfd{};
            pfd.fd = m_listenFd;
            pfd.events = POLLIN;
            if (::poll(&pfd, 1, 50) <= 0) {
                continue;
            }
            const int clientFd = ::accept4(m_listenFd, nullptr, nullptr, SOCK_CLOEXEC);
            if (clientFd < 0) {
                continue;
            }
            handleClient(clientFd);
            ::close(clientFd);
        }
    }

    void handleClient(int fd)
    {
        FrameReader reader(true, kDefaultMaxInlineBytes);
        std::uint32_t nextStreamId = 1;
        std::uint32_t nextImageId = 100;
        std::uint32_t serverSeq = 1;
        std::deque<int> pendingFds;

        auto closePendingFds = [&pendingFds]() {
            while (!pendingFds.empty()) {
                ::close(pendingFds.front());
                pendingFds.pop_front();
            }
        };

        while (m_running.load()) {
            struct pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            if (::poll(&pfd, 1, 50) <= 0) {
                continue;
            }
            std::array<std::uint8_t, 8192> buf{};
            alignas(struct cmsghdr) char cmsgBuf[CMSG_SPACE(sizeof(int) * 4)] = {};
            struct iovec iov{buf.data(), buf.size()};
            struct msghdr msg{};
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            msg.msg_control = cmsgBuf;
            msg.msg_controllen = sizeof(cmsgBuf);
            const ssize_t n = ::recvmsg(fd, &msg, 0);
            if (n <= 0) {
                break;
            }
            for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
                if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
                    const std::size_t fdCount = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                    for (std::size_t i = 0; i < fdCount; ++i) {
                        int rfd = -1;
                        std::memcpy(&rfd, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(int));
                        if (rfd >= 0) {
                            ++receivedFds;
                            pendingFds.push_back(rfd);
                        }
                    }
                }
            }

            reader.feed(buf.data(), static_cast<std::size_t>(n));
            Frame frame;
            while (reader.next(frame) == FrameReader::Status::FrameReady) {
                if (frame.header.type == MessageType::Hello) {
                    const auto h = decodeHello(frame.payload.data(), frame.payload.size());
                    if (!h.has_value() || h->paneToken != m_token) {
                        sendAll(
                            fd,
                            encodeFrame(MessageType::Error, 0, 0, serverSeq++,
                                        encodeError(ErrorMessage{frame.header.seq, ErrorCode::Eperm, "bad token"})));
                        closePendingFds();
                        return;
                    }
                    const Capabilities caps{
                        kProtocolVersion, m_transportFlags, 65536u, 8192u, CodecBit::kAllV1, 9u, 18u};
                    sendAll(fd,
                            encodeFrame(MessageType::Capabilities, 0, 0, frame.header.seq, encodeCapabilities(caps)));
                } else if (frame.header.type == MessageType::Open) {
                    const OpenOk ok{nextStreamId++, nextImageId++, 65536u};
                    sendAll(fd, encodeFrame(MessageType::OpenOk, 0, 0, frame.header.seq, encodeOpenOk(ok)));
                } else if (frame.header.type == MessageType::Data) {
                    if ((frame.header.flags & FrameFlag::kHasFds) != 0) {
                        bool okSeal = false;
                        if (!pendingFds.empty()) {
                            const int rfd = pendingFds.front();
                            pendingFds.pop_front();
                            std::uint64_t sz = 0;
                            okSeal = verifyImmutableSealedMemfd(rfd, &sz);
                            ::close(rfd);
                        }
                        if (!okSeal) {
                            sendAll(fd,
                                    encodeFrame(MessageType::Error, 0, frame.header.streamId, serverSeq++,
                                                encodeError(ErrorMessage{frame.header.seq, ErrorCode::Einval,
                                                                         "expected immutable sealed memfd"})));
                            continue;
                        }
                        ++receivedSealedMemfds;
                        // Real MediaServer commits sealed-memfd v1 uploads immediately on MEDIA_DATA(HasFds).
                        sendAll(fd,
                                encodeFrame(MessageType::Ack, 0, frame.header.streamId, frame.header.seq,
                                            encodeAck(Ack{0u, true, std::nullopt})));
                    } else {
                        ++receivedInlineChunks;
                        if (frame.payload.empty()) {
                            // 0-byte MEDIA_DATA commits compressed inline uploads without MEDIA_CLOSE.
                            sendAll(fd,
                                    encodeFrame(MessageType::Ack, 0, frame.header.streamId, frame.header.seq,
                                                encodeAck(Ack{0u, true, std::nullopt})));
                        } else {
                            sendAll(fd,
                                    encodeFrame(MessageType::Ack, 0, frame.header.streamId, frame.header.seq,
                                                encodeAck(Ack{static_cast<std::uint32_t>(frame.payload.size()), false,
                                                              std::nullopt})));
                        }
                    }
                } else if (frame.header.type == MessageType::Close) {
                    sendAll(fd,
                            encodeFrame(MessageType::Ack, 0, frame.header.streamId, frame.header.seq,
                                        encodeAck(Ack{0u, true, std::nullopt})));
                } else if (frame.header.type == MessageType::PoolCreate) {
                    bool okPool = false;
                    if (!pendingFds.empty()) {
                        const int rfd = pendingFds.front();
                        pendingFds.pop_front();
                        std::uint64_t sz = 0;
                        okPool = verifyReusablePoolMemfd(rfd, &sz);
                        ::close(rfd);
                    }
                    if (!okPool) {
                        sendAll(fd,
                                encodeFrame(MessageType::Error, 0, 0, serverSeq++,
                                            encodeError(ErrorMessage{frame.header.seq, ErrorCode::Einval,
                                                                     "expected reusable pool memfd"})));
                        continue;
                    }
                    ++receivedPoolMemfds;
                    ++receivedPools;
                    sendAll(
                        fd,
                        encodeFrame(MessageType::Ack, 0, 0, frame.header.seq, encodeAck(Ack{0u, true, std::nullopt})));
                } else if (frame.header.type == MessageType::PoolDestroy) {
                    ++destroyedPools;
                    sendAll(
                        fd,
                        encodeFrame(MessageType::Ack, 0, 0, frame.header.seq, encodeAck(Ack{0u, true, std::nullopt})));
                } else if (frame.header.type == MessageType::Frame) {
                    const auto vf = decodeVideoFrame(frame.payload.data(), frame.payload.size());
                    if (vf.has_value()) {
                        ++receivedFrames;
                        sendAll(fd,
                                encodeFrame(MessageType::Ack, 0, frame.header.streamId, frame.header.seq,
                                            encodeAck(Ack{0u, true, vf->frameId})));
                        if (sendVisibilityToggleAfterFirstFrame.load() && receivedFrames.load() == 1) {
                            sendAll(fd,
                                    encodeFrame(MessageType::Control, 0, frame.header.streamId, serverSeq++,
                                                encodeControl(ControlMessage{
                                                    ControlKind::Visibility,
                                                    static_cast<std::uint32_t>(VisibilityState::Hidden)})));
                        }
                    }
                }
            }
        }
        closePendingFds();
    }

    std::string m_path;
    Token m_token{};
    std::uint32_t m_transportFlags = 0;
    int m_listenFd = -1;
    std::atomic<bool> m_running{false};
    std::thread m_thread;
};

} // namespace

class SidebandEndToEndTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void v1MemfdUploadAndV2RingPoolWithVisibilityControl()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string sockPath = dir.filePath(QStringLiteral("afterglow-media.sock")).toStdString();
        const auto token = tokenFromHex("abcdef0123456789abcdef0123456789");
        QVERIFY(token.has_value());

        MockSidebandServer server(sockPath, *token,
                                  TransportFlag::kInline | TransportFlag::kMemfd | TransportFlag::kPool);
        server.sendVisibilityToggleAfterFirstFrame.store(true);
        QVERIFY(server.start());

        SidebandClient client;
        std::string err;
        QVERIFY2(client.connect(sockPath, *token, 3000, err), err.c_str());
        QVERIFY((client.capabilities().transportFlags & TransportFlag::kPool) != 0);

        // 1. v1 sealed-memfd thumbnail upload (commits without MEDIA_CLOSE).
        const std::vector<std::uint8_t> fakePng(2048u, 0x89u);
        std::uint32_t thumbId = 0;
        QVERIFY2(client.uploadImage(Codec::Png, 160u, 90u, fakePng.data(), fakePng.size(), thumbId, err), err.c_str());
        QVERIFY(thumbId >= 100u);
        QCOMPARE(server.receivedFds.load(), 1);
        QCOMPARE(server.receivedSealedMemfds.load(), 1);

        // 2. v2 reusable memfd ring pool + video stream + frame release ACK + visibility event.
        VideoRingPool pool;
        QVERIFY2(pool.create(1u, 64u, 36u, 3u, err), err.c_str());
        QVERIFY2(client.createPool(1u, pool.fd(), pool.totalBytes(), err), err.c_str());
        QCOMPARE(server.receivedPools.load(), 1);
        QCOMPARE(server.receivedFds.load(), 2);
        QCOMPARE(server.receivedPoolMemfds.load(), 1);

        std::uint32_t streamId = 0;
        std::uint32_t videoImageId = 0;
        QVERIFY2(client.openVideoStream(64u, 36u, streamId, videoImageId, err), err.c_str());
        QVERIFY(streamId > 0u);
        QVERIFY(videoImageId > thumbId);

        const int slot = pool.acquireWriteSlot();
        QCOMPARE(slot, 0);
        std::memset(pool.slotData(slot), 0x42, pool.frameBytes());
        VideoFrame vf{1u, pool.slotOffset(slot), pool.strideBytes(), pool.frameBytes(), 77u, 16666666u};
        QVERIFY2(client.sendVideoFrame(streamId, vf, err), err.c_str());
        pool.markInFlight(slot, 77u);

        bool sawRelease = false;
        bool sawHidden = false;
        for (int i = 0; i < 20 && (!sawRelease || !sawHidden); ++i) {
            SidebandClient::StreamEvent ev;
            QVERIFY2(client.pollEvent(100, ev, err), err.c_str());
            if (ev.kind == SidebandClient::StreamEvent::Kind::FrameReleased && ev.releasedFrameId == 77u) {
                QVERIFY(pool.releaseByFrameId(77u));
                sawRelease = true;
            } else if (ev.kind == SidebandClient::StreamEvent::Kind::VisibilityChanged && !ev.visible) {
                sawHidden = true;
            }
        }
        QVERIFY(sawRelease);
        QVERIFY(sawHidden);
        QCOMPARE(pool.slotStates()[0].state, RingSlotState::Free);

        QVERIFY2(client.closeStream(streamId, CloseReason::Normal, err), err.c_str());
        QVERIFY2(client.destroyPool(1u, err), err.c_str());
        QCOMPARE(server.destroyedPools.load(), 1);

        // Creating a second pool after destroyPool verifies that destroyPool consumed its ACK cleanly.
        VideoRingPool pool2;
        QVERIFY2(pool2.create(2u, 64u, 36u, 2u, err), err.c_str());
        QVERIFY2(client.createPool(2u, pool2.fd(), pool2.totalBytes(), err), err.c_str());
        QCOMPARE(server.receivedPools.load(), 2);
        QVERIFY2(client.destroyPool(2u, err), err.c_str());

        client.close();
        server.stop();
    }

    void v1InlineFallbackHonorsByteCreditWhenMemfdUnavailable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string sockPath = dir.filePath(QStringLiteral("afterglow-ssh.sock")).toStdString();
        const auto token = tokenFromHex("11112222333344445555666677778888");
        QVERIFY(token.has_value());

        MockSidebandServer server(sockPath, *token, TransportFlag::kInline);
        QVERIFY(server.start());

        SidebandClient client;
        std::string err;
        QVERIFY2(client.connect(sockPath, *token, 3000, err), err.c_str());
        QCOMPARE(client.capabilities().transportFlags, TransportFlag::kInline);

        const std::vector<std::uint8_t> bigImg(140000u, 0x33u);
        std::uint32_t imgId = 0;
        QVERIFY2(client.uploadImage(Codec::Jpeg, 320u, 180u, bigImg.data(), bigImg.size(), imgId, err), err.c_str());
        QVERIFY(imgId >= 100u);
        QCOMPARE(server.receivedFds.load(), 0);
        // Expect 3 data chunks + 1 zero-byte EOF commit frame = 4 inline frames.
        QCOMPARE(server.receivedInlineChunks.load(), 4);

        client.close();
        server.stop();
    }

    void playbackSessionRespectsVisibilityPauseAndFallback()
    {
        PlaybackConfig cfg;
        cfg.disableSideband = true;
        cfg.startSplitQueue = true;
        cfg.startTelemetryHud = true;
        PlaybackSession session(cfg);
        std::string status;
        QVERIFY(!session.connectSideband(status));
        QVERIFY(status.find("fallback") != std::string::npos);

        SidebandClient::StreamEvent hideEv;
        hideEv.kind = SidebandClient::StreamEvent::Kind::VisibilityChanged;
        hideEv.visible = false;
        session.handleStreamEvent(hideEv);
        QVERIFY(session.snapshotState().pausedByVisibility);
        QVERIFY(!session.snapshotState().telemetry.paneVisible);

        SidebandClient::StreamEvent showEv;
        showEv.kind = SidebandClient::StreamEvent::Kind::VisibilityChanged;
        showEv.visible = true;
        session.handleStreamEvent(showEv);
        QVERIFY(!session.snapshotState().pausedByVisibility);
        QVERIFY(session.snapshotState().telemetry.paneVisible);
    }
};

QTEST_MAIN(SidebandEndToEndTest)
#include "test_sideband_end_to_end.moc"
