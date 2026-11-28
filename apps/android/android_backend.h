#pragma once

#include <QObject>
#include <QString>
#include <QVariant>

namespace app::data {
class Database;
}

// The C++ surface the QML side sees: the product list, the sales path, and the
// connection settings the Réglages page edits. The connection is stored once in
// the settings table so no two pages disagree about where the PC lives.
class AndroidBackend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList products READ products NOTIFY productsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingCountChanged)
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY connectionChanged)
    Q_PROPERTY(QString syncKey READ syncKey WRITE setSyncKey NOTIFY connectionChanged)
    Q_PROPERTY(QString deviceId READ deviceId NOTIFY connectionChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY connectionChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(bool connectionTesting READ connectionTesting NOTIFY connectionTestingChanged)
    Q_PROPERTY(QString lastConnectionTest READ lastConnectionTest NOTIFY lastConnectionTestChanged)

public:
    explicit AndroidBackend(app::data::Database& db, QObject* parent = nullptr);

    QVariantList products() const;
    QString lastError() const;
    int pendingCount() const { return m_pendingCount; }
    bool syncing() const { return m_syncing; }

    QString serverUrl() const { return m_serverUrl; }
    QString syncKey() const { return m_syncKey; }
    QString deviceId() const { return m_deviceId; }
    QString deviceName() const { return m_deviceName; }
    QString appVersion() const;
    bool connectionTesting() const { return m_connectionTesting; }
    QString lastConnectionTest() const { return m_lastConnectionTest; }

    // Each setter writes the value through to the settings table immediately,
    // so it survives a restart without a separate "save" step.
    void setServerUrl(const QString& serverUrl);
    void setSyncKey(const QString& syncKey);
    void setDeviceName(const QString& deviceName);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void syncProducts();

    // GET /api/health against the stored server. Health takes no HMAC; a 200
    // means the PC is reachable, which is all the settings page needs to say.
    Q_INVOKABLE void testConnection();

    // Flush queued sales, then pull the product catalog, both using the stored
    // connection.
    Q_INVOKABLE void syncNow();

    // Records the sale locally and in the outbox in one transaction, then
    // returns immediately. The network flush is deferred, so this returns true
    // for "saved locally", not "the PC has accepted it". totalAmount is kept
    // for signature compatibility; the service recomputes the total from the
    // local product rows so a stale cart cannot invent money.
    Q_INVOKABLE bool sendSale(const QVariantList& items, double totalAmount);

public slots:
    // Drains the durable outbox (up to 50 per batch) through SyncCoordinator.
    // Exposed for QML and tests; the normal path schedules it automatically.
    void flushOutbox();

signals:
    void productsChanged();
    void syncStatusChanged(const QString& status);
    void lastErrorChanged();
    void pendingCountChanged();
    void syncingChanged();
    void connectionChanged();
    void connectionTestingChanged();
    void lastConnectionTestChanged();
    void connectionTested(bool ok, const QString& message);

private:
    void setLastError(const QString& error);
    void setSyncing(bool syncing);
    void refreshPendingCount();
    void loadStoredConnection();
    void scheduleFlush();

    app::data::Database& m_db;
    QVariantList m_cache;
    QString m_lastError;
    QString m_serverUrl;
    QString m_syncKey;
    QString m_deviceId;
    QString m_deviceName;
    QString m_lastConnectionTest;
    int m_pendingCount = 0;
    bool m_syncing = false;
    bool m_connectionTesting = false;
    bool m_flushScheduled = false;
};
