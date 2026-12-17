// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/PlaybackSession.h>

#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace LumenCore {

namespace {

constexpr qint64 kMaxAudioSinkQueueBytes = 192000; // ~1 s of 48 kHz stereo s16le

void terminateProcess(std::unique_ptr<QProcess>& proc)
{
    if (!proc) {
        return;
    }
    if (proc->state() != QProcess::NotRunning) {
        proc->terminate();
        if (!proc->waitForFinished(300)) {
            proc->kill();
            proc->waitForFinished(300);
        }
    }
    proc.reset();
}

} // namespace

PlaybackSession::PlaybackSession(PlaybackConfig config)
    : m_config(std::move(config))
    , m_splitQueueOpen(m_config.startSplitQueue)
    , m_telemetryHudOpen(m_config.startTelemetryHud)
    , m_fullpane(m_config.startFullpane)
{
}

PlaybackSession::~PlaybackSession()
{
    stopDecoders();
    disconnectSideband();
}

void PlaybackSession::setStopCheck(std::function<bool()> stop)
{
    m_client.setStopCheck(std::move(stop));
}

bool PlaybackSession::connectSideband(std::string& statusOut)
{
    if (m_config.disableSideband) {
        statusOut = "Sideband disabled by CLI flag (fallback TUI active)";
        m_statusMessage = QString::fromStdString(statusOut);
        return false;
    }
    if (m_config.socketPath.empty() || m_config.tokenHex.empty()) {
        statusOut = "No sideband socket discovered (fallback TUI active)";
        m_statusMessage = QString::fromStdString(statusOut);
        return false;
    }
    const auto tok = Protocol::tokenFromHex(m_config.tokenHex);
    if (!tok.has_value()) {
        statusOut = "Invalid sideband token hex (fallback TUI active)";
        m_statusMessage = QString::fromStdString(statusOut);
        return false;
    }
    std::string err;
    if (!m_client.connect(m_config.socketPath, *tok, 3000, err)) {
        statusOut = "Sideband connect failed: " + err + " (fallback TUI active)";
        m_statusMessage = QString::fromStdString(statusOut);
        return false;
    }
    m_telemetry.connected = true;
    m_telemetry.transportFlags = m_client.capabilities().transportFlags;
    m_telemetry.usingRingPool = (m_telemetry.transportFlags & Protocol::TransportFlag::kPool) != 0;
    statusOut = m_telemetry.usingRingPool ? "Connected to afterglow.media.v1 (v2 ring pool)"
                                          : "Connected to afterglow.media.v1 (v1 sideband)";
    m_statusMessage = QString::fromStdString(statusOut);
    return true;
}

void PlaybackSession::disconnectSideband()
{
    std::string ignored;
    if (m_streamId != 0) {
        m_client.closeStream(m_streamId, Protocol::CloseReason::Normal, ignored);
        m_streamId = 0;
    }
    if (m_ringPool.isValid()) {
        m_client.destroyPool(m_ringPool.poolId(), ignored);
        m_ringPool.destroy();
    }
    m_client.close();
    m_mainImageId = 0;
    m_telemetry.connected = false;
    m_telemetry.usingRingPool = false;
    m_telemetry.poolId = 0;
    m_telemetry.poolSlotBytes = 0;
    m_telemetry.poolTotalBytes = 0;
    m_telemetry.widthPx = 0;
    m_telemetry.heightPx = 0;
    m_telemetry.currentFps = 0.0;
    m_telemetry.lastUploadUs = 0.0;
    m_telemetry.avgUploadUs = 0.0;
    m_telemetry.v1ThumbnailsUploaded = 0;
    m_telemetry.ringSlots.clear();
    for (int i = 0; i < m_queue.count(); ++i) {
        if (auto* q = m_queue.itemAt(i)) {
            q->thumbnailImageId = 0;
            q->thumbnailTried = false;
        }
    }
}

void PlaybackSession::enqueuePath(const QString& path)
{
    QueueItem item;
    item.path = path;
    item.title = QFileInfo(path).completeBaseName();
    if (item.title.isEmpty()) {
        item.title = QFileInfo(path).fileName();
    }
    // Probe the first queued item immediately so playback metadata is ready; remaining items probe on open.
    if (m_queue.isEmpty()) {
        item.metadataProbed = true;
        QString err;
        if (const auto probed = probeMediaFile(path, 3000, &err); probed.has_value()) {
            item.metadata = *probed;
            item.title = probed->title;
            item.durationSec = probed->durationSec;
            item.hasVideo = probed->hasVideo;
        }
    }
    m_queue.addItem(std::move(item));
}

void PlaybackSession::computeTargetVideoSize(std::uint32_t& outW, std::uint32_t& outH) const
{
    const auto* item = m_queue.currentItem();
    std::uint32_t srcW = (item && item->metadata.widthPx > 0) ? item->metadata.widthPx : 640u;
    std::uint32_t srcH = (item && item->metadata.heightPx > 0) ? item->metadata.heightPx : 360u;
    const std::uint32_t maxDim = std::min<std::uint32_t>(
        1280u, m_client.isOpen() && m_client.capabilities().maxDimPx > 0 ? m_client.capabilities().maxDimPx : 1280u);
    if (srcW > maxDim || srcH > maxDim) {
        const double scale = std::min(static_cast<double>(maxDim) / static_cast<double>(srcW),
                                      static_cast<double>(maxDim) / static_cast<double>(srcH));
        srcW = std::max<std::uint32_t>(16u, static_cast<std::uint32_t>(std::round(static_cast<double>(srcW) * scale)));
        srcH = std::max<std::uint32_t>(16u, static_cast<std::uint32_t>(std::round(static_cast<double>(srcH) * scale)));
    }
    outW = std::max<std::uint32_t>(16u, srcW & ~1u);
    outH = std::max<std::uint32_t>(16u, srcH & ~1u);
}

bool PlaybackSession::openCurrentTrack()
{
    stopDecoders();
    auto* item = m_queue.itemAt(m_queue.currentIndex());
    if (!item) {
        return false;
    }
    if (!item->metadataProbed && item->metadata.path.isEmpty()) {
        item->metadataProbed = true;
        QString err;
        if (const auto probed = probeMediaFile(item->path, 3000, &err); probed.has_value()) {
            item->metadata = *probed;
            item->title = probed->title;
            item->durationSec = probed->durationSec;
            item->hasVideo = probed->hasVideo;
        }
    }

    m_positionSec = 0.0;
    m_durationSec = item->durationSec;
    m_activeAudioTrack = item->metadata.audioTracks.isEmpty() ? -1 : 0;
    m_activeSubtitleTrack = -1;
    m_audioSinkName.clear();
    m_spectrum.reset();
    m_telemetry.poolId = 0;
    m_telemetry.poolSlotBytes = 0;
    m_telemetry.poolTotalBytes = 0;
    m_telemetry.widthPx = 0;
    m_telemetry.heightPx = 0;
    m_telemetry.currentFps = 0.0;
    m_telemetry.lastUploadUs = 0.0;
    m_telemetry.avgUploadUs = 0.0;
    m_uploadUsSum = 0.0;
    m_telemetry.framesSent = 0;
    m_telemetry.sourceWidthPx = item->metadata.widthPx;
    m_telemetry.sourceHeightPx = item->metadata.heightPx;
    m_telemetry.sourceFps = item->metadata.fps;
    m_telemetry.videoCodec = item->metadata.videoCodec.toStdString();
    m_telemetry.bitDepth = item->metadata.bitDepth;
    m_telemetry.ringSlots.clear();

    if (m_client.isOpen()) {
        std::string err;
        if (m_streamId != 0) {
            m_client.closeStream(m_streamId, Protocol::CloseReason::Normal, err);
            m_streamId = 0;
        }
        if (m_ringPool.isValid()) {
            m_client.destroyPool(m_ringPool.poolId(), err);
            m_ringPool.destroy();
        }
        m_mainImageId = 0;

        if (item->hasVideo && m_telemetry.usingRingPool) {
            std::uint32_t w = 0;
            std::uint32_t h = 0;
            computeTargetVideoSize(w, h);
            const std::uint32_t slotCount = std::clamp(m_config.ringSlots, 2u, 8u);
            const std::uint32_t newPoolId = m_poolId++;
            if (m_ringPool.create(newPoolId, w, h, slotCount, err)) {
                if (m_client.createPool(newPoolId, m_ringPool.fd(), m_ringPool.totalBytes(), err)) {
                    if (m_client.openVideoStream(w, h, m_streamId, m_mainImageId, err)) {
                        m_telemetry.poolId = newPoolId;
                        m_telemetry.poolSlotBytes = m_ringPool.frameBytes();
                        m_telemetry.poolTotalBytes = m_ringPool.totalBytes();
                        m_telemetry.widthPx = w;
                        m_telemetry.heightPx = h;
                        m_telemetry.ringSlots = m_ringPool.slotStates();
                    } else {
                        std::string ignored;
                        m_client.destroyPool(newPoolId, ignored);
                        m_ringPool.destroy();
                        m_statusMessage =
                            QStringLiteral("Video stream open failed: %1").arg(QString::fromStdString(err));
                    }
                } else {
                    m_ringPool.destroy();
                    m_statusMessage = QStringLiteral("Ring pool register failed: %1").arg(QString::fromStdString(err));
                }
            } else {
                m_statusMessage = QStringLiteral("Ring pool create failed: %1").arg(QString::fromStdString(err));
            }
        } else {
            const QByteArray coverPng = extractThumbnailPng(item->path, 640, 360, 0.0, 4000);
            if (!coverPng.isEmpty()) {
                std::uint32_t imgId = 0;
                if (m_client.uploadImage(Protocol::Codec::Png, 640, 360,
                                         reinterpret_cast<const std::uint8_t*>(coverPng.constData()),
                                         static_cast<std::size_t>(coverPng.size()), imgId, err)) {
                    m_mainImageId = imgId;
                    ++m_telemetry.v1ThumbnailsUploaded;
                } else if (!m_client.isOpen()) {
                    terminateProcess(m_videoProc);
                    m_videoAccum.clear();
                    disconnectSideband();
                    m_statusMessage = QStringLiteral("Sideband disconnected during cover upload: %1")
                                          .arg(QString::fromStdString(err));
                }
            }
        }
    }

    m_playing = true;
    m_lastTickTime = std::chrono::steady_clock::now();
    m_fpsWindowStart = m_lastTickTime;
    m_fpsWindowFrames = 0;

    if (m_paneVisible && item->hasVideo && m_ringPool.isValid()) {
        startVideoDecoder(m_positionSec);
    }
    if (item->metadata.hasAudio) {
        startAudioDecoder(m_positionSec);
    }
    return true;
}

void PlaybackSession::stopDecoders()
{
    terminateProcess(m_videoProc);
    terminateProcess(m_audioProc);
    terminateProcess(m_audioSinkProc);
    m_videoAccum.clear();
    m_audioRemainder.clear();
}

bool PlaybackSession::startVideoDecoder(double startSec)
{
    const auto* item = m_queue.currentItem();
    if (!item || !m_ringPool.isValid()) {
        return false;
    }
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        m_statusMessage = QStringLiteral("System ffmpeg not found. Video decoding is unavailable.");
        return false;
    }
    terminateProcess(m_videoProc);
    m_videoProc = std::make_unique<QProcess>();
    m_videoProc->setProcessChannelMode(QProcess::SeparateChannels);
    m_videoProc->setStandardErrorFile(QProcess::nullDevice());
    QStringList args{QStringLiteral("-nostdin"), QStringLiteral("-v"),
                     QStringLiteral("error"),    QStringLiteral("-protocol_whitelist"),
                     QStringLiteral("file"),     QStringLiteral("-re")};
    if (startSec > 0.05) {
        args << QStringLiteral("-ss") << QString::number(startSec, 'f', 3);
    }
    args << QStringLiteral("-i") << (QStringLiteral("file:") + item->path) << QStringLiteral("-an")
         << QStringLiteral("-sn") << QStringLiteral("-vf")
         << QStringLiteral("scale=%1:%2:flags=bilinear").arg(m_ringPool.widthPx()).arg(m_ringPool.heightPx())
         << QStringLiteral("-pix_fmt") << QStringLiteral("rgba") << QStringLiteral("-f") << QStringLiteral("rawvideo")
         << QStringLiteral("pipe:1");
    m_videoProc->start(ffmpeg, args);
    m_videoAccum.clear();
    if (!m_videoProc->waitForStarted(1500)) {
        terminateProcess(m_videoProc);
        return false;
    }
    return true;
}

bool PlaybackSession::startAudioDecoder(double startSec)
{
    const auto* item = m_queue.currentItem();
    if (!item || !item->metadata.hasAudio) {
        return false;
    }
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        return false;
    }
    terminateProcess(m_audioProc);
    terminateProcess(m_audioSinkProc);
    m_audioRemainder.clear();

    m_audioProc = std::make_unique<QProcess>();
    m_audioProc->setProcessChannelMode(QProcess::SeparateChannels);
    m_audioProc->setStandardErrorFile(QProcess::nullDevice());
    QStringList args{QStringLiteral("-nostdin"), QStringLiteral("-v"),
                     QStringLiteral("error"),    QStringLiteral("-protocol_whitelist"),
                     QStringLiteral("file"),     QStringLiteral("-re")};
    if (startSec > 0.05) {
        args << QStringLiteral("-ss") << QString::number(startSec, 'f', 3);
    }
    args << QStringLiteral("-i") << (QStringLiteral("file:") + item->path) << QStringLiteral("-vn")
         << QStringLiteral("-sn");
    if (m_activeAudioTrack >= 0 && m_activeAudioTrack < static_cast<int>(item->metadata.audioTracks.size())
        && item->metadata.audioTracks[m_activeAudioTrack].streamIndex >= 0) {
        args << QStringLiteral("-map")
             << QStringLiteral("0:%1").arg(item->metadata.audioTracks[m_activeAudioTrack].streamIndex);
    }
    args << QStringLiteral("-ac") << QStringLiteral("2") << QStringLiteral("-ar") << QStringLiteral("48000")
         << QStringLiteral("-f") << QStringLiteral("s16le") << QStringLiteral("pipe:1");
    m_audioProc->start(ffmpeg, args);
    if (!m_audioProc->waitForStarted(1500)) {
        terminateProcess(m_audioProc);
        return false;
    }

    auto tryStartSink = [&](const QString& bin, const QStringList& sinkArgs) -> bool {
        if (bin.isEmpty()) {
            return false;
        }
        auto sink = std::make_unique<QProcess>();
        sink->setStandardOutputFile(QProcess::nullDevice());
        sink->setStandardErrorFile(QProcess::nullDevice());
        sink->start(bin, sinkArgs);
        if (!sink->waitForStarted(800)) {
            terminateProcess(sink);
            return false;
        }
        m_audioSinkProc = std::move(sink);
        return true;
    };

    const QString pwCat = QStandardPaths::findExecutable(QStringLiteral("pw-cat"));
    const QString aplay = QStandardPaths::findExecutable(QStringLiteral("aplay"));
    m_audioSinkName.clear();
    if (tryStartSink(pwCat,
                     {QStringLiteral("--playback"), QStringLiteral("--rate=48000"), QStringLiteral("--channels=2"),
                      QStringLiteral("--format=s16"), QStringLiteral("-")})) {
        m_audioSinkName = "PipeWire";
    } else if (tryStartSink(aplay,
                            {QStringLiteral("-q"), QStringLiteral("-f"), QStringLiteral("S16_LE"), QStringLiteral("-c"),
                             QStringLiteral("2"), QStringLiteral("-r"), QStringLiteral("48000"),
                             QStringLiteral("-")})) {
        m_audioSinkName = "ALSA";
    }
    return true;
}

void PlaybackSession::uploadNextQueueThumbnail()
{
    if (!m_splitQueueOpen || m_fullpane) {
        return;
    }
    const int limit = std::min(m_queue.count(), 6);
    for (int i = 0; i < limit; ++i) {
        auto* item = m_queue.itemAt(i);
        if (!item) {
            continue;
        }
        const bool needProbe = !item->metadataProbed && item->metadata.path.isEmpty();
        const bool needThumb = m_client.isOpen() && !item->thumbnailTried;
        if (!needProbe && !needThumb) {
            continue;
        }
        if (needProbe) {
            item->metadataProbed = true;
            QString err;
            if (const auto probed = probeMediaFile(item->path, 1500, &err); probed.has_value()) {
                item->metadata = *probed;
                item->title = probed->title;
                item->durationSec = probed->durationSec;
                item->hasVideo = probed->hasVideo;
            }
        }
        if (needThumb) {
            item->thumbnailTried = true;
            const QByteArray png = extractThumbnailPng(item->path, 160, 90, 2.0, 1500);
            if (!png.isEmpty()) {
                std::uint32_t imgId = 0;
                std::string err;
                if (m_client.uploadImage(Protocol::Codec::Png, 160, 90,
                                         reinterpret_cast<const std::uint8_t*>(png.constData()),
                                         static_cast<std::size_t>(png.size()), imgId, err)) {
                    m_queue.setThumbnailImageId(i, imgId);
                    ++m_telemetry.v1ThumbnailsUploaded;
                } else if (!m_client.isOpen()) {
                    terminateProcess(m_videoProc);
                    m_videoAccum.clear();
                    disconnectSideband();
                    m_statusMessage = QStringLiteral("Sideband disconnected during thumbnail upload: %1")
                                          .arg(QString::fromStdString(err));
                }
            }
        }
        // Probe and upload at most one queue card per tick to keep TUI interaction responsive.
        break;
    }
}

void PlaybackSession::handleStreamEvent(const SidebandClient::StreamEvent& event)
{
    switch (event.kind) {
    case SidebandClient::StreamEvent::Kind::None:
        break;
    case SidebandClient::StreamEvent::Kind::FrameReleased:
        if (m_ringPool.releaseByFrameId(event.releasedFrameId)) {
            ++m_telemetry.framesReleased;
            m_telemetry.ringSlots = m_ringPool.slotStates();
        }
        break;
    case SidebandClient::StreamEvent::Kind::VisibilityChanged: {
        const bool wasVisible = m_paneVisible;
        m_paneVisible = event.visible;
        m_telemetry.paneVisible = m_paneVisible;
        if (wasVisible && !m_paneVisible) {
            terminateProcess(m_videoProc);
            m_videoAccum.clear();
            m_statusMessage = QStringLiteral("Pane hidden: video decoding paused");
        } else if (!wasVisible && m_paneVisible) {
            if (m_playing && m_ringPool.isValid()) {
                startVideoDecoder(m_positionSec);
            }
            m_statusMessage = QStringLiteral("Pane visible: video decoding resumed");
        }
        break;
    }
    case SidebandClient::StreamEvent::Kind::StreamClosed:
        if (event.streamId == 0) {
            terminateProcess(m_videoProc);
            m_videoAccum.clear();
            disconnectSideband();
            m_statusMessage = QStringLiteral("Sideband connection closed by terminal");
        } else if (event.streamId == m_streamId) {
            terminateProcess(m_videoProc);
            m_videoAccum.clear();
            m_streamId = 0;
            m_statusMessage = QStringLiteral("Sideband stream closed by terminal");
        }
        break;
    case SidebandClient::StreamEvent::Kind::ServerError:
        m_statusMessage = QStringLiteral("Sideband error: %1").arg(QString::fromStdString(event.errorMessage));
        break;
    }
}

void PlaybackSession::pumpServerEvents()
{
    if (!m_client.isOpen()) {
        return;
    }
    for (int i = 0; i < 16; ++i) {
        SidebandClient::StreamEvent ev;
        std::string err;
        if (!m_client.pollEvent(0, ev, err)) {
            terminateProcess(m_videoProc);
            m_videoAccum.clear();
            disconnectSideband();
            m_statusMessage = QStringLiteral("Sideband disconnected: %1").arg(QString::fromStdString(err));
            break;
        }
        if (ev.kind == SidebandClient::StreamEvent::Kind::None) {
            break;
        }
        handleStreamEvent(ev);
        if (!m_client.isOpen()) {
            break;
        }
    }
}

void PlaybackSession::pumpVideoDecoder()
{
    if (!m_videoProc || !m_ringPool.isValid() || m_streamId == 0 || !m_playing || !m_paneVisible) {
        return;
    }
    const std::size_t frameBytes = m_ringPool.frameBytes();
    if (frameBytes == 0) {
        return;
    }
    // Drain multiple 64 KiB pipe buffers within a short time budget.
    // Full RGBA8 frames, such as 3.6 MiB at 720p, then assemble at 30 to 60 fps.
    const auto drainDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(6);
    const std::size_t maxAccum = frameBytes * 2u;
    while (m_videoAccum.size() < maxAccum) {
        QByteArray chunk = m_videoProc->readAllStandardOutput();
        if (chunk.isEmpty()) {
            if (std::chrono::steady_clock::now() >= drainDeadline) {
                break;
            }
            if (!m_videoProc->waitForReadyRead(1)) {
                break;
            }
            chunk = m_videoProc->readAllStandardOutput();
            if (chunk.isEmpty()) {
                break;
            }
        }
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(chunk.constData());
        m_videoAccum.insert(m_videoAccum.end(), ptr, ptr + chunk.size());
        if (m_videoAccum.size() >= frameBytes) {
            break;
        }
    }
    while (m_videoAccum.size() >= frameBytes) {
        const int slot = m_ringPool.acquireWriteSlot();
        if (slot < 0) {
            m_videoAccum.erase(m_videoAccum.begin(), m_videoAccum.begin() + static_cast<std::ptrdiff_t>(frameBytes));
            ++m_telemetry.framesDropped;
            continue;
        }
        const auto t0 = std::chrono::steady_clock::now();
        std::memcpy(m_ringPool.slotData(slot), m_videoAccum.data(), frameBytes);
        m_videoAccum.erase(m_videoAccum.begin(), m_videoAccum.begin() + static_cast<std::ptrdiff_t>(frameBytes));

        Protocol::VideoFrame vf;
        vf.poolId = m_ringPool.poolId();
        vf.offset = m_ringPool.slotOffset(slot);
        vf.stride = m_ringPool.strideBytes();
        vf.size = m_ringPool.frameBytes();
        vf.frameId = m_nextFrameId++;
        vf.ptsNs = static_cast<std::uint64_t>(std::max(0.0, m_positionSec) * 1e9);

        std::string err;
        if (m_client.sendVideoFrame(m_streamId, vf, err)) {
            m_ringPool.markInFlight(slot, vf.frameId);
            const auto t1 = std::chrono::steady_clock::now();
            const double us =
                static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
            ++m_telemetry.framesSent;
            ++m_fpsWindowFrames;
            m_telemetry.lastUploadUs = us;
            m_uploadUsSum += us;
            m_telemetry.avgUploadUs = m_uploadUsSum / static_cast<double>(m_telemetry.framesSent);
            m_telemetry.ringSlots = m_ringPool.slotStates();
        } else {
            m_ringPool.abortWrite(slot);
            terminateProcess(m_videoProc);
            m_videoAccum.clear();
            disconnectSideband();
            m_statusMessage = QStringLiteral("Frame send failed: %1").arg(QString::fromStdString(err));
            break;
        }
    }
}

void PlaybackSession::pumpAudioDecoder()
{
    if (!m_audioProc || !m_playing) {
        m_spectrum.decayStep();
        return;
    }
    m_audioProc->waitForReadyRead(1);
    const QByteArray incoming = m_audioProc->readAllStandardOutput();
    if (incoming.isEmpty()) {
        m_spectrum.decayStep(0.92f);
        return;
    }
    // Preserve any trailing 1..3-byte partial s16le stereo frame across ticks.
    QByteArray pcm;
    pcm.reserve(static_cast<qsizetype>(m_audioRemainder.size()) + incoming.size());
    if (!m_audioRemainder.empty()) {
        pcm.append(m_audioRemainder.data(), static_cast<qsizetype>(m_audioRemainder.size()));
        m_audioRemainder.clear();
    }
    pcm.append(incoming);
    const std::size_t alignedBytes = (static_cast<std::size_t>(pcm.size()) / 4u) * 4u;
    const std::size_t remBytes = static_cast<std::size_t>(pcm.size()) - alignedBytes;
    if (remBytes > 0) {
        m_audioRemainder.assign(pcm.constData() + alignedBytes, pcm.constData() + pcm.size());
    }
    if (alignedBytes < 4u) {
        return;
    }
    const std::size_t frames = alignedBytes / 4u;
    auto* samples = reinterpret_cast<std::int16_t*>(pcm.data());
    if (m_muted || m_volumePercent != 100) {
        const float gain = m_muted ? 0.0f : (static_cast<float>(m_volumePercent) / 100.0f);
        for (std::size_t i = 0; i < frames * 2u; ++i) {
            const float scaled = std::clamp(static_cast<float>(samples[i]) * gain, -32768.0f, 32767.0f);
            samples[i] = static_cast<std::int16_t>(scaled);
        }
    }
    m_spectrum.pushInterleavedS16(samples, frames, 2);
    if (m_audioSinkProc && m_audioSinkProc->state() == QProcess::Running
        && m_audioSinkProc->bytesToWrite() <= kMaxAudioSinkQueueBytes) {
        m_audioSinkProc->write(pcm.constData(), static_cast<qint64>(alignedBytes));
    }
}

void PlaybackSession::tick()
{
    const auto now = std::chrono::steady_clock::now();
    const double dtSec = std::chrono::duration<double>(now - m_lastTickTime).count();
    m_lastTickTime = now;

    pumpServerEvents();
    uploadNextQueueThumbnail();

    if (m_playing) {
        m_positionSec += std::max(0.0, dtSec);
        const bool reachedKnownEnd = (m_durationSec > 0.0 && m_positionSec >= m_durationSec);
        const bool decodersFinished = (m_durationSec <= 0.0) && (m_videoProc || m_audioProc)
            && (!m_videoProc || m_videoProc->state() == QProcess::NotRunning)
            && (!m_audioProc || m_audioProc->state() == QProcess::NotRunning);
        if (reachedKnownEnd || decodersFinished) {
            if (m_queue.selectNext(m_config.loop)) {
                openCurrentTrack();
                return;
            }
            if (m_durationSec > 0.0) {
                m_positionSec = m_durationSec;
            }
            m_playing = false;
            stopDecoders();
        }
    }
    pumpVideoDecoder();
    pumpAudioDecoder();

    const auto fpsNow = std::chrono::steady_clock::now();
    const double fpsSpan = std::chrono::duration<double>(fpsNow - m_fpsWindowStart).count();
    if (fpsSpan >= 0.5) {
        const double measured = static_cast<double>(m_fpsWindowFrames) / fpsSpan;
        if (m_fpsWindowFrames > 0 || fpsSpan >= 1.5) {
            m_telemetry.currentFps = measured;
            m_fpsWindowFrames = 0;
            m_fpsWindowStart = fpsNow;
        }
    }
}

void PlaybackSession::togglePlayPause()
{
    if (m_queue.isEmpty()) {
        return;
    }
    m_playing = !m_playing;
    if (!m_playing) {
        stopDecoders();
    } else {
        const auto* item = m_queue.currentItem();
        if (item && m_paneVisible && item->hasVideo && m_ringPool.isValid()) {
            startVideoDecoder(m_positionSec);
        }
        if (item && item->metadata.hasAudio) {
            startAudioDecoder(m_positionSec);
        }
    }
}

void PlaybackSession::seekRelative(double deltaSec)
{
    seekAbsolute(m_positionSec + deltaSec);
}

void PlaybackSession::seekAbsolute(double targetSec)
{
    const double clamped = (m_durationSec > 0.0) ? std::clamp(targetSec, 0.0, m_durationSec) : std::max(0.0, targetSec);
    m_positionSec = clamped;
    if (m_playing) {
        stopDecoders();
        const auto* item = m_queue.currentItem();
        if (item && m_paneVisible && item->hasVideo && m_ringPool.isValid()) {
            startVideoDecoder(m_positionSec);
        }
        if (item && item->metadata.hasAudio) {
            startAudioDecoder(m_positionSec);
        }
    }
}

void PlaybackSession::nextChapter()
{
    const auto* item = m_queue.currentItem();
    if (!item) {
        return;
    }
    if (const auto target = PlaylistQueue::nextChapterStart(item->metadata.chapters, m_positionSec);
        target.has_value()) {
        seekAbsolute(*target);
    }
}

void PlaybackSession::previousChapter()
{
    const auto* item = m_queue.currentItem();
    if (!item) {
        return;
    }
    if (const auto target = PlaylistQueue::previousChapterStart(item->metadata.chapters, m_positionSec);
        target.has_value()) {
        seekAbsolute(*target);
    }
}

void PlaybackSession::cycleAudioTrack()
{
    const auto* item = m_queue.currentItem();
    if (!item || item->metadata.audioTracks.isEmpty()) {
        return;
    }
    m_activeAudioTrack = (m_activeAudioTrack + 1) % static_cast<int>(item->metadata.audioTracks.size());
    if (m_playing) {
        stopDecoders();
        if (m_paneVisible && item->hasVideo && m_ringPool.isValid()) {
            startVideoDecoder(m_positionSec);
        }
        startAudioDecoder(m_positionSec);
    }
}

void PlaybackSession::cycleSubtitleTrack()
{
    const auto* item = m_queue.currentItem();
    if (!item || item->metadata.subtitleTracks.isEmpty()) {
        m_activeSubtitleTrack = -1;
        return;
    }
    if (m_activeSubtitleTrack + 1 < static_cast<int>(item->metadata.subtitleTracks.size())) {
        ++m_activeSubtitleTrack;
    } else {
        m_activeSubtitleTrack = -1;
    }
}

void PlaybackSession::adjustVolume(int deltaPercent)
{
    m_volumePercent = std::clamp(m_volumePercent + deltaPercent, 0, 150);
    if (m_volumePercent > 0) {
        m_muted = false;
    }
}

void PlaybackSession::toggleMute()
{
    m_muted = !m_muted;
}

void PlaybackSession::toggleSplitQueue()
{
    m_splitQueueOpen = !m_splitQueueOpen;
}

void PlaybackSession::toggleTelemetryHud()
{
    m_telemetryHudOpen = !m_telemetryHudOpen;
}

void PlaybackSession::toggleFullpane()
{
    m_fullpane = !m_fullpane;
}

void PlaybackSession::nextTrack()
{
    if (m_queue.selectNext(m_config.loop)) {
        openCurrentTrack();
    }
}

void PlaybackSession::previousTrack()
{
    if (m_queue.selectPrevious(m_config.loop)) {
        openCurrentTrack();
    }
}

void PlaybackSession::setFilter(const QString& text)
{
    m_queue.setFilter(text);
    m_selectedQueueRow = 0;
}

void PlaybackSession::setFilterEditing(bool editing)
{
    m_filterEditing = editing;
}

void PlaybackSession::moveQueueSelection(int delta)
{
    const auto filtered = m_queue.filteredIndices();
    if (filtered.isEmpty()) {
        m_selectedQueueRow = 0;
        return;
    }
    m_selectedQueueRow = std::clamp(m_selectedQueueRow + delta, 0, static_cast<int>(filtered.size()) - 1);
}

void PlaybackSession::activateSelectedQueueItem()
{
    const auto filtered = m_queue.filteredIndices();
    if (m_selectedQueueRow >= 0 && m_selectedQueueRow < static_cast<int>(filtered.size())) {
        if (m_queue.selectIndex(filtered[m_selectedQueueRow])) {
            openCurrentTrack();
        }
    }
}

TuiState PlaybackSession::snapshotState() const
{
    TuiState st;
    if (const auto* item = m_queue.currentItem()) {
        st.title = item->title;
        st.filename = QFileInfo(item->path).fileName();
        st.subtitle = item->metadata.artist.isEmpty() ? item->path : item->metadata.artist;
        st.audioTracks = item->metadata.audioTracks;
        st.subtitleTracks = item->metadata.subtitleTracks;
        st.chapters = item->metadata.chapters;
    }
    st.playing = m_playing;
    st.pausedByVisibility = !m_paneVisible;
    st.muted = m_muted;
    st.volumePercent = m_volumePercent;
    st.positionSec = m_positionSec;
    st.durationSec = m_durationSec;
    st.activeAudioTrack = m_activeAudioTrack;
    st.activeSubtitleTrack = m_activeSubtitleTrack;
    st.fullpane = m_fullpane;
    st.splitQueueOpen = m_splitQueueOpen;
    st.telemetryHudOpen = m_telemetryHudOpen;
    st.filterEditing = m_filterEditing;
    st.filterText = m_queue.filter();
    st.selectedQueueRow = m_selectedQueueRow;
    st.currentQueueIndex = m_queue.currentIndex();
    st.filteredQueueIndices = m_queue.filteredIndices();
    for (int i = 0; i < m_queue.count(); ++i) {
        if (const auto* q = m_queue.itemAt(i)) {
            st.queueItems.push_back(*q);
        }
    }
    st.mainImageId = m_mainImageId;
    st.telemetry = m_telemetry;
    st.telemetry.audioSinkName = m_audioSinkName;
    st.spectrumBands = m_spectrum.bands();
    st.statusMessage = m_statusMessage;
    return st;
}

std::string PlaybackSession::removePlacementSequences() const
{
    std::string out;
    if (m_mainImageId != 0) {
        out += Protocol::formatRemove(Protocol::RemoveCommand{m_mainImageId, 1});
    }
    for (int i = 0; i < m_queue.count(); ++i) {
        if (const auto* q = m_queue.itemAt(i); q && q->thumbnailImageId != 0) {
            out += Protocol::formatRemove(Protocol::RemoveCommand{q->thumbnailImageId, 0});
        }
    }
    return out;
}

} // namespace LumenCore
