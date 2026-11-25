#pragma once

#include <QByteArray>
#include <QHttpServer>
#include <QHttpServerResponder>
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

signals:
    // Emitted after a batch has been processed and at least one operation was
    // applied (or replayed as already applied). The desktop pages listen for it
    // so an incoming phone sale appears without the operator changing pages.
    void syncApplied();

private:
    app::data::Database& m_db;
    QByteArray m_hmacKey;
    QHttpServer m_server;
};

} // namespace app::network