// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/MediaProbe.h>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace LumenCore {

namespace {

double parseRationalFps(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return 0.0;
    }
    const qsizetype slash = trimmed.indexOf(QLatin1Char('/'));
    if (slash < 0) {
        bool ok = false;
        const double v = trimmed.toDouble(&ok);
        return (ok && std::isfinite(v) && v > 0.0) ? v : 0.0;
    }
    bool okNum = false;
    bool okDen = false;
    const double num = trimmed.left(slash).toDouble(&okNum);
    const double den = trimmed.mid(slash + 1).toDouble(&okDen);
    if (!okNum || !okDen || den <= 0.0) {
        return 0.0;
    }
    const double fps = num / den;
    return (std::isfinite(fps) && fps > 0.0) ? fps : 0.0;
}

QString tagCaseInsensitive(const QJsonObject& tags, QLatin1String key)
{
    if (tags.contains(key)) {
        return tags.value(key).toString().trimmed();
    }
    for (auto it = tags.constBegin(); it != tags.constEnd(); ++it) {
        if (it.key().compare(key, Qt::CaseInsensitive) == 0) {
            return it.value().toString().trimmed();
        }
    }
    return {};
}

int detectBitDepth(const QJsonObject& st, const QString& pixFmt)
{
    const QJsonValue bitsVal = st.value(QLatin1String("bits_per_raw_sample"));
    int bitsRaw = 0;
    if (bitsVal.isDouble()) {
        bitsRaw = bitsVal.toInt(0);
    } else if (bitsVal.isString()) {
        bitsRaw = bitsVal.toString().toInt();
    }
    if (bitsRaw >= 8 && bitsRaw <= 16) {
        return bitsRaw;
    }
    const QString fmt = pixFmt.toLower();
    if (fmt.contains(QLatin1String("p16")) || fmt.contains(QLatin1String("p016")) || fmt.contains(QLatin1String("16le"))
        || fmt.contains(QLatin1String("16be"))) {
        return 16;
    }
    if (fmt.contains(QLatin1String("p14")) || fmt.contains(QLatin1String("14le"))
        || fmt.contains(QLatin1String("14be"))) {
        return 14;
    }
    if (fmt.contains(QLatin1String("p12")) || fmt.contains(QLatin1String("p012")) || fmt.contains(QLatin1String("12le"))
        || fmt.contains(QLatin1String("12be"))) {
        return 12;
    }
    if (fmt.contains(QLatin1String("p10")) || fmt.contains(QLatin1String("p010")) || fmt.contains(QLatin1String("10le"))
        || fmt.contains(QLatin1String("10be"))) {
        return 10;
    }
    return 8;
}

} // namespace

std::optional<MediaInfo> parseFfprobeJson(const QByteArray& jsonBytes, const QString& sourcePath)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    const QJsonObject root = doc.object();
    MediaInfo info;
    info.path = sourcePath;

    const QJsonObject fmt = root.value(QLatin1String("format")).toObject();
    if (!fmt.isEmpty()) {
        if (info.path.isEmpty()) {
            info.path = fmt.value(QLatin1String("filename")).toString();
        }
        bool okDur = false;
        const double dur = fmt.value(QLatin1String("duration")).toString().toDouble(&okDur);
        if (okDur && std::isfinite(dur) && dur >= 0.0) {
            info.durationSec = dur;
        }
        const QJsonObject tags = fmt.value(QLatin1String("tags")).toObject();
        info.title = tagCaseInsensitive(tags, QLatin1String("title"));
        info.artist = tagCaseInsensitive(tags, QLatin1String("artist"));
        info.album = tagCaseInsensitive(tags, QLatin1String("album"));
    }
    if (info.title.isEmpty() && !info.path.isEmpty()) {
        info.title = QFileInfo(info.path).completeBaseName();
        if (info.title.isEmpty()) {
            info.title = QFileInfo(info.path).fileName();
        }
    }

    const QJsonArray streams = root.value(QLatin1String("streams")).toArray();
    for (const QJsonValue& val : streams) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject st = val.toObject();
        const QString codecType = st.value(QLatin1String("codec_type")).toString();
        const QJsonObject disp = st.value(QLatin1String("disposition")).toObject();
        const bool attachedPic = disp.value(QLatin1String("attached_pic")).toInt(0) != 0;
        const QJsonObject tags = st.value(QLatin1String("tags")).toObject();

        MediaTrack track;
        track.streamIndex = st.value(QLatin1String("index")).toInt(-1);
        track.codec = st.value(QLatin1String("codec_name")).toString();
        track.language = tagCaseInsensitive(tags, QLatin1String("language"));
        track.title = tagCaseInsensitive(tags, QLatin1String("title"));
        track.isDefault = disp.value(QLatin1String("default")).toInt(0) != 0;

        if (codecType == QLatin1String("video")) {
            if (attachedPic) {
                info.hasAttachedCover = true;
                continue;
            }
            track.kind = TrackKind::Video;
            info.videoTracks.push_back(track);
            if (!info.hasVideo) {
                info.hasVideo = true;
                info.videoCodec = track.codec;
                info.pixelFormat = st.value(QLatin1String("pix_fmt")).toString();
                info.bitDepth = detectBitDepth(st, info.pixelFormat);
                const int w = st.value(QLatin1String("width")).toInt(0);
                const int h = st.value(QLatin1String("height")).toInt(0);
                if (w > 0 && h > 0) {
                    info.widthPx = static_cast<std::uint32_t>(w);
                    info.heightPx = static_cast<std::uint32_t>(h);
                }
                double fps = parseRationalFps(st.value(QLatin1String("avg_frame_rate")).toString());
                if (fps <= 0.0) {
                    fps = parseRationalFps(st.value(QLatin1String("r_frame_rate")).toString());
                }
                info.fps = std::clamp(fps, 0.0, 240.0);
            }
        } else if (codecType == QLatin1String("audio")) {
            track.kind = TrackKind::Audio;
            track.channels = st.value(QLatin1String("channels")).toInt(0);
            track.sampleRate = st.value(QLatin1String("sample_rate")).toString().toInt();
            info.hasAudio = true;
            info.audioTracks.push_back(track);
        } else if (codecType == QLatin1String("subtitle")) {
            track.kind = TrackKind::Subtitle;
            info.subtitleTracks.push_back(track);
        }
    }

    const QJsonArray chapters = root.value(QLatin1String("chapters")).toArray();
    for (const QJsonValue& val : chapters) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject ch = val.toObject();
        bool okStart = false;
        bool okEnd = false;
        const double start = ch.value(QLatin1String("start_time")).toString().toDouble(&okStart);
        const double end = ch.value(QLatin1String("end_time")).toString().toDouble(&okEnd);
        if (!okStart || !std::isfinite(start) || start < 0.0) {
            continue;
        }
        ChapterMark mark;
        mark.startSec = start;
        mark.endSec = (okEnd && std::isfinite(end) && end >= start) ? end : start;
        mark.title = tagCaseInsensitive(ch.value(QLatin1String("tags")).toObject(), QLatin1String("title"));
        if (mark.title.isEmpty()) {
            mark.title = QStringLiteral("Chapter %1").arg(info.chapters.size() + 1);
        }
        info.chapters.push_back(std::move(mark));
    }
    std::sort(info.chapters.begin(), info.chapters.end(), [](const ChapterMark& a, const ChapterMark& b) {
        return a.startSec < b.startSec;
    });

    return info;
}

std::optional<MediaInfo> probeMediaFile(const QString& filePath, int timeoutMs, QString* errorOut)
{
    const int effectiveTimeoutMs = std::max(100, timeoutMs);
    const QString ffprobe = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
    if (ffprobe.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("system ffprobe executable not found in PATH");
        }
        return std::nullopt;
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::SeparateChannels);
    proc.setStandardErrorFile(QProcess::nullDevice());
    const QStringList args{
        QStringLiteral("-v"),
        QStringLiteral("quiet"),
        QStringLiteral("-protocol_whitelist"),
        QStringLiteral("file"),
        QStringLiteral("-print_format"),
        QStringLiteral("json"),
        QStringLiteral("-show_format"),
        QStringLiteral("-show_streams"),
        QStringLiteral("-show_chapters"),
        QStringLiteral("-i"),
        QStringLiteral("file:") + filePath,
    };
    proc.start(ffprobe, args);
    if (!proc.waitForStarted(std::min(effectiveTimeoutMs, 2000))) {
        if (proc.state() != QProcess::NotRunning) {
            proc.kill();
            proc.waitForFinished(500);
        }
        if (errorOut) {
            *errorOut = QStringLiteral("failed to start ffprobe");
        }
        return std::nullopt;
    }
    if (!proc.waitForFinished(effectiveTimeoutMs)) {
        proc.kill();
        proc.waitForFinished(500);
        if (errorOut) {
            *errorOut = QStringLiteral("ffprobe timed out");
        }
        return std::nullopt;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("ffprobe failed with exit code %1").arg(proc.exitCode());
        }
        return std::nullopt;
    }
    const QByteArray stdoutBytes = proc.readAllStandardOutput();
    auto parsed = parseFfprobeJson(stdoutBytes, filePath);
    if (!parsed.has_value() && errorOut) {
        *errorOut = QStringLiteral("failed to parse ffprobe JSON");
    }
    return parsed;
}

QByteArray extractThumbnailPng(const QString& filePath, std::uint32_t maxWidthPx, std::uint32_t maxHeightPx,
                               double seekSec, int timeoutMs)
{
    const int effectiveTimeoutMs = std::max(100, timeoutMs);
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty() || maxWidthPx == 0 || maxHeightPx == 0) {
        return {};
    }
    const QString scaleFilter =
        QStringLiteral("scale=%1:%2:force_original_aspect_ratio=decrease").arg(maxWidthPx).arg(maxHeightPx);
    auto runOnce = [&](double atSec) -> QByteArray {
        QProcess proc;
        proc.setProcessChannelMode(QProcess::SeparateChannels);
        proc.setStandardErrorFile(QProcess::nullDevice());
        QStringList args{QStringLiteral("-nostdin"), QStringLiteral("-v"), QStringLiteral("error"),
                         QStringLiteral("-protocol_whitelist"), QStringLiteral("file")};
        if (atSec > 0.0) {
            args << QStringLiteral("-ss") << QString::number(atSec, 'f', 2);
        }
        args << QStringLiteral("-i") << (QStringLiteral("file:") + filePath) << QStringLiteral("-frames:v")
             << QStringLiteral("1") << QStringLiteral("-vf") << scaleFilter << QStringLiteral("-f")
             << QStringLiteral("image2pipe") << QStringLiteral("-vcodec") << QStringLiteral("png")
             << QStringLiteral("pipe:1");
        proc.start(ffmpeg, args);
        if (!proc.waitForStarted(std::min(effectiveTimeoutMs, 2000)) || !proc.waitForFinished(effectiveTimeoutMs)) {
            if (proc.state() != QProcess::NotRunning) {
                proc.kill();
                proc.waitForFinished(500);
            }
            return {};
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            return {};
        }
        return proc.readAllStandardOutput();
    };
    QByteArray png = runOnce(seekSec);
    if (png.isEmpty() && seekSec > 0.0) {
        png = runOnce(0.0);
    }
    return png;
}

namespace {

std::optional<double> parseVttTimestamp(const QString& raw)
{
    QString s = raw.trimmed();
    s.replace(QLatin1Char(','), QLatin1Char('.'));
    const QStringList parts = s.split(QLatin1Char(':'));
    if (parts.size() != 2 && parts.size() != 3) {
        return std::nullopt;
    }
    bool okH = true;
    bool okM = false;
    bool okS = false;
    const int hrs = (parts.size() == 3) ? parts[0].toInt(&okH) : 0;
    const int mins = parts[parts.size() - 2].toInt(&okM);
    const double secs = parts[parts.size() - 1].toDouble(&okS);
    if (!okH || !okM || !okS || hrs < 0 || mins < 0 || mins >= 60 || !std::isfinite(secs) || secs < 0.0
        || secs >= 60.0) {
        return std::nullopt;
    }
    return static_cast<double>(hrs) * 3600.0 + static_cast<double>(mins) * 60.0 + secs;
}

QString stripSubtitleMarkup(const QString& raw)
{
    QString out;
    out.reserve(raw.size());
    bool inAngle = false;
    bool inBrace = false;
    for (const QChar ch : raw) {
        if (ch == QLatin1Char('<')) {
            inAngle = true;
            continue;
        }
        if (ch == QLatin1Char('>') && inAngle) {
            inAngle = false;
            continue;
        }
        if (ch == QLatin1Char('{')) {
            inBrace = true;
            continue;
        }
        if (ch == QLatin1Char('}') && inBrace) {
            inBrace = false;
            continue;
        }
        if (!inAngle && !inBrace) {
            out.append(ch);
        }
    }
    out.replace(QLatin1String("&lt;"), QLatin1String("<"));
    out.replace(QLatin1String("&gt;"), QLatin1String(">"));
    out.replace(QLatin1String("&nbsp;"), QLatin1String(" "));
    out.replace(QLatin1String("&amp;"), QLatin1String("&"));
    return out.simplified();
}

} // namespace

QVector<SubtitleCue> parseWebVtt(const QByteArray& vttBytes)
{
    constexpr int kMaxSubtitleCues = 50000;
    QString text = QString::fromUtf8(vttBytes);
    if (text.startsWith(QChar(0xFEFF))) {
        text.remove(0, 1);
    }
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    const QStringList lines = text.split(QLatin1Char('\n'));
    QVector<SubtitleCue> cues;
    int i = 0;
    while (i < lines.size() && cues.size() < kMaxSubtitleCues) {
        const QString line = lines[i].trimmed();
        const qsizetype arrow = line.indexOf(QLatin1String("-->"));
        if (arrow < 0) {
            ++i;
            continue;
        }
        const QString left = line.left(arrow).trimmed();
        const QString rightAll = line.mid(arrow + 3).trimmed();
        qsizetype wsPos = 0;
        while (wsPos < rightAll.size() && !rightAll[wsPos].isSpace()) {
            ++wsPos;
        }
        const QString right = rightAll.left(wsPos);
        const auto startSec = parseVttTimestamp(left);
        const auto endSec = parseVttTimestamp(right);
        ++i;
        QStringList bodyLines;
        while (i < lines.size() && !lines[i].trimmed().isEmpty()) {
            bodyLines.push_back(lines[i].trimmed());
            ++i;
        }
        if (!startSec.has_value() || !endSec.has_value() || *endSec <= *startSec) {
            continue;
        }
        const QString clean = stripSubtitleMarkup(bodyLines.join(QLatin1Char(' ')));
        if (!clean.isEmpty()) {
            cues.push_back(SubtitleCue{*startSec, *endSec, clean});
        }
    }
    std::stable_sort(cues.begin(), cues.end(), [](const SubtitleCue& a, const SubtitleCue& b) {
        return a.startSec < b.startSec;
    });
    return cues;
}

QVector<SubtitleCue> extractSubtitlesVtt(const QString& filePath, int streamIndex, int timeoutMs)
{
    if (streamIndex < 0) {
        return {};
    }
    const int effectiveTimeoutMs = std::max(100, timeoutMs);
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        return {};
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::SeparateChannels);
    proc.setStandardErrorFile(QProcess::nullDevice());
    const QStringList args{
        QStringLiteral("-nostdin"),
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-protocol_whitelist"),
        QStringLiteral("file"),
        QStringLiteral("-i"),
        QStringLiteral("file:") + filePath,
        QStringLiteral("-map"),
        QStringLiteral("0:%1").arg(streamIndex),
        QStringLiteral("-f"),
        QStringLiteral("webvtt"),
        QStringLiteral("pipe:1"),
    };
    proc.start(ffmpeg, args);
    if (!proc.waitForStarted(std::min(effectiveTimeoutMs, 2000))) {
        if (proc.state() != QProcess::NotRunning) {
            proc.kill();
            proc.waitForFinished(500);
        }
        return {};
    }
    constexpr qsizetype kMaxVttBytes = 8 * 1024 * 1024;
    QByteArray vttBytes;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(effectiveTimeoutMs);
    bool exceededCap = false;
    while (true) {
        const QByteArray chunk = proc.readAllStandardOutput();
        if (!chunk.isEmpty()) {
            const qsizetype room = kMaxVttBytes - vttBytes.size();
            if (chunk.size() >= room) {
                vttBytes.append(chunk.constData(), room);
                exceededCap = true;
                proc.kill();
                proc.waitForFinished(500);
                break;
            }
            vttBytes.append(chunk);
        }
        if (proc.state() == QProcess::NotRunning) {
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            proc.kill();
            proc.waitForFinished(500);
            return {};
        }
        const auto remMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        proc.waitForReadyRead(static_cast<int>(std::clamp<std::int64_t>(remMs, 1, 50)));
    }
    if (!exceededCap) {
        const QByteArray tail = proc.readAllStandardOutput();
        if (!tail.isEmpty() && vttBytes.size() < kMaxVttBytes) {
            vttBytes.append(tail.constData(), std::min(tail.size(), kMaxVttBytes - vttBytes.size()));
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            return {};
        }
    }
    return parseWebVtt(vttBytes);
}

QString activeSubtitleAt(const QVector<SubtitleCue>& cues, double positionSec)
{
    if (!std::isfinite(positionSec) || cues.isEmpty()) {
        return {};
    }
    QString active;
    for (const auto& cue : cues) {
        if (cue.startSec > positionSec) {
            break;
        }
        if (positionSec >= cue.startSec && positionSec < cue.endSec) {
            active = cue.text;
        }
    }
    return active;
}

} // namespace LumenCore
