// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <functional>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include "citra_qt/discord.h"
#include "mm3d/presence_state.h"

namespace DiscordRPC {
struct ReMaskedOptions {
    bool enabled = false;
    bool location = true;
    bool cycle = true;
    bool statistics = true;
    bool session = true;
    QString application_id;
};

bool ValidApplicationId(const QString& id);
QStringList DiscordEndpoints();
QJsonObject ReMaskedActivity(const MM3D::Presence::Snapshot& snapshot,
                             const ReMaskedOptions& options, const QString& fallback,
                             qint64 session_start);

// QLocalSocket's event-driven I/O never waits on the GUI or rendering thread.
// The IPC parser handles partial frames; only the latest activity is retained.
class ReMasked final : public QObject, public DiscordInterface {
public:
    explicit ReMasked(std::function<QString()> settings_path, QObject* parent = nullptr);
    ~ReMasked() override;
    void Pause() override;
    void Update(bool powered_on) override;
    void Starting();

private:
    void Tick();
    void ConnectNext();
    void Receive();
    void Send(quint32 opcode, const QByteArray& body);
    void Close();
    ReMaskedOptions ReadOptions() const;

    std::function<QString()> settings_path;
    QLocalSocket socket;
    QTimer timer;
    QElapsedTimer clock;
    QByteArray input, last_activity;
    QStringList endpoints;
    QString application_id;
    int endpoint = 0;
    bool ready = false, running = false, paused = false, starting = true;
    qint64 session_start = 0, next_connect = 0, connection_deadline = 0;
    qint64 next_update = 0;
    quint64 nonce = 0;
};
} // namespace DiscordRPC
