// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/AudioSpectrum.h>
#include <LumenCore/MediaProbe.h>
#include <LumenCore/PlaylistQueue.h>
#include <LumenCore/TuiRenderer.h>

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string>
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
                { "index": 0, "codec_type": "video", "codec_name": "hevc", "pix_fmt": "yuv420p10le", "width": 1920, "height": 1080, "avg_frame_rate": "60000/1001", "disposition": { "default": 1 } },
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
        QCOMPARE(info->videoCodec, QStringLiteral("hevc"));
        QCOMPARE(info->bitDepth, 10);
        QVERIFY(info->fps > 59.9 && info->fps < 60.0);
        QCOMPARE(info->audioTracks.size(), 2);
        QCOMPARE(info->subtitleTracks.size(), 1);
        QCOMPARE(info->chapters.size(), 2);
        // Chapters must be sorted by startSec.
        QCOMPARE(info->chapters[0].title, QStringLiteral("Intro"));
        QCOMPARE(info->chapters[1].title, QStringLiteral("Main Act"));

        // Verify bit-depth heuristic avoids nv12/yuv410p false positives and handles 16-bit and numeric JSON.
        const auto nv12 = parseFfprobeJson(
            R"json({"streams":[{"index":0,"codec_type":"video","codec_name":"h264","pix_fmt":"nv12"}]})json");
        QVERIFY(nv12.has_value());
        QCOMPARE(nv12->bitDepth, 8);
        const auto yuv410 = parseFfprobeJson(
            R"json({"streams":[{"index":0,"codec_type":"video","codec_name":"h264","pix_fmt":"yuv410p"}]})json");
        QVERIFY(yuv410.has_value());
        QCOMPARE(yuv410->bitDepth, 8);
        const auto p16 = parseFfprobeJson(
            R"json({"streams":[{"index":0,"codec_type":"video","codec_name":"ffv1","pix_fmt":"yuv420p16le"}]})json");
        QVERIFY(p16.has_value());
        QCOMPARE(p16->bitDepth, 16);
        const auto numBits = parseFfprobeJson(
            R"json({"streams":[{"index":0,"codec_type":"video","codec_name":"hevc","pix_fmt":"yuv420p","bits_per_raw_sample":10}]})json");
        QVERIFY(numBits.has_value());
        QCOMPARE(numBits->bitDepth, 10);

        QVERIFY(!parseFfprobeJson(QByteArrayLiteral("not json")).has_value());
    }

    void parseWebVttAndActiveSubtitleLookup()
    {
        const QByteArray vtt =
            "\xEF\xBB\xBFWEBVTT\r\n\r\n"
            "NOTE header comment\r\n\r\n"
            "00:00:05.000 --> 00:00:09.500\talign:center\r\n"
            "{\\an8}<i>All trains &amp;lt;coaches&amp;gt; &amp; cars</i>\r\n"
            "depart before twilight.\r\n\r\n"
            "00:01.000 --> 00:03.000\r\n"
            "Departure platform.\r\n\r\n"
            "bad --> timestamp\r\n"
            "ignored\r\n";

        const auto cues = parseWebVtt(vtt);
        QCOMPARE(cues.size(), 2);
        QCOMPARE(cues[0].text, QStringLiteral("Departure platform."));
        QCOMPARE(cues[1].text, QStringLiteral("All trains &lt;coaches&gt; & cars depart before twilight."));

        QCOMPARE(activeSubtitleAt(cues, 0.5), QString());
        QCOMPARE(activeSubtitleAt(cues, 2.0), QStringLiteral("Departure platform."));
        QCOMPARE(activeSubtitleAt(cues, 4.0), QString());
        QCOMPARE(activeSubtitleAt(cues, 6.0),
                 QStringLiteral("All trains &lt;coaches&gt; & cars depart before twilight."));
        QCOMPARE(activeSubtitleAt(cues, std::numeric_limits<double>::quiet_NaN()), QString());
    }

    void parseSgrMouseValidatesSequences()
    {
        const auto press = TuiRenderer::parseSgrMouse("<0;42;15M");
        QVERIFY(press.has_value());
        QCOMPARE(press->button, 0);
        QCOMPARE(press->col, 42);
        QCOMPARE(press->row, 15);
        QVERIFY(press->pressed);

        const auto release = TuiRenderer::parseSgrMouse("<0;42;15m");
        QVERIFY(release.has_value());
        QVERIFY(!release->pressed);

        const auto wheel = TuiRenderer::parseSgrMouse("<64;10;5M");
        QVERIFY(wheel.has_value());
        QCOMPARE(wheel->button, 64);

        QVERIFY(!TuiRenderer::parseSgrMouse("0;10;10M").has_value());
        QVERIFY(!TuiRenderer::parseSgrMouse("<0;0;10M").has_value());
        QVERIFY(!TuiRenderer::parseSgrMouse("<-1;10;10M").has_value());
        QVERIFY(!TuiRenderer::parseSgrMouse("<0;10;10;1M").has_value());
        QVERIFY(!TuiRenderer::parseSgrMouse("<0;10;10X").has_value());
    }

    void audioSpectrumRespondsToToneAndDecays()
    {
        AudioSpectrumAnalyzer analyzer(48000);
        QCOMPARE(analyzer.bands().size(), std::size_t{48});
        constexpr double kTwoPi = 6.283185307179586;

        auto makeStereoSine = [&](double freqHz, std::size_t frames, std::size_t startFrame) {
            std::vector<std::int16_t> pcm(frames * 2u, 0);
            for (std::size_t i = 0; i < frames; ++i) {
                const auto sample = static_cast<std::int16_t>(
                    std::sin(kTwoPi * freqHz * static_cast<double>(startFrame + i) / 48000.0) * 20000.0);
                pcm[i * 2u] = sample;
                pcm[i * 2u + 1u] = sample;
            }
            return pcm;
        };

        // Guard invalid arguments without crashing or mutating zero state.
        analyzer.pushInterleavedS16(nullptr, 1024u, 2);
        const std::vector<std::int16_t> tiny(8u, 1000);
        analyzer.pushInterleavedS16(tiny.data(), 0u, 2);
        analyzer.pushInterleavedS16(tiny.data(), 4u, 0);
        analyzer.pushInterleavedS16(tiny.data(), 4u, 99);
        QCOMPARE(analyzer.rmsLevel(), 0.0f);

        // Stream 5 chunks of 512 frames (2560 total) so the 2048-sample ring buffer wraps past zero.
        for (std::size_t chunk = 0; chunk < 5u; ++chunk) {
            const auto pcm = makeStereoSine(440.0, 512u, chunk * 512u);
            analyzer.pushInterleavedS16(pcm.data(), 512u, 2);
        }
        QVERIFY(analyzer.rmsLevel() > 0.3f);
        std::size_t peak440Idx = 0;
        float peak440Val = 0.0f;
        for (std::size_t i = 0; i < analyzer.bands().size(); ++i) {
            if (analyzer.bands()[i] > peak440Val) {
                peak440Val = analyzer.bands()[i];
                peak440Idx = i;
            }
        }
        QVERIFY(peak440Val > 0.6f);
        // 440 Hz maps to band ~19 on the 40 Hz..16 kHz log scale. Distant treble stays quiet.
        QVERIFY(peak440Idx >= 15u && peak440Idx <= 22u);
        QVERIFY(analyzer.bands()[44] < 0.15f);

        // Verify higher frequency tone peaks in upper bands while bass stays quiet.
        AudioSpectrumAnalyzer highAnalyzer(48000);
        for (std::size_t chunk = 0; chunk < 5u; ++chunk) {
            const auto pcm = makeStereoSine(4000.0, 512u, chunk * 512u);
            highAnalyzer.pushInterleavedS16(pcm.data(), 512u, 2);
        }
        std::size_t peak4kIdx = 0;
        float peak4kVal = 0.0f;
        for (std::size_t i = 0; i < highAnalyzer.bands().size(); ++i) {
            if (highAnalyzer.bands()[i] > peak4kVal) {
                peak4kVal = highAnalyzer.bands()[i];
                peak4kIdx = i;
            }
        }
        QVERIFY(peak4kVal > 0.6f);
        QVERIFY(peak4kIdx > 32u);
        QVERIFY(highAnalyzer.bands()[3] < 0.15f);

        // Verify reset clears bands, RMS, and ring-buffer state.
        highAnalyzer.reset();
        QCOMPARE(highAnalyzer.rmsLevel(), 0.0f);
        for (float b : highAnalyzer.bands()) {
            QCOMPARE(b, 0.0f);
        }

        auto inspectBraille = [](const std::string& s, bool& anyBraille, bool& anyRightDot) {
            anyBraille = false;
            anyRightDot = false;
            for (std::size_t i = 0; i + 2 < s.size(); ++i) {
                const auto b0 = static_cast<unsigned char>(s[i]);
                const auto b1 = static_cast<unsigned char>(s[i + 1]);
                const auto b2 = static_cast<unsigned char>(s[i + 2]);
                if (b0 == 0xE2u && b1 >= 0xA0u && b1 <= 0xA3u && (b2 & 0xC0u) == 0x80u) {
                    const std::uint32_t cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                    if (cp >= 0x2801u && cp <= 0x28FFu) {
                        anyBraille = true;
                        if (((cp - 0x2800u) & 0xB8u) != 0u) {
                            anyRightDot = true;
                        }
                    }
                }
            }
        };

        auto countDistinctRgbEscapes = [](const std::string& s) {
            std::set<std::string> colors;
            std::size_t pos = 0;
            while ((pos = s.find("\x1b[38;2;", pos)) != std::string::npos) {
                const std::size_t end = s.find('m', pos);
                if (end == std::string::npos) {
                    break;
                }
                colors.insert(s.substr(pos, end - pos + 1));
                pos = end + 1;
            }
            return colors.size();
        };

        const auto specRows = TuiRenderer::renderSpectrumRows(analyzer.bands(), 40, 4);
        QCOMPARE(specRows.size(), std::size_t{4});
        bool anyBraille = false;
        for (const auto& row : specRows) {
            bool rowBraille = false;
            bool rowRight = false;
            inspectBraille(row, rowBraille, rowRight);
            anyBraille |= rowBraille;
            // Spaced vertical bars draw only left-column dots so adjacent columns stay visually separated.
            QVERIFY(!rowRight);
        }
        QVERIFY(anyBraille);
        QVERIFY(TuiRenderer::renderSpectrumRows(analyzer.bands(), 0, 4).empty());
        QVERIFY(TuiRenderer::renderSpectrumRows(analyzer.bands(), 40, 0).empty());

        // Continuous 24-bit RGB gradient emits more than 12 distinct colors across an active spectrum.
        std::array<float, AudioSpectrumAnalyzer::kBandCount> fullBands{};
        fullBands.fill(0.7f);
        const auto gradRows = TuiRenderer::renderSpectrumRows(fullBands, 40, 4);
        QCOMPARE(gradRows.size(), std::size_t{4});
        QVERIFY(countDistinctRgbEscapes(gradRows[3]) > 12u);
        const std::string gradBar = TuiRenderer::renderSpectrumBar(fullBands);
        QVERIFY(countDistinctRgbEscapes(gradBar) > 12u);

        for (int i = 0; i < 60; ++i) {
            analyzer.decayStep(0.8f);
        }
        QCOMPARE(analyzer.rmsLevel(), 0.0f);
        const auto silentRows = TuiRenderer::renderSpectrumRows(analyzer.bands(), 40, 4);
        QCOMPARE(silentRows.size(), std::size_t{4});
        for (const auto& row : silentRows) {
            bool rowBraille = false;
            bool rowRight = false;
            inspectBraille(row, rowBraille, rowRight);
            QVERIFY(!rowBraille);
            QCOMPARE(countDistinctRgbEscapes(row), std::size_t{0});
        }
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
        st.title = QStringLiteral("Observatory Express");
        st.filename = QStringLiteral("observatory_express_1080p60.mkv");
        st.activeSubtitleText = QStringLiteral("All trains depart before astronomical twilight.");
        st.playing = true;
        st.positionSec = 42.0;
        st.durationSec = 120.0;
        st.splitQueueOpen = true;
        st.telemetryHudOpen = true;
        st.mainImageId = 101u;
        st.telemetry.connected = true;
        st.telemetry.usingRingPool = true;
        st.telemetry.poolId = 1u;
        st.telemetry.poolSlotBytes = 1920u * 1080u * 4u;
        st.telemetry.poolTotalBytes = 4u * 1920u * 1080u * 4u;
        st.telemetry.sourceWidthPx = 1920u;
        st.telemetry.sourceHeightPx = 1080u;
        st.telemetry.sourceFps = 59.94;
        st.telemetry.videoCodec = "hevc";
        st.telemetry.bitDepth = 10;
        st.telemetry.audioSinkName = "PipeWire";
        st.telemetry.transportFlags =
            Protocol::TransportFlag::kInline | Protocol::TransportFlag::kMemfd | Protocol::TransportFlag::kPool;
        st.telemetry.currentFps = 59.94;
        st.telemetry.lastUploadUs = 280.0;
        st.telemetry.avgUploadUs = 290.0;
        st.telemetry.ringSlots = {
            RingSlotInfo{0, 0, RingSlotState::InFlight, 12},
            RingSlotInfo{1, 4096, RingSlotState::InFlight, 13},
            RingSlotInfo{2, 8192, RingSlotState::Writing, 0},
            RingSlotInfo{3, 12288, RingSlotState::Free, 0},
        };
        st.spectrumBands.fill(0.6f);
        QueueItem qi;
        qi.title = QStringLiteral("Observatory Express");
        qi.durationSec = 120.0;
        qi.thumbnailImageId = 202u;
        qi.metadata.videoCodec = QStringLiteral("hevc");
        qi.metadata.heightPx = 1080u;
        qi.metadata.fps = 60.0;
        st.queueItems.push_back(qi);
        st.filteredQueueIndices.push_back(0);
        st.chapters.push_back(ChapterMark{0.0, 60.0, QStringLiteral("Causeway to Meridian Dome")});
        st.chapters.push_back(ChapterMark{60.0, 120.0, QStringLiteral("Finale")});

        const auto frame = TuiRenderer::renderFrame(st, 160, 44);
        QVERIFY(!frame.ansiBytes.empty());
        QVERIFY(frame.viewportRect.cols > 80);
        QVERIFY(frame.viewportRect.rows > 20);
        // Expect 1 main video placement (z=-1) + 1 multi-cell queue v1 thumbnail placement (10x3).
        QCOMPARE(frame.placements.size(), std::size_t{2});
        QCOMPARE(frame.placements[0].command.imageId, 101u);
        QCOMPARE(frame.placements[0].command.zIndex, -1);
        QCOMPARE(frame.placements[1].command.imageId, 202u);
        QCOMPARE(frame.placements[1].command.cols, 10);
        QCOMPARE(frame.placements[1].command.rows, 3);
        QVERIFY(frame.ansiBytes.find("LUMEN TUI") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("VIDEO VIEWPORT") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("TRANSPORT & AUDIO") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("PROTOCOL TELEMETRY") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("RING SLOTS (zero-copy mmap)") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("QUEUE") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("v2 Ring Pool") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("HEVC 10-bit") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("All trains depart before astronomical twilight.") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("\x1b]24569;a=place,m=101") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("\x1b]24569;a=place,m=202,c=10,r=3") != std::string::npos);
        QVERIFY(frame.ansiBytes.find("[p] v1/v2") != std::string::npos);

        // Hit layout geometry matches rendered controls and queue cards.
        QVERIFY(frame.hitLayout.timelineBarRect.cols > 10);
        QVERIFY(frame.hitLayout.btnPlayRect.cols > 0);
        QVERIFY(frame.hitLayout.btnSpeedRect.cols > 0);
        QVERIFY(frame.hitLayout.btnSubRect.cols > 0);
        QVERIFY(frame.hitLayout.btnAudioRect.cols > 0);
        QVERIFY(frame.hitLayout.btnVolRect.cols > 0);
        QVERIFY(frame.hitLayout.queuePanelRect.cols > 20);
        QCOMPARE(frame.hitLayout.queueCardRects.size(), std::size_t{1});
        QCOMPARE(frame.hitLayout.queueCardRects[0].filteredRow, 0);

        // v1 mode labels viewport as (v1 Sideband), and control-only subtitle text draws no empty pill.
        TuiState noSubState = st;
        noSubState.telemetry.usingRingPool = false;
        noSubState.activeSubtitleText.clear();
        const auto noSubFrame = TuiRenderer::renderFrame(noSubState, 160, 44);
        TuiState v1State = noSubState;
        v1State.activeSubtitleText = QString::fromUtf8("\x1b\x07\x7F");
        const auto v1Frame = TuiRenderer::renderFrame(v1State, 160, 44);
        QVERIFY(v1Frame.ansiBytes.find("(v1 Sideband)") != std::string::npos);
        QVERIFY(v1Frame.ansiBytes.find("(LiveVideoSource)") == std::string::npos);
        QCOMPARE(v1Frame.ansiBytes, noSubFrame.ansiBytes);

        // Fullpane mode hides the right queue/telemetry column and drops thumbnail placements.
        TuiState full = st;
        full.fullpane = true;
        const auto fullFrame = TuiRenderer::renderFrame(full, 160, 44);
        QCOMPARE(fullFrame.placements.size(), std::size_t{1});
        QVERIFY(fullFrame.viewportRect.cols > frame.viewportRect.cols);

        // Fallback mode without sideband connection emits no OSC 24569 placements.
        st.telemetry.connected = false;
        const auto fallback = TuiRenderer::renderFrame(st, 100, 28);
        QCOMPARE(fallback.placements.size(), std::size_t{0});
        QVERIFY(fallback.ansiBytes.find("FALLBACK TUI") != std::string::npos);

        // Stale placement removals emit a=remove for placements no longer present.
        const std::string removals = TuiRenderer::formatStaleRemovals(frame.placements, fallback.placements);
        QVERIFY(removals.find("\x1b]24569;a=remove,m=101,p=1\x1b\\") != std::string::npos);
        QVERIFY(removals.find("\x1b]24569;a=remove,m=202,p=1000\x1b\\") != std::string::npos);

        // C0, DEL, C1 (0xC2 0x9B CSI), and malformed UTF-8 in media metadata and audio/subtitle badges are stripped.
        TuiState hostile;
        hostile.title = QString::fromUtf8(
            "Bad\x1b[31mTitle\xC2\x9B"
            "2J\x7F"
            "End");
        hostile.statusMessage = QStringLiteral("Sideband notice visible");
        hostile.activeAudioTrack = 0;
        hostile.activeSubtitleTrack = 0;
        MediaTrack badAudio;
        badAudio.codec = QString::fromUtf8("op\x1b[31mus");
        badAudio.language = QString::fromUtf8(
            "e\xC2\x9B"
            "ng");
        badAudio.channels = 2;
        hostile.audioTracks.push_back(badAudio);
        MediaTrack badSub;
        badSub.codec = QString::fromUtf8("a\x1b[2Jss");
        badSub.language = QString::fromUtf8(
            "j\xC2\x9B"
            "pn");
        hostile.subtitleTracks.push_back(badSub);
        const auto safeFrame = TuiRenderer::renderFrame(hostile, 140, 32);
        QVERIFY(safeFrame.ansiBytes.find("Bad[31mTitle2JEnd") != std::string::npos);
        QVERIFY(safeFrame.ansiBytes.find("Sideband notice visible") != std::string::npos);
        QVERIFY(safeFrame.ansiBytes.find("\xC2\x9B") == std::string::npos);
        QVERIFY(safeFrame.ansiBytes.find("\x1b[31m") == std::string::npos);
        QVERIFY(safeFrame.ansiBytes.find("\x1b[2J") == std::string::npos);

        // Non-finite values and out-of-range queue selection render safely without NaN/Inf or blanking the queue.
        TuiState nanState = st;
        nanState.positionSec = std::numeric_limits<double>::quiet_NaN();
        nanState.durationSec = std::numeric_limits<double>::infinity();
        nanState.playbackSpeed = std::numeric_limits<double>::quiet_NaN();
        nanState.selectedQueueRow = 999;
        nanState.spectrumBands[0] = std::numeric_limits<float>::quiet_NaN();
        nanState.queueItems[0].title = QString::fromUtf8("日本語タイトル Observatoire");
        nanState.queueItems[0].metadata.fps = std::numeric_limits<double>::infinity();
        nanState.chapters.push_back(ChapterMark{std::numeric_limits<double>::quiet_NaN(), 10.0, QStringLiteral("Bad")});
        const auto nanFrame = TuiRenderer::renderFrame(nanState, 160, 44);
        QVERIFY(nanFrame.ansiBytes.find("Speed 1.00x") != std::string::npos);
        QVERIFY(nanFrame.ansiBytes.find("nan") == std::string::npos);
        QVERIFY(nanFrame.ansiBytes.find("inf") == std::string::npos);
        QVERIFY(nanFrame.ansiBytes.find("Observ") != std::string::npos);

        // Small terminals (< 40x14) render a clipped notice without emitting placements.
        const auto tinyFrame = TuiRenderer::renderFrame(st, 30, 10);
        QCOMPARE(tinyFrame.placements.size(), std::size_t{0});
        QVERIFY(tinyFrame.ansiBytes.find("too small") != std::string::npos);
    }
};

QTEST_MAIN(PlayerComponentsTest)
#include "test_player_components.moc"
