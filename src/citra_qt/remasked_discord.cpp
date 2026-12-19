// SPDX-License-Identifier: GPL-2.0-or-later
#include "citra_qt/remasked_discord.h"

#include <algorithm>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSettings>
#include <QtEndian>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
#include "mm3d/pause_control.h"
#include "mm3d/presence_settings.h"

namespace DiscordRPC {
namespace {
QString Location(unsigned scene) {
    // IDs from bundled Project Restoration source/game/scene.h.
    switch (scene) {
    case 0x00:
        return QStringLiteral("Southern Swamp (clear)");
    case 0x07:
        return QStringLiteral("Grottos");
    case 0x0a:
        return QStringLiteral("Potion Shop");
    case 0x0b:
        return QStringLiteral("Majora's Lair");
    case 0x0c:
        return QStringLiteral("Beneath the Graves");
    case 0x0d:
        return QStringLiteral("Curiosity Shop");
    case 0x10:
        return QStringLiteral("Barn");
    case 0x11:
        return QStringLiteral("Honey & Darling's Shop");
    case 0x12:
        return QStringLiteral("Mayor's Residence");
    case 0x13:
        return QStringLiteral("Ikana Canyon");
    case 0x14:
    case 0x23:
    case 0x3b:
        return QStringLiteral("Pirates' Fortress");
    case 0x15:
        return QStringLiteral("Milk Bar");
    case 0x16:
        return QStringLiteral("Stone Tower Temple");
    case 0x17:
        return QStringLiteral("Treasure Chest Shop");
    case 0x18:
        return QStringLiteral("Stone Tower Temple (inverted)");
    case 0x19:
        return QStringLiteral("Clock Tower Rooftop");
    case 0x1b:
        return QStringLiteral("Woodfall Temple");
    case 0x1c:
        return QStringLiteral("Path to Mountain Village");
    case 0x1d:
        return QStringLiteral("Ikana Castle");
    case 0x1e:
        return QStringLiteral("Deku Scrub Playground");
    case 0x1f:
        return QStringLiteral("Odolwa's Lair");
    case 0x20:
        return QStringLiteral("Town Shooting Gallery");
    case 0x21:
        return QStringLiteral("Snowhead Temple");
    case 0x22:
        return QStringLiteral("Milk Road");
    case 0x24:
        return QStringLiteral("Swamp Shooting Gallery");
    case 0x25:
        return QStringLiteral("Pinnacle Rock");
    case 0x26:
        return QStringLiteral("Great Fairy's Fountain");
    case 0x27:
        return QStringLiteral("Swamp Spider House");
    case 0x28:
        return QStringLiteral("Oceanside Spider House");
    case 0x29:
        return QStringLiteral("Astral Observatory");
    case 0x2a:
        return QStringLiteral("Deku Trial");
    case 0x2b:
        return QStringLiteral("Deku Palace");
    case 0x2c:
        return QStringLiteral("Mountain Smithy");
    case 0x2d:
        return QStringLiteral("Termina Field");
    case 0x2e:
        return QStringLiteral("Post Office");
    case 0x2f:
        return QStringLiteral("Marine Research Laboratory");
    case 0x30:
        return QStringLiteral("Dampé's House");
    case 0x32:
        return QStringLiteral("Goron Shrine");
    case 0x33:
    case 0x4c:
        return QStringLiteral("Zora Hall");
    case 0x34:
        return QStringLiteral("Trading Post");
    case 0x35:
        return QStringLiteral("Romani Ranch");
    case 0x36:
        return QStringLiteral("Twinmold's Lair");
    case 0x37:
        return QStringLiteral("Great Bay Coast");
    case 0x38:
        return QStringLiteral("Zora Cape");
    case 0x39:
        return QStringLiteral("Lottery Shop");
    case 0x3c:
        return QStringLiteral("Fisherman's Hut");
    case 0x3d:
        return QStringLiteral("Goron Shop");
    case 0x3e:
        return QStringLiteral("Deku King's Chamber");
    case 0x3f:
        return QStringLiteral("Goron Trial");
    case 0x40:
        return QStringLiteral("Road to Southern Swamp");
    case 0x41:
        return QStringLiteral("Doggy Racetrack");
    case 0x42:
        return QStringLiteral("Cucco Shack");
    case 0x43:
        return QStringLiteral("Ikana Graveyard");
    case 0x44:
        return QStringLiteral("Goht's Lair");
    case 0x45:
        return QStringLiteral("Southern Swamp");
    case 0x46:
        return QStringLiteral("Woodfall");
    case 0x47:
        return QStringLiteral("Zora Trial");
    case 0x48:
        return QStringLiteral("Goron Village (spring)");
    case 0x49:
        return QStringLiteral("Great Bay Temple");
    case 0x4a:
        return QStringLiteral("Waterfall Rapids");
    case 0x4b:
        return QStringLiteral("Beneath the Well");
    case 0x4d:
        return QStringLiteral("Goron Village (winter)");
    case 0x4e:
        return QStringLiteral("Goron Graveyard");
    case 0x4f:
        return QStringLiteral("Sakon's Hideout");
    case 0x50:
        return QStringLiteral("Mountain Village (winter)");
    case 0x51:
        return QStringLiteral("Ghost Hut");
    case 0x52:
        return QStringLiteral("Deku Shrine");
    case 0x53:
        return QStringLiteral("Road to Ikana");
    case 0x54:
        return QStringLiteral("Swordsman's School");
    case 0x55:
        return QStringLiteral("Music Box House");
    case 0x56:
        return QStringLiteral("Igos du Ikana's Lair");
    case 0x57:
        return QStringLiteral("Tourist Information");
    case 0x58:
        return QStringLiteral("Stone Tower");
    case 0x59:
        return QStringLiteral("Stone Tower (inverted)");
    case 0x5a:
        return QStringLiteral("Mountain Village (spring)");
    case 0x5b:
        return QStringLiteral("Path to Snowhead");
    case 0x5c:
        return QStringLiteral("Snowhead");
    case 0x5d:
    case 0x5e:
        return QStringLiteral("Path to Goron Village");
    case 0x5f:
        return QStringLiteral("Gyorg's Lair");
    case 0x60:
        return QStringLiteral("Secret Shrine");
    case 0x61:
        return QStringLiteral("Stock Pot Inn");
    case 0x63:
        return QStringLiteral("Clock Tower Interior");
    case 0x64:
        return QStringLiteral("Woods of Mystery");
    case 0x65:
        return QStringLiteral("Lost Woods");
    case 0x66:
        return QStringLiteral("Link Trial");
    case 0x67:
        return QStringLiteral("The Moon");
    case 0x68:
        return QStringLiteral("Bomb Shop");
    case 0x69:
        return QStringLiteral("Giants' Chamber");
    case 0x6a:
        return QStringLiteral("Gorman Track");
    case 0x6b:
        return QStringLiteral("Goron Racetrack");
    case 0x6c:
        return QStringLiteral("East Clock Town");
    case 0x6d:
        return QStringLiteral("West Clock Town");
    case 0x6e:
        return QStringLiteral("North Clock Town");
    case 0x6f:
        return QStringLiteral("South Clock Town");
    case 0x70:
        return QStringLiteral("Laundry Pool");
    case 0x71:
        return QStringLiteral("Swamp Fishing Hole");
    case 0x72:
        return QStringLiteral("Ocean Fishing Hole");
    default:
        return {}; // Unknown/test/cutscene scenes have no guessed label.
    }
}

QString Limit(QString text) {
    while (text.toUtf8().size() > 128) {
        if (text.back().isLowSurrogate())
            text.chop(2);
        else
            text.chop(1);
    }
    return text;
}
} // namespace

bool ValidApplicationId(const QString& id) {
    if (id.size() < 17 || id.size() > 20 || id.startsWith(QLatin1Char('0')))
        return false;
    for (const auto c : id)
        if (c < QLatin1Char('0') || c > QLatin1Char('9'))
            return false;
    bool ok = false;
    id.toULongLong(&ok);
    return ok;
}

QStringList DiscordEndpoints() {
    QStringList paths;
#ifdef Q_OS_WIN
    for (int i = 0; i < 10; ++i)
        paths << QStringLiteral("discord-ipc-%1").arg(i);
#else
    QStringList roots;
    for (const auto* env : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        const auto root = qEnvironmentVariable(env);
        if (!root.isEmpty() && QDir::isAbsolutePath(root))
            roots << root;
    }
    roots << QDir::tempPath() << QStringLiteral("/tmp");
    roots.removeDuplicates();
    for (const auto& root : roots) {
        for (const auto& suffix :
             {QString{}, QStringLiteral("/app/com.discordapp.Discord"),
              QStringLiteral("/app/com.discordapp.DiscordCanary"),
              QStringLiteral("/app/com.discordapp.DiscordPTB"), QStringLiteral("/snap.discord")}) {
            for (int i = 0; i < 10; ++i)
                paths << root + suffix + QStringLiteral("/discord-ipc-%1").arg(i);
        }
    }
#endif
    return paths;
}

QJsonObject ReMaskedActivity(const MM3D::Presence::Snapshot& snapshot,
                             const ReMaskedOptions& options, const QString& fallback,
                             qint64 session_start) {
    using MM3D::Presence::Phase;
    QString state = fallback;
    bool playing = false;
    switch (snapshot.phase) {
    case Phase::MainMenu:
        state = QStringLiteral("Main menu");
        break;
    case Phase::FileSelect:
        state = QStringLiteral("Selecting a save");
        break;
    case Phase::Playing:
        state = QStringLiteral("Playing");
        playing = true;
        break;
    case Phase::Paused:
        state = QStringLiteral("Paused");
        playing = true;
        break;
    default:
        break;
    }
    QJsonObject assets{{QStringLiteral("large_image"), QStringLiteral("majora_remasked")},
                       {QStringLiteral("large_text"), QStringLiteral("Majora ReMasked")}};
    if (playing) {
        QStringList context;
        if (snapshot.phase == Phase::Paused)
            context << state;
        if (options.location && snapshot.scene) {
            const auto location = Location(*snapshot.scene);
            if (!location.isEmpty())
                context << location;
        }
        if (options.cycle && snapshot.day && *snapshot.day >= 1 && *snapshot.day <= 3) {
            const QStringList days{QStringLiteral("First Day"), QStringLiteral("Second Day"),
                                   QStringLiteral("Final Day")};
            context << days[int(*snapshot.day - 1)];
            if (snapshot.time && *snapshot.time <= 65535) {
                const unsigned minutes = *snapshot.time * 1440 / 65536;
                context << QStringLiteral("%1:%2")
                               .arg(minutes / 60, 2, 10, QLatin1Char('0'))
                               .arg(minutes % 60, 2, 10, QLatin1Char('0'));
            }
        }
        if (!context.isEmpty())
            state = context.join(QStringLiteral(" • "));
        QStringList stats;
        if (options.statistics) {
            if (snapshot.health && snapshot.capacity)
                stats << QStringLiteral("♥ %1/%2")
                             .arg(*snapshot.health / 16.0, 0, 'f', *snapshot.health % 16 ? 2 : 0)
                             .arg(*snapshot.capacity / 16);
            if (snapshot.rupees)
                stats << QStringLiteral("%1 Rupees").arg(*snapshot.rupees);
        }
        // Discord has two text rows, not three. Statistics use the large-image tooltip.
        if (!stats.isEmpty())
            assets[QStringLiteral("large_text")] = stats.join(QStringLiteral(" • "));
        if (snapshot.form && *snapshot.form <= 4) {
            const QStringList keys{QStringLiteral("link_fierce_deity"),
                                   QStringLiteral("link_goron"), QStringLiteral("link_zora"),
                                   QStringLiteral("link_deku"), QStringLiteral("link_human")};
            const QStringList names{QStringLiteral("Fierce Deity Link"),
                                    QStringLiteral("Goron Link"), QStringLiteral("Zora Link"),
                                    QStringLiteral("Deku Link"), QStringLiteral("Human Link")};
            assets[QStringLiteral("small_image")] = keys[int(*snapshot.form)];
            assets[QStringLiteral("small_text")] = names[int(*snapshot.form)];
        }
    }
    QJsonObject activity{
        {QStringLiteral("details"), QStringLiteral("The Legend of Zelda: Majora's Mask 3D")},
        {QStringLiteral("state"), Limit(state)},
        {QStringLiteral("assets"), assets},
        {QStringLiteral("instance"), false}};
    if (options.session && session_start > 0)
        activity[QStringLiteral("timestamps")] =
            QJsonObject{{QStringLiteral("start"), session_start}};
    return activity;
}

ReMasked::ReMasked(std::function<QString()> path, QObject* parent)
    : QObject(parent), settings_path(std::move(path)) {
    clock.start();
    socket.setReadBufferSize(65544);
    connect(&socket, &QLocalSocket::connected, this, [this] {
        Send(0, QJsonDocument(QJsonObject{{QStringLiteral("v"), 1},
                                          {QStringLiteral("client_id"), application_id}})
                    .toJson(QJsonDocument::Compact));
    });
    connect(&socket, &QLocalSocket::readyRead, this, [this] { Receive(); });
    connect(&socket, &QLocalSocket::disconnected, this, [this] { ready = false; });
    connect(&socket, &QLocalSocket::errorOccurred, this, [this](auto) { ready = false; });
    connect(&timer, &QTimer::timeout, this, [this] { Tick(); });
    timer.start(1000);
}

ReMasked::~ReMasked() {
    timer.stop();
    ReadOptions(); // Persist any last edit queued from the in-game settings.
    Close();
}

void ReMasked::Starting() {
    starting = true;
    paused = false;
}

void ReMasked::Pause() {
    paused = true;
}

void ReMasked::Update(bool powered_on) {
    if (powered_on && !running)
        session_start = QDateTime::currentSecsSinceEpoch();
    if (!powered_on)
        session_start = 0;
    running = powered_on;
    paused = false;
    starting = false;
}

ReMaskedOptions ReMasked::ReadOptions() const {
    QSettings settings(settings_path(), QSettings::IniFormat);
    settings.beginGroup(QStringLiteral("DiscordRichPresence"));
    if (const auto pending = MM3D::PresenceSettings::Take()) {
        const QStringList keys{QStringLiteral("enabled"), QStringLiteral("location"),
                               QStringLiteral("cycle"), QStringLiteral("statistics"),
                               QStringLiteral("session")};
        for (int i = 0; i < keys.size(); ++i)
            settings.setValue(keys[i], pending->flags[i]);
        settings.setValue(QStringLiteral("application_id"),
                          QString::fromLatin1(pending->application_id.data()));
        settings.sync();
    }
    ReMaskedOptions result;
    result.enabled = settings.value(QStringLiteral("enabled"), false).toBool();
    result.location = settings.value(QStringLiteral("location"), true).toBool();
    result.cycle = settings.value(QStringLiteral("cycle"), true).toBool();
    result.statistics = settings.value(QStringLiteral("statistics"), true).toBool();
    result.session = settings.value(QStringLiteral("session"), true).toBool();
    result.application_id = settings.value(QStringLiteral("application_id")).toString().trimmed();
    MM3D::PresenceSettings::Values value;
    value.flags = {result.enabled, result.location, result.cycle, result.statistics,
                   result.session};
    const auto id = result.application_id.toLatin1().left(20);
    std::copy(id.begin(), id.end(), value.application_id.begin());
    MM3D::PresenceSettings::Publish(value);
    return result;
}

void ReMasked::Send(quint32 opcode, const QByteArray& body) {
    if (socket.state() != QLocalSocket::ConnectedState || socket.bytesToWrite() > 65536)
        return;
    QByteArray frame(8, '\0');
    qToLittleEndian(opcode, frame.data());
    qToLittleEndian(quint32(body.size()), frame.data() + 4);
    frame += body;
    socket.write(frame);
}

void ReMasked::Close() {
    if (ready) {
        Send(1, QJsonDocument(
                    QJsonObject{
                        {QStringLiteral("cmd"), QStringLiteral("SET_ACTIVITY")},
                        {QStringLiteral("args"),
                         QJsonObject{{QStringLiteral("pid"), QCoreApplication::applicationPid()},
                                     {QStringLiteral("activity"), QJsonValue::Null}}},
                        {QStringLiteral("nonce"), QString::number(++nonce)}})
                    .toJson(QJsonDocument::Compact));
        socket.flush(); // nonblocking; closing the IPC connection also removes its activity
    }
    socket.abort();
    ready = false;
    input.clear();
    last_activity.clear();
}

void ReMasked::ConnectNext() {
#ifdef Q_OS_UNIX
    while (endpoint < endpoints.size()) {
        const QFileInfo candidate(endpoints[endpoint]);
        if (candidate.exists() && candidate.ownerId() == geteuid())
            break;
        ++endpoint;
    }
#endif
    if (endpoint >= endpoints.size()) {
        endpoint = 0;
        next_connect = clock.elapsed() + 10000;
        return;
    }
    input.clear();
    socket.abort();
    connection_deadline = clock.elapsed() + 3000;
    socket.connectToServer(endpoints[endpoint++]);
}

void ReMasked::Receive() {
    input += socket.readAll();
    while (input.size() >= 8) {
        const auto opcode = qFromLittleEndian<quint32>(input.constData());
        const auto size = qFromLittleEndian<quint32>(input.constData() + 4);
        if (size > 65536) {
            Close();
            return;
        }
        if (input.size() < 8 + qsizetype(size))
            return;
        const auto body = input.mid(8, size);
        input.remove(0, 8 + size);
        if (opcode == 3) {
            Send(4, body);
            continue;
        }
        if (opcode == 2) {
            Close();
            next_connect = clock.elapsed() + 10000;
            return;
        }
        if (opcode != 1)
            continue;
        QJsonParseError error;
        const auto message = QJsonDocument::fromJson(body, &error);
        if (error.error != QJsonParseError::NoError || !message.isObject()) {
            Close();
            return;
        }
        if (message.object().value(QStringLiteral("evt")).toString() == QStringLiteral("READY")) {
            ready = true;
            last_activity.clear();
        } else if (message.object().value(QStringLiteral("evt")).toString() ==
                   QStringLiteral("ERROR")) {
            Close();
            next_connect = clock.elapsed() + 30000;
        }
    }
}

void ReMasked::Tick() {
    const auto options = ReadOptions();
    if (!options.enabled || !ValidApplicationId(options.application_id)) {
        Close();
        application_id.clear();
        return;
    }
    if (application_id != options.application_id) {
        Close();
        application_id = options.application_id;
        endpoints = DiscordEndpoints();
        endpoint = 0;
        next_connect = 0;
    }
    const auto now = clock.elapsed();
    if (!ready) {
        if (now < next_connect)
            return;
        if (socket.state() != QLocalSocket::UnconnectedState && now < connection_deadline)
            return;
        ConnectNext();
        return;
    }
    if (now < next_update)
        return;
    MM3D::Presence::Snapshot snapshot;
    QString fallback = starting  ? QStringLiteral("Starting up")
                       : running ? QStringLiteral("Game running")
                                 : QStringLiteral("Main menu");
    if (running && !starting) {
        snapshot = MM3D::Presence::Latest();
        const bool host_paused = paused || MM3D::inspection_paused.load();
        if (!host_paused &&
            std::chrono::steady_clock::now() - snapshot.captured > std::chrono::seconds(3))
            snapshot = {};
        if (host_paused) {
            snapshot.phase = MM3D::Presence::Phase::Paused;
            fallback = QStringLiteral("Paused");
        }
    }
    const auto activity = ReMaskedActivity(snapshot, options, fallback, session_start);
    const auto serialized = QJsonDocument(activity).toJson(QJsonDocument::Compact);
    if (serialized == last_activity)
        return;
    Send(1,
         QJsonDocument(
             QJsonObject{{QStringLiteral("cmd"), QStringLiteral("SET_ACTIVITY")},
                         {QStringLiteral("args"),
                          QJsonObject{{QStringLiteral("pid"), QCoreApplication::applicationPid()},
                                      {QStringLiteral("activity"), activity}}},
                         {QStringLiteral("nonce"), QString::number(++nonce)}})
             .toJson(QJsonDocument::Compact));
    last_activity = serialized;
    next_update = now + 15000;
}
} // namespace DiscordRPC
