<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: LGPL-2.1-or-later -->

# lumen-core

What lumen-core is for, in one paragraph.

## Responsibility

What lumen-core owns, and what it leaves to the app or to other libraries.

## Key types

| Type | What it does |
| --- | --- |
| `LumenCore::version()` | Gives the version of the library. |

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
