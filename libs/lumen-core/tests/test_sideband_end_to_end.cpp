// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/PlaybackSession.h>
#include <LumenCore/SidebandClient.h>
#include <LumenCore/SidebandProtocol.h>

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <cmath>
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

        // Speed controls clamp cleanly at both bounds and reset to 1.00x.
        session.adjustSpeed(0.5);
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 1.5) < 0.01);
        session.adjustSpeed(5.0);
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 2.0) < 0.01);
        session.adjustSpeed(-5.0);
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 0.5) < 0.01);
        session.resetSpeed();
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 1.0) < 0.01);

        // Live v1/v2 toggle refuses cleanly while disconnected.
        QVERIFY(!session.toggleTransportMode());

        // Mouse hit layout routes clicks and wheel events accurately and ignores releases.
        const auto frame = TuiRenderer::renderFrame(session.snapshotState(), 160, 44);
        QVERIFY(!session.handleMouseEvent(
            SgrMouseEvent{0, frame.hitLayout.btnSpeedRect.col, frame.hitLayout.btnSpeedRect.row, false},
            frame.hitLayout));
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 1.0) < 0.01);

        QVERIFY(session.handleMouseEvent(
            SgrMouseEvent{0, frame.hitLayout.btnSpeedRect.col, frame.hitLayout.btnSpeedRect.row, true},
            frame.hitLayout));
        QVERIFY(std::abs(session.snapshotState().playbackSpeed - 1.25) < 0.01);

        QVERIFY(session.handleMouseEvent(
            SgrMouseEvent{0, frame.hitLayout.btnVolRect.col, frame.hitLayout.btnVolRect.row, true}, frame.hitLayout));
        QVERIFY(session.snapshotState().muted);

        // Ignore wheel releases. Wheel press outside the queue unmutes and raises volume.
        QVERIFY(!session.handleMouseEvent(SgrMouseEvent{64, 5, 5, false}, frame.hitLayout));
        QVERIFY(session.snapshotState().muted);
        QVERIFY(session.handleMouseEvent(SgrMouseEvent{64, 5, 5, true}, frame.hitLayout));
        QVERIFY(!session.snapshotState().muted);
        QCOMPARE(session.snapshotState().volumePercent, 105);

        // Clicking timelineBarRect returns true cleanly.
        QVERIFY(session.handleMouseEvent(
            SgrMouseEvent{0, frame.hitLayout.timelineBarRect.col + 5, frame.hitLayout.timelineBarRect.row, true},
            frame.hitLayout));
    }

    void playbackSessionTogglesLiveV1AndV2Transport()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // 1. Server advertising only inline refuses v1/v2 toggle.
        const std::string inlineSock = dir.filePath(QStringLiteral("afterglow-inline.sock")).toStdString();
        const auto tok = tokenFromHex("00112233445566778899aabbccddeeff");
        QVERIFY(tok.has_value());
        MockSidebandServer inlineServer(inlineSock, *tok, TransportFlag::kInline);
        QVERIFY(inlineServer.start());
        {
            PlaybackConfig cfg;
            cfg.socketPath = inlineSock;
            cfg.tokenHex = "00112233445566778899aabbccddeeff";
            PlaybackSession inlineSession(cfg);
            std::string st;
            QVERIFY2(inlineSession.connectSideband(st), st.c_str());
            QVERIFY(!inlineSession.snapshotState().telemetry.usingRingPool);
            QVERIFY(!inlineSession.toggleTransportMode());
            inlineSession.disconnectSideband();
        }
        inlineServer.stop();

        // 2. Server advertising v2 ring pool toggles v2 -> v1 -> v2 live (including pool create/destroy when ffmpeg is
        // available).
        const std::string sockPath = dir.filePath(QStringLiteral("afterglow-toggle.sock")).toStdString();
        MockSidebandServer server(sockPath, *tok,
                                  TransportFlag::kInline | TransportFlag::kMemfd | TransportFlag::kPool);
        QVERIFY(server.start());

        PlaybackConfig cfg;
        cfg.socketPath = sockPath;
        cfg.tokenHex = "00112233445566778899aabbccddeeff";
        PlaybackSession session(cfg);
        std::string status;
        QVERIFY2(session.connectSideband(status), status.c_str());
        QVERIFY(session.snapshotState().telemetry.usingRingPool);

        // Create a tiny real 1-second video clip via system ffmpeg if installed so openCurrentTrack() exercises pools.
        const QString ffmpegBin = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        const QString ffprobeBin = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
        const QString clipPath = dir.filePath(QStringLiteral("tiny.mkv"));
        bool hasClip = false;
        if (!ffmpegBin.isEmpty() && !ffprobeBin.isEmpty()) {
            QProcess gen;
            gen.start(ffmpegBin,
                      {QStringLiteral("-nostdin"), QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
                       QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-t"), QStringLiteral("1"),
                       QStringLiteral("-i"), QStringLiteral("color=c=black:s=64x36:r=10"), QStringLiteral("-c:v"),
                       QStringLiteral("libx264"), QStringLiteral("-preset"), QStringLiteral("ultrafast"), clipPath});
            hasClip = gen.waitForFinished(5000) && gen.exitCode() == 0;
        }
        if (hasClip) {
            session.enqueuePath(clipPath);
            QVERIFY(session.openCurrentTrack());
            QCOMPARE(server.receivedPools.load(), 1);
            QCOMPARE(server.destroyedPools.load(), 0);
        }

        QVERIFY(session.toggleTransportMode());
        QVERIFY(!session.snapshotState().telemetry.usingRingPool);
        if (hasClip) {
            QCOMPARE(server.destroyedPools.load(), 1);
        }

        QVERIFY(session.toggleTransportMode());
        QVERIFY(session.snapshotState().telemetry.usingRingPool);
        if (hasClip) {
            QCOMPARE(server.receivedPools.load(), 2);
        }

        session.stopDecoders();
        session.disconnectSideband();
        server.stop();
    }

    void audioSinkReceivesRawFlagAndFlushedPcmBytes()
    {
        const QString ffmpegBin = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        const QString ffprobeBin = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
        if (ffmpegBin.isEmpty() || ffprobeBin.isEmpty()) {
            QSKIP("Audio sink test requires system ffmpeg and ffprobe.");
        }

        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString wavPath = dir.filePath(QStringLiteral("tone.wav"));
        {
            QProcess gen;
            gen.start(ffmpegBin,
                      {QStringLiteral("-nostdin"), QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
                       QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-t"), QStringLiteral("1"),
                       QStringLiteral("-i"), QStringLiteral("sine=f=440:r=48000:d=1"), QStringLiteral("-ac"),
                       QStringLiteral("2"), wavPath});
            QVERIFY(gen.waitForFinished(5000));
            QCOMPARE(gen.exitStatus(), QProcess::NormalExit);
            QCOMPARE(gen.exitCode(), 0);
        }

        auto writeStub = [&](const QString& name, const QByteArray& body) -> bool {
            const QString path = dir.filePath(name);
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                return false;
            }
            if (f.write(body) != body.size()) {
                return false;
            }
            f.close();
            return f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        };
        const QByteArray failStub = QByteArrayLiteral("#!/bin/sh\nexit 1\n");
        auto makeCaptureStub = [](const QString& argsLog, const QString& pcmDump) -> QByteArray {
            return QByteArrayLiteral("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"") + argsLog.toUtf8()
                + QByteArrayLiteral("\"\nexec cat > \"") + pcmDump.toUtf8() + QByteArrayLiteral("\"\n");
        };

        const QByteArray origPath = qgetenv("PATH");
        auto restorePath = qScopeGuard([origPath]() {
            qputenv("PATH", origPath);
        });
        const QByteArray newPath = dir.path().toUtf8() + ':' + origPath;
        qputenv("PATH", newPath);

        auto verifySinkCase = [&](const QString& activeName, const std::string& expectedSinkName,
                                  const QByteArray& expectedArgs) {
            const QString argsLog = dir.filePath(activeName + QStringLiteral("_args.txt"));
            const QString pcmDump = dir.filePath(activeName + QStringLiteral("_pcm.raw"));
            QFile::remove(argsLog);
            QFile::remove(pcmDump);
            // Shadow all three sink binaries in dir so host audio sinks can never run.
            for (const QString& name : {QStringLiteral("pw-cat"), QStringLiteral("paplay"), QStringLiteral("aplay")}) {
                QVERIFY(writeStub(name, (name == activeName) ? makeCaptureStub(argsLog, pcmDump) : failStub));
            }

            PlaybackConfig cfg;
            cfg.disableSideband = true;
            PlaybackSession session(cfg);
            session.enqueuePath(wavPath);
            QVERIFY(session.openCurrentTrack());
            QCOMPARE(session.snapshotState().telemetry.audioSinkName, expectedSinkName);

            for (int i = 0; i < 40; ++i) {
                session.tick();
                if (QFileInfo(pcmDump).size() >= 4096) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            session.stopDecoders();

            QFile af(argsLog);
            QVERIFY(af.open(QIODevice::ReadOnly));
            QCOMPARE(af.readAll(), expectedArgs);
            QVERIFY2(QFileInfo(pcmDump).size() >= 4096, "audio sink did not receive flushed PCM bytes");
        };

        // 1. PipeWire (pw-cat --raw)
        verifySinkCase(QStringLiteral("pw-cat"), "PipeWire",
                       QByteArrayLiteral("--playback\n--raw\n--rate=48000\n--channels=2\n--format=s16\n-\n"));
        if (QTest::currentTestFailed()) {
            return;
        }

        // 2. PulseAudio fallback (paplay --raw) when pw-cat exits immediately at startup
        verifySinkCase(QStringLiteral("paplay"), "PulseAudio",
                       QByteArrayLiteral("--raw\n--rate=48000\n--channels=2\n--format=s16le\n"));
        if (QTest::currentTestFailed()) {
            return;
        }

        // 3. ALSA fallback (aplay -t raw) when pw-cat and paplay both exit at startup
        verifySinkCase(QStringLiteral("aplay"), "ALSA",
                       QByteArrayLiteral("-q\n-t\nraw\n-f\nS16_LE\n-c\n2\n-r\n48000\n-\n"));
    }
};

QTEST_MAIN(SidebandEndToEndTest)
#include "test_sideband_end_to_end.moc"
