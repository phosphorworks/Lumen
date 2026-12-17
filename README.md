<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Lumen

A terminal media player built on the Afterglow sideband media protocol.

## Features

- Connects to `afterglow.media.v1` over `OSC 24569` discovery or `AFTERGLOW_MEDIA_SOCKET`, and falls back to text mode on standard terminals.
- Streams local RGBA8 video frames through reusable `memfd` ring pools (`SCM_RIGHTS`) and uploads queue thumbnails with v1 sideband handles.
- Probes metadata with system `ffprobe` and decodes video and audio through system `ffmpeg` without bundled codecs.
- Pauses video decoding when `MEDIA_CONTROL(VISIBILITY)` reports a hidden pane.
- Renders bordered viewport and transport cards, a multi-row 48-band Braille spectrum, filterable queue cards with v1 thumbnails, and a docked protocol telemetry panel.
- Supports live text subtitle overlays, playback speed control, live v1 and v2 transport switching, and SGR mouse controls.

## Install

Build and install Lumen from source:

```sh
cmake --workflow --preset release
cmake --install build-release
```

## Build

```sh
cmake --workflow --preset dev
```

This command configures into `build/`, builds and runs the tests. It needs CMake 3.25, Ninja, Qt 6.10 and the KDE
Extra CMake Modules. The first configure downloads the pinned phosphor-libs.

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) tells how to propose a change, which licenses apply, and how to sign off your
commits.

## License

GPL-3.0-or-later. The license texts are in `LICENSES/`.
