#include "sync_server.h"

#include <QDateTime>
#include <QHttpServerRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "sync_processor.h"
#include "sync_protocol.h"
#include "data/product_repository.h"

namespace app::network {

namespace {

// JSON text fields must never be null: the phone's columns are NOT NULL and a
// null QString serializes as null on some Qt paths. An empty string is the
// "nothing stored" value the schema uses for every text column.
QString textOrEmpty(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

} // namespace

SyncServer::SyncServer(app::data::Database& db, const QByteArray& hmacKey, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_hmacKey(hmacKey)
{
    // /api/sync — receive a batch of operations, verify authenticity, apply each
    // in its own transaction, and return the per-op ACK list.
    m_server.route("/api/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       const QByteArray body = request.body();
                       const QByteArray signature = QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       SyncProcessor processor(m_db);
                       const SyncBatchResult result = processor.process(body, signature, m_hmacKey);
                       if (!result.applied.isEmpty()) {
                           emit syncApplied();
                       }

                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), result.hmacValid && result.batchValid);
                       if (!result.error.isEmpty()) {
                           payload.insert(QStringLiteral("error"), result.error);
                       }

                       QJsonArray applied;
                       for (const SyncAppliedOp& op : result.applied) {
                           QJsonObject ack;
                           ack.insert(QStringLiteral("opId"), op.opId);
                           ack.insert(QStringLiteral("type"), op.type);
                           ack.insert(QStringLiteral("entityId"), op.entityId);
                           ack.insert(QStringLiteral("totalCents"),
                                      QJsonValue(static_cast<double>(op.totalCents)));
                           ack.insert(QStringLiteral("cogsCents"),
                                      QJsonValue(static_cast<double>(op.cogsCents)));
                           if (op.alreadyApplied) {
                               ack.insert(QStringLiteral("alreadyApplied"), true);
                           }
                           applied.append(ack);
                       }
                       payload.insert(QStringLiteral("applied"), applied);

                       QJsonArray errors;
                       for (const SyncOpError& op : result.errors) {
                           QJsonObject error;
                           // The client cannot tell which outbox row to cancel without this. A missing
                           // opId in an error ack is the reason a permanent rejection becomes an
                           // infinite retry: the coordinator sees an error, finds no row by opId 0,
                           // and leaves the row pending forever.
                           error.insert(QStringLiteral("opId"), op.opId);
                           error.insert(QStringLiteral("errorClass"),
                                        static_cast<int>(op.errorClass));
                           error.insert(QStringLiteral("message"), op.message);
                           errors.append(error);
                       }
                       payload.insert(QStringLiteral("errors"), errors);

                       if (!result.hmacValid) {
                           responder.write(QJsonDocument(payload),
                                           QHttpServerResponder::StatusCode::Forbidden);
                           return;
                       }
                       if (!result.batchValid) {
                           responder.write(QJsonDocument(payload),
                                           QHttpServerResponder::StatusCode::BadRequest);
                           return;
                       }
                       responder.write(QJsonDocument(payload),
                                       QHttpServerResponder::StatusCode::Ok);
                   });

    // /api/health — liveness probe used by the phone before sending batches.
    m_server.route("/api/health",
                   [this](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                       QJsonObject payload;
                       payload.insert(QStringLiteral("status"), QStringLiteral("ok"));
                       payload.insert(QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
                       responder.write(QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok);
                   });

    // /api/products — serve product catalog to Android client (read-only pull).
    m_server.route("/api/products",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       const QByteArray key = request.value("X-Mahali-Key");
                       if (key != m_hmacKey) {
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::Forbidden);
                           return;
                       }
                       data::ProductRepository repo(m_db);
                       const std::vector<core::Product> products = repo.findAll();
                       QJsonArray array;
                       for (const core::Product& product : products) {
                           QJsonObject obj;
                           obj.insert(QStringLiteral("id"), product.id);
                           obj.insert(QStringLiteral("barcode"), textOrEmpty(product.barcode));
                           obj.insert(QStringLiteral("name"), textOrEmpty(product.name));
                           obj.insert(QStringLiteral("costPriceCents"), static_cast<double>(product.costPriceCents));
                           obj.insert(QStringLiteral("salePriceCents"), static_cast<double>(product.salePriceCents));
                           obj.insert(QStringLiteral("quantity"), static_cast<double>(product.quantity));
                           obj.insert(QStringLiteral("unit"), textOrEmpty(product.unit));
                           obj.insert(QStringLiteral("packageSize"), product.packageSize);
                           obj.insert(QStringLiteral("active"), product.active);
                           obj.insert(QStringLiteral("soldByWeight"), product.soldByWeight);
                           obj.insert(QStringLiteral("packageName"), textOrEmpty(product.packageName));
                           obj.insert(QStringLiteral("piecesPerPackage"), product.piecesPerPackage);
                           obj.insert(QStringLiteral("packageBarcode"), textOrEmpty(product.packageBarcode));
                           obj.insert(QStringLiteral("packageCostCents"), static_cast<double>(product.packageCostCents));
                           obj.insert(QStringLiteral("isQuickItem"), product.isQuickItem);
                           obj.insert(QStringLiteral("restockDays"), product.restockDays);
                           obj.insert(QStringLiteral("lastRestockedAt"), textOrEmpty(product.lastRestockedAt));
                           array.append(obj);
                       }
                       responder.write(QJsonDocument(array), QHttpServerResponder::StatusCode::Ok);
                   });
}
QHttpServer& SyncServer::server()
{
    return m_server;
}

} // namespace app::network