// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <LumenCore/AudioSpectrum.h>
#include <LumenCore/MediaProbe.h>
#include <LumenCore/PlaylistQueue.h>
#include <LumenCore/SidebandClient.h>
#include <LumenCore/SidebandProtocol.h>
#include "lumencore_export.h"

#include <QString>
#include <QVector>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace LumenCore {

struct CellRect
{
    int col = 1; // 1-based terminal column
    int row = 1; // 1-based terminal row
    int cols = 0;
    int rows = 0;
    bool operator==(const CellRect&) const = default;
    [[nodiscard]] bool contains(int testCol, int testRow) const noexcept
    {
        return cols > 0 && rows > 0 && testCol >= col && testCol < col + cols && testRow >= row && testRow < row + rows;
    }
};

struct SgrMouseEvent
{
    int button = 0; // 0=left, 1=middle, 2=right, 64=wheelUp, 65=wheelDown
    int col = 1; // 1-based terminal column
    int row = 1; // 1-based terminal row
    bool pressed = false;
    bool operator==(const SgrMouseEvent&) const = default;
};

struct QueueHitRect
{
    CellRect rect;
    int filteredRow = 0;
    bool operator==(const QueueHitRect&) const = default;
};

struct HitLayout
{
    CellRect timelineBarRect;
    CellRect btnPrevRect;
    CellRect btnSeekBackRect;
    CellRect btnPlayRect;
    CellRect btnSeekFwdRect;
    CellRect btnNextRect;
    CellRect btnSpeedRect;
    CellRect btnSubRect;
    CellRect btnAudioRect;
    CellRect btnVolRect;
    CellRect queuePanelRect;
    std::vector<QueueHitRect> queueCardRects;
};

struct PlacementOutput
{
    CellRect rect;
    Protocol::PlaceCommand command;
    bool operator==(const PlacementOutput&) const = default;
};

struct TuiState
{
    QString title;
    QString filename;
    QString subtitle;
    QString activeSubtitleText;
    bool playing = false;
    bool pausedByVisibility = false;
    bool muted = false;
    int volumePercent = 100;
    double playbackSpeed = 1.0;
    double positionSec = 0.0;
    double durationSec = 0.0;
    int activeAudioTrack = 0;
    int activeSubtitleTrack = -1;
    QVector<MediaTrack> audioTracks;
    QVector<MediaTrack> subtitleTracks;
    QVector<ChapterMark> chapters;

    bool fullpane = false;
    bool splitQueueOpen = true;
    bool telemetryHudOpen = true;
    bool filterEditing = false;
    QString filterText;
    int selectedQueueRow = 0;
    int currentQueueIndex = 0;
    QVector<QueueItem> queueItems;
    QVector<int> filteredQueueIndices;

    std::uint32_t mainImageId = 0;
    std::uint32_t mainPlacementId = 1;
    TelemetrySnapshot telemetry;
    std::array<float, AudioSpectrumAnalyzer::kBandCount> spectrumBands{};
    QString statusMessage;
};

struct TuiFrameOutput
{
    std::string ansiBytes;
    CellRect viewportRect;
    HitLayout hitLayout;
    std::vector<PlacementOutput> placements;
};

/// Pure ANSI/UTF-8 TUI layout and rendering engine with sideband placement geometry.
class LUMENCORE_EXPORT TuiRenderer
{
public:
    static constexpr int kMinCols = 40;
    static constexpr int kMinRows = 14;

    /// Computes a full ANSI frame plus exact OSC 24569 placement rectangles for the viewport and queue thumbnails.
    [[nodiscard]] static TuiFrameOutput renderFrame(const TuiState& state, int cols, int rows);

    /// Emits OSC 24569 a=remove sequences for any placement in @p previous not present in @p current.
    [[nodiscard]] static std::string formatStaleRemovals(const std::vector<PlacementOutput>& previous,
                                                         const std::vector<PlacementOutput>& current);

    /// Formats seconds as MM:SS or H:MM:SS.
    [[nodiscard]] static std::string formatTimestamp(double seconds);

    /// Renders a segmented chapter-marked progress bar of @p width columns.
    [[nodiscard]] static std::string renderTimelineBar(double positionSec, double durationSec,
                                                       const QVector<ChapterMark>& chapters, int width);

    /// Renders a single-row audio spectrum bar using Unicode block characters.
    [[nodiscard]] static std::string
    renderSpectrumBar(const std::array<float, AudioSpectrumAnalyzer::kBandCount>& bands);

    /// Renders a multi-row Braille dot-matrix audio spectrum across @p widthCols x @p heightRows cells.
    [[nodiscard]] static std::vector<std::string>
    renderSpectrumRows(const std::array<float, AudioSpectrumAnalyzer::kBandCount>& bands, int widthCols,
                       int heightRows);

    /// Parses an SGR 1006 CSI mouse body (`<Cb;Cx;CyM` or `<Cb;Cx;Cym`) without the leading `ESC [`.
    [[nodiscard]] static std::optional<SgrMouseEvent> parseSgrMouse(std::string_view csiBody);
};

} // namespace LumenCore
