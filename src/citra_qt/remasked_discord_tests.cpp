// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstdlib>
#include <iostream>
#include <map>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonDocument>
#include <QLocalServer>
#include <QSettings>
#include <QTemporaryDir>
#include <QtEndian>
#include "citra_qt/remasked_discord.h"

namespace {
void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}
#ifdef Q_OS_LINUX
bool Until(const std::function<bool()>& predicate, int timeout = 5000) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!predicate() && elapsed.elapsed() < timeout) {
        QEventLoop loop;
        QTimer::singleShot(10, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return predicate();
}
QByteArray Frame(quint32 opcode, const QByteArray& body) {
    QByteArray data(8, '\0');
    qToLittleEndian(opcode, data.data());
    qToLittleEndian(quint32(body.size()), data.data() + 4);
    return data + body;
}
#endif
struct Memory {
    std::map<std::uint32_t, std::uint32_t> words;
    unsigned reads = 0;
    std::optional<std::uint32_t> Read(std::uint32_t at) {
        ++reads;
        const auto it = words.find(at);
        return it == words.end() ? std::nullopt : std::optional(it->second);
    }
    // Deliberately no Write method: the presence reader must be read-only.
};
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    using namespace MM3D::Presence;
    using namespace DiscordRPC;
    Memory memory;
    Check(Read(memory, 0x0004000000125600ULL).phase == Phase::Unknown && memory.reads == 0,
          "EUR must not read USA addresses");
    for (auto [at, value] : MM3D::SimpleCheats::Guards)
        memory.words[at] = value;
    memory.words[0x72f5c0] = 0x10000000;
    memory.words[0x1000016c] = 0x11000000;
    memory.words[0x1100013c] = 0x0402;
    Reset();
    Check(Read(memory, 0x0004000000125500ULL).phase == Phase::MainMenu,
          "attract sequence must not expose fake gameplay");
    memory.words[0x1100013c] = 0x0602;
    MM3D::RomRegion::SetEuropeanPreview(true);
    Check(Read(memory, MM3D::RomRegion::EUR).phase == Phase::Unknown, "unverified EUR binary");
    european_binary_matches = true;
    Check(Read(memory, MM3D::RomRegion::EUR).phase == Phase::FileSelect, "identical EUR binary");
    european_binary_matches = false;
    MM3D::RomRegion::SetEuropeanPreview(false);
    Check(Read(memory, 0x0004000000125500ULL).phase == Phase::FileSelect, "file select");
    memory.words[0x1100013c] = 0x0402;
    memory.words[0x11000148] = 0x6f;
    memory.words[0x11000aac] = 0;
    memory.words[0x110020dc] = 0x12000000;
    memory.words[0x12000000] = 0x020000;
    memory.words[0x120001fc] = 4u << 24;
    memory.words[0x7751ec] = 3;
    memory.words[0x7751f8] = 0xc556; // 18:30, rounded up to the next representable tick
    memory.words[0x775310] = 320u << 16;
    memory.words[0x775314] = 192;
    memory.words[0x775318] = 150;
    auto snapshot = Read(memory, 0x0004000000125500ULL);
    Check(snapshot.phase == Phase::Playing && snapshot.capacity == 320 && snapshot.health == 192 &&
              snapshot.rupees == 150 && snapshot.form == 4,
          "USA sample");
    ReMaskedOptions options;
    auto activity = ReMaskedActivity(snapshot, options, QStringLiteral("Game running"), 12345);
    Check(activity.value(QStringLiteral("state")).toString() ==
              QStringLiteral("South Clock Town • Final Day • 18:30"),
          "location and clock");
    Check(activity.value(QStringLiteral("assets")).toObject().value(QStringLiteral("large_text")) ==
              QStringLiteral("♥ 12/20 • 150 Rupees"),
          "statistics tooltip");
    Check(activity.value(QStringLiteral("timestamps"))
                  .toObject()
                  .value(QStringLiteral("start"))
                  .toInteger() == 12345,
          "stable timestamp");
    for (unsigned form = 0; form <= 4; ++form) {
        memory.words[0x120001fc] = form << 24;
        const auto sample = Read(memory, MM3D::RomRegion::USA);
        Check(sample.form == form, "form read");
        const auto assets =
            ReMaskedActivity(sample, options, {}, 0).value(QStringLiteral("assets")).toObject();
        Check(assets.value(QStringLiteral("small_image"))
                  .toString()
                  .startsWith(QStringLiteral("link_")),
              "form image");
    }
    memory.words[0x7751f8] = 0;
    const auto midnight = ReMaskedActivity(Read(memory, MM3D::RomRegion::USA), options, {}, 0);
    Check(midnight.value(QStringLiteral("state"))
              .toString()
              .endsWith(QStringLiteral("Final Day • 00:00")),
          "midnight must not advance day");
    options.location = options.cycle = options.statistics = options.session = false;
    activity = ReMaskedActivity(snapshot, options, {}, 12345);
    Check(activity.value(QStringLiteral("state")) == QStringLiteral("Playing") &&
              !activity.contains(QStringLiteral("timestamps")) &&
              activity.value(QStringLiteral("assets"))
                      .toObject()
                      .value(QStringLiteral("large_text")) == QStringLiteral("Majora ReMasked"),
          "privacy options");
    memory.words[0x11000aac] = 1;
    Check(Read(memory, 0x0004000000125500ULL).phase == Phase::Paused, "native pause");
    memory.words[0x7751ec] = 99;
    memory.words[0x775314] = 999;
    snapshot = Read(memory, 0x0004000000125500ULL);
    Check(!snapshot.day && !snapshot.time && !snapshot.health, "invalid data suppressed");
    memory.words[0x4bfab4] ^= 1;
    Check(Read(memory, 0x0004000000125500ULL).phase == Phase::Unknown, "code guard");
    Check(!ValidApplicationId(QStringLiteral("123")) &&
              !ValidApplicationId(QStringLiteral("1234567890123456x")) &&
              !ValidApplicationId(QStringLiteral("99999999999999999999")) &&
              ValidApplicationId(QStringLiteral("123456789012345678")),
          "ID validation");

#ifdef Q_OS_LINUX
    QTemporaryDir temporary;
    Check(temporary.isValid(), "temporary directory");
    qputenv("XDG_RUNTIME_DIR", temporary.path().toUtf8());
    qputenv("TMPDIR", temporary.path().toUtf8());
    const auto flatpak = temporary.path() + QStringLiteral("/app/com.discordapp.Discord");
    QDir().mkpath(flatpak);
    const auto endpoint = flatpak + QStringLiteral("/discord-ipc-0");
    Check(DiscordEndpoints().contains(endpoint), "Flatpak discovery");
    const auto config = temporary.path() + QStringLiteral("/settings.ini");
    auto settings = [&](const QString& key, const QVariant& value) {
        QSettings ini(config, QSettings::IniFormat);
        ini.setValue(QStringLiteral("DiscordRichPresence/") + key, value);
        ini.sync();
    };
    settings(QStringLiteral("enabled"), true);
    settings(QStringLiteral("application_id"), QStringLiteral("123456789012345678"));
    QLocalServer server;
    ReMasked client([&] { return config; });
    client.Update(false);
    // Discord starts later: the client must survive an initial failed discovery.
    QEventLoop startup;
    QTimer::singleShot(1200, &startup, &QEventLoop::quit);
    startup.exec();
    Check(server.listen(endpoint), "fake Discord server");
    Check(Until([&] { return server.hasPendingConnections(); }, 13000), "late Discord reconnect");
    auto* peer = server.nextPendingConnection();
    Check(Until([&] { return peer->bytesAvailable() >= 8; }), "handshake");
    auto handshake = peer->readAll();
    Check(qFromLittleEndian<quint32>(handshake.constData()) == 0 &&
              handshake.contains("123456789012345678"),
          "own application identity");
    const auto ready = Frame(1, R"({"cmd":"DISPATCH","evt":"READY","data":{}})");
    peer->write(ready.left(5));
    peer->flush();
    QCoreApplication::processEvents();
    peer->write(ready.mid(5));
    peer->flush();
    Check(Until([&] { return peer->bytesAvailable() > 8; }), "fragmented READY");
    const auto first = peer->readAll();
    Check(first.contains("SET_ACTIVITY") && first.contains("Main menu"), "initial presence");
    peer->write(Frame(3, "ping"));
    peer->flush();
    Check(Until([&] { return peer->bytesAvailable() >= 12; }), "ping response");
    const auto pong = peer->readAll();
    Check(qFromLittleEndian<quint32>(pong.constData()) == 4 && pong.mid(8) == "ping", "pong");
    client.Update(true);
    client.Pause();
    Check(!Until([&] { return peer->bytesAvailable() > 0; }, 1500), "update throttling");
    Check(Until([&] { return peer->bytesAvailable() > 8; }, 16000), "paused update");
    Check(peer->readAll().contains("Paused"), "pause lifecycle");
    settings(QStringLiteral("enabled"), false);
    Check(Until([&] { return peer->state() == QLocalSocket::UnconnectedState; }),
          "disable closes IPC");
    Check(peer->readAll().contains("\"activity\":null"), "clear activity");
    delete peer;
    server.close();
    Check(server.listen(temporary.path() + QStringLiteral("/discord-ipc-0")), "native socket");
    settings(QStringLiteral("enabled"), true);
    Check(Until([&] { return server.hasPendingConnections(); }), "reenable");
    peer = server.nextPendingConnection();
    Check(Until([&] { return peer->bytesAvailable() >= 8; }), "second handshake");
    peer->readAll();
    // A malicious or broken IPC peer cannot cause an unbounded buffer allocation.
    auto oversized = Frame(1, {});
    qToLittleEndian(quint32(65537), oversized.data() + 4);
    peer->write(oversized);
    peer->flush();
    Check(Until([&] { return peer->state() == QLocalSocket::UnconnectedState; }), "frame size cap");
    delete peer;
    settings(QStringLiteral("application_id"), QStringLiteral("123456789012345679"));
    Check(Until([&] { return server.hasPendingConnections(); }), "change ID");
    peer = server.nextPendingConnection();
    Check(Until([&] { return peer->bytesAvailable() > 8; }), "new ID handshake");
    Check(peer->readAll().contains("123456789012345679"), "new ID used");
    peer->abort();
    delete peer;
    Check(Until([&] { return server.hasPendingConnections(); }, 14000),
          "reconnect after disconnect");
    delete server.nextPendingConnection();
#endif
    std::cout << "ReMasked presence: read-only sampler, payload, IPC and lifecycle checks passed\n";
}
