// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "lumencore_export.h"

#include <QByteArray>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace LumenCore {

enum class TrackKind : std::uint8_t {
    Video = 0,
    Audio = 1,
    Subtitle = 2,
};

struct MediaTrack
{
    int streamIndex = -1;
    TrackKind kind = TrackKind::Audio;
    QString codec;
    QString language;
    QString title;
    int channels = 0;
    int sampleRate = 0;
    bool isDefault = false;
    bool operator==(const MediaTrack&) const = default;
};

struct ChapterMark
{
    double startSec = 0.0;
    double endSec = 0.0;
    QString title;
    bool operator==(const ChapterMark&) const = default;
};

struct SubtitleCue
{
    double startSec = 0.0;
    double endSec = 0.0;
    QString text;
    bool operator==(const SubtitleCue&) const = default;
};

struct MediaInfo
{
    QString path;
    QString title;
    QString artist;
    QString album;
    double durationSec = 0.0;
    std::uint32_t widthPx = 0;
    std::uint32_t heightPx = 0;
    double fps = 0.0;
    QString videoCodec;
    QString pixelFormat;
    int bitDepth = 8;
    bool hasVideo = false;
    bool hasAudio = false;
    bool hasAttachedCover = false;
    QVector<MediaTrack> videoTracks;
    QVector<MediaTrack> audioTracks;
    QVector<MediaTrack> subtitleTracks;
    QVector<ChapterMark> chapters;
};

/// Parses JSON output from `ffprobe -print_format json -show_format -show_streams -show_chapters`.
LUMENCORE_EXPORT std::optional<MediaInfo> parseFfprobeJson(const QByteArray& jsonBytes, const QString& sourcePath = {});

/// Probes a local media file using system `ffprobe`. Returns nullopt when ffprobe is absent or fails.
LUMENCORE_EXPORT std::optional<MediaInfo> probeMediaFile(const QString& filePath, int timeoutMs = 5000,
                                                         QString* errorOut = nullptr);

/// Extracts a PNG thumbnail or attached cover art via system `ffmpeg`.
LUMENCORE_EXPORT QByteArray extractThumbnailPng(const QString& filePath, std::uint32_t maxWidthPx = 320,
                                                std::uint32_t maxHeightPx = 180, double seekSec = 2.0,
                                                int timeoutMs = 8000);

/// Parses WebVTT cue text into sorted SubtitleCue entries with formatting tags stripped.
LUMENCORE_EXPORT QVector<SubtitleCue> parseWebVtt(const QByteArray& vttBytes);

/// Extracts a text subtitle stream as WebVTT via system `ffmpeg` and parses its cues.
LUMENCORE_EXPORT QVector<SubtitleCue> extractSubtitlesVtt(const QString& filePath, int streamIndex,
                                                          int timeoutMs = 4000);

/// Returns the active subtitle cue text at @p positionSec, or an empty string if none is active.
LUMENCORE_EXPORT QString activeSubtitleAt(const QVector<SubtitleCue>& cues, double positionSec);

} // namespace LumenCore
