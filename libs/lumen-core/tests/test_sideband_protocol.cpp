// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <LumenCore/SidebandProtocol.h>

#include <QScopeGuard>
#include <QtTest>

#include <limits>
#include <unistd.h>

using namespace LumenCore::Protocol;

class SidebandProtocolTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void headerAndPayloadsRoundTrip()
    {
        const auto tok = tokenFromHex("0123456789abcdef0123456789abcdef");
        QVERIFY(tok.has_value());
        QCOMPARE(tokenToHex(*tok), std::string("0123456789abcdef0123456789abcdef"));
        QVERIFY(!validTokenHex("short"));
        QVERIFY(!validTokenHex("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"));

        const Hello hello{kProtocolVersion, *tok};
        const auto helloBytes = encodeHello(hello);
        const auto helloDec = decodeHello(helloBytes.data(), helloBytes.size());
        QVERIFY(helloDec.has_value());
        QCOMPARE(*helloDec, hello);

        const Capabilities caps{kProtocolVersion,
                                TransportFlag::kInline | TransportFlag::kMemfd | TransportFlag::kPool,
                                1024u * 1024u,
                                8192u,
                                CodecBit::kAllV1,
                                9u,
                                18u};
        const auto capsBytes = encodeCapabilities(caps);
        const auto capsDec = decodeCapabilities(capsBytes.data(), capsBytes.size());
        QVERIFY(capsDec.has_value());
        QCOMPARE(*capsDec, caps);

        const Open open{MediaKind::Video, Codec::Rgba8, OpenFlag::kPersistOnClose, 1280u, 720u};
        const auto openBytes = encodeOpen(open);
        const auto openDec = decodeOpen(openBytes.data(), openBytes.size());
        QVERIFY(openDec.has_value());
        QCOMPARE(*openDec, open);

        const OpenOk ok{7u, 42u, 65536u};
        const auto okBytes = encodeOpenOk(ok);
        const auto okDec = decodeOpenOk(okBytes.data(), okBytes.size());
        QVERIFY(okDec.has_value());
        QCOMPARE(*okDec, ok);

        const MemfdSlice slice{4096u, 65536u};
        const auto sliceBytes = encodeMemfdSlice(slice);
        const auto sliceDec = decodeMemfdSlice(sliceBytes.data(), sliceBytes.size());
        QVERIFY(sliceDec.has_value());
        QCOMPARE(*sliceDec, slice);

        // ACK without releasedFrameId: 8 bytes, byte 5 == 0.
        const Ack ackNoRelease{4096u, true, std::nullopt};
        const auto ackNoReleaseBytes = encodeAck(ackNoRelease);
        QCOMPARE(ackNoReleaseBytes.size(), std::size_t{8});
        QCOMPARE(ackNoReleaseBytes[5], std::uint8_t{0});
        const auto ackNoReleaseDec = decodeAck(ackNoReleaseBytes.data(), ackNoReleaseBytes.size());
        QVERIFY(ackNoReleaseDec.has_value());
        QCOMPARE(*ackNoReleaseDec, ackNoRelease);

        // ACK with releasedFrameId: 16 bytes, byte 5 == 1.
        const Ack ack{4096u, true, 99u};
        const auto ackBytes = encodeAck(ack);
        QCOMPARE(ackBytes.size(), std::size_t{16});
        QCOMPARE(ackBytes[5], std::uint8_t{1});
        const auto ackDec = decodeAck(ackBytes.data(), ackBytes.size());
        QVERIFY(ackDec.has_value());
        QCOMPARE(*ackDec, ack);

        // Reject malformed ACK encodings (bad byte 5 or releasedFrameId == 0).
        auto badAckFlag = ackBytes;
        badAckFlag[5] = 0;
        QVERIFY(!decodeAck(badAckFlag.data(), badAckFlag.size()).has_value());
        auto badAckZero = ackBytes;
        for (std::size_t i = 8; i < 16; ++i) {
            badAckZero[i] = 0;
        }
        QVERIFY(!decodeAck(badAckZero.data(), badAckZero.size()).has_value());

        const PoolCreate pool{3u, 8u * 1024u * 1024u};
        const auto poolBytes = encodePoolCreate(pool);
        const auto poolDec = decodePoolCreate(poolBytes.data(), poolBytes.size());
        QVERIFY(poolDec.has_value());
        QCOMPARE(*poolDec, pool);

        const PoolDestroy poolDestroy{3u};
        const auto pdBytes = encodePoolDestroy(poolDestroy);
        const auto pdDec = decodePoolDestroy(pdBytes.data(), pdBytes.size());
        QVERIFY(pdDec.has_value());
        QCOMPARE(*pdDec, poolDestroy);

        const VideoFrame vf{3u, 4096u, 2560u, 2560u * 360u, 55u, 16666666u};
        const auto vfBytes = encodeVideoFrame(vf);
        const auto vfDec = decodeVideoFrame(vfBytes.data(), vfBytes.size());
        QVERIFY(vfDec.has_value());
        QCOMPARE(*vfDec, vf);

        const ControlMessage ctrl{ControlKind::Visibility, static_cast<std::uint32_t>(VisibilityState::Hidden)};
        const auto ctrlBytes = encodeControl(ctrl);
        const auto ctrlDec = decodeControl(ctrlBytes.data(), ctrlBytes.size());
        QVERIFY(ctrlDec.has_value());
        QCOMPARE(*ctrlDec, ctrl);

        const ErrorMessage err{12u, ErrorCode::Enospc, "pool quota exceeded"};
        const auto errBytes = encodeError(err);
        const auto errDec = decodeError(errBytes.data(), errBytes.size());
        QVERIFY(errDec.has_value());
        QCOMPARE(*errDec, err);
    }

    void frameReaderHandlesIncrementalChunksAndRejectsBadPreface()
    {
        FrameReader reader(true, 1024u);
        const auto f1 =
            encodeFrame(MessageType::Close, FrameFlag::kNone, 5u, 1u, encodeClose(Close{CloseReason::Normal}));
        std::vector<std::uint8_t> stream(kPreface.begin(), kPreface.end());
        stream.insert(stream.end(), f1.begin(), f1.end());

        Frame out;
        for (std::size_t i = 0; i < stream.size(); ++i) {
            reader.feed(&stream[i], 1);
            const auto st = reader.next(out);
            if (i + 1 < stream.size()) {
                QCOMPARE(st, FrameReader::Status::NeedMore);
            } else {
                QCOMPARE(st, FrameReader::Status::FrameReady);
            }
        }
        QVERIFY(reader.prefaceVerified());
        QCOMPARE(out.header.type, MessageType::Close);
        QCOMPARE(out.header.streamId, 5u);

        FrameReader badReader(true, 1024u);
        const char bad[] = "BADPREF!";
        badReader.feed(reinterpret_cast<const std::uint8_t*>(bad), 8);
        QCOMPARE(badReader.next(out), FrameReader::Status::ProtocolError);
    }

    void sealedMemfdsAndBoundsChecks()
    {
        const std::vector<std::uint8_t> sample(4096u, 0x5Au);
        const int immFd = createImmutableSealedMemfd("test-imm", sample.data(), sample.size());
        QVERIFY(immFd >= 0);
        auto closeImm = qScopeGuard([immFd]() {
            ::close(immFd);
        });
        std::uint64_t sz = 0;
        QVERIFY(verifyImmutableSealedMemfd(immFd, &sz));
        QCOMPARE(sz, std::uint64_t{4096u});
        // File offset must be rewound to 0 so readers start at byte 0.
        QCOMPARE(::lseek(immFd, 0, SEEK_CUR), off_t{0});

        const int poolFd = createReusablePoolMemfd("test-pool", 16384u);
        QVERIFY(poolFd >= 0);
        auto closePool = qScopeGuard([poolFd]() {
            ::close(poolFd);
        });
        QVERIFY(verifyReusablePoolMemfd(poolFd, &sz));
        QCOMPARE(sz, std::uint64_t{16384u});
        // Reusable pool is writable (no F_SEAL_WRITE), so immutable verification rejects it.
        QVERIFY(!verifyImmutableSealedMemfd(poolFd, &sz));

        std::uint64_t end = 0;
        QVERIFY(checkedBufferBounds(1000u, 100u, 40u, 20u, &end));
        QCOMPARE(end, std::uint64_t{900u});
        QVERIFY(!checkedBufferBounds(800u, 100u, 40u, 20u));
        QVERIFY(!checkedBufferBounds(1000u, 0u, std::numeric_limits<std::uint64_t>::max(), 2u));
    }

    void osc24569DiscoveryAndPlacementRoundTrip()
    {
        QCOMPARE(formatDiscoveryQuery(), std::string("\x1b]24569;q=media\x1b\\"));

        const auto ans =
            parseDiscoveryReply("24569;media=/run/user/1000/afterglow.sock,tok=0123456789abcdef0123456789abcdef");
        QVERIFY(ans.has_value());
        QCOMPARE(ans->path, std::string("/run/user/1000/afterglow.sock"));
        QCOMPARE(ans->token, std::string("0123456789abcdef0123456789abcdef"));

        const auto offAns = parseDiscoveryReply("24569;merror=off");
        QVERIFY(offAns.has_value());
        QVERIFY(offAns->path.empty());
        QCOMPARE(offAns->error, DiscoveryError::Off);

        // Reject malformed discovery replies (unknown key, duplicate key, or merror paired with media).
        QVERIFY(!parseDiscoveryReply("24569;media=/tmp/a,tok=0123456789abcdef0123456789abcdef,bogus=1").has_value());
        QVERIFY(!parseDiscoveryReply("24569;merror=off,media=/tmp/a").has_value());

        const PlaceCommand place{42u, 80, 24, 7u, 1, false};
        const std::string encoded = formatPlace(place);
        QVERIFY(encoded.starts_with("\x1b]24569;"));
        QVERIFY(encoded.ends_with("\x1b\\"));
        const std::string_view payload(encoded.data() + 2, encoded.size() - 4);
        const auto parsed = parseOscCommand(payload);
        QVERIFY(parsed.has_value());
        QVERIFY(std::holds_alternative<PlaceCommand>(*parsed));
        QCOMPARE(std::get<PlaceCommand>(*parsed), place);

        const RemoveCommand rem{42u, 7u};
        const std::string remEnc = formatRemove(rem);
        const std::string_view remPayload(remEnc.data() + 2, remEnc.size() - 4);
        const auto remParsed = parseOscCommand(remPayload);
        QVERIFY(remParsed.has_value());
        QVERIFY(std::holds_alternative<RemoveCommand>(*remParsed));
        QCOMPARE(std::get<RemoveCommand>(*remParsed), rem);

        // Reject unknown keys, duplicate keys, and place-only keys on a=remove.
        QVERIFY(!parseOscCommand("24569;a=place,m=42,c=80,r=24,extra=1").has_value());
        QVERIFY(!parseOscCommand("24569;a=place,m=42,m=43,c=80,r=24").has_value());
        QVERIFY(!parseOscCommand("24569;a=remove,m=42,c=10").has_value());
    }
};

QTEST_MAIN(SidebandProtocolTest)
#include "test_sideband_protocol.moc"
