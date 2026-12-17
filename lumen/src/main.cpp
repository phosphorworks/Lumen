// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include <LumenCore/PlaybackSession.h>
#include <LumenCore/SidebandProtocol.h>
#include <LumenCore/TuiRenderer.h>
#include <LumenCore/Version.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_stopRequested = 0;
volatile std::sig_atomic_t g_resizeRequested = 0;

void handleSignal(int sig)
{
    if (sig == SIGWINCH) {
        g_resizeRequested = 1;
    } else {
        g_stopRequested = 1;
    }
}

void installSignalHandlers()
{
    struct sigaction sa{};
    sa.sa_handler = handleSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGHUP, &sa, nullptr);
    ::sigaction(SIGWINCH, &sa, nullptr);

    struct sigaction ign{};
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    ign.sa_flags = 0;
    ::sigaction(SIGPIPE, &ign, nullptr);
}

void writeStdoutAll(std::string_view bytes)
{
    std::size_t off = 0;
    while (off < bytes.size()) {
        const ssize_t n = ::write(STDOUT_FILENO, bytes.data() + off, bytes.size() - off);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        off += static_cast<std::size_t>(n);
    }
}

struct TerminalGuard
{
    bool active = false;
    bool altScreenActive = false;
    struct termios orig{};

    bool enterRaw(bool altScreen)
    {
        if (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)) {
            return false;
        }
        if (::tcgetattr(STDIN_FILENO, &orig) != 0) {
            return false;
        }
        struct termios raw = orig;
        raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN);
        raw.c_iflag &= ~static_cast<tcflag_t>(IXON | ICRNL);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (::tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) {
            return false;
        }
        active = true;
        if (altScreen) {
            writeStdoutAll("\x1b[?1049h\x1b[2J\x1b[H\x1b[?25l\x1b[?1000h\x1b[?1006h");
            altScreenActive = true;
        }
        return true;
    }

    void leave(const std::string& cleanupSequences = {})
    {
        if (!cleanupSequences.empty()) {
            writeStdoutAll(cleanupSequences);
        }
        if (active) {
            if (altScreenActive) {
                writeStdoutAll("\x1b[?1006l\x1b[?1000l\x1b[?25h\x1b[0m\x1b[?1049l");
                altScreenActive = false;
            } else {
                writeStdoutAll("\x1b[?25h\x1b[0m");
            }
            ::tcsetattr(STDIN_FILENO, TCSANOW, &orig);
            active = false;
        }
    }

    ~TerminalGuard()
    {
        leave();
    }
};

void queryTerminalSize(int& cols, int& rows)
{
    struct winsize ws{};
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        cols = ws.ws_col;
        rows = ws.ws_row;
    } else {
        cols = 100;
        rows = 30;
    }
}

std::optional<LumenCore::Protocol::DiscoveryAnswer> discoverSidebandViaOsc(int timeoutMs)
{
    if (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)) {
        return std::nullopt;
    }
    const std::string q = LumenCore::Protocol::formatDiscoveryQuery();
    writeStdoutAll(q);

    constexpr std::size_t kMaxDiscoveryBuf = 4096;
    std::string buf;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, timeoutMs));
    while (std::chrono::steady_clock::now() < deadline && g_stopRequested == 0) {
        struct pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1, 25);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (rc == 0) {
            continue;
        }
        char tmp[512];
        const ssize_t n = ::read(STDIN_FILENO, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        const std::size_t room = buf.size() < kMaxDiscoveryBuf ? (kMaxDiscoveryBuf - buf.size()) : 0;
        const std::size_t toAppend = std::min(static_cast<std::size_t>(n), room);
        buf.append(tmp, toAppend);

        const std::size_t oscPos = buf.find("\x1b]24569;");
        if (oscPos == std::string::npos) {
            if (buf.size() >= kMaxDiscoveryBuf) {
                return std::nullopt;
            }
            continue;
        }
        const std::size_t payloadStart = oscPos + 2;
        const std::size_t stPos = buf.find("\x1b\\", payloadStart);
        const std::size_t belPos = buf.find('\x07', payloadStart);
        std::size_t endPos = std::string::npos;
        if (stPos != std::string::npos && belPos != std::string::npos) {
            endPos = std::min(stPos, belPos);
        } else if (stPos != std::string::npos) {
            endPos = stPos;
        } else {
            endPos = belPos;
        }
        if (endPos != std::string::npos) {
            return LumenCore::Protocol::parseDiscoveryReply(
                std::string_view(buf).substr(payloadStart, endPos - payloadStart));
        }
        if (buf.size() >= kMaxDiscoveryBuf) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void printUsage()
{
    std::cout << "Usage: lumen [options] [--] [FILES...]\n"
              << "\n"
              << "A terminal media player built on the Afterglow sideband media protocol.\n"
              << "\n"
              << "Options:\n"
              << "  --socket PATH      Afterglow sideband media Unix socket path\n"
              << "  --token HEX        32-character hex capability token for the pane\n"
              << "  --slots N          Ring buffer slot count, 2 to 8 (default: 4)\n"
              << "  --no-sideband      Disable sideband transport and use fallback TUI\n"
              << "  --split            Start with the filterable queue sidebar open (default)\n"
              << "  --no-split         Start with the queue sidebar hidden\n"
              << "  --hud              Start with the protocol telemetry panel open (default)\n"
              << "  --no-hud           Start with the protocol telemetry panel hidden\n"
              << "  --fullpane         Start in full-pane viewport mode\n"
              << "  --loop             Loop playlist playback\n"
              << "  -v, --version      Print version and exit\n"
              << "  -h, --help         Show this help and exit\n";
}

void collectMediaPaths(const QString& inputPath, QStringList& outPaths)
{
    const QFileInfo fi(inputPath);
    if (!fi.exists()) {
        return;
    }
    if (fi.isFile()) {
        outPaths.push_back(fi.absoluteFilePath());
        return;
    }
    if (fi.isDir()) {
        static const QStringList kMediaGlobs{
            QStringLiteral("*.mp4"),  QStringLiteral("*.mkv"), QStringLiteral("*.webm"), QStringLiteral("*.mov"),
            QStringLiteral("*.avi"),  QStringLiteral("*.mp3"), QStringLiteral("*.flac"), QStringLiteral("*.ogg"),
            QStringLiteral("*.opus"), QStringLiteral("*.wav"), QStringLiteral("*.m4a"),
        };
        const QDir dir(fi.absoluteFilePath());
        const QFileInfoList entries = dir.entryInfoList(kMediaGlobs, QDir::Files | QDir::Readable, QDir::Name);
        for (const QFileInfo& entry : entries) {
            outPaths.push_back(entry.absoluteFilePath());
        }
    }
}

void handleArrowKey(LumenCore::PlaybackSession& session, char finalByte, bool splitQueueOpen)
{
    switch (finalByte) {
    case 'C':
        session.seekRelative(5.0);
        break;
    case 'D':
        session.seekRelative(-5.0);
        break;
    case 'A':
        if (splitQueueOpen) {
            session.moveQueueSelection(-1);
        } else {
            session.adjustVolume(5);
        }
        break;
    case 'B':
        if (splitQueueOpen) {
            session.moveQueueSelection(1);
        } else {
            session.adjustVolume(-5);
        }
        break;
    default:
        break;
    }
}

void handleKeyBytes(LumenCore::PlaybackSession& session, std::string& inputBuf, const LumenCore::HitLayout& hitLayout,
                    bool flushIncompleteEsc)
{
    auto st = session.snapshotState();
    QString filter = st.filterText;
    const std::string_view input(inputBuf);
    std::size_t consumed = 0;

    for (std::size_t i = 0; i < input.size();) {
        const char c = input[i];

        if (c == '\x1b') {
            if (i + 1 >= input.size()) {
                if (!flushIncompleteEsc) {
                    break;
                }
                if (st.filterEditing) {
                    session.setFilterEditing(false);
                    st.filterEditing = false;
                }
                ++i;
                consumed = i;
                continue;
            }
            if (input[i + 1] == '[') {
                // Consume a complete CSI sequence: ESC [ <params/intermediates> <0x40..0x7E>.
                std::size_t j = i + 2;
                bool complete = false;
                while (j < input.size()) {
                    const auto b = static_cast<unsigned char>(input[j]);
                    if (b >= 0x40 && b <= 0x7E) {
                        const std::string_view csiBody = input.substr(i + 2, j - (i + 2) + 1);
                        if (!st.filterEditing) {
                            if (csiBody.size() == 1) {
                                handleArrowKey(session, input[j], st.splitQueueOpen && !st.fullpane);
                            } else if (csiBody.front() == '<') {
                                if (const auto mev = LumenCore::TuiRenderer::parseSgrMouse(csiBody); mev.has_value()) {
                                    session.handleMouseEvent(*mev, hitLayout);
                                    st = session.snapshotState();
                                }
                            }
                        }
                        ++j;
                        complete = true;
                        break;
                    }
                    ++j;
                }
                if (!complete && !flushIncompleteEsc && (input.size() - i) < 64) {
                    break;
                }
                i = j;
                consumed = i;
                continue;
            }
            if (input[i + 1] == ']') {
                // Consume an OSC sequence terminated by BEL or ST.
                std::size_t j = i + 2;
                bool complete = false;
                while (j < input.size()) {
                    if (input[j] == '\x07') {
                        ++j;
                        complete = true;
                        break;
                    }
                    if (input[j] == '\x1b' && j + 1 < input.size() && input[j + 1] == '\\') {
                        j += 2;
                        complete = true;
                        break;
                    }
                    ++j;
                }
                if (!complete && !flushIncompleteEsc && (input.size() - i) < 256) {
                    break;
                }
                i = j;
                consumed = i;
                continue;
            }
            if (input[i + 1] == 'O') {
                // SS3 sequence (application cursor keys, F1-F4).
                if (i + 2 >= input.size()) {
                    if (!flushIncompleteEsc) {
                        break;
                    }
                    i += 2;
                    consumed = i;
                    continue;
                }
                if (!st.filterEditing) {
                    handleArrowKey(session, input[i + 2], st.splitQueueOpen && !st.fullpane);
                }
                i += 3;
                consumed = i;
                continue;
            }
            if (st.filterEditing) {
                session.setFilterEditing(false);
                st.filterEditing = false;
            }
            ++i;
            consumed = i;
            continue;
        }

        if (st.filterEditing) {
            if (c == '\r' || c == '\n') {
                session.setFilterEditing(false);
                st.filterEditing = false;
            } else if (c == 0x7f || c == '\b') {
                if (!filter.isEmpty()) {
                    filter.chop(1);
                    session.setFilter(filter);
                }
            } else if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7f) {
                filter.append(QLatin1Char(c));
                session.setFilter(filter);
            }
            ++i;
            consumed = i;
            continue;
        }

        switch (c) {
        case 'q':
        case 'Q':
        case '\x03':
            session.requestQuit();
            break;
        case ' ':
            session.togglePlayPause();
            break;
        case '[':
            session.previousChapter();
            break;
        case ']':
            session.nextChapter();
            break;
        case 'n':
            session.nextTrack();
            break;
        case 'P':
            session.previousTrack();
            break;
        case 'p':
            session.toggleTransportMode();
            break;
        case '<':
        case '{':
            session.adjustSpeed(-0.25);
            break;
        case '>':
        case '}':
            session.adjustSpeed(0.25);
            break;
        case 0x7f:
        case '\b':
            session.resetSpeed();
            break;
        case 'a':
            session.cycleAudioTrack();
            break;
        case 's':
            session.cycleSubtitleTrack();
            break;
        case 'm':
            session.toggleMute();
            break;
        case '+':
        case '=':
            session.adjustVolume(5);
            break;
        case '-':
            session.adjustVolume(-5);
            break;
        case 'v':
            session.toggleSplitQueue();
            st.splitQueueOpen = !st.splitQueueOpen;
            break;
        case 't':
            session.toggleTelemetryHud();
            break;
        case 'f':
            session.toggleFullpane();
            st.fullpane = !st.fullpane;
            break;
        case '/':
            if (st.fullpane) {
                session.toggleFullpane();
                st.fullpane = false;
            }
            if (!st.splitQueueOpen) {
                session.toggleSplitQueue();
                st.splitQueueOpen = true;
            }
            session.setFilterEditing(true);
            st.filterEditing = true;
            break;
        case '\r':
        case '\n':
            if (st.splitQueueOpen && !st.fullpane) {
                session.activateSelectedQueueItem();
            }
            break;
        default:
            break;
        }
        ++i;
        consumed = i;
    }
    if (consumed > 0) {
        inputBuf.erase(0, consumed);
    }
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("lumen"));
    QCoreApplication::setApplicationVersion(LumenCore::version());

    LumenCore::PlaybackConfig config;
    QStringList inputArgs;
    bool endOfOptions = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (endOfOptions) {
            inputArgs.push_back(QString::fromLocal8Bit(argv[i]));
            continue;
        }
        if (arg == "--") {
            endOfOptions = true;
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        }
        if (arg == "-v" || arg == "--version") {
            std::cout << "lumen " << LumenCore::version().toStdString() << '\n';
            return 0;
        }
        if (arg == "--no-sideband") {
            config.disableSideband = true;
        } else if (arg == "--split") {
            config.startSplitQueue = true;
        } else if (arg == "--no-split") {
            config.startSplitQueue = false;
        } else if (arg == "--hud") {
            config.startTelemetryHud = true;
        } else if (arg == "--no-hud") {
            config.startTelemetryHud = false;
        } else if (arg == "--fullpane") {
            config.startFullpane = true;
        } else if (arg == "--loop") {
            config.loop = true;
        } else if (arg == "--socket" || arg == "--token" || arg == "--slots") {
            if (i + 1 >= argc) {
                std::cerr << "lumen: option requires a value: " << arg << '\n';
                return 2;
            }
            const std::string_view val(argv[++i]);
            if (arg == "--socket") {
                config.socketPath = std::string(val);
            } else if (arg == "--token") {
                config.tokenHex = std::string(val);
            } else {
                int parsed = 0;
                const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
                if (ec != std::errc{} || ptr != val.data() + val.size() || parsed < 2 || parsed > 8) {
                    std::cerr << "lumen: --slots must be an integer between 2 and 8\n";
                    return 2;
                }
                config.ringSlots = static_cast<std::uint32_t>(parsed);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "lumen: unknown option: " << arg << '\n';
            return 2;
        } else {
            inputArgs.push_back(QString::fromLocal8Bit(argv[i]));
        }
    }

    // Read environment fallback when CLI flags are omitted.
    if (!config.disableSideband && config.socketPath.empty()) {
        if (const char* envSock = std::getenv("AFTERGLOW_MEDIA_SOCKET"); envSock && *envSock) {
            config.socketPath = envSock;
        }
    }
    if (!config.disableSideband && config.tokenHex.empty()) {
        if (const char* envTok = std::getenv("AFTERGLOW_MEDIA_TOKEN"); envTok && *envTok) {
            config.tokenHex = envTok;
        }
    }

    installSignalHandlers();

    TerminalGuard term;
    const bool interactive = term.enterRaw(true);

    // Query Afterglow pane via OSC 24569 ; q=media when running interactively without explicit socket/token.
    if (interactive && !config.disableSideband && (config.socketPath.empty() || config.tokenHex.empty())) {
        if (const auto ans = discoverSidebandViaOsc(250);
            ans.has_value() && !ans->path.empty() && !ans->token.empty()) {
            config.socketPath = ans->path;
            config.tokenHex = ans->token;
        }
    }

    LumenCore::PlaybackSession session(config);
    session.setStopCheck([]() {
        return g_stopRequested != 0;
    });
    std::string sidebandStatus;
    session.connectSideband(sidebandStatus);

    QStringList files;
    for (const QString& arg : inputArgs) {
        collectMediaPaths(arg, files);
    }
    for (const QString& f : files) {
        session.enqueuePath(f);
    }

    if (!interactive) {
        // Non-TTY invocation prints one clean frame summary without spawning decoders or audio sinks.
        const auto frame = LumenCore::TuiRenderer::renderFrame(session.snapshotState(), 100, 28);
        std::cout << "lumen " << LumenCore::version().toStdString() << ": " << sidebandStatus << " (" << files.size()
                  << " item(s) queued, viewport " << frame.viewportRect.cols << "x" << frame.viewportRect.rows << ")\n";
        return 0;
    }

    if (!files.isEmpty()) {
        session.openCurrentTrack();
    }

    int cols = 100;
    int rows = 30;
    queryTerminalSize(cols, rows);
    std::vector<LumenCore::PlacementOutput> previousPlacements;
    LumenCore::HitLayout lastHitLayout;
    std::string pendingInput;
    auto lastInputTime = std::chrono::steady_clock::now();

    while (session.isRunning() && g_stopRequested == 0) {
        if (g_resizeRequested != 0) {
            g_resizeRequested = 0;
            queryTerminalSize(cols, rows);
        }
        struct pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, 16) > 0 && (pfd.revents & POLLIN) != 0) {
            char keyBuf[512];
            const ssize_t n = ::read(STDIN_FILENO, keyBuf, sizeof(keyBuf));
            if (n > 0) {
                constexpr std::size_t kMaxPendingInput = 4096;
                const std::size_t room =
                    pendingInput.size() < kMaxPendingInput ? (kMaxPendingInput - pendingInput.size()) : 0;
                pendingInput.append(keyBuf, std::min(static_cast<std::size_t>(n), room));
                lastInputTime = std::chrono::steady_clock::now();
                handleKeyBytes(session, pendingInput, lastHitLayout, false);
            }
        } else if (!pendingInput.empty()) {
            const auto ageMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lastInputTime)
                    .count();
            if (ageMs >= 50) {
                handleKeyBytes(session, pendingInput, lastHitLayout, true);
            }
        }
        QCoreApplication::processEvents();
        session.tick();
        const auto frame = LumenCore::TuiRenderer::renderFrame(session.snapshotState(), cols, rows);
        const std::string removals = LumenCore::TuiRenderer::formatStaleRemovals(previousPlacements, frame.placements);
        if (!removals.empty()) {
            writeStdoutAll(removals);
        }
        writeStdoutAll(frame.ansiBytes);
        previousPlacements = frame.placements;
        lastHitLayout = frame.hitLayout;
    }

    term.leave(session.removePlacementSequences());
    return 0;
}
