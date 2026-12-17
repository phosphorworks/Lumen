// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/TuiRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace LumenCore {

namespace {

constexpr int kMaxRenderCols = 512;
constexpr int kMaxRenderRows = 256;

constexpr const char* kReset = "\x1b[0m";
constexpr const char* kBgBase = "\x1b[48;2;17;18;28m";
constexpr const char* kBgPanel = "\x1b[48;2;24;26;39m";
constexpr const char* kBgAccent = "\x1b[48;2;52;42;82m";
constexpr const char* kFgText = "\x1b[38;2;205;214;244m";
constexpr const char* kFgMuted = "\x1b[38;2;147;153;178m";
constexpr const char* kFgAccent = "\x1b[38;2;203;166;247m";
constexpr const char* kFgCyan = "\x1b[38;2;137;220;235m";
constexpr const char* kFgGreen = "\x1b[38;2;166;227;161m";
constexpr const char* kFgAmber = "\x1b[38;2;249;226;175m";
constexpr const char* kFgRose = "\x1b[38;2;243;139;168m";
constexpr const char* kBold = "\x1b[1m";

void moveCursor(std::string& out, int row, int col)
{
    out += "\x1b[" + std::to_string(std::max(1, row)) + ";" + std::to_string(std::max(1, col)) + "H";
}

/// Validates UTF-8 strictly and strips C0 (U+0000..001F), DEL (U+007F), and C1 (U+0080..009F) controls.
std::string fitText(const std::string& input, int maxCols)
{
    if (maxCols <= 0) {
        return {};
    }
    std::string out;
    int cols = 0;
    std::size_t i = 0;
    while (i < input.size() && cols < maxCols) {
        const auto b0 = static_cast<unsigned char>(input[i]);
        std::size_t step = 0;
        std::uint32_t cp = 0;
        if (b0 < 0x80u) {
            step = 1;
            cp = b0;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                cp = ((static_cast<std::uint32_t>(b0 & 0x1Fu)) << 6) | (b1 & 0x3Fu);
                if (cp >= 0x80u) {
                    step = 2;
                }
            }
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            const auto b2 = static_cast<unsigned char>(input[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                cp = ((static_cast<std::uint32_t>(b0 & 0x0Fu)) << 12) | ((static_cast<std::uint32_t>(b1 & 0x3Fu)) << 6)
                    | (b2 & 0x3Fu);
                if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                    step = 3;
                }
            }
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            const auto b2 = static_cast<unsigned char>(input[i + 2]);
            const auto b3 = static_cast<unsigned char>(input[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                cp = ((static_cast<std::uint32_t>(b0 & 0x07u)) << 18) | ((static_cast<std::uint32_t>(b1 & 0x3Fu)) << 12)
                    | ((static_cast<std::uint32_t>(b2 & 0x3Fu)) << 6) | (b3 & 0x3Fu);
                if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                    step = 4;
                }
            }
        }
        if (step == 0) {
            ++i;
            continue;
        }
        if (cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu)) {
            i += step;
            continue;
        }
        out.append(input, i, step);
        i += step;
        ++cols;
    }
    if (cols < maxCols) {
        out.append(static_cast<std::size_t>(maxCols - cols), ' ');
    }
    return out;
}

std::string repeatStr(const char* s, int count)
{
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += s;
    }
    return out;
}

std::string slotBadge(RingSlotState state)
{
    switch (state) {
    case RingSlotState::Free:
        return "FREE";
    case RingSlotState::Writing:
        return "WRIT";
    case RingSlotState::InFlight:
        return "FLY ";
    }
    return "FREE";
}

} // namespace

std::string TuiRenderer::formatTimestamp(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0) {
        seconds = 0.0;
    }
    seconds = std::min(seconds, 35999999.0);
    const auto total = static_cast<std::int64_t>(std::floor(seconds));
    const auto hrs = total / 3600;
    const auto mins = (total % 3600) / 60;
    const auto secs = total % 60;
    char buf[32];
    if (hrs > 0) {
        std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", static_cast<long long>(hrs), static_cast<long long>(mins),
                      static_cast<long long>(secs));
    } else {
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld", static_cast<long long>(mins), static_cast<long long>(secs));
    }
    return std::string(buf);
}

std::string TuiRenderer::renderTimelineBar(double positionSec, double durationSec, const QVector<ChapterMark>& chapters,
                                           int width)
{
    if (width <= 0) {
        return {};
    }
    const double ratio = (durationSec > 0.0) ? std::clamp(positionSec / durationSec, 0.0, 1.0) : 0.0;
    const int headCol = std::clamp(static_cast<int>(std::round(ratio * static_cast<double>(width - 1))), 0, width - 1);

    std::vector<bool> chapterCols(static_cast<std::size_t>(width), false);
    if (durationSec > 0.0) {
        for (const auto& ch : chapters) {
            const double cr = std::clamp(ch.startSec / durationSec, 0.0, 1.0);
            const int c = std::clamp(static_cast<int>(std::round(cr * static_cast<double>(width - 1))), 0, width - 1);
            chapterCols[static_cast<std::size_t>(c)] = true;
        }
    }

    std::string out;
    for (int i = 0; i < width; ++i) {
        if (i == headCol) {
            out += kFgAccent;
            out += "●";
        } else if (chapterCols[static_cast<std::size_t>(i)]) {
            out += (i < headCol) ? kFgCyan : kFgAmber;
            out += "◆";
        } else if (i < headCol) {
            out += kFgCyan;
            out += "━";
        } else {
            out += kFgMuted;
            out += "─";
        }
    }
    return out;
}

std::string TuiRenderer::renderSpectrumBar(const std::array<float, AudioSpectrumAnalyzer::kBandCount>& bands)
{
    static constexpr const char* kBlocks[9] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string out;
    for (std::size_t i = 0; i < bands.size(); ++i) {
        const float v = std::clamp(bands[i], 0.0f, 1.0f);
        const int idx = std::clamp(static_cast<int>(std::round(v * 8.0f)), 0, 8);
        if (idx >= 7) {
            out += kFgRose;
        } else if (idx >= 4) {
            out += kFgAccent;
        } else {
            out += kFgCyan;
        }
        out += kBlocks[idx];
    }
    return out;
}

std::string TuiRenderer::formatStaleRemovals(const std::vector<PlacementOutput>& previous,
                                             const std::vector<PlacementOutput>& current)
{
    std::string out;
    for (const auto& prev : previous) {
        const bool stillPresent = std::any_of(current.begin(), current.end(), [&](const PlacementOutput& cur) {
            return cur.command.imageId == prev.command.imageId && cur.command.placementId == prev.command.placementId;
        });
        if (!stillPresent) {
            out += Protocol::formatRemove(Protocol::RemoveCommand{prev.command.imageId, prev.command.placementId});
        }
    }
    return out;
}

TuiFrameOutput TuiRenderer::renderFrame(const TuiState& state, int cols, int rows)
{
    TuiFrameOutput frame;
    if (cols < kMinCols || rows < kMinRows) {
        const int w = std::max(1, std::min(cols, kMaxRenderCols));
        const int h = std::max(1, std::min(rows, kMaxRenderRows));
        std::string& out = frame.ansiBytes;
        out += "\x1b[?25l";
        for (int r = 1; r <= h; ++r) {
            moveCursor(out, r, 1);
            out += kBgBase;
            out += kFgAmber;
            out += (r == 1) ? fitText("Lumen: terminal too small (min 40x14)", w)
                            : std::string(static_cast<std::size_t>(w), ' ');
            out += kReset;
        }
        return frame;
    }

    const int w = std::clamp(cols, kMinCols, kMaxRenderCols);
    const int h = std::clamp(rows, kMinRows, kMaxRenderRows);
    std::string& out = frame.ansiBytes;
    out.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);

    out += "\x1b[?25l";
    out += kBgBase;
    out += kFgText;

    // 1. Top Header Bar (row 1), padded to exact terminal width w
    moveCursor(out, 1, 1);
    out += kBgPanel;
    out += kBold;
    out += kFgAccent;
    const std::string brand = " LUMEN ";
    out += brand;
    out += kReset;
    out += kBgPanel;
    out += kFgText;

    std::string modeBadge = "Fallback TUI";
    const char* modeColor = kFgAmber;
    if (state.telemetry.connected) {
        if (state.telemetry.usingRingPool) {
            modeBadge = "v2 Ring Pool";
            modeColor = kFgGreen;
        } else {
            modeBadge = "v1 Sideband";
            modeColor = kFgCyan;
        }
    }
    const std::string titleText = state.title.isEmpty() ? std::string("No media loaded") : state.title.toStdString();
    const std::string playLabel = state.pausedByVisibility ? "HIDDEN" : (state.playing ? "PLAY" : "PAUSE");
    const std::string rightBadges = "[" + modeBadge + "] [" + playLabel + "] ";
    const int titleCols = std::max(1, w - static_cast<int>(brand.size()) - static_cast<int>(rightBadges.size()));
    out += fitText(" " + titleText, titleCols);
    out += modeColor;
    out += "[" + modeBadge + "] ";
    out += state.pausedByVisibility ? kFgAmber : (state.playing ? kFgGreen : kFgMuted);
    out += "[" + playLabel + "] ";
    out += kReset;

    // 2. Main Area (rows 2 .. h - 4)
    const int bodyTop = 2;
    const int bodyHeight = std::max(4, h - 5);
    const bool showSidebar = state.splitQueueOpen && w >= 68;
    const int sidebarWidth = showSidebar ? std::clamp(w / 3, 26, 44) : 0;
    const int viewWidth = showSidebar ? (w - sidebarWidth - 1) : w;

    frame.viewportRect = CellRect{2, bodyTop + 1, std::max(4, viewWidth - 2), std::max(2, bodyHeight - 2)};

    for (int r = 0; r < bodyHeight; ++r) {
        moveCursor(out, bodyTop + r, 1);
        out += kBgBase;
        if (r == 0) {
            out += kFgMuted;
            out += "╭" + repeatStr("─", std::max(0, viewWidth - 2)) + "╮";
        } else if (r == bodyHeight - 1) {
            out += kFgMuted;
            out += "╰" + repeatStr("─", std::max(0, viewWidth - 2)) + "╯";
        } else {
            out += kFgMuted;
            out += "│";
            out += kFgText;
            out += std::string(static_cast<std::size_t>(std::max(0, viewWidth - 2)), ' ');
            out += kFgMuted;
            out += "│";
        }
        if (showSidebar) {
            // Clear the 1-column gutter between the viewport and the queue sidebar.
            out += kBgBase;
            out += " ";
        }
    }

    if (state.telemetry.connected && state.mainImageId != 0) {
        Protocol::PlaceCommand place;
        place.imageId = state.mainImageId;
        place.cols = frame.viewportRect.cols;
        place.rows = frame.viewportRect.rows;
        place.placementId = state.mainPlacementId;
        place.zIndex = 0;
        place.moveCursor = false;
        frame.placements.push_back(PlacementOutput{frame.viewportRect, place});
    } else {
        const int midRow = bodyTop + bodyHeight / 2;
        const int innerW = std::max(4, viewWidth - 4);
        moveCursor(out, std::max(bodyTop + 1, midRow - 1), 3);
        out += kBgBase;
        out += kBold;
        out += kFgCyan;
        out += fitText(titleText, innerW);
        moveCursor(out, midRow, 3);
        out += kReset;
        out += kBgBase;
        out += kFgMuted;
        const std::string sub = state.subtitle.isEmpty() ? "Standalone terminal fallback mode (no sideband socket)"
                                                         : state.subtitle.toStdString();
        out += fitText(sub, innerW);
        if (midRow + 1 < bodyTop + bodyHeight - 1) {
            moveCursor(out, midRow + 1, 3);
            out += renderSpectrumBar(state.spectrumBands);
        }
    }

    // 3. Optional Protocol Telemetry HUD overlay
    if (state.telemetryHudOpen && viewWidth >= 34 && bodyHeight >= 8) {
        const int hudW = std::min(viewWidth - 4, 42);
        const int hudX = std::max(3, viewWidth - hudW - 1);
        const int hudY = bodyTop + 1;
        std::vector<std::string> hudLines;
        hudLines.push_back("PROTOCOL TELEMETRY HUD");
        std::string capsStr;
        if ((state.telemetry.transportFlags & Protocol::TransportFlag::kPool) != 0) {
            capsStr += "POOL ";
        }
        if ((state.telemetry.transportFlags & Protocol::TransportFlag::kMemfd) != 0) {
            capsStr += "MEMFD ";
        }
        if ((state.telemetry.transportFlags & Protocol::TransportFlag::kInline) != 0) {
            capsStr += "INLINE";
        }
        if (capsStr.empty()) {
            capsStr = "NONE";
        }
        hudLines.push_back("Caps: " + capsStr);
        char statBuf[96];
        std::snprintf(statBuf, sizeof(statBuf), "FPS: %.1f  Drop: %llu  V1: %u", state.telemetry.currentFps,
                      static_cast<unsigned long long>(state.telemetry.framesDropped),
                      state.telemetry.v1ThumbnailsUploaded);
        hudLines.push_back(statBuf);
        std::snprintf(statBuf, sizeof(statBuf), "Upload: %.0f us (avg %.0f us)", state.telemetry.lastUploadUs,
                      state.telemetry.avgUploadUs);
        hudLines.push_back(statBuf);
        hudLines.push_back(std::string("Visibility: ") + (state.telemetry.paneVisible ? "VISIBLE" : "HIDDEN"));
        std::string slotsLine = "Slots:";
        for (const auto& s : state.telemetry.ringSlots) {
            slotsLine += " [" + slotBadge(s.state) + "]";
        }
        if (state.telemetry.ringSlots.empty()) {
            slotsLine += " [none]";
        }
        hudLines.push_back(slotsLine);

        const int maxHudRows = std::min<int>(static_cast<int>(hudLines.size()), bodyHeight - 2);
        for (int i = 0; i < maxHudRows; ++i) {
            moveCursor(out, hudY + i, hudX);
            out += kBgPanel;
            out += (i == 0) ? kFgAccent : kFgText;
            if (i == 0) {
                out += kBold;
            }
            out += fitText(" " + hudLines[static_cast<std::size_t>(i)], hudW);
            out += kReset;
        }
    }

    // 4. Optional Split-Pane Filterable Queue Sidebar with v1 Thumbnail Slots
    if (showSidebar) {
        const int sx = viewWidth + 2;
        for (int r = 0; r < bodyHeight; ++r) {
            moveCursor(out, bodyTop + r, sx);
            out += kBgPanel;
            if (r == 0) {
                out += kBold;
                out += kFgAccent;
                out += fitText(" Queue (" + std::to_string(state.filteredQueueIndices.size()) + ")", sidebarWidth);
                out += kReset;
            } else if (r == 1) {
                out += state.filterEditing ? kFgCyan : kFgMuted;
                const std::string filt = " / " + state.filterText.toStdString() + (state.filterEditing ? "_" : "");
                out += fitText(filt, sidebarWidth);
            } else {
                const int itemRow = r - 2;
                if (itemRow < static_cast<int>(state.filteredQueueIndices.size())) {
                    const int origIdx = state.filteredQueueIndices[itemRow];
                    const bool isCur = (origIdx == state.currentQueueIndex);
                    const bool isSel = (itemRow == state.selectedQueueRow);
                    const QString itemTitle = (origIdx >= 0 && origIdx < static_cast<int>(state.queueItems.size()))
                        ? state.queueItems[origIdx].title
                        : QString();
                    const std::uint32_t thumbId = (origIdx >= 0 && origIdx < static_cast<int>(state.queueItems.size()))
                        ? state.queueItems[origIdx].thumbnailImageId
                        : 0u;
                    out += isSel ? kBgAccent : kBgPanel;
                    out += isCur ? kFgGreen : kFgText;
                    const std::string prefix = isCur ? " ▶ " : "   ";
                    if (state.telemetry.connected && thumbId != 0 && sidebarWidth >= 16) {
                        out += "  ";
                        out += fitText(prefix + itemTitle.toStdString(), sidebarWidth - 2);
                        Protocol::PlaceCommand thumbPlace;
                        thumbPlace.imageId = thumbId;
                        thumbPlace.cols = 2;
                        thumbPlace.rows = 1;
                        thumbPlace.placementId = 1000u + static_cast<std::uint32_t>(itemRow);
                        thumbPlace.zIndex = 1;
                        thumbPlace.moveCursor = false;
                        frame.placements.push_back(PlacementOutput{CellRect{sx, bodyTop + r, 2, 1}, thumbPlace});
                    } else {
                        out += fitText(prefix + itemTitle.toStdString(), sidebarWidth);
                    }
                    out += kReset;
                } else {
                    out += std::string(static_cast<std::size_t>(sidebarWidth), ' ');
                }
            }
        }
    }

    // 5. Bottom Transport Chrome (rows h-3 .. h), each row padded to exact width w
    const int timelineRow = h - 3;
    const int controlsRow = h - 2;
    const int tracksRow = h - 1;
    const int hintsRow = h;

    moveCursor(out, timelineRow, 1);
    out += kBgPanel;
    const std::string curTs = formatTimestamp(state.positionSec);
    const std::string durTs = formatTimestamp(state.durationSec);
    const int tsTotal = static_cast<int>(curTs.size() + durTs.size()) + 4;
    const int barW = std::max(1, w - tsTotal);
    out += kFgText;
    out += " " + curTs + " ";
    out += renderTimelineBar(state.positionSec, state.durationSec, state.chapters, barW);
    out += kFgMuted;
    out += " " + durTs + " ";
    out += kReset;

    moveCursor(out, controlsRow, 1);
    out += kBgPanel;
    const int chIdx = PlaylistQueue::chapterIndexAt(state.chapters, state.positionSec);
    const std::string chTitle = (chIdx >= 0 && chIdx < static_cast<int>(state.chapters.size()))
        ? ("Ch " + std::to_string(chIdx + 1) + ": " + state.chapters[chIdx].title.toStdString())
        : "No chapters";
    const std::string volStr =
        state.muted ? "Vol MUTE" : ("Vol " + std::to_string(std::clamp(state.volumePercent, 0, 150)) + "%");
    const int specCols = static_cast<int>(AudioSpectrumAnalyzer::kBandCount);
    const int rightSpecW = 1 + specCols + 2 + static_cast<int>(volStr.size()) + 1;
    const int leftW = std::max(1, w - rightSpecW);
    out += kFgCyan;
    out += fitText(" " + chTitle, leftW);
    out += " ";
    out += renderSpectrumBar(state.spectrumBands);
    out += kFgText;
    out += "  " + volStr + " ";
    out += kReset;

    moveCursor(out, tracksRow, 1);
    out += kBgBase;
    std::string audioLbl = "Audio: none";
    if (state.activeAudioTrack >= 0 && state.activeAudioTrack < static_cast<int>(state.audioTracks.size())) {
        const auto& t = state.audioTracks[state.activeAudioTrack];
        audioLbl = "Audio: " + (t.language.isEmpty() ? t.codec.toStdString() : t.language.toStdString());
    }
    std::string subLbl = "Sub: off";
    if (state.activeSubtitleTrack >= 0 && state.activeSubtitleTrack < static_cast<int>(state.subtitleTracks.size())) {
        const auto& t = state.subtitleTracks[state.activeSubtitleTrack];
        subLbl = "Sub: " + (t.language.isEmpty() ? t.codec.toStdString() : t.language.toStdString());
    }
    std::string trackLine = " " + audioLbl + "  |  " + subLbl;
    if (!state.statusMessage.isEmpty()) {
        trackLine += "  |  " + state.statusMessage.toStdString();
    }
    out += kFgMuted;
    out += fitText(trackLine, w);
    out += kReset;

    moveCursor(out, hintsRow, 1);
    out += kBgPanel;
    out += kFgMuted;
    out += fitText(" Space Play/Pause  Left/Right Seek  [/] Chapter  a/s Tracks  v Queue  / Filter  t HUD  q Quit", w);
    out += kReset;

    for (const auto& p : frame.placements) {
        moveCursor(out, p.rect.row, p.rect.col);
        out += Protocol::formatPlace(p.command);
    }
    return frame;
}

} // namespace LumenCore
