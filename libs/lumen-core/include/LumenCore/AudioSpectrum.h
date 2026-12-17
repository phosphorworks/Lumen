// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "lumencore_export.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace LumenCore {

/// Real-time 48-band logarithmic FFT audio spectrum analyzer for s16le PCM.
class LUMENCORE_EXPORT AudioSpectrumAnalyzer
{
public:
    static constexpr std::size_t kBandCount = 48;
    static constexpr std::size_t kFftSize = 2048;

    explicit AudioSpectrumAnalyzer(int sampleRateHz = 48000);

    void reset();

    /// Feeds interleaved signed 16-bit PCM frames and updates smoothed normalized band levels [0, 1].
    void pushInterleavedS16(const std::int16_t* samples, std::size_t frameCount, int channels = 2);

    /// Decays bands gently when playback is paused or muted.
    void decayStep(float factor = 0.86f);

    [[nodiscard]] const std::array<float, kBandCount>& bands() const noexcept
    {
        return m_bands;
    }

    [[nodiscard]] float rmsLevel() const noexcept
    {
        return m_rms;
    }

private:
    static constexpr float kDefaultAgcRefDb = -6.0f;

    struct BandRange
    {
        float binLo = 1.0f;
        float binHi = 1.0f;
        float tiltDb = 0.0f;
    };

    int m_sampleRate = 48000;
    std::array<BandRange, kBandCount> m_bandRanges{};
    std::array<float, kFftSize> m_ring{};
    std::size_t m_ringPos = 0;
    std::size_t m_ringFilled = 0;
    std::array<float, kBandCount> m_bands{};
    float m_agcRefDb = kDefaultAgcRefDb;
    float m_rms = 0.0f;
};

} // namespace LumenCore
