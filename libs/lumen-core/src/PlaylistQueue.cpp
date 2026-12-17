// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/PlaylistQueue.h>

#include <QFileInfo>

namespace LumenCore {

void PlaylistQueue::addItem(QueueItem item)
{
    if (item.title.isEmpty() && !item.path.isEmpty()) {
        item.title = QFileInfo(item.path).completeBaseName();
        if (item.title.isEmpty()) {
            item.title = QFileInfo(item.path).fileName();
        }
    }
    m_items.push_back(std::move(item));
    if (m_currentIndex < 0) {
        m_currentIndex = 0;
    }
}

void PlaylistQueue::clear()
{
    m_items.clear();
    m_currentIndex = -1;
}

const QueueItem* PlaylistQueue::currentItem() const noexcept
{
    return itemAt(m_currentIndex);
}

QueueItem* PlaylistQueue::itemAt(int index) noexcept
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return nullptr;
    }
    return &m_items[index];
}

const QueueItem* PlaylistQueue::itemAt(int index) const noexcept
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return nullptr;
    }
    return &m_items[index];
}

bool PlaylistQueue::selectIndex(int index)
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return false;
    }
    m_currentIndex = index;
    return true;
}

bool PlaylistQueue::selectNext(bool wrap)
{
    if (m_items.isEmpty()) {
        return false;
    }
    if (m_currentIndex + 1 < static_cast<int>(m_items.size())) {
        ++m_currentIndex;
        return true;
    }
    if (wrap) {
        m_currentIndex = 0;
        return true;
    }
    return false;
}

bool PlaylistQueue::selectPrevious(bool wrap)
{
    if (m_items.isEmpty()) {
        return false;
    }
    if (m_currentIndex > 0) {
        --m_currentIndex;
        return true;
    }
    if (wrap) {
        m_currentIndex = static_cast<int>(m_items.size()) - 1;
        return true;
    }
    return false;
}

void PlaylistQueue::setFilter(const QString& text)
{
    m_filter = text;
}

QVector<int> PlaylistQueue::filteredIndices() const
{
    QVector<int> out;
    out.reserve(m_items.size());
    const QString needle = m_filter.trimmed();
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (needle.isEmpty() || m_items[i].title.contains(needle, Qt::CaseInsensitive)
            || m_items[i].path.contains(needle, Qt::CaseInsensitive)) {
            out.push_back(i);
        }
    }
    return out;
}

void PlaylistQueue::setThumbnailImageId(int index, std::uint32_t imageId)
{
    if (auto* item = itemAt(index)) {
        item->thumbnailImageId = imageId;
        item->thumbnailTried = true;
    }
}

int PlaylistQueue::chapterIndexAt(const QVector<ChapterMark>& chapters, double positionSec) noexcept
{
    int active = -1;
    for (int i = 0; i < static_cast<int>(chapters.size()); ++i) {
        if (chapters[i].startSec <= positionSec + 0.05) {
            active = i;
        } else {
            break;
        }
    }
    return active;
}

std::optional<double> PlaylistQueue::nextChapterStart(const QVector<ChapterMark>& chapters, double positionSec) noexcept
{
    for (const auto& ch : chapters) {
        if (ch.startSec > positionSec + 0.25) {
            return ch.startSec;
        }
    }
    return std::nullopt;
}

std::optional<double> PlaylistQueue::previousChapterStart(const QVector<ChapterMark>& chapters,
                                                          double positionSec) noexcept
{
    for (int i = static_cast<int>(chapters.size()) - 1; i >= 0; --i) {
        if (chapters[i].startSec < positionSec - 1.5) {
            return chapters[i].startSec;
        }
    }
    return std::nullopt;
}

} // namespace LumenCore
