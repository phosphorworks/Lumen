// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/Version.h>

namespace LumenCore {

QString version()
{
    return QStringLiteral(LUMENCORE_VERSION_STRING);
}

} // namespace LumenCore
