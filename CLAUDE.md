<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

<!-- BEGIN shared: tools/sync writes this block from workspace/sync/claude-header.md. Change it there. -->
# Lumen

This file has two parts. The rules that every phosphor-works repository follows come first, from the conventions of
the workspace repository, imported below. The sections after them belong to this repository only: what it is, its
layout, how to build and test it, and its own rules, code, skills and agents, and links to the other repositories.
A section here does not repeat a convention. When a section and the conventions disagree, change one of them so
that they agree.

The Claude Code tooling comes from the plugins that `.claude/settings.json` enables and `workspace/tools/setup`
installs. The `phosphor-works` plugin has the command guard, the shared skills (`phosphor-works:build`, `debug`,
`code-audit`, `record-lesson`, `new-repo`), the shared reviewers, and the lesson index, which adds the lessons that
fit each prompt.

@../workspace/claude/conventions.md
<!-- END shared -->

## Overview

A terminal media player built on the Afterglow sideband media protocol. Qt 6, C++20 and QML. Application ID `org.phosphor_works.Lumen` (the `.desktop` file, the AppStream id and the
icon).

## Layout

| Folder | What it is |
| --- | --- |
| `lumen/src/` | The program: `main.cpp` sets the application up and loads the window |
| `lumen/qml/` | The `Lumen` QML module (`lumen_ui`, a static library that the program and the tests link). List every QML file in its `qt_add_qml_module` |
| `lumen/tests/` | Qt Test cases of the application, offscreen |
| `lumen/data/` | The `.desktop` file and the AppStream metadata, which install with the program |
| `libs/lumen-core/` | `LumenCore`: code that another program could use, as a library of its own (`LGPL-2.1-or-later`) |

- A new library in `libs/` has the shape of `libs/lumen-core`: its own `CMakeLists.txt`, `project()`, `include/`,
  `src/`, `tests/` and find_package config. Add it in the root `CMakeLists.txt` before the application.

## Build and test

- `cmake --workflow --preset dev` configures into `build/`, builds phosphor-libs and this tree, and tests. Follow
  `phosphor-works:build` for the memory cap, jobs and warnings.
- CI is the shared C++ CI of the workspace repository (`cpp-ci.yml`): the `dev` preset on Arch, with a warning
  failing the build, and clang-format and qmlformat on every tracked file. There is no flake yet, so the Nix jobs are
  off. Add `flake.nix` and `nix/package.nix` and drop `nix: false` from `ci.yml` to turn them on.
- `cmake/LumenDependencies.cmake` pins the phosphor-libs commit (VERSION, URL, FILE and SHA256, changed together)
  and CPM.cmake. `-DCPM_phosphor-libs_SOURCE=<dir>` builds against a local checkout, and the workspace superbuild
  (`cmake --workflow --preset dev` in `../workspace`) builds it with every sibling library.

## Rules

- The application, its tests and its tools are `GPL-3.0-or-later`. `libs/**` is `LGPL-2.1-or-later`, its tests
  included. The `.desktop` file and the AppStream metadata are `CC0-1.0`. `REUSE.toml` licenses the files that cannot
  hold a header, and the license texts are in `LICENSES/`.
- A user-visible change gets a line under `## Unreleased` in `CHANGELOG.md`.
