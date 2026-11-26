#pragma once

#include <QObject>
#include <QVariant>

namespace app::data {
class Database;
}

// The entire C++ surface the QML side sees in this phase: the product list.
class AndroidBackend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList products READ products NOTIFY productsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingCountChanged)
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)

public:
    explicit AndroidBackend(app::data::Database& db, QObject* parent = nullptr);

    QVariantList products() const;
    QString lastError() const;
    int pendingCount() const { return m_pendingCount; }
    bool syncing() const { return m_syncing; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void syncProducts(const QString& serverUrl, const QString& key);

    // Records the sale locally and in the outbox in one transaction, then
    // returns immediately. The network flush is deferred, so this returns true
    // for "saved locally", not "the PC has accepted it". totalAmount is kept
    // for signature compatibility; the service recomputes the total from the
    // local product rows so a stale cart cannot invent money.
    Q_INVOKABLE bool sendSale(const QVariantList& items, double totalAmount,
                              const QString& serverUrl, const QString& syncKey);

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

private:
    void setLastError(const QString& error);
    void setSyncing(bool syncing);
    void refreshPendingCount();
    void rememberConnection(const QString& serverUrl, const QString& key);
    void loadStoredConnection();
    void scheduleFlush();

    app::data::Database& m_db;
    QVariantList m_cache;
    QString m_lastError;
    QString m_serverUrl;
    QString m_syncKey;
    int m_pendingCount = 0;
    bool m_syncing = false;
    bool m_flushScheduled = false;
};

