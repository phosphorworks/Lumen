// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/AudioSpectrum.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace LumenCore {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kMaxWindowFrames = 1024u;
} // namespace

AudioSpectrumAnalyzer::AudioSpectrumAnalyzer(int sampleRateHz)
    : m_sampleRate(std::max(8000, sampleRateHz))
{
    constexpr double kMinHz = 45.0;
    const double maxHz = std::min(16000.0, static_cast<double>(m_sampleRate) * 0.45);
    for (std::size_t i = 0; i < kBandCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kBandCount - 1);
        m_centerHz[i] = static_cast<float>(kMinHz * std::pow(maxHz / kMinHz, t));
    }
}

void AudioSpectrumAnalyzer::reset()
{
    m_bands.fill(0.0f);
    m_rms = 0.0f;
}

void AudioSpectrumAnalyzer::pushInterleavedS16(const std::int16_t* samples, std::size_t frameCount, int channels)
{
    if (!samples || frameCount == 0 || channels <= 0) {
        return;
    }
    const std::size_t n = std::min<std::size_t>(frameCount, kMaxWindowFrames);
    std::array<double, kMaxWindowFrames> mono{};
    double sumSq = 0.0;
    const double invChannels = 1.0 / static_cast<double>(channels);
    for (std::size_t i = 0; i < n; ++i) {
        double acc = 0.0;
        for (int c = 0; c < channels; ++c) {
            acc += static_cast<double>(samples[i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(c)])
                / 32768.0;
        }
        const double s = acc * invChannels;
        sumSq += s * s;
        const double w =
            (n > 1) ? 0.5 * (1.0 - std::cos((2.0 * kPi * static_cast<double>(i)) / static_cast<double>(n - 1))) : 1.0;
        mono[i] = s * w;
    }
    const float instantRms = static_cast<float>(std::clamp(std::sqrt(sumSq / static_cast<double>(n)), 0.0, 1.0));
    m_rms = std::max(instantRms, m_rms * 0.85f);

    for (std::size_t b = 0; b < kBandCount; ++b) {
        const double omega = (2.0 * kPi * static_cast<double>(m_centerHz[b])) / static_cast<double>(m_sampleRate);
        const double coeff = 2.0 * std::cos(omega);
        double q0 = 0.0;
        double q1 = 0.0;
        double q2 = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            q0 = coeff * q1 - q2 + mono[i];
            q2 = q1;
            q1 = q0;
        }
        const double power = q1 * q1 + q2 * q2 - q1 * q2 * coeff;
        const double mag = std::sqrt(std::max(0.0, power)) / (static_cast<double>(n) * 0.25);
        const double db = 20.0 * std::log10(std::max(mag, 1e-4));
        const float norm = static_cast<float>(std::clamp((db + 54.0) / 54.0, 0.0, 1.0));
        m_bands[b] = (norm >= m_bands[b]) ? norm : (m_bands[b] * 0.78f + norm * 0.22f);
    }
}

void AudioSpectrumAnalyzer::decayStep(float factor)
{
    const float f = std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 0.82f;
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
