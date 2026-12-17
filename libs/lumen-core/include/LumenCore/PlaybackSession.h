// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <LumenCore/AudioSpectrum.h>
#include <LumenCore/MediaProbe.h>
#include <LumenCore/PlaylistQueue.h>
#include <LumenCore/SidebandClient.h>
#include <LumenCore/TuiRenderer.h>
#include "lumencore_export.h"

#include <QProcess>
#include <QString>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace LumenCore {

struct PlaybackConfig
{
    std::string socketPath;
    std::string tokenHex;
    bool disableSideband = false;
    std::uint32_t ringSlots = 4;
    bool startSplitQueue = true;
    bool startTelemetryHud = true;
    bool startFullpane = false;
    bool loop = false;
};

/// Coordinates Afterglow sideband media transport, system ffmpeg decoders, audio output, and TUI state.
class LUMENCORE_EXPORT PlaybackSession
{
public:
    explicit PlaybackSession(PlaybackConfig config = {});
    ~PlaybackSession();
    PlaybackSession(const PlaybackSession&) = delete;
    PlaybackSession& operator=(const PlaybackSession&) = delete;

    void setStopCheck(std::function<bool()> stop);

    /// Connects to the sideband socket when configured, falling back cleanly if unavailable.
    bool connectSideband(std::string& statusOut);
    void disconnectSideband();

    void enqueuePath(const QString& path);
    bool openCurrentTrack();
    void stopDecoders();

    /// Advances playback, reads decoded video/audio chunks, drains server events, and returns updated TUI state.
    void tick();

    void togglePlayPause();
    void seekRelative(double deltaSec);
    void seekAbsolute(double targetSec);
    void nextChapter();
    void previousChapter();
    void cycleAudioTrack();
    void cycleSubtitleTrack();
    void adjustVolume(int deltaPercent);
    void toggleMute();
    void adjustSpeed(double delta);
    void resetSpeed();
    void cycleSpeed();
    bool toggleTransportMode();
    void toggleSplitQueue();
    void toggleTelemetryHud();
    void toggleFullpane();
    void nextTrack();
    void previousTrack();
    void setFilter(const QString& text);
    void setFilterEditing(bool editing);
    void moveQueueSelection(int delta);
    void activateSelectedQueueItem();
    bool handleMouseEvent(const SgrMouseEvent& ev, const HitLayout& layout);

    [[nodiscard]] bool isRunning() const noexcept
    {
        return m_running;
    }
    void requestQuit() noexcept
    {
        m_running = false;
    }

    [[nodiscard]] TuiState snapshotState() const;
    [[nodiscard]] std::string removePlacementSequences() const;

    /// Applies a server StreamEvent (exposed for deterministic unit tests).
    void handleStreamEvent(const SidebandClient::StreamEvent& event);

private:
    bool canDecodeVideo() const noexcept;
    bool setupVideoTransportForCurrentItem();
    void loadActiveSubtitleCues();
    void restartDecodersIfPlaying();
    bool startVideoDecoder(double startSec);
    bool startAudioDecoder(double startSec);
    void pumpVideoDecoder();
    void pumpAudioDecoder();
    void pumpServerEvents();
    void uploadNextQueueThumbnail();
    void computeTargetVideoSize(std::uint32_t& outW, std::uint32_t& outH, std::uint32_t maxCap = 1280u) const;

    PlaybackConfig m_config;
    SidebandClient m_client;
    VideoRingPool m_ringPool;
    AudioSpectrumAnalyzer m_spectrum;
    PlaylistQueue m_queue;

    std::unique_ptr<QProcess> m_videoProc;
    std::unique_ptr<QProcess> m_audioProc;
    std::unique_ptr<QProcess> m_audioSinkProc;
    std::vector<std::uint8_t> m_videoAccum;
    std::vector<char> m_audioRemainder;

    std::uint32_t m_streamId = 0;
    std::uint32_t m_mainImageId = 0;
    std::uint32_t m_poolId = 1;
    std::uint32_t m_v1VideoWidthPx = 0;
    std::uint32_t m_v1VideoHeightPx = 0;
    std::uint64_t m_nextFrameId = 1;

    bool m_running = true;
    bool m_playing = false;
    bool m_paneVisible = true;
    bool m_muted = false;
    bool m_preferV1Transport = false;
    int m_volumePercent = 100;
    double m_playbackSpeed = 1.0;
    double m_positionSec = 0.0;
    double m_durationSec = 0.0;
    int m_activeAudioTrack = 0;
    int m_activeSubtitleTrack = -1;
    QVector<SubtitleCue> m_subtitleCues;
    bool m_splitQueueOpen = true;
    bool m_telemetryHudOpen = true;
    bool m_fullpane = false;
    bool m_filterEditing = false;
    int m_selectedQueueRow = 0;
    std::string m_audioSinkName;
    QString m_statusMessage;

    TelemetrySnapshot m_telemetry;
    double m_uploadUsSum = 0.0;
    std::chrono::steady_clock::time_point m_lastTickTime = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_fpsWindowStart = std::chrono::steady_clock::now();
    std::uint64_t m_fpsWindowFrames = 0;
};

} // namespace LumenCore
