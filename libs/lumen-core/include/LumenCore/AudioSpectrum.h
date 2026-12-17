// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "lumencore_export.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace LumenCore {

/// Real-time 16-band logarithmic Goertzel audio spectrum analyzer for s16le stereo PCM.
class LUMENCORE_EXPORT AudioSpectrumAnalyzer
{
public:
    static constexpr std::size_t kBandCount = 16;

    explicit AudioSpectrumAnalyzer(int sampleRateHz = 48000);

    void reset();

    /// Feeds interleaved signed 16-bit PCM frames and updates smoothed normalized band levels [0, 1].
    void pushInterleavedS16(const std::int16_t* samples, std::size_t frameCount, int channels = 2);

    /// Decays bands gently when playback is paused or muted.
    void decayStep(float factor = 0.82f);

    [[nodiscard]] const std::array<float, kBandCount>& bands() const noexcept
    {
        return m_bands;
    }

    [[nodiscard]] float rmsLevel() const noexcept
    {
        return m_rms;
    }

private:
    int m_sampleRate = 48000;
    std::array<float, kBandCount> m_centerHz{};
    std::array<float, kBandCount> m_bands{};
    float m_rms = 0.0f;
};

} // namespace LumenCore
