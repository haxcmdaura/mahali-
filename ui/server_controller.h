#pragma once

#include <QByteArray>
#include <QObject>
#include <QTimer>

#include <memory>

#include "data/applied_op_repository.h"
#include "data/database.h"
#include "network/sync_server.h"

class QThread;

namespace app::ui {

// Lives on the dedicated server thread. It owns its own Database connection
// (Qt SQL connections are thread-affine) and the QHttpServer, so neither the
// desktop UI nor the GUI DB handle is ever touched from the HTTP event loop.
class ServerControllerWorker : public QObject {
    Q_OBJECT

public:
    ServerControllerWorker(QString databasePath, QByteArray hmacKey);
    ~ServerControllerWorker() override;

public slots:
    quint16 startAt(quint16 port);
    void stop();

signals:
    void syncApplied();
    void message(const QString& text);

private:
    QString m_databasePath;
    QByteArray m_hmacKey;
    std::unique_ptr<app::data::Database> m_db;
    std::unique_ptr<network::SyncServer> m_server;
    quint16 m_port = 0;
};

// Headless brain of the Windows central PC: owns the sync HTTP server and
// answers pure-logic questions the UI shows. Kept UI-free on purpose so every
// behaviour here is unit-testable without a display.
class ServerController : public QObject {
    Q_OBJECT

public:
    struct Stats {
        bool listening = false;
        quint16 port = 0;
        int appliedOps = 0;   // exactly-once journal rows (sum of all time)
        int devices = 0;      // distinct device ids that ever synced
        int salesToday = 0;
        long long revenueTodayCents = 0;
    };

    ServerController(app::data::Database& db, const QByteArray& hmacKey, QObject* parent = nullptr);
    ~ServerController() override;

    // The port the phone is told to use unless the shop overrides sync_port.
    static constexpr quint16 kDefaultPort = 8080;

    // The configured port, or the default when sync_port is absent or invalid.
    static quint16 configuredPort(app::data::Database& db);

    // First non-loopback IPv4 address, or loopback when the machine has none.
    // Shown beside the sync key so the phone can be paired without guesswork.
    static QString localIpAddress();

    // Listens on all interfaces (the shop LAN), on the configured port. If that
    // port is taken, logs the failure and falls back to an OS-assigned one.
    bool start();
    bool startAt(quint16 port);
    void stop();

    bool isListening() const;
    quint16 port() const;
    Stats stats() const;

    // Removes the central exactly-once journal rows older than `days`. Returns
    // rows pruned. Call on a schedule (daily) to keep the file lean for years.
    int runRetention(int days);

    // Test/tuning hook: how often stats are polled and broadcast (default 2s).
    void setStatsIntervalMs(int msec);

signals:
    void statsChanged();
    // A batch from a phone/second device was applied; pages showing sales,
    // stock or invoices should re-read.
    void syncApplied();
    // Human-readable one-liner for the operator (server started on port N, ...).
    void message(const QString& text);

private:
    void refreshStats();

    app::data::Database& m_db;
    QByteArray m_hmacKey;
    QThread* m_serverThread = nullptr;
    ServerControllerWorker* m_worker = nullptr;
    QTimer m_statsTimer;
    quint16 m_port = 0;
    Stats m_stats;
};

} // namespace app::ui