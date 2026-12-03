#pragma once

#include <QByteArray>
#include <QHash>
#include <QHttpServer>
#include <QHttpServerResponder>
#include <QMutex>
#include <QObject>

#include "data/database.h"

namespace app::network {

// HTTP front-end for the local API server. Owns a QHttpServer and an
// HMAC-authenticated /api/sync endpoint that bulk-applies phone operations to
// the Windows database, returning a per-operation ACK list.
class SyncServer : public QObject {
    Q_OBJECT

public:
    explicit SyncServer(app::data::Database& db, const QByteArray& hmacKey = QByteArray(),
                        QObject* parent = nullptr);

    QHttpServer& server();

    // Tests that fire bursts from one loopback address turn this off; production
    // keeps the default limit. It is intentionally tiny and in-memory.
    void setRateLimitEnabled(bool enabled);

signals:
    // Emitted after a batch has been processed and at least one operation was
    // applied (or replayed as already applied), and after a supplier-invoice
    // image is accepted. The desktop pages listen for it so incoming phone work
    // appears without the operator changing pages.
    void syncApplied();

private:
    // Rejects a request before any body parsing/DB work when this peer exceeded
    // its per-second budget or sent a body over `maxBodyBytes`. Writes a signed
    // 429/413 and returns false.
    bool acceptRequest(const QHttpServerRequest& request,
                       QHttpServerResponder& responder, qsizetype maxBodyBytes);
    bool allowRequest(const QHttpServerRequest& request);

    app::data::Database& m_db;
    QByteArray m_hmacKey;
    QHttpServer m_server;
    bool m_rateLimitEnabled = true;

    struct RateBucket {
        qint64 windowStartMs = 0;
        int count = 0;
    };
    QMutex m_rateMutex;
    QHash<QString, RateBucket> m_rateBuckets;
};

} // namespace app::network