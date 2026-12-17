// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <LumenCore/SidebandProtocol.h>
#include "lumencore_export.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace LumenCore {

enum class RingSlotState : std::uint8_t {
    Free = 0,
    Writing = 1,
    InFlight = 2,
};

struct RingSlotInfo
{
    std::uint32_t index = 0;
    std::uint64_t offset = 0;
    RingSlotState state = RingSlotState::Free;
    std::uint64_t frameId = 0;
};

struct TelemetrySnapshot
{
    bool connected = false;
    bool usingRingPool = false;
    bool paneVisible = true;
    std::uint32_t transportFlags = 0;
    std::uint32_t poolId = 0;
    std::uint64_t poolSlotBytes = 0;
    std::uint64_t poolTotalBytes = 0;
    std::uint32_t widthPx = 0;
    std::uint32_t heightPx = 0;
    std::uint32_t sourceWidthPx = 0;
    std::uint32_t sourceHeightPx = 0;
    double sourceFps = 0.0;
    std::string videoCodec;
    int bitDepth = 8;
    std::string audioSinkName;
    std::uint64_t framesSent = 0;
    std::uint64_t framesReleased = 0;
    std::uint64_t framesDropped = 0;
    std::uint32_t v1ThumbnailsUploaded = 0;
    double lastUploadUs = 0.0;
    double avgUploadUs = 0.0;
    double currentFps = 0.0;
    std::vector<RingSlotInfo> ringSlots;
};

/// Reusable mmap-backed memfd ring buffer for zero-copy RGBA8 video frames.
class LUMENCORE_EXPORT VideoRingPool
{
public:
    VideoRingPool() = default;
    ~VideoRingPool();
    VideoRingPool(const VideoRingPool&) = delete;
    VideoRingPool& operator=(const VideoRingPool&) = delete;

    bool create(std::uint32_t poolId, std::uint32_t widthPx, std::uint32_t heightPx, std::uint32_t slotCount,
                std::string& error);
    void destroy();

    [[nodiscard]] bool isValid() const noexcept
    {
        return m_fd >= 0 && m_mapping != nullptr;
    }
    [[nodiscard]] int fd() const noexcept
    {
        return m_fd;
    }
    [[nodiscard]] std::uint32_t poolId() const noexcept
    {
        return m_poolId;
    }
    [[nodiscard]] std::uint32_t widthPx() const noexcept
    {
        return m_widthPx;
    }
    [[nodiscard]] std::uint32_t heightPx() const noexcept
    {
        return m_heightPx;
    }
    [[nodiscard]] std::uint32_t strideBytes() const noexcept
    {
        return m_strideBytes;
    }
    [[nodiscard]] std::uint32_t frameBytes() const noexcept
    {
        return m_frameBytes;
    }
    [[nodiscard]] std::uint64_t totalBytes() const noexcept
    {
        return m_totalBytes;
    }
    [[nodiscard]] std::uint32_t slotCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_slots.size());
    }

    /// Acquires a free slot for writing. Returns -1 when all slots are in flight.
    [[nodiscard]] int acquireWriteSlot();
    [[nodiscard]] std::uint8_t* slotData(int slotIndex) noexcept;
    [[nodiscard]] std::uint64_t slotOffset(int slotIndex) const noexcept;
    void markInFlight(int slotIndex, std::uint64_t frameId);
    void abortWrite(int slotIndex);
    bool releaseByFrameId(std::uint64_t frameId);
    [[nodiscard]] std::vector<RingSlotInfo> slotStates() const;

private:
    int m_fd = -1;
    std::uint8_t* m_mapping = nullptr;
    std::uint32_t m_poolId = 0;
    std::uint32_t m_widthPx = 0;
    std::uint32_t m_heightPx = 0;
    std::uint32_t m_strideBytes = 0;
    std::uint32_t m_frameBytes = 0;
    std::uint64_t m_totalBytes = 0;
    std::vector<RingSlotInfo> m_slots;
};

/// POSIX Unix-socket client for Afterglow's `afterglow.media.v1` sideband protocol.
class LUMENCORE_EXPORT SidebandClient
{
public:
    SidebandClient() = default;
    ~SidebandClient();
    SidebandClient(const SidebandClient&) = delete;
    SidebandClient& operator=(const SidebandClient&) = delete;

    void setStopCheck(std::function<bool()> stop)
    {
        m_stop = std::move(stop);
    }

    bool connect(const std::string& socketPath, const Protocol::Token& token, int timeoutMs, std::string& error);
    void close();

    [[nodiscard]] bool isOpen() const noexcept
    {
        return m_fd >= 0;
    }
    [[nodiscard]] const Protocol::Capabilities& capabilities() const noexcept
    {
        return m_caps;
    }

    /// Uploads a single v1 image (thumbnail or cover art) using sealed memfd or inline fallback.
    bool uploadImage(Protocol::Codec codec, std::uint32_t widthPx, std::uint32_t heightPx, const std::uint8_t* data,
                     std::size_t size, std::uint32_t& outImageId, std::string& error);

    struct StreamEvent
    {
        enum class Kind {
            None,
            FrameReleased,
            VisibilityChanged,
            StreamClosed,
            ServerError,
        };
        Kind kind = Kind::None;
        std::uint32_t streamId = 0;
        std::uint64_t releasedFrameId = 0;
        bool visible = true;
        std::string errorMessage;
    };

    bool openVideoStream(std::uint32_t widthPx, std::uint32_t heightPx, std::uint32_t& outStreamId,
                         std::uint32_t& outImageId, std::string& error);
    bool createPool(std::uint32_t poolId, int memfd, std::uint64_t sizeBytes, std::string& error);
    bool destroyPool(std::uint32_t poolId, std::string& error);
    bool sendVideoFrame(std::uint32_t streamId, const Protocol::VideoFrame& frame, std::string& error);
    bool closeStream(std::uint32_t streamId, Protocol::CloseReason reason, std::string& error);
    bool pollEvent(int timeoutMs, StreamEvent& out, std::string& error);

private:
    using Clock = std::chrono::steady_clock;

    bool waitFd(short events, Clock::time_point deadline, std::string& error);
    bool writeAll(const void* data, std::size_t size, Clock::time_point deadline, std::string& error);
    bool sendFrameWithFd(const std::vector<std::uint8_t>& frameBytes, int fd, Clock::time_point deadline,
                         std::string& error);
    bool readFrame(Protocol::Frame& out, Clock::time_point deadline, std::string& error);
    bool decodeEvent(const Protocol::Frame& frame, StreamEvent& out, std::string& error);

    int m_fd = -1;
    int m_timeoutMs = 5000;
    std::uint32_t m_seq = 1;
    std::function<bool()> m_stop;
    Protocol::Capabilities m_caps;
    Protocol::FrameReader m_reader{false, Protocol::kDefaultMaxInlineBytes};
    std::deque<StreamEvent> m_pendingEvents;
};

} // namespace LumenCore
