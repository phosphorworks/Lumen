<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Release notes

## Unreleased

- Add `afterglow.media.v1` wire codec, `OSC 24569` placement and discovery, sealed `memfd` v1 uploads, and v2 reusable video ring pools in `LumenCore`.
- Add system `ffprobe` and `ffmpeg` media probing, decoding, PipeWire and ALSA audio output, and a 48-band real-time audio spectrum analyzer.
- Add the `lumen` terminal media player with bordered viewport and transport cards, a multi-row Braille spectrum, and full-pane mode.
- Add filterable queue cards with v1 thumbnails, a docked protocol telemetry panel with ring slot cards, visibility pause, and fallback mode.
- Add live WebVTT subtitle decoding and overlays, playback speed control, live v1 and v2 transport switching, and SGR mouse input.
- Fix raw PCM audio output by passing `--raw` to `pw-cat` and `-t raw` to `aplay`, and by flushing audio sink writes on every tick.
- Add a `paplay` (PulseAudio) fallback sink when `pw-cat` is unavailable or exits at startup.
- Replace the Goertzel spectrum probe with a 2048-sample sliding FFT, band-integrated RMS energy, perceptual tilt, adaptive gain, and spatial and temporal smoothing.
- Render the audio spectrum with spaced vertical Braille dot columns and a continuous 24-bit RGB gradient across cyan, blue, violet, and magenta.
