// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/AudioSpectrum.h>
#include <LumenCore/MediaProbe.h>
#include <LumenCore/PlaylistQueue.h>
#include <LumenCore/TuiRenderer.h>

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace LumenCore;

class PlayerComponentsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parseFfprobeJsonExtractsTracksChaptersAndCover()
    {
        const QByteArray sample = R"json({
            "format": {
                "filename": "/media/demo.mkv",
                "duration": "125.5",
                "tags": { "TITLE": "Starlight Demo", "artist": "Phosphor Team" }
            },
            "streams": [
                { "index": 0, "codec_type": "video", "codec_name": "h264", "width": 1920, "height": 1080, "avg_frame_rate": "60000/1001", "disposition": { "default": 1 } },
                { "index": 1, "codec_type": "audio", "codec_name": "opus", "channels": 2, "sample_rate": "48000", "tags": { "language": "eng" }, "disposition": { "default": 1 } },
                { "index": 2, "codec_type": "audio", "codec_name": "aac", "channels": 2, "sample_rate": "48000", "tags": { "language": "jpn" } },
                { "index": 3, "codec_type": "subtitle", "codec_name": "ass", "tags": { "language": "eng" } },
                { "index": 4, "codec_type": "video", "codec_name": "mjpeg", "disposition": { "attached_pic": 1 } }
            ],
            "chapters": [
                { "start_time": "60.0", "end_time": "125.5", "tags": { "title": "Main Act" } },
                { "start_time": "0.0", "end_time": "60.0", "tags": { "title": "Intro" } }
            ]
        })json";

        const auto info = parseFfprobeJson(sample);
        QVERIFY(info.has_value());
        QCOMPARE(info->title, QStringLiteral("Starlight Demo"));
        QCOMPARE(info->artist, QStringLiteral("Phosphor Team"));
        QVERIFY(std::abs(info->durationSec - 125.5) < 0.01);
        QVERIFY(info->hasVideo);
        QVERIFY(info->hasAudio);
        QVERIFY(info->hasAttachedCover);
        QCOMPARE(info->widthPx, 1920u);
        QCOMPARE(info->heightPx, 1080u);
        QVERIFY(info->fps > 59.9 && info->fps < 60.0);
        QCOMPARE(info->audioTracks.size(), 2);
        QCOMPARE(info->subtitleTracks.size(), 1);
        QCOMPARE(info->chapters.size(), 2);
        // Chapters must be sorted by startSec.
        QCOMPARE(info->chapters[0].title, QStringLiteral("Intro"));
        QCOMPARE(info->chapters[1].title, QStringLiteral("Main Act"));

        QVERIFY(!parseFfprobeJson(QByteArrayLiteral("not json")).has_value());
    }

    void audioSpectrumRespondsToToneAndDecays()
    {
        AudioSpectrumAnalyzer analyzer(48000);
        std::vector<std::int16_t> pcm(1024u * 2u, 0);
        constexpr double kFreqHz = 440.0;
        constexpr double kTwoPi = 6.283185307179586;
        for (std::size_t i = 0; i < 1024u; ++i) {
            const auto sample =
                static_cast<std::int16_t>(std::sin(kTwoPi * kFreqHz * static_cast<double>(i) / 48000.0) * 20000.0);
            pcm[i * 2u] = sample;
            pcm[i * 2u + 1u] = sample;
        }
        analyzer.pushInterleavedS16(pcm.data(), 1024u, 2);
        QVERIFY(analyzer.rmsLevel() > 0.3f);
        float maxBand = 0.0f;
        for (float b : analyzer.bands()) {
            maxBand = std::max(maxBand, b);
        }
        QVERIFY(maxBand > 0.5f);

        for (int i = 0; i < 40; ++i) {
            analyzer.decayStep(0.8f);
        }
        QCOMPARE(analyzer.rmsLevel(), 0.0f);
    }

    void playlistQueueFilterAndChapters()
    {
        PlaylistQueue q;
        QueueItem a;
        a.path = QStringLiteral("/media/alpha.mkv");
        a.title = QStringLiteral("Alpha Trailer");
        q.addItem(a);
        QueueItem b;
        b.path = QStringLiteral("/media/beta.flac");
        b.title = QStringLiteral("Beta Soundtrack");
        q.addItem(b);

        QCOMPARE(q.count(), 2);
        QCOMPARE(q.currentIndex(), 0);
        q.setFilter(QStringLiteral("sound"));
        const auto filtered = q.filteredIndices();
        QCOMPARE(filtered.size(), 1);
        QCOMPARE(filtered[0], 1);

        q.setThumbnailImageId(0, 501u);
        QCOMPARE(q.itemAt(0)->thumbnailImageId, 501u);

        QVector<ChapterMark> chs{
            ChapterMark{0.0, 30.0, QStringLiteral("Opening")},
            ChapterMark{30.0, 90.0, QStringLiteral("Scene 2")},
            ChapterMark{90.0, 120.0, QStringLiteral("Credits")},
        };
        QCOMPARE(PlaylistQueue::chapterIndexAt(chs, 45.0), 1);
        QCOMPARE(PlaylistQueue::nextChapterStart(chs, 45.0).value_or(-1.0), 90.0);
        QCOMPARE(PlaylistQueue::previousChapterStart(chs, 45.0).value_or(-1.0), 30.0);
    }

    void tuiRendererProducesSplitViewportPlacementsHudAndFallback()
    {
        TuiState st;
        st.title = QStringLiteral("Starlight Demo");
        st.playing = true;
        st.positionSec = 42.0;
        st.durationSec = 120.0;
        st.splitQueueOpen = true;
        st.telemetryHudOpen = true;
        st.mainImageId = 101u;
        st.telemetry.connected = true;
        st.telemetry.usingRingPool = true;
        st.telemetry.transportFlags =
            Protocol::TransportFlag::kInline | Protocol::TransportFlag::kMemfd | Protocol::TransportFlag::kPool;
        st.telemetry.currentFps = 59.9;
        st.telemetry.lastUploadUs = 140.0;
        st.telemetry.avgUploadUs = 152.0;
        st.telemetry.ringSlots = {
            RingSlotInfo{0, 0, RingSlotState::Free, 0},
            RingSlotInfo{1, 4096, RingSlotState::InFlight, 12},
            RingSlotInfo{2, 8192, RingSlotState::Writing, 0},
        };
        QueueItem qi;
        qi.title = QStringLiteral("Starlight Demo");
        qi.thumbnailImageId = 202u;
        st.queueItems.push_back(qi);
        st.filteredQueueIndices.push_back(0);
        st.chapters.push_back(ChapterMark{0.0, 60.0, QStringLiteral("Intro")});
        st.chapters.push_back(ChapterMark{60.0, 120.0, QStringLiteral("Finale")});

        const auto frame = TuiRenderer::renderFrame(st, 120, 32);
        QVERIFY(!frame.ansiBytes.empty());
        QVERIFY(frame.viewportRect.cols > 40);
        QVERIFY(frame.viewportRect.rows > 10);
        // Expect 1 main video placement + 1 queue v1 thumbnail placement.
        QCOMPARE(frame.placements.size(), std::size_t{2});
        QCOMPARE(frame.placements[0].command.imageId, 101u);
        QCOMPARE(frame.placements[1].command.imageId, 202u);
        QVERIFY(frame.ansiBytes.find("PROTOCOL TELEMETRY HUD") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("v2 Ring Pool") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("\x1b]24569;a=place,m=101") != std::string::npos);

        // Fallback mode without sideband connection emits no OSC 24569 placements.
        st.telemetry.connected = false;
        const auto fallback = TuiRenderer::renderFrame(st, 80, 24);
        QCOMPARE(fallback.placements.size(), std::size_t{0});
        QVERIFY(fallback.ansiBytes.find("Fallback TUI") != std::string::npos);

        // Stale placement removals emit a=remove for placements no longer present.
        const std::string removals = TuiRenderer::formatStaleRemovals(frame.placements, fallback.placements);
        QVERIFY(removals.find("\x1b]24569;a=remove,m=101,p=1\x1b\\") != std::string::npos);
        QVERIFY(removals.find("\x1b]24569;a=remove,m=202,p=1000\x1b\\") != std::string::npos);

        // C0, DEL, C1 (0xC2 0x9B CSI), and malformed UTF-8 in media metadata are stripped before terminal output.
        TuiState hostile;
        hostile.title = QString::fromUtf8(
            "Bad\x1b[31mTitle\xC2\x9B"
            "2J\x7F"
            "End");
        const auto safeFrame = TuiRenderer::renderFrame(hostile, 80, 24);
        QVERIFY(safeFrame.ansiBytes.find("Bad[31mTitle2JEnd") != std::string::npos);
        QVERIFY(safeFrame.ansiBytes.find("\xC2\x9B") == std::string::npos);

        // Small terminals (< 40x14) render a clipped notice without emitting placements.
        const auto tinyFrame = TuiRenderer::renderFrame(st, 30, 10);
        QCOMPARE(tinyFrame.placements.size(), std::size_t{0});
        QVERIFY(tinyFrame.ansiBytes.find("too small") != std::string::npos);
    }
};

QTEST_MAIN(PlayerComponentsTest)
#include "test_player_components.moc"
