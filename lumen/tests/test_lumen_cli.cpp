// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QProcess>
#include <QtTest>

class LumenCliTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void helpAndVersionFlags()
    {
        QProcess proc;
        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--help")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        const QByteArray out = proc.readAllStandardOutput();
        QVERIFY(out.contains("Usage: lumen"));
        QVERIFY(out.contains("--no-sideband"));
        QVERIFY(out.contains("--no-split"));
        QVERIFY(out.contains("--no-hud"));
        QVERIFY(out.contains("--fullpane"));

        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--version")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY(proc.readAllStandardOutput().startsWith("lumen "));
    }

    void rejectsInvalidSlotsMissingValuesAndUnknownOptions()
    {
        QProcess proc;
        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--slots"), QStringLiteral("99")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 2);

        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--slots"), QStringLiteral("3abc")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 2);

        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--socket")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 2);
        QVERIFY(proc.readAllStandardError().contains("requires a value"));

        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--unknown-flag")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 2);
    }

    void nonTtyFallbackAndDefaultIsolationRunCleanly()
    {
        QProcess proc;
        proc.start(QStringLiteral(LUMEN_BIN_PATH),
                   {QStringLiteral("--no-sideband"), QStringLiteral("--split"), QStringLiteral("--hud")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY(proc.readAllStandardOutput().contains("fallback"));

        // Without --no-sideband, test environment isolation clears AFTERGLOW_MEDIA_SOCKET / TOKEN.
        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--"), QStringLiteral("-dash-name.mkv")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        const QByteArray defaultOut = proc.readAllStandardOutput();
        QVERIFY(defaultOut.contains("No sideband socket discovered"));
        QVERIFY(defaultOut.contains("viewport 59x"));

        // --fullpane and --no-split --no-hud expand the viewport to full terminal width (98 cols at 100x28).
        proc.start(QStringLiteral(LUMEN_BIN_PATH), {QStringLiteral("--no-sideband"), QStringLiteral("--fullpane")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY(proc.readAllStandardOutput().contains("viewport 98x"));

        proc.start(QStringLiteral(LUMEN_BIN_PATH),
                   {QStringLiteral("--no-sideband"), QStringLiteral("--no-split"), QStringLiteral("--no-hud")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY(proc.readAllStandardOutput().contains("viewport 98x"));
    }
};

QTEST_MAIN(LumenCliTest)
#include "test_lumen_cli.moc"
