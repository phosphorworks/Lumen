// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/TuiRenderer.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string_view>

namespace LumenCore {

namespace {

constexpr int kMaxRenderCols = 512;
constexpr int kMaxRenderRows = 256;

// Afterglow obsidian + cyan/mint/amber/magenta TUI palette.
constexpr const char* kReset = "\x1b[0m";
constexpr const char* kBold = "\x1b[1m";
constexpr const char* kBgBase = "\x1b[48;2;8;11;18m";
constexpr const char* kBgCard = "\x1b[48;2;14;19;32m";
constexpr const char* kBgCardActive = "\x1b[48;2;19;35;56m";
constexpr const char* kBgPillDark = "\x1b[48;2;16;23;38m";
constexpr const char* kBgPlayPill = "\x1b[48;2;16;43;38m";

constexpr const char* kFgBorder = "\x1b[38;2;37;55;82m";
constexpr const char* kFgBorderCyan = "\x1b[38;2;56;182;232m";
constexpr const char* kFgText = "\x1b[38;2;226;234;246m";
constexpr const char* kFgMuted = "\x1b[38;2;110;129;158m";
constexpr const char* kFgCyan = "\x1b[38;2;79;209;255m";
constexpr const char* kFgGreen = "\x1b[38;2;76;229;165m";
constexpr const char* kFgAmber = "\x1b[38;2;242;190;92m";
constexpr const char* kFgMagenta = "\x1b[38;2;226;103;184m";

void moveCursor(std::string& out, int row, int col)
{
    out += "\x1b[" + std::to_string(std::max(1, row)) + ";" + std::to_string(std::max(1, col)) + "H";
}

/// Locale-independent terminal cell width: -1 strips control/format/combining, 2 for wide CJK/emoji, else 1.
int codepointDisplayWidth(std::uint32_t cp) noexcept
{
    if (cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu)) {
        return -1;
    }
    // Strip zero-width format, soft hyphen, BiDi override/isolate controls, and combining marks.
    if (cp == 0x00ADu || cp == 0x061Cu || (cp >= 0x0300u && cp <= 0x036Fu) || (cp >= 0x1AB0u && cp <= 0x1AFFu)
        || (cp >= 0x1DC0u && cp <= 0x1DFFu) || (cp >= 0x200Bu && cp <= 0x200Fu) || (cp >= 0x202Au && cp <= 0x202Eu)
        || (cp >= 0x2060u && cp <= 0x206Fu) || (cp >= 0x20D0u && cp <= 0x20FFu) || (cp >= 0xFE00u && cp <= 0xFE0Fu)
        || (cp >= 0xFE20u && cp <= 0xFE2Fu) || cp == 0xFEFFu || (cp >= 0xFFF9u && cp <= 0xFFFBu)
        || (cp >= 0xE0100u && cp <= 0xE01EFu)) {
        return -1;
    }
    // East Asian Wide / Fullwidth and emoji blocks occupy 2 terminal columns.
    if ((cp >= 0x1100u && cp <= 0x115Fu) || cp == 0x2329u || cp == 0x232Au || (cp >= 0x2E80u && cp <= 0x303Eu)
        || (cp >= 0x3040u && cp <= 0xA4CFu) || (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0xF900u && cp <= 0xFAFFu)
        || (cp >= 0xFE10u && cp <= 0xFE19u) || (cp >= 0xFE30u && cp <= 0xFE6Fu) || (cp >= 0xFF00u && cp <= 0xFF60u)
        || (cp >= 0xFFE0u && cp <= 0xFFE6u) || (cp >= 0x1F300u && cp <= 0x1FAFFu)
        || (cp >= 0x20000u && cp <= 0x3FFFDu)) {
        return 2;
    }
    return 1;
}

/// Validates UTF-8 strictly, strips C0/DEL/C1/BiDi/combining controls, and fits within @p maxCols terminal cells.
std::string sanitizeAndTrim(std::string_view input, int maxCols, int* outCols = nullptr)
{
    if (maxCols <= 0) {
        if (outCols) {
            *outCols = 0;
        }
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
        const int cw = codepointDisplayWidth(cp);
        if (cw < 0) {
            i += step;
            continue;
        }
        if (cols + cw > maxCols) {
            break;
        }
        out.append(input.data() + i, step);
        i += step;
        cols += cw;
    }
    if (outCols) {
        *outCols = cols;
    }
    return out;
}

/// Validates UTF-8 strictly, strips controls, and pads with spaces to exact @p maxCols terminal cells.
std::string fitText(std::string_view input, int maxCols)
{
    int cols = 0;
    std::string out = sanitizeAndTrim(input, maxCols, &cols);
    if (cols < maxCols) {
        out.append(static_cast<std::size_t>(maxCols - cols), ' ');
    }
    return out;
}

/// Validates UTF-8 strictly, strips controls, and appends an ellipsis when truncated.
std::string fitTextEllipsis(std::string_view input, int maxCols)
{
    if (maxCols <= 0) {
        return {};
    }
    int fullCols = 0;
    (void)sanitizeAndTrim(input, maxCols + 2, &fullCols);
    if (fullCols <= maxCols) {
        return fitText(input, maxCols);
    }
    if (maxCols == 1) {
        return "…";
    }
    int cutCols = 0;
    std::string out = sanitizeAndTrim(input, maxCols - 1, &cutCols);
    out += "…";
    if (cutCols + 1 < maxCols) {
        out.append(static_cast<std::size_t>(maxCols - cutCols - 1), ' ');
    }
    return out;
}

/// Picks the first candidate string that fits completely within @p maxCols, or empty if none fits.
std::string pickFitting(int maxCols, std::initializer_list<std::string_view> candidates)
{
    if (maxCols <= 0) {
        return {};
    }
    for (std::string_view cand : candidates) {
        if (cand.empty()) {
            continue;
        }
        int cols = 0;
        const std::string clean = sanitizeAndTrim(cand, maxCols + 2, &cols);
        if (cols <= maxCols) {
            return clean;
        }
    }
    return {};
}

std::string repeatStr(const char* s, int count)
{
    std::string out;
    if (count <= 0) {
        return out;
    }
    for (int i = 0; i < count; ++i) {
        out += s;
    }
    return out;
}

/// Locale-independent ASCII uppercase helper that leaves non-ASCII UTF-8 bytes untouched.
std::string upperAscii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c >= 'a' && c <= 'z') {
            out.push_back(static_cast<char>(c - ('a' - 'A')));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string formatChannels(int ch)
{
    if (ch == 6) {
        return "5.1";
    }
    if (ch == 8) {
        return "7.1";
    }
    if (ch == 2) {
        return "2.0";
    }
    if (ch == 1) {
        return "1.0";
    }
    if (ch > 0) {
        return std::to_string(ch) + "ch";
    }
    return {};
}

std::string formatFpsShort(double fps)
{
    if (!std::isfinite(fps) || fps <= 0.0 || fps > 1000.0) {
        return {};
    }
    char buf[32];
    const double nearest = std::round(fps);
    if (std::abs(fps - nearest) < 0.05) {
        std::snprintf(buf, sizeof(buf), "%.0f", nearest);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", fps);
    }
    return std::string(buf);
}

std::string formatMiB(std::uint64_t bytes)
{
    char buf[32];
    const double mib = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mib >= 10.0) {
        std::snprintf(buf, sizeof(buf), "%.1f MiB", mib);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f MiB", mib);
    }
    return std::string(buf);
}

std::string formatQueueMeta(const QueueItem& item, int maxCols)
{
    std::string out = TuiRenderer::formatTimestamp(item.durationSec);
    if (!item.metadata.videoCodec.isEmpty()) {
        std::string full = out + " · " + upperAscii(item.metadata.videoCodec.toStdString());
        if (item.metadata.heightPx > 0) {
            const std::string res = " " + std::to_string(item.metadata.heightPx) + "p";
            const bool validFps =
                std::isfinite(item.metadata.fps) && item.metadata.fps > 1.0 && item.metadata.fps <= 1000.0;
            const std::string withFps =
                validFps ? (res + std::to_string(static_cast<int>(std::round(item.metadata.fps)))) : res;
            int colsWithFps = 0;
            (void)sanitizeAndTrim(full + withFps, maxCols + 2, &colsWithFps);
            full += (colsWithFps <= maxCols) ? withFps : res;
        }
        return full;
    }
    if (!item.metadata.audioTracks.isEmpty()) {
        const auto& a = item.metadata.audioTracks.first();
        if (!a.codec.isEmpty()) {
            out += " · " + upperAscii(a.codec.toStdString());
        }
        if (a.sampleRate > 0) {
            out += " " + std::to_string(a.sampleRate / 1000) + "kHz";
        }
    }
    return out;
}

/// Draws a rounded card frame with optional left and right header titles on the top border.
void drawCard(std::string& out, int row, int col, int width, int height, const char* borderColor, const char* bgColor,
              std::string_view leftTitle, std::string_view rightTitle, const char* leftColor = kFgCyan,
              const char* rightColor = kFgMuted, std::string_view shortRightTitle = {})
{
    if (width < 2 || height < 2) {
        return;
    }
    const int innerW = width - 2;

    moveCursor(out, row, col);
    out += bgColor;
    out += borderColor;
    out += "╭";

    int leftLen = 0;
    int rightLen = 0;
    std::string cleanLeft;
    std::string cleanRight;

    const int maxLeft = std::max(0, innerW - 4);
    if (!leftTitle.empty() && maxLeft > 0) {
        cleanLeft = sanitizeAndTrim(leftTitle, maxLeft, &leftLen);
    }
    const int usedLeft = (leftLen > 0) ? (leftLen + 3) : 0;
    const int availRight = innerW - usedLeft - 4;
    if (availRight >= 4) {
        cleanRight = pickFitting(availRight, {rightTitle, shortRightTitle});
        if (!cleanRight.empty()) {
            (void)sanitizeAndTrim(cleanRight, availRight, &rightLen);
        }
    }
    const int usedRight = (rightLen > 0) ? (rightLen + 3) : 0;
    const int dashCount = std::max(0, innerW - usedLeft - usedRight);

    if (leftLen > 0) {
        out += "─ ";
        out += kBold;
        out += leftColor;
        out += cleanLeft;
        out += kReset;
        out += bgColor;
        out += borderColor;
        out += " ";
    }
    out += repeatStr("─", dashCount);
    if (rightLen > 0) {
        out += " ";
        out += rightColor;
        out += cleanRight;
        out += borderColor;
        out += " ─";
    }
    out += "╮";
    out += kReset;

    const std::string blankInner(static_cast<std::size_t>(innerW), ' ');
    for (int r = 1; r < height - 1; ++r) {
        moveCursor(out, row + r, col);
        out += bgColor;
        out += borderColor;
        out += "│";
        out += kFgText;
        out += blankInner;
        out += borderColor;
        out += "│";
        out += kReset;
    }

    moveCursor(out, row + height - 1, col);
    out += bgColor;
    out += borderColor;
    out += "╰";
    out += repeatStr("─", innerW);
    out += "╯";
    out += kReset;
}

const char* slotStateColor(RingSlotState st, bool isFirstInFlight)
{
    switch (st) {
    case RingSlotState::InFlight:
        return isFirstInFlight ? kFgCyan : kFgGreen;
    case RingSlotState::Writing:
        return kFgAmber;
    case RingSlotState::Free:
        return kFgMuted;
    }
    return kFgMuted;
}

const char* slotStateLabel(RingSlotState st, bool isFirstInFlight)
{
    switch (st) {
    case RingSlotState::InFlight:
        return isFirstInFlight ? "GPU" : "RDY";
    case RingSlotState::Writing:
        return "DEC";
    case RingSlotState::Free:
        return "FREE";
    }
    return "FREE";
}

struct RgbColor
{
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    bool operator==(const RgbColor& other) const noexcept = default;
};

/// Smoothly interpolates a 24-bit RGB gradient from cyan through blue and violet to magenta.
RgbColor spectrumGradientRgb(int col, int totalCols, double rowHeightRatio)
{
    struct Stop
    {
        double t;
        double r;
        double g;
        double b;
    };
    static constexpr Stop kStops[5] = {
        {0.00, 56.0, 228.0, 255.0},  {0.28, 74.0, 178.0, 255.0},  {0.56, 126.0, 134.0, 255.0},
        {0.80, 184.0, 110.0, 238.0}, {1.00, 234.0, 102.0, 186.0},
    };
    const double t =
        (totalCols > 1) ? std::clamp(static_cast<double>(col) / static_cast<double>(totalCols - 1), 0.0, 1.0) : 0.0;
    double r = kStops[4].r;
    double g = kStops[4].g;
    double b = kStops[4].b;
    for (int i = 0; i < 4; ++i) {
        if (t <= kStops[i + 1].t) {
            const double span = kStops[i + 1].t - kStops[i].t;
            const double u = (span > 0.0) ? ((t - kStops[i].t) / span) : 0.0;
            r = kStops[i].r + (kStops[i + 1].r - kStops[i].r) * u;
            g = kStops[i].g + (kStops[i + 1].g - kStops[i].g) * u;
            b = kStops[i].b + (kStops[i + 1].b - kStops[i].b) * u;
            break;
        }
    }
    const double hRatio = std::isfinite(rowHeightRatio) ? std::clamp(rowHeightRatio, 0.0, 1.0) : 0.0;
    const double lum = 0.84 + 0.20 * hRatio;
    const double peakLift = 14.0 * hRatio * hRatio;
    return RgbColor{
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(r * lum + peakLift)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(g * lum + peakLift)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(b * lum + peakLift)), 0, 255)),
    };
}

void appendRgbFg(std::string& out, RgbColor c)
{
    char buf[24];
    const int n = std::snprintf(buf, sizeof(buf), "\x1b[38;2;%u;%u;%um", static_cast<unsigned>(c.r),
                                static_cast<unsigned>(c.g), static_cast<unsigned>(c.b));
    if (n > 0 && static_cast<std::size_t>(n) < sizeof(buf)) {
        out.append(buf, static_cast<std::size_t>(n));
    }
}

/// Encodes a 2x4 Braille cell (UTF-8 U+2800..U+28FF) from left/right dot counts (0..4 from bottom).
std::string brailleCell(int leftDots, int rightDots)
{
    static constexpr std::uint8_t kLeftMasks[5] = {0x00, 0x40, 0x44, 0x46, 0x47};
    static constexpr std::uint8_t kRightMasks[5] = {0x00, 0x80, 0xA0, 0xB0, 0xB8};
    const int l = std::clamp(leftDots, 0, 4);
    const int r = std::clamp(rightDots, 0, 4);
    const std::uint32_t cp = 0x2800u | static_cast<std::uint32_t>(kLeftMasks[l] | kRightMasks[r]);
    std::string out(3, '\0');
    out[0] = static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu));
    out[1] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
    out[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
    return out;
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
    const int safeWidth = std::min(width, kMaxRenderCols);
    const bool validDur = std::isfinite(durationSec) && durationSec > 0.0;
    const double safePos = std::isfinite(positionSec) ? positionSec : 0.0;
    const double ratio = validDur ? std::clamp(safePos / durationSec, 0.0, 1.0) : 0.0;
    const int headCol =
        std::clamp(static_cast<int>(std::round(ratio * static_cast<double>(safeWidth - 1))), 0, safeWidth - 1);

    std::vector<bool> chapterCols(static_cast<std::size_t>(safeWidth), false);
    if (validDur) {
        for (const auto& ch : chapters) {
            if (!std::isfinite(ch.startSec) || ch.startSec <= 0.0 || ch.startSec >= durationSec) {
                continue;
            }
            const double cr = std::clamp(ch.startSec / durationSec, 0.0, 1.0);
            const int c =
                std::clamp(static_cast<int>(std::round(cr * static_cast<double>(safeWidth - 1))), 0, safeWidth - 1);
            chapterCols[static_cast<std::size_t>(c)] = true;
        }
    }

    std::string out;
    for (int i = 0; i < safeWidth; ++i) {
        if (i == headCol) {
            out += kFgText;
            out += "●";
        } else if (chapterCols[static_cast<std::size_t>(i)]) {
            out += kFgBorder;
            out += "▏";
        } else if (i < headCol) {
            out += kFgCyan;
            out += "━";
        } else {
            out += kFgBorder;
            out += "─";
        }
    }
    return out;
}

std::string TuiRenderer::renderSpectrumBar(const std::array<float, AudioSpectrumAnalyzer::kBandCount>& bands)
{
    static constexpr const char* kBlocks[9] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string out;
    const int total = static_cast<int>(bands.size());
    out.reserve(static_cast<std::size_t>(total) * 24u);
    RgbColor lastColor{};
    bool hasColor = false;
    for (int i = 0; i < total; ++i) {
        const float raw = bands[static_cast<std::size_t>(i)];
        const float v = std::isfinite(raw) ? std::clamp(raw, 0.0f, 1.0f) : 0.0f;
        const int idx = std::clamp(static_cast<int>(std::lround(v * 8.0f)), 0, 8);
        if (idx == 0) {
            out += ' ';
        } else {
            const RgbColor rgb = spectrumGradientRgb(i, total, static_cast<double>(v));
            if (!hasColor || rgb != lastColor) {
                appendRgbFg(out, rgb);
                lastColor = rgb;
                hasColor = true;
            }
            out += kBlocks[idx];
        }
    }
    return out;
}

std::vector<std::string>
TuiRenderer::renderSpectrumRows(const std::array<float, AudioSpectrumAnalyzer::kBandCount>& bands, int widthCols,
                                int heightRows)
{
    std::vector<std::string> rows;
    if (widthCols <= 0 || heightRows <= 0) {
        return rows;
    }
    const int safeCols = std::min(widthCols, kMaxRenderCols);
    const int safeRows = std::min(heightRows, kMaxRenderRows);
    const int totalDotRows = safeRows * 4;

    std::vector<int> barDotHeights(static_cast<std::size_t>(safeCols), 0);
    for (int c = 0; c < safeCols; ++c) {
        const double pos = (safeCols > 1)
            ? (static_cast<double>(c) * static_cast<double>(bands.size() - 1u)) / static_cast<double>(safeCols - 1)
            : 0.0;
        const auto lo = static_cast<std::size_t>(std::floor(pos));
        const auto hi = std::min(bands.size() - 1u, lo + 1u);
        const double frac = pos - static_cast<double>(lo);
        const float rawLo = std::isfinite(bands[lo]) ? std::clamp(bands[lo], 0.0f, 1.0f) : 0.0f;
        const float rawHi = std::isfinite(bands[hi]) ? std::clamp(bands[hi], 0.0f, 1.0f) : 0.0f;
        const float v =
            static_cast<float>(static_cast<double>(rawLo) * (1.0 - frac) + static_cast<double>(rawHi) * frac);
        if (v >= 0.015f) {
            barDotHeights[static_cast<std::size_t>(c)] =
                std::clamp(static_cast<int>(std::lround(v * static_cast<float>(totalDotRows))), 1, totalDotRows);
        }
    }

    rows.resize(static_cast<std::size_t>(safeRows));
    for (int r = 0; r < safeRows; ++r) {
        const int rowBottomDot = (safeRows - 1 - r) * 4;
        const double rowHeightRatio =
            (safeRows > 1) ? (static_cast<double>(safeRows - 1 - r) / static_cast<double>(safeRows - 1)) : 1.0;
        std::string line;
        line.reserve(static_cast<std::size_t>(safeCols) * 24u);
        RgbColor lastColor{};
        bool hasColor = false;
        for (int c = 0; c < safeCols; ++c) {
            const int dots = std::clamp(barDotHeights[static_cast<std::size_t>(c)] - rowBottomDot, 0, 4);
            if (dots == 0) {
                line += ' ';
                continue;
            }
            const RgbColor rgb = spectrumGradientRgb(c, safeCols, rowHeightRatio);
            if (!hasColor || rgb != lastColor) {
                appendRgbFg(line, rgb);
                lastColor = rgb;
                hasColor = true;
            }
            // Emit one vertical Braille column per cell so adjacent bars stay cleanly separated.
            line += brailleCell(dots, 0);
        }
        rows[static_cast<std::size_t>(r)] = std::move(line);
    }
    return rows;
}

std::optional<SgrMouseEvent> TuiRenderer::parseSgrMouse(std::string_view csiBody)
{
    if (csiBody.size() < 7 || csiBody.front() != '<') {
        return std::nullopt;
    }
    const char term = csiBody.back();
    if (term != 'M' && term != 'm') {
        return std::nullopt;
    }
    const std::string_view inner = csiBody.substr(1, csiBody.size() - 2);
    const std::size_t s1 = inner.find(';');
    if (s1 == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t s2 = inner.find(';', s1 + 1);
    if (s2 == std::string_view::npos || inner.find(';', s2 + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    auto parseInt = [](std::string_view tok, int& outVal) -> bool {
        if (tok.empty()) {
            return false;
        }
        const auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), outVal);
        return ec == std::errc{} && ptr == tok.data() + tok.size();
    };
    int btn = -1;
    int col = 0;
    int row = 0;
    if (!parseInt(inner.substr(0, s1), btn) || !parseInt(inner.substr(s1 + 1, s2 - s1 - 1), col)
        || !parseInt(inner.substr(s2 + 1), row)) {
        return std::nullopt;
    }
    if (btn < 0 || col < 1 || row < 1 || col > kMaxRenderCols * 4 || row > kMaxRenderRows * 4) {
        return std::nullopt;
    }
    return SgrMouseEvent{btn, col, row, term == 'M'};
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
    out.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 6u);

    out += "\x1b[?25l";
    out += kBgBase;
    out += kFgText;

    // 1. Top Header Strip (row 1)
    moveCursor(out, 1, 1);
    out += kBgCard;

    const std::string brandPill = " LUMEN TUI ";
    const std::string statePill =
        state.pausedByVisibility ? " ◌ HIDDEN " : (state.playing ? " ▶ PLAYING " : " ⏸ PAUSED ");
    const char* statePillBg = state.pausedByVisibility ? kBgPillDark : (state.playing ? kBgPlayPill : kBgPillDark);
    const char* statePillFg = state.pausedByVisibility ? kFgAmber : (state.playing ? kFgGreen : kFgMuted);

    std::string rightBadge;
    const char* rightBadgeBg = kBgPillDark;
    const char* rightBadgeFg = kFgAmber;
    if (state.telemetry.connected) {
        rightBadgeBg = kBgCardActive;
        rightBadgeFg = kFgCyan;
        if (state.telemetry.usingRingPool) {
            const std::uint32_t pid = state.telemetry.poolId > 0 ? state.telemetry.poolId : 1u;
            rightBadge = " OSC 24569 · v2 POOL #" + std::to_string(pid) + " · "
                + std::to_string(state.telemetry.framesDropped) + " DROPS ";
        } else {
            rightBadge = " OSC 24569 · v1 SIDEBAND · " + std::to_string(state.telemetry.framesDropped) + " DROPS ";
        }
    } else {
        rightBadge = " FALLBACK TUI · NO SIDEBAND ";
    }

    const std::string fileLabel = !state.filename.isEmpty()
        ? state.filename.toStdString()
        : (state.title.isEmpty() ? std::string("No media loaded") : state.title.toStdString());
    std::string codecSeg;
    if (!state.telemetry.videoCodec.empty()) {
        codecSeg = "  │  " + upperAscii(state.telemetry.videoCodec);
        if (state.telemetry.bitDepth > 0) {
            codecSeg += " " + std::to_string(state.telemetry.bitDepth) + "-bit";
        }
        codecSeg += " → RGBA8";
    }
    const std::uint32_t srcW =
        state.telemetry.sourceWidthPx > 0 ? state.telemetry.sourceWidthPx : state.telemetry.widthPx;
    const std::uint32_t srcH =
        state.telemetry.sourceHeightPx > 0 ? state.telemetry.sourceHeightPx : state.telemetry.heightPx;
    const double dispFps = state.telemetry.sourceFps > 0.0 ? state.telemetry.sourceFps : state.telemetry.currentFps;
    std::string resSeg;
    if (srcW > 0 && srcH > 0) {
        resSeg = "  │  " + std::to_string(srcW) + "×" + std::to_string(srcH);
        const std::string fpsText = formatFpsShort(dispFps);
        if (!fpsText.empty()) {
            resSeg += " @ " + fpsText + " fps";
        }
    }

    int brandCols = 0;
    int stateCols = 0;
    int badgeCols = 0;
    (void)sanitizeAndTrim(brandPill, w, &brandCols);
    (void)sanitizeAndTrim(statePill, w, &stateCols);
    (void)sanitizeAndTrim(rightBadge, w, &badgeCols);

    const bool showRightBadge = (w >= brandCols + stateCols + badgeCols + 12);
    const int midCols = std::max(1, w - brandCols - stateCols - 2 - (showRightBadge ? (badgeCols + 1) : 0));

    out += kBgCardActive;
    out += kBold;
    out += kFgCyan;
    out += brandPill;
    out += kReset;
    out += kBgCard;
    out += " ";
    out += statePillBg;
    out += kBold;
    out += statePillFg;
    out += statePill;
    out += kReset;
    out += kBgCard;
    out += " ";

    int fileCols = 0;
    const std::string cleanFile = sanitizeAndTrim(fileLabel, midCols, &fileCols);
    out += kBold;
    out += kFgText;
    out += cleanFile;
    out += kReset;
    out += kBgCard;
    out += kFgMuted;
    const int pipeAvail = std::max(0, midCols - fileCols);
    const std::string chosenMeta = pickFitting(pipeAvail, {codecSeg + resSeg, codecSeg, resSeg});
    out += fitText(chosenMeta, pipeAvail);

    if (showRightBadge) {
        out += " ";
        out += rightBadgeBg;
        out += kBold;
        out += rightBadgeFg;
        out += rightBadge;
    }
    out += kReset;

    // 2. Main 2-Column Body Geometry (rows 2 .. h - 1)
    const int bodyTop = 2;
    const int bodyH = std::max(6, h - 2);
    const bool wantRight = !state.fullpane && (state.splitQueueOpen || state.telemetryHudOpen) && w >= 84;
    const int rightW = wantRight ? std::clamp(w * 31 / 100, 38, 52) : 0;
    const int leftW = wantRight ? (w - rightW - 1) : w;
    const int rightX = leftW + 2;

    if (wantRight) {
        for (int r = 0; r < bodyH; ++r) {
            moveCursor(out, bodyTop + r, leftW + 1);
            out += kBgBase;
            out += " ";
            out += kReset;
        }
    }

    const int transportH = (bodyH >= 22) ? 10 : ((bodyH >= 15) ? 7 : 5);
    const int vpH = std::max(4, bodyH - transportH);
    const int transportTop = bodyTop + vpH;

    frame.viewportRect = CellRect{2, bodyTop + 1, std::max(4, leftW - 2), std::max(2, vpH - 2)};

    // 3. VIDEO VIEWPORT Card (Left Top)
    std::string vpLeftTitle = "VIDEO VIEWPORT";
    if (state.telemetry.connected && state.mainImageId != 0) {
        vpLeftTitle += " · id=" + std::to_string(state.mainImageId)
            + (state.telemetry.usingRingPool ? " (LiveVideoSource)" : " (v1 Sideband)");
    } else {
        vpLeftTitle += " · Fallback TUI";
    }
    const std::string vpShortRight =
        std::to_string(frame.viewportRect.cols) + "×" + std::to_string(frame.viewportRect.rows) + " cells";
    std::string vpRightTitle;
    if (srcW > 0 && srcH > 0) {
        vpRightTitle = std::to_string(srcW) + "×" + std::to_string(srcH) + " → ";
    }
    vpRightTitle += vpShortRight;
    if (state.telemetry.connected) {
        vpRightTitle += " · 1:1 QRhiTexture";
    }
    drawCard(out, bodyTop, 1, leftW, vpH, state.telemetry.connected ? kFgBorderCyan : kFgBorder, kBgBase, vpLeftTitle,
             vpRightTitle, kFgCyan, kFgMuted, vpShortRight);

    const double safeFps =
        std::isfinite(state.telemetry.currentFps) ? std::clamp(state.telemetry.currentFps, 0.0, 999.99) : 0.0;
    const double safeUploadMs = std::isfinite(state.telemetry.lastUploadUs)
        ? std::clamp(state.telemetry.lastUploadUs / 1000.0, 0.0, 99999.0)
        : 0.0;

    if (state.telemetry.connected && state.mainImageId != 0) {
        Protocol::PlaceCommand place;
        place.imageId = state.mainImageId;
        place.cols = frame.viewportRect.cols;
        place.rows = frame.viewportRect.rows;
        place.placementId = state.mainPlacementId;
        // z=-1 renders video beneath terminal text glyphs so chapter, FPS, and subtitle pills stay legible.
        place.zIndex = -1;
        place.moveCursor = false;
        frame.placements.push_back(PlacementOutput{frame.viewportRect, place});

        const int innerRow = bodyTop + 1;
        const int innerW = frame.viewportRect.cols;
        const int chIdx = PlaylistQueue::chapterIndexAt(state.chapters, state.positionSec);
        int chPillCols = 0;
        if (chIdx >= 0 && chIdx < static_cast<int>(state.chapters.size()) && innerW >= 24) {
            char chNum[32];
            std::snprintf(chNum, sizeof(chNum), " ● Ch. %02d ", chIdx + 1);
            const std::string chText = std::string(chNum) + state.chapters[chIdx].title.toStdString() + " ";
            const std::string trimmedCh = sanitizeAndTrim(chText, std::max(10, innerW - 24), &chPillCols);
            moveCursor(out, innerRow, 3);
            out += kBgPillDark;
            out += kFgGreen;
            out += trimmedCh;
            out += kReset;
        }
        if (innerW >= chPillCols + 22) {
            char statBuf[64];
            std::snprintf(statBuf, sizeof(statBuf), " %.2f fps  %.2fms ", safeFps, safeUploadMs);
            int pillW = 0;
            const std::string pill = sanitizeAndTrim(statBuf, innerW - chPillCols - 2, &pillW);
            const int pillX = std::max(3, 2 + innerW - pillW - 1);
            moveCursor(out, innerRow, pillX);
            out += kBgPillDark;
            out += kFgCyan;
            out += kBold;
            out += pill;
            out += kReset;
        }

        if (!state.activeSubtitleText.isEmpty() && vpH >= 6 && innerW >= 16) {
            int rawSubCols = 0;
            const std::string cleanRaw =
                sanitizeAndTrim(state.activeSubtitleText.toStdString(), innerW - 6, &rawSubCols);
            if (rawSubCols > 0) {
                const int subCols = rawSubCols + 2;
                const int subX = 2 + std::max(0, (innerW - subCols) / 2);
                const int subY = bodyTop + vpH - 2;
                moveCursor(out, subY, subX);
                out += kBgPillDark;
                out += kFgText;
                out += " " + cleanRaw + " ";
                out += kReset;
            }
        }
    } else {
        const int midRow = bodyTop + vpH / 2;
        const int innerW = std::max(4, leftW - 6);
        const std::string titleText =
            state.title.isEmpty() ? std::string("No media loaded") : state.title.toStdString();
        moveCursor(out, std::max(bodyTop + 1, midRow - 1), 4);
        out += kBgBase;
        out += kBold;
        out += kFgCyan;
        out += fitText(titleText, innerW);
        moveCursor(out, midRow, 4);
        out += kReset;
        out += kBgBase;
        out += kFgMuted;
        const std::string sub = state.subtitle.isEmpty() ? "Standalone terminal fallback mode (no sideband socket)"
                                                         : state.subtitle.toStdString();
        out += fitText(sub, innerW);
        if (!state.activeSubtitleText.isEmpty() && midRow + 1 < bodyTop + vpH - 1) {
            moveCursor(out, midRow + 1, 4);
            out += kFgText;
            out += fitText(state.activeSubtitleText.toStdString(), innerW);
        } else if (!state.statusMessage.isEmpty() && midRow + 1 < bodyTop + vpH - 1) {
            moveCursor(out, midRow + 1, 4);
            out += kFgAmber;
            out += fitTextEllipsis(state.statusMessage.toStdString(), innerW);
        }
        out += kReset;
    }

    // 4. TRANSPORT & AUDIO Card (Left Bottom)
    std::string audioRightTitle =
        state.telemetry.audioSinkName.empty() ? std::string("Audio") : state.telemetry.audioSinkName;
    if (state.activeAudioTrack >= 0 && state.activeAudioTrack < static_cast<int>(state.audioTracks.size())) {
        const auto& at = state.audioTracks[state.activeAudioTrack];
        if (!at.codec.isEmpty()) {
            audioRightTitle += " · " + upperAscii(at.codec.toStdString());
        }
        const std::string chStr = formatChannels(at.channels);
        if (!chStr.empty()) {
            audioRightTitle += " " + chStr;
        }
        if (at.sampleRate > 0) {
            audioRightTitle += " · " + std::to_string(at.sampleRate / 1000) + " kHz";
        }
    }
    drawCard(out, transportTop, 1, leftW, transportH, kFgBorder, kBgCard, "TRANSPORT & AUDIO", audioRightTitle, kFgCyan,
             kFgMuted, state.telemetry.audioSinkName);

    const int tInnerW = std::max(4, leftW - 4);
    if (transportH >= 4) {
        moveCursor(out, transportTop + 1, 3);
        out += kBgCard;
        const std::string curTs = formatTimestamp(state.positionSec);
        const std::string durTs = formatTimestamp(state.durationSec);
        const int barW = std::max(1, tInnerW - static_cast<int>(curTs.size() + durTs.size()) - 2);
        frame.hitLayout.timelineBarRect = CellRect{3 + static_cast<int>(curTs.size()) + 1, transportTop + 1, barW, 1};
        out += kBold;
        out += kFgCyan;
        out += curTs;
        out += kReset;
        out += kBgCard;
        out += " ";
        out += renderTimelineBar(state.positionSec, state.durationSec, state.chapters, barW);
        out += kFgMuted;
        out += " ";
        out += durTs;
        out += kReset;
    }

    if (transportH >= 5) {
        const int btnRow = transportTop + 2;
        moveCursor(out, btnRow, 3);
        out += kBgCard;
        const std::string playBtn = state.playing ? "|| Pause" : "▶ Play";
        const std::string playShort = state.playing ? "||" : "▶";
        struct LeftBtnSpec
        {
            std::string label;
            CellRect* target = nullptr;
        };
        std::vector<LeftBtnSpec> btnSpecs;
        if (tInnerW >= 112) {
            btnSpecs = {
                {"[|< Prev]", &frame.hitLayout.btnPrevRect},           {"[<< -5s]", &frame.hitLayout.btnSeekBackRect},
                {"[ " + playBtn + " ]", &frame.hitLayout.btnPlayRect}, {"[+5s >>]", &frame.hitLayout.btnSeekFwdRect},
                {"[Next >|]", &frame.hitLayout.btnNextRect},
            };
        } else if (tInnerW >= 50) {
            btnSpecs = {
                {"[|<]", &frame.hitLayout.btnPrevRect},
                {"[<<]", &frame.hitLayout.btnSeekBackRect},
                {"[" + playBtn + "]", &frame.hitLayout.btnPlayRect},
                {"[>>]", &frame.hitLayout.btnSeekFwdRect},
                {"[>|]", &frame.hitLayout.btnNextRect},
            };
        } else {
            btnSpecs = {{"[" + playShort + "]", &frame.hitLayout.btnPlayRect}};
        }
        int leftBtnCols = 0;
        std::string cleanBtns;
        for (const auto& spec : btnSpecs) {
            int bCols = 0;
            const std::string clean = sanitizeAndTrim(spec.label, tInnerW - leftBtnCols, &bCols);
            const int sep = cleanBtns.empty() ? 0 : 1;
            if (bCols <= 0 || leftBtnCols + sep + bCols > tInnerW) {
                break;
            }
            if (sep > 0) {
                cleanBtns += ' ';
                leftBtnCols += 1;
            }
            if (spec.target) {
                *spec.target = CellRect{3 + leftBtnCols, btnRow, bCols, 1};
            }
            cleanBtns += clean;
            leftBtnCols += bCols;
        }
        out += kFgText;
        out += cleanBtns;

        const double safeSpeed = std::isfinite(state.playbackSpeed) ? std::clamp(state.playbackSpeed, 0.25, 4.0) : 1.0;
        char spdBuf[24];
        std::snprintf(spdBuf, sizeof(spdBuf), "Speed %.2fx", safeSpeed);
        std::string subBadge = "Sub: Off";
        if (state.activeSubtitleTrack >= 0
            && state.activeSubtitleTrack < static_cast<int>(state.subtitleTracks.size())) {
            const auto& st = state.subtitleTracks[state.activeSubtitleTrack];
            const std::string lang = st.language.isEmpty() ? std::string("ON") : upperAscii(st.language.toStdString());
            subBadge = "Sub: " + lang;
            if (!st.codec.isEmpty()) {
                subBadge += " (" + upperAscii(st.codec.toStdString()) + ")";
            }
        }
        std::string audBadge = "Audio: None";
        if (state.activeAudioTrack >= 0 && state.activeAudioTrack < static_cast<int>(state.audioTracks.size())) {
            const auto& at = state.audioTracks[state.activeAudioTrack];
            const std::string lang =
                at.language.isEmpty() ? upperAscii(at.codec.toStdString()) : upperAscii(at.language.toStdString());
            audBadge = "Audio: " + lang;
            const std::string chStr = formatChannels(at.channels);
            if (!chStr.empty()) {
                audBadge += " " + chStr;
            }
        }
        const int volPct = std::clamp(state.volumePercent, 0, 150);
        const std::string volStr = state.muted ? "Vol MUTE" : ("Vol " + std::to_string(volPct) + "%");
        const int volBarLen = 6;
        const int volFill = state.muted ? 0 : std::clamp((volPct * volBarLen) / 100, 0, volBarLen);
        const std::string volBar = repeatStr("━", volFill) + repeatStr("─", volBarLen - volFill);

        struct RightPillSpec
        {
            std::string text;
            int cols = 0;
            CellRect* target = nullptr;
            bool isVol = false;
        };
        const std::vector<RightPillSpec> pillOrder = {
            {volStr + " " + volBar, 0, &frame.hitLayout.btnVolRect, true},
            {"[" + audBadge + "]", 0, &frame.hitLayout.btnAudioRect, false},
            {"[" + subBadge + "]", 0, &frame.hitLayout.btnSubRect, false},
            {std::string(spdBuf), 0, &frame.hitLayout.btnSpeedRect, false},
        };
        const int availRight = std::max(0, tInnerW - leftBtnCols - 2);
        std::vector<RightPillSpec> chosen;
        int rcCols = 0;
        for (const auto& pill : pillOrder) {
            int pCols = 0;
            const std::string cleanPill = sanitizeAndTrim(pill.text, availRight + 2, &pCols);
            const int needed = pCols + (chosen.empty() ? 0 : 2);
            if (rcCols + needed <= availRight) {
                chosen.push_back(RightPillSpec{cleanPill, pCols, pill.target, pill.isVol});
                rcCols += needed;
            }
        }
        const int pad = std::max(0, tInnerW - leftBtnCols - rcCols);
        out += std::string(static_cast<std::size_t>(pad), ' ');
        int curCol = 3 + leftBtnCols + pad;
        for (auto it = chosen.rbegin(); it != chosen.rend(); ++it) {
            if (it != chosen.rbegin()) {
                out += "  ";
                curCol += 2;
            }
            if (it->target) {
                *it->target = CellRect{curCol, btnRow, it->cols, 1};
            }
            out += it->isVol ? (state.muted ? kFgAmber : kFgGreen) : kFgCyan;
            out += it->text;
            curCol += it->cols;
        }
        out += kReset;
    }

    if (transportH >= 7) {
        moveCursor(out, transportTop + 3, 3);
        out += kBgCard;
        out += kFgMuted;
        if (!state.statusMessage.isEmpty() && tInnerW >= 24) {
            out += "SPECTRUM  ";
            out += kFgAmber;
            out += fitTextEllipsis(state.statusMessage.toStdString(), tInnerW - 10);
        } else {
            out += fitText("SPECTRUM", tInnerW);
        }
        out += kReset;

        const int specRowsCount = std::max(1, transportH - 5);
        const auto specLines = renderSpectrumRows(state.spectrumBands, tInnerW, specRowsCount);
        for (int sr = 0; sr < specRowsCount && sr < static_cast<int>(specLines.size()); ++sr) {
            moveCursor(out, transportTop + 4 + sr, 3);
            out += kBgCard;
            out += specLines[static_cast<std::size_t>(sr)];
            out += kReset;
        }
    }

    // 5. Right Column: QUEUE (Top) + PROTOCOL TELEMETRY (Bottom)
    if (wantRight) {
        const bool showQueue = state.splitQueueOpen;
        const bool showTelemetry = state.telemetryHudOpen;
        int telemetryH = 0;
        int queueH = 0;
        if (showQueue && showTelemetry) {
            telemetryH = (bodyH >= 28) ? 14 : ((bodyH >= 22) ? 12 : 9);
            queueH = std::max(6, bodyH - telemetryH);
            telemetryH = bodyH - queueH;
        } else if (showQueue) {
            queueH = bodyH;
        } else if (showTelemetry) {
            telemetryH = bodyH;
        }

        // 5a. QUEUE Panel
        if (showQueue && queueH >= 4) {
            frame.hitLayout.queuePanelRect = CellRect{rightX, bodyTop, rightW, queueH};
            const std::string qTitle = "QUEUE · " + std::to_string(state.filteredQueueIndices.size()) + " ITEMS";
            drawCard(out, bodyTop, rightX, rightW, queueH, kFgBorder, kBgCard, qTitle, "v1 sideband thumbs", kFgCyan,
                     kFgMuted, "v1 thumbs");

            const int cardAreaTop = bodyTop + 1;
            const int filterRow = bodyTop + queueH - 2;
            const int cardAreaH = std::max(0, filterRow - cardAreaTop);
            const int cardW = std::max(12, rightW - 4);
            const int cardH = (cardAreaH >= 10) ? 5 : ((cardAreaH >= 4) ? 4 : 1);
            const int maxCards = (cardH > 0) ? (cardAreaH / cardH) : 0;

            const int totalFiltered = static_cast<int>(state.filteredQueueIndices.size());
            int startIdx = 0;
            if (maxCards > 0 && totalFiltered > maxCards) {
                const int clampedSel = std::clamp(state.selectedQueueRow, 0, totalFiltered - 1);
                if (clampedSel >= maxCards) {
                    startIdx = std::clamp(clampedSel - maxCards + 1, 0, totalFiltered - maxCards);
                }
            }

            for (int slot = 0; slot < maxCards && (startIdx + slot) < totalFiltered; ++slot) {
                const int filteredRow = startIdx + slot;
                const int origIdx = state.filteredQueueIndices[filteredRow];
                if (origIdx < 0 || origIdx >= static_cast<int>(state.queueItems.size())) {
                    continue;
                }
                const auto& item = state.queueItems[origIdx];
                const bool isCur = (origIdx == state.currentQueueIndex);
                const bool isSel = (filteredRow == state.selectedQueueRow);
                const int cy = cardAreaTop + slot * cardH;
                const int cx = rightX + 2;
                frame.hitLayout.queueCardRects.push_back(QueueHitRect{CellRect{cx, cy, cardW, cardH}, filteredRow});

                if (cardH >= 4) {
                    const char* cardBorder = (isCur || isSel) ? kFgBorderCyan : kFgBorder;
                    const char* cardBg = (isCur || isSel) ? kBgCardActive : kBgPillDark;
                    drawCard(out, cy, cx, cardW, cardH, cardBorder, cardBg, {}, {});

                    const int thumbCols = (cardW >= 28) ? 10 : 0;
                    const int thumbRows = cardH - 2;
                    const int textX = cx + 2 + (thumbCols > 0 ? (thumbCols + 2) : 0);
                    const int textW = std::max(4, cardW - 4 - (thumbCols > 0 ? (thumbCols + 2) : 0));

                    if (thumbCols > 0) {
                        if (state.telemetry.connected && item.thumbnailImageId != 0) {
                            Protocol::PlaceCommand thumbPlace;
                            thumbPlace.imageId = item.thumbnailImageId;
                            thumbPlace.cols = thumbCols;
                            thumbPlace.rows = thumbRows;
                            thumbPlace.placementId = 1000u + static_cast<std::uint32_t>(filteredRow);
                            thumbPlace.zIndex = 1;
                            thumbPlace.moveCursor = false;
                            frame.placements.push_back(
                                PlacementOutput{CellRect{cx + 2, cy + 1, thumbCols, thumbRows}, thumbPlace});
                        } else {
                            for (int tr = 0; tr < thumbRows; ++tr) {
                                moveCursor(out, cy + 1 + tr, cx + 2);
                                out += kBgBase;
                                out += kFgBorder;
                                if (tr == thumbRows / 2) {
                                    out += kFgCyan;
                                    const char* phLabel = (isCur && state.telemetry.usingRingPool)
                                        ? "   ▶ v2"
                                        : (isCur ? "   ▶ v1" : "   ◉ v1");
                                    out += fitText(phLabel, thumbCols);
                                } else {
                                    out += std::string(static_cast<std::size_t>(thumbCols), ' ');
                                }
                                out += kReset;
                            }
                        }
                    }

                    char idxPrefix[32];
                    std::snprintf(idxPrefix, sizeof(idxPrefix), "%02d ", origIdx + 1);
                    const std::string titleLine =
                        (isCur ? std::string("▶ ") : std::string(idxPrefix)) + item.title.toStdString();
                    moveCursor(out, cy + 1, textX);
                    out += cardBg;
                    out += isCur ? kBold : "";
                    out += kFgText;
                    out += fitTextEllipsis(titleLine, textW);
                    out += kReset;

                    moveCursor(out, cy + 2, textX);
                    out += cardBg;
                    out += kFgMuted;
                    out += fitText(formatQueueMeta(item, textW), textW);
                    out += kReset;

                    if (cardH >= 5) {
                        moveCursor(out, cy + 3, textX);
                        out += cardBg;
                        std::string badge;
                        const char* badgeFg = kFgMuted;
                        if (isCur && state.telemetry.connected) {
                            badge = state.telemetry.usingRingPool ? "[▶ PLAYING (v2)]" : "[▶ PLAYING (v1)]";
                            badgeFg = kFgCyan;
                        } else if (isCur) {
                            badge = "[▶ PLAYING]";
                            badgeFg = kFgGreen;
                        } else if (item.thumbnailImageId != 0) {
                            const std::string longBadge = "[id=" + std::to_string(item.thumbnailImageId) + " (v1)]";
                            const std::string shortBadge = "[v1 #" + std::to_string(item.thumbnailImageId) + "]";
                            badge = pickFitting(textW, {longBadge, shortBadge});
                            if (badge.empty()) {
                                badge = "[v1 cached]";
                            }
                            badgeFg = kFgCyan;
                        } else {
                            badge = "[queued]";
                        }
                        out += badgeFg;
                        out += fitText(badge, textW);
                        out += kReset;
                    }
                } else {
                    moveCursor(out, cy, cx);
                    out += isSel ? kBgCardActive : kBgCard;
                    out += isCur ? kFgGreen : kFgText;
                    out += fitTextEllipsis((isCur ? "▶ " : "  ") + item.title.toStdString(), cardW);
                    out += kReset;
                }
            }

            moveCursor(out, filterRow, rightX + 2);
            out += kBgPillDark;
            const std::string rightTag = "a=place (v1)";
            const int filterW = std::max(6, rightW - 4 - static_cast<int>(rightTag.size()) - 1);
            out += state.filterEditing ? kFgCyan : kFgMuted;
            const std::string filtPrompt = state.filterText.isEmpty() && !state.filterEditing
                ? std::string(" / filter queue...")
                : (" / " + state.filterText.toStdString() + (state.filterEditing ? "_" : ""));
            out += fitText(filtPrompt, filterW);
            out += kFgMuted;
            out += " " + rightTag;
            out += kReset;
        }

        // 5b. PROTOCOL TELEMETRY Panel (Docked Below Queue)
        if (showTelemetry && telemetryH >= 6) {
            const int telTop = bodyTop + queueH;
            drawCard(out, telTop, rightX, rightW, telemetryH, kFgBorder, kBgCard, "PROTOCOL TELEMETRY",
                     "afterglow.media.v1", kFgCyan, kFgMuted, "media.v1");

            const int innerX = rightX + 2;
            const int innerW = std::max(10, rightW - 4);
            const int labelW = 12;
            const int valW = std::max(4, innerW - labelW);

            auto writeKv = [&](int offsetRow, const char* label, const std::string& val, const char* valColor) {
                if (offsetRow >= telemetryH - 1) {
                    return;
                }
                moveCursor(out, telTop + offsetRow, innerX);
                out += kBgCard;
                out += kFgMuted;
                out += fitText(label, labelW);
                out += valColor;
                out += fitText(val, valW);
                out += kReset;
            };

            const std::string transportVal = !state.telemetry.connected
                ? pickFitting(valW, {"Fallback TUI (disconnected)", "Fallback TUI"})
                : (state.telemetry.usingRingPool
                       ? pickFitting(valW, {"v2 Ring Pool (SCM_RIGHTS memfd)", "v2 Ring Pool (memfd)", "v2 Ring Pool"})
                       : pickFitting(valW, {"v1 Sideband (memfd/inline)", "v1 Sideband"}));
            writeKv(1, "Transport", transportVal.empty() ? std::string("Sideband") : transportVal,
                    state.telemetry.connected ? kFgCyan : kFgAmber);

            std::string poolVal = "none";
            if (!state.telemetry.ringSlots.empty()) {
                const std::string nSlots = std::to_string(state.telemetry.ringSlots.size());
                if (state.telemetry.poolSlotBytes > 0 && state.telemetry.poolTotalBytes > 0) {
                    const std::string longP = nSlots + " slots × " + formatMiB(state.telemetry.poolSlotBytes) + " ("
                        + formatMiB(state.telemetry.poolTotalBytes) + ")";
                    const std::string medP = nSlots + "×" + formatMiB(state.telemetry.poolSlotBytes) + " ("
                        + formatMiB(state.telemetry.poolTotalBytes) + ")";
                    const std::string shortP = nSlots + " slots (" + formatMiB(state.telemetry.poolTotalBytes) + ")";
                    poolVal = pickFitting(valW, {longP, medP, shortP});
                }
                if (poolVal.empty() || poolVal == "none") {
                    poolVal = nSlots + " slots";
                }
            }
            writeKv(2, "Pool", poolVal, kFgText);

            char upLong[64];
            char upShort[64];
            std::snprintf(upLong, sizeof(upLong), "%.2f ms/frame · 1 QRhiTexture", safeUploadMs);
            std::snprintf(upShort, sizeof(upShort), "%.2f ms · 1 QRhiTex", safeUploadMs);
            const std::string upVal = pickFitting(valW, {upLong, upShort});
            writeKv(3, "Upload", upVal.empty() ? std::string(upShort) : upVal, kFgCyan);

            const std::string vtVal = state.telemetry.connected
                ? pickFitting(valW, {"0 bytes/frame (no base64)", "0 B/frame (no b64)", "0 B/frame"})
                : std::string("ANSI text only");
            writeKv(4, "VT Stream", vtVal.empty() ? std::string("0 B/frame") : vtVal,
                    state.telemetry.connected ? kFgGreen : kFgMuted);

            const std::string placeLong = "OSC 24569 (" + std::to_string(frame.viewportRect.cols) + "×"
                + std::to_string(frame.viewportRect.rows) + " cells)";
            const std::string placeShort = "OSC 24569 (" + std::to_string(frame.viewportRect.cols) + "×"
                + std::to_string(frame.viewportRect.rows) + ")";
            const std::string placeVal = pickFitting(valW, {placeLong, placeShort});
            writeKv(5, "Placement", placeVal.empty() ? placeShort : placeVal, kFgText);

            const std::string visFallback = state.telemetry.paneVisible ? "VISIBLE" : "HIDDEN";
            const std::string visVal = state.telemetry.paneVisible
                ? pickFitting(valW, {"VISIBLE (auto-pause armed)", "VISIBLE (auto-pause)", "VISIBLE"})
                : pickFitting(valW, {"HIDDEN (decode paused)", "HIDDEN (paused)", "HIDDEN"});
            writeKv(6, "Visibility", visVal.empty() ? visFallback : visVal,
                    state.telemetry.paneVisible ? kFgAmber : kFgMagenta);

            const std::string thumbLong =
                std::to_string(state.telemetry.v1ThumbnailsUploaded) + "× v1 sideband (cached)";
            const std::string thumbShort = std::to_string(state.telemetry.v1ThumbnailsUploaded) + "× v1 (cached)";
            const std::string thumbVal = pickFitting(valW, {thumbLong, thumbShort});
            writeKv(7, "Thumbnails", thumbVal.empty() ? thumbShort : thumbVal, kFgCyan);

            // Ring Slots Section (Row +8 label, Rows +9..+12 4-row bordered cards when telemetryH >= 14)
            if (telemetryH >= 14) {
                moveCursor(out, telTop + 8, innerX);
                out += kBgCard;
                out += kFgMuted;
                out += fitText("RING SLOTS (zero-copy mmap)", innerW);
                out += kReset;

                const int numSlots = std::min<int>(4, static_cast<int>(state.telemetry.ringSlots.size()));
                if (numSlots > 0) {
                    const int gap = 1;
                    const int slotW = std::max(6, (innerW - gap * (numSlots - 1)) / numSlots);
                    bool seenInFlight = false;
                    for (int s = 0; s < numSlots; ++s) {
                        const auto& slot = state.telemetry.ringSlots[static_cast<std::size_t>(s)];
                        const bool firstFly = (slot.state == RingSlotState::InFlight && !seenInFlight);
                        if (slot.state == RingSlotState::InFlight) {
                            seenInFlight = true;
                        }
                        const char* sc = slotStateColor(slot.state, firstFly);
                        const char* sl = slotStateLabel(slot.state, firstFly);
                        const int sx = innerX + s * (slotW + gap);
                        drawCard(out, telTop + 9, sx, slotW, 4, sc, kBgPillDark, {}, {});
                        moveCursor(out, telTop + 10, sx + 1);
                        out += kBgPillDark;
                        out += kBold;
                        out += kFgText;
                        out += fitText(" S" + std::to_string(slot.index), slotW - 2);
                        moveCursor(out, telTop + 11, sx + 1);
                        out += kReset;
                        out += kBgPillDark;
                        out += sc;
                        out += fitText(std::string(" ") + sl, slotW - 2);
                        out += kReset;
                    }
                } else {
                    moveCursor(out, telTop + 9, innerX);
                    out += kBgCard;
                    out += kFgMuted;
                    out += fitText("[no active ring pool]", innerW);
                    out += kReset;
                }
            } else if (telemetryH >= 10) {
                std::string compactSlots;
                bool seenInFlight = false;
                for (const auto& s : state.telemetry.ringSlots) {
                    const bool firstFly = (s.state == RingSlotState::InFlight && !seenInFlight);
                    if (s.state == RingSlotState::InFlight) {
                        seenInFlight = true;
                    }
                    const std::string token = "S" + std::to_string(s.index) + ":" + slotStateLabel(s.state, firstFly);
                    if (!compactSlots.empty()) {
                        compactSlots += " ";
                    }
                    compactSlots += token;
                }
                if (compactSlots.empty()) {
                    compactSlots = "none";
                }
                writeKv(telemetryH - 2, "Ring Slots", compactSlots, kFgCyan);
            }
        }
    }

    // 6. Bottom Footer Key Hint Bar (row h, complete keycap hints without mid-word truncation)
    moveCursor(out, h, 1);
    out += kBgBase;
    const int footerRightCap = std::max(0, w - 122);
    const std::string rightFooter = pickFitting(footerRightCap,
                                                {"aglow media stream · zero bundled codecs (system ffmpeg) ",
                                                 "aglow media · zero bundled codecs ", "zero bundled codecs "});
    int rightFooterCols = 0;
    if (!rightFooter.empty()) {
        (void)sanitizeAndTrim(rightFooter, w, &rightFooterCols);
    }
    const int leftBudget = std::max(8, w - rightFooterCols - (rightFooterCols > 0 ? 2 : 0));
    const bool queueShown = wantRight && state.splitQueueOpen;
    const char* verticalHint = queueShown ? "[↑/↓] Select" : "[↑/↓] Vol";
    const char* hintTokens[] = {
        "[Space] Play/Pause", "[←/→] Seek ±5s", verticalHint,    "[f] Full-pane", "[s] Sub",
        "[a] Audio",          "[v] Queue",      "[t] Telemetry", "[p] v1/v2",     "[q] Quit",
    };
    std::string leftHints = " ";
    int leftUsed = 1;
    const int tokenGap = (leftBudget >= 132) ? 2 : 1;
    for (const char* tok : hintTokens) {
        int tokCols = 0;
        (void)sanitizeAndTrim(tok, leftBudget + 2, &tokCols);
        const int sep = (leftUsed > 1) ? tokenGap : 0;
        if (leftUsed + sep + tokCols <= leftBudget) {
            if (sep > 0) {
                leftHints.append(static_cast<std::size_t>(sep), ' ');
            }
            leftHints += tok;
            leftUsed += sep + tokCols;
        }
    }
    out += kFgMuted;
    out += fitText(leftHints, w - rightFooterCols);
    if (rightFooterCols > 0) {
        out += kFgMuted;
        out += rightFooter;
    }
    out += kReset;

    // 7. Emit OSC 24569 placements after cell chrome so positions match rendered rects.
    for (const auto& p : frame.placements) {
        moveCursor(out, p.rect.row, p.rect.col);
        out += Protocol::formatPlace(p.command);
    }
    return frame;
}

} // namespace LumenCore
