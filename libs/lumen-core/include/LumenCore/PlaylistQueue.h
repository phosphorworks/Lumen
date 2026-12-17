// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <LumenCore/MediaProbe.h>
#include "lumencore_export.h"

#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace LumenCore {

struct QueueItem
{
    QString path;
    QString title;
    double durationSec = 0.0;
    bool hasVideo = false;
    std::uint32_t thumbnailImageId = 0;
    bool metadataProbed = false;
    bool thumbnailTried = false;
    MediaInfo metadata;
};

/// Filterable playback queue with v1 sideband thumbnail state and chapter navigation helpers.
class LUMENCORE_EXPORT PlaylistQueue
{
public:
    void addItem(QueueItem item);
    void clear();

    [[nodiscard]] int count() const noexcept
    {
        return static_cast<int>(m_items.size());
    }
    [[nodiscard]] bool isEmpty() const noexcept
    {
        return m_items.isEmpty();
    }
    [[nodiscard]] int currentIndex() const noexcept
    {
        return m_currentIndex;
    }
    [[nodiscard]] const QueueItem* currentItem() const noexcept;
    [[nodiscard]] QueueItem* itemAt(int index) noexcept;
    [[nodiscard]] const QueueItem* itemAt(int index) const noexcept;

    bool selectIndex(int index);
    bool selectNext(bool wrap = false);
    bool selectPrevious(bool wrap = false);

    void setFilter(const QString& text);
    [[nodiscard]] const QString& filter() const noexcept
    {
        return m_filter;
    }
    /// Returns original queue indices matching the active case-insensitive filter.
    [[nodiscard]] QVector<int> filteredIndices() const;

    void setThumbnailImageId(int index, std::uint32_t imageId);

    /// Returns the active chapter index for @p positionSec, or -1 if none.
    [[nodiscard]] static int chapterIndexAt(const QVector<ChapterMark>& chapters, double positionSec) noexcept;
    [[nodiscard]] static std::optional<double> nextChapterStart(const QVector<ChapterMark>& chapters,
                                                                double positionSec) noexcept;
    [[nodiscard]] static std::optional<double> previousChapterStart(const QVector<ChapterMark>& chapters,
                                                                    double positionSec) noexcept;

private:
    QVector<QueueItem> m_items;
    int m_currentIndex = -1;
    QString m_filter;
};

} // namespace LumenCore
