<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: LGPL-2.1-or-later -->

# lumen-core

`LumenCore` implements the core media playback, probing, spectrum analysis, TUI rendering and Afterglow sideband media
protocol client used by `lumen`.

## Responsibility

`LumenCore` owns the `afterglow.media.v1` wire framing, `OSC 24569` discovery and placement formatting, `memfd` ring
buffers, system `ffprobe` and `ffmpeg` orchestration, playlist state and terminal frame composition. The `lumen`
executable owns CLI parsing, raw TTY setup, signal handling and the top-level event loop.

## Key types

| Type | What it does |
| --- | --- |
| `LumenCore::Protocol` | Encodes and decodes `afterglow.media.v1` frames, `OSC 24569` commands and sealed `memfd` helpers. |
| `LumenCore::SidebandClient` | Connects to an Afterglow media Unix socket, negotiates capabilities, uploads images and streams video frames. |
| `LumenCore::VideoRingPool` | Manages a reusable `memfd` ring buffer with per-slot in-flight frame release tracking. |
| `LumenCore::MediaInfo` | Holds metadata, audio tracks, subtitle tracks and sorted chapter marks parsed from `ffprobe` JSON. |
| `LumenCore::AudioSpectrumAnalyzer` | Computes a 48-band audio spectrum and RMS level from signed 16-bit PCM samples. |
| `LumenCore::PlaylistQueue` | Stores queued media items, thumbnail IDs, filter state and chapter navigation helpers. |
| `LumenCore::TuiRenderer` | Builds ANSI frames, `OSC 24569` placements, SGR mouse hit layouts and the protocol telemetry panel. |
| `LumenCore::PlaybackSession` | Coordinates sideband streaming, decoder and audio child processes, subtitles, speed, mouse and user controls. |
| `LumenCore::version()` | Returns the `LumenCore` version string. |

## Use

```cmake
find_package(LumenCore REQUIRED)
target_link_libraries(myapp PRIVATE LumenCore::LumenCore)
```

```cpp
#include <LumenCore/Version.h>

const QString v = LumenCore::version();
```

## Dependencies

- Qt 6 Core
