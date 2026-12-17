// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/AudioSpectrum.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace LumenCore {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kMaxChannels = 64u;
constexpr float kDynamicRangeDb = 54.0f;
constexpr float kMinAgcRefDb = -26.0f;
constexpr float kMaxAgcRefDb = -2.0f;
static_assert((AudioSpectrumAnalyzer::kFftSize & (AudioSpectrumAnalyzer::kFftSize - 1u)) == 0u,
              "kFftSize must be a power of two");

struct FftTables
{
    std::array<float, AudioSpectrumAnalyzer::kFftSize> window{};
    double windowSum = 0.0;
    std::array<float, AudioSpectrumAnalyzer::kFftSize / 2u> twiddleCos{};
    std::array<float, AudioSpectrumAnalyzer::kFftSize / 2u> twiddleSin{};
};

const FftTables& fftTables()
{
    static const FftTables tables = []() {
        FftTables t;
        constexpr std::size_t kN = AudioSpectrumAnalyzer::kFftSize;
        for (std::size_t i = 0; i < kN; ++i) {
            const double w =
                0.5 * (1.0 - std::cos((2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kN - 1u)));
            t.window[i] = static_cast<float>(w);
            t.windowSum += w;
        }
        for (std::size_t k = 0; k < kN / 2u; ++k) {
            const double angle = (-2.0 * kPi * static_cast<double>(k)) / static_cast<double>(kN);
            t.twiddleCos[k] = static_cast<float>(std::cos(angle));
            t.twiddleSin[k] = static_cast<float>(std::sin(angle));
        }
        return t;
    }();
    return tables;
}
} // namespace

AudioSpectrumAnalyzer::AudioSpectrumAnalyzer(int sampleRateHz)
    : m_sampleRate(std::max(8000, sampleRateHz))
{
    constexpr double kMinHz = 40.0;
    const double maxHz = std::min(16000.0, static_cast<double>(m_sampleRate) * 0.45);
    const double binScale = static_cast<double>(kFftSize) / static_cast<double>(m_sampleRate);
    const double maxBin = static_cast<double>(kFftSize / 2u - 1u);
    const double span = static_cast<double>(kBandCount - 1u);
    for (std::size_t i = 0; i < kBandCount; ++i) {
        const double tCenter = static_cast<double>(i) / span;
        const double tLo = std::max(0.0, (static_cast<double>(i) - 0.5) / span);
        const double tHi = std::min(1.0, (static_cast<double>(i) + 0.5) / span);
        const double fCenter = kMinHz * std::pow(maxHz / kMinHz, tCenter);
        const double fLo = kMinHz * std::pow(maxHz / kMinHz, tLo);
        const double fHi = kMinHz * std::pow(maxHz / kMinHz, tHi);
        const double binLo = std::clamp(fLo * binScale, 1.0, maxBin);
        const double binHi = std::clamp(fHi * binScale, binLo, maxBin);
        m_bandRanges[i].binLo = static_cast<float>(binLo);
        m_bandRanges[i].binHi = static_cast<float>(binHi);
        m_bandRanges[i].tiltDb = static_cast<float>(2.0 * std::log2(std::max(1.0, fCenter / kMinHz)));
    }
}

void AudioSpectrumAnalyzer::reset()
{
    m_ring.fill(0.0f);
    m_ringPos = 0;
    m_ringFilled = 0;
    m_bands.fill(0.0f);
    m_agcRefDb = kDefaultAgcRefDb;
    m_rms = 0.0f;
}

void AudioSpectrumAnalyzer::pushInterleavedS16(const std::int16_t* samples, std::size_t frameCount, int channels)
{
    if (!samples || frameCount == 0 || channels <= 0 || static_cast<std::size_t>(channels) > kMaxChannels) {
        return;
    }

    const auto ch = static_cast<std::size_t>(channels);
    if (frameCount > std::numeric_limits<std::size_t>::max() / ch) {
        return;
    }

    const double invScale = 1.0 / (32768.0 * static_cast<double>(channels));
    const std::size_t maxFrames = kFftSize * 4u;
    const std::size_t startFrame = (frameCount > maxFrames) ? (frameCount - maxFrames) : 0u;
    const std::size_t analyzedFrames = frameCount - startFrame;
    const std::size_t ringStartFrame = (frameCount > kFftSize) ? (frameCount - kFftSize) : startFrame;

    double sumSq = 0.0;
    for (std::size_t i = startFrame; i < frameCount; ++i) {
        double acc = 0.0;
        const std::size_t base = i * ch;
        for (std::size_t c = 0; c < ch; ++c) {
            acc += static_cast<double>(samples[base + c]);
        }
        const double s = acc * invScale;
        sumSq += s * s;
        if (i >= ringStartFrame) {
            m_ring[m_ringPos] = static_cast<float>(s);
            m_ringPos = (m_ringPos + 1u) & (kFftSize - 1u);
            if (m_ringFilled < kFftSize) {
                ++m_ringFilled;
            }
        }
    }

    const float instantRms =
        static_cast<float>(std::clamp(std::sqrt(sumSq / static_cast<double>(analyzedFrames)), 0.0, 1.0));
    m_rms = std::max(instantRms, m_rms * 0.85f);

    // Assemble Hann-windowed chronological samples from the sliding ring buffer.
    // While m_ringFilled < kFftSize, taper the active slice with a matched Hann window.
    // Zero-pad the tail to avoid step-edge leakage into low bands.
    const FftTables& tables = fftTables();
    std::array<float, kFftSize> re{};
    std::array<float, kFftSize> im{};
    double windowSum = 0.0;
    if (m_ringFilled == kFftSize) {
        for (std::size_t i = 0; i < kFftSize; ++i) {
            const std::size_t ringIdx = (m_ringPos + i) & (kFftSize - 1u);
            re[i] = m_ring[ringIdx] * tables.window[i];
        }
        windowSum = tables.windowSum;
    } else if (m_ringFilled > 1u) {
        const std::size_t startIdx = (m_ringPos + kFftSize - m_ringFilled) & (kFftSize - 1u);
        const double invDenom = (2.0 * kPi) / static_cast<double>(m_ringFilled - 1u);
        for (std::size_t i = 0; i < m_ringFilled; ++i) {
            const std::size_t ringIdx = (startIdx + i) & (kFftSize - 1u);
            const double w = 0.5 * (1.0 - std::cos(invDenom * static_cast<double>(i)));
            re[i] = m_ring[ringIdx] * static_cast<float>(w);
            windowSum += w;
        }
    } else if (m_ringFilled == 1u) {
        const std::size_t idx = (m_ringPos + kFftSize - 1u) & (kFftSize - 1u);
        re[0] = m_ring[idx];
        windowSum = 1.0;
    }

    // In-place iterative radix-2 Cooley-Tukey FFT.
    for (std::size_t i = 1, j = 0; i < kFftSize; ++i) {
        std::size_t bit = kFftSize >> 1u;
        for (; (j & bit) != 0u; bit >>= 1u) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
        }
    }
    for (std::size_t len = 2; len <= kFftSize; len <<= 1u) {
        const std::size_t half = len >> 1u;
        const std::size_t step = kFftSize / len;
        for (std::size_t i = 0; i < kFftSize; i += len) {
            for (std::size_t j = 0; j < half; ++j) {
                const float wRe = tables.twiddleCos[j * step];
                const float wIm = tables.twiddleSin[j * step];
                const std::size_t uIdx = i + j;
                const std::size_t vIdx = uIdx + half;
                const float vRe = re[vIdx] * wRe - im[vIdx] * wIm;
                const float vIm = re[vIdx] * wIm + im[vIdx] * wRe;
                const float uRe = re[uIdx];
                const float uIm = im[uIdx];
                re[uIdx] = uRe + vRe;
                im[uIdx] = uIm + vIm;
                re[vIdx] = uRe - vRe;
                im[vIdx] = uIm - vIm;
            }
        }
    }

    // Normalize half-spectrum power so a full-scale sine yields power near 1.0.
    constexpr std::size_t kHalfBins = kFftSize / 2u;
    const double invNorm = 2.0 / std::max(1.0, windowSum);
    const double invNormSq = invNorm * invNorm;
    std::array<double, kHalfBins> power{};
    for (std::size_t k = 1; k < kHalfBins; ++k) {
        const double rk = static_cast<double>(re[k]);
        const double ik = static_cast<double>(im[k]);
        power[k] = (rk * rk + ik * ik) * invNormSq;
    }

    std::array<float, kBandCount> bandDb{};
    float peakBandDb = -100.0f;
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const double binLo = static_cast<double>(m_bandRanges[b].binLo);
        const double binHi = static_cast<double>(m_bandRanges[b].binHi);
        double bandPower = 0.0;
        if (binHi - binLo < 1.0) {
            const double mid = 0.5 * (binLo + binHi);
            const auto k0 = std::min(kHalfBins - 1u, static_cast<std::size_t>(std::floor(mid)));
            const auto k1 = std::min(kHalfBins - 1u, k0 + 1u);
            const double frac = mid - static_cast<double>(k0);
            bandPower = power[k0] * (1.0 - frac) + power[k1] * frac;
        } else {
            const auto kLo = std::min(kHalfBins - 1u, static_cast<std::size_t>(std::floor(binLo)));
            const auto kHi = std::min(kHalfBins - 1u, static_cast<std::size_t>(std::ceil(binHi)));
            double weightedSum = 0.0;
            double totalWeight = 0.0;
            double peakPower = 0.0;
            for (std::size_t k = kLo; k <= kHi; ++k) {
                const double cellLo = static_cast<double>(k) - 0.5;
                const double cellHi = static_cast<double>(k) + 0.5;
                const double overlap = std::max(0.0, std::min(binHi, cellHi) - std::max(binLo, cellLo));
                if (overlap > 0.0) {
                    const double contrib = power[k] * overlap;
                    weightedSum += contrib;
                    totalWeight += overlap;
                    peakPower = std::max(peakPower, contrib);
                }
            }
            const double avgPower = (totalWeight > 0.0) ? (weightedSum / totalWeight) : 0.0;
            // Blend RMS band power with local peak so crisp treble transients remain visible.
            bandPower = 0.65 * avgPower + 0.35 * peakPower;
        }
        const float db = static_cast<float>(10.0 * std::log10(std::max(bandPower, 1e-10))) + m_bandRanges[b].tiltDb;
        bandDb[b] = db;
        peakBandDb = std::max(peakBandDb, db);
    }

    if (peakBandDb > -52.0f) {
        const float targetRef = std::clamp(peakBandDb + 3.0f, kMinAgcRefDb, kMaxAgcRefDb);
        const float agcAlpha = (targetRef > m_agcRefDb) ? 0.08f : 0.015f;
        m_agcRefDb += (targetRef - m_agcRefDb) * agcAlpha;
    }

    const float floorDb = m_agcRefDb - kDynamicRangeDb;
    std::array<float, kBandCount> rawNorm{};
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const float lin = std::clamp((bandDb[b] - floorDb) / kDynamicRangeDb, 0.0f, 1.0f);
        rawNorm[b] = std::pow(lin, 1.15f);
    }

    // Gentle 3-tap spatial smoothing turns isolated bin jitter into musical hills.
    std::array<float, kBandCount> smoothed{};
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const float prev = (b > 0) ? rawNorm[b - 1u] : rawNorm[b];
        const float next = (b + 1u < kBandCount) ? rawNorm[b + 1u] : rawNorm[b];
        smoothed[b] = 0.16f * prev + 0.68f * rawNorm[b] + 0.16f * next;
    }

    // Apply an asymmetric temporal envelope with a fast attack and a slower release.
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const float target = smoothed[b];
        if (target >= m_bands[b]) {
            m_bands[b] += (target - m_bands[b]) * 0.62f;
        } else {
            m_bands[b] = std::max(target, m_bands[b] * 0.85f + target * 0.15f - 0.003f);
        }
        m_bands[b] = std::clamp(m_bands[b], 0.0f, 1.0f);
    }
}

void AudioSpectrumAnalyzer::decayStep(float factor)
{
    const float f = std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 0.86f;
    for (float& v : m_bands) {
        v *= f;
        if (v < 0.005f) {
            v = 0.0f;
        }
    }
    m_rms *= f;
    if (m_rms < 0.005f) {
        m_rms = 0.0f;
    }
}

} // namespace LumenCore
