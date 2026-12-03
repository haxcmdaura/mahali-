#include "sync_server.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QHttpServerRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSqlError>
#include <QSqlQuery>
#include <QTime>
#include <QUuid>
#include <QVariant>

#include "sync_processor.h"
#include "sync_protocol.h"
#include "data/customer_repository.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/product_repository.h"
#include "data/setting_repository.h"
#include "data/sale_item_repository.h"
#include "data/sale_repository.h"
#include "data/supplier_invoice_repository.h"

namespace app::network {

namespace {

// JSON text fields must never be null: the phone's columns are NOT NULL and a
// null QString serializes as null on some Qt paths. An empty string is the
// "nothing stored" value the schema uses for every text column.
QString textOrEmpty(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

// Limits are checked before HMAC/JSON/DB work. A LAN peer must not be able to
// make the PC buffer an arbitrarily large body or hammer one route.
constexpr qsizetype kMaxJsonBodyBytes = 5 * 1024 * 1024;
constexpr qsizetype kMaxImageBodyBytes = 15 * 1024 * 1024;
constexpr int kMaxRequestsPerSecond = 10;

void writeSignedJson(QHttpServerResponder& responder, const QJsonDocument& document,
                     QHttpServerResponder::StatusCode status, const QByteArray& key)
{
    const QByteArray body = document.toJson(QJsonDocument::Compact);
    responder.write(body,
                    { { QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json") },
                      { QByteArray(app::network::kResponseSignatureHeader),
                        app::network::SyncProtocol::hmacSha256(body, key).toHex() } },
                    status);
}

void writeSignedError(QHttpServerResponder& responder, const QString& message,
                      QHttpServerResponder::StatusCode status, const QByteArray& key)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), false);
    payload.insert(QStringLiteral("error"), message);
    writeSignedJson(responder, QJsonDocument(payload), status, key);
}

// Every read is HMAC-authenticated over a UTC timestamp plus any endpoint
// specific context (the sales day range). Sending the timestamp in its own
// header lets the server verify the exact payload and reject stale captures.
constexpr qint64 kSignedGetMaxSkewSeconds = 300;

bool verifySignedGet(const QHttpServerRequest& request, const QByteArray& prefix,
                     const QByteArray& key)
{
    const QByteArray timestamp = request.value("X-Mahali-Timestamp");
    bool ok = false;
    const qint64 stamp = timestamp.toLongLong(&ok);
    if (!ok || timestamp.isEmpty()) {
        return false;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (stamp < now - kSignedGetMaxSkewSeconds
        || stamp > now + kSignedGetMaxSkewSeconds) {
        return false;
    }
    const QByteArray signature =
        QByteArray::fromHex(request.value("X-Mahali-Signature"));
    return SyncProtocol::constantTimeEquals(
        signature, SyncProtocol::hmacSha256(prefix + timestamp, key));
}

// A read of /api/sales binds the effective day range into the signed payload.
QByteArray salesSignaturePayload(const QString& from, const QString& to)
{
    return (from + QLatin1Char('|') + to + QLatin1Char('|')).toUtf8();
}

// An offer's optional columns travel as null when they were never set, and as a
// string number otherwise so a large cents amount never loses precision in JSON.
QVariant optionalLongLong(const QJsonValue& value)
{
    if (value.isNull() || value.isUndefined()) {
        return QVariant();
    }
    return QVariant::fromValue(value.toVariant().toLongLong());
}

core::Product productFromJson(const QJsonObject& obj)
{
    core::Product product;
    product.id = obj.value(QStringLiteral("id")).toInt();
    product.barcode = textOrEmpty(obj.value(QStringLiteral("barcode")).toString());
    product.name = textOrEmpty(obj.value(QStringLiteral("name")).toString()).trimmed();
    product.costPriceCents =
        obj.value(QStringLiteral("costPriceCents")).toVariant().toLongLong();
    product.salePriceCents =
        obj.value(QStringLiteral("salePriceCents")).toVariant().toLongLong();
    product.quantity = obj.value(QStringLiteral("quantity")).toVariant().toLongLong();
    product.unit = textOrEmpty(obj.value(QStringLiteral("unit")).toString());
    product.packageSize = obj.value(QStringLiteral("packageSize")).toInt(1);
    product.active = obj.value(QStringLiteral("active")).toBool(true);
    product.soldByWeight = obj.value(QStringLiteral("soldByWeight")).toBool(false);
    product.packageName = textOrEmpty(obj.value(QStringLiteral("packageName")).toString());
    product.piecesPerPackage =
        obj.value(QStringLiteral("piecesPerPackage"))
            .toInt(product.packageSize > 0 ? product.packageSize : 1);
    product.packageBarcode =
        textOrEmpty(obj.value(QStringLiteral("packageBarcode")).toString());
    product.packageCostCents =
        obj.value(QStringLiteral("packageCostCents")).toVariant().toLongLong();
    product.palletBarcode =
        textOrEmpty(obj.value(QStringLiteral("palletBarcode")).toString());
    product.piecesPerPallet = obj.value(QStringLiteral("piecesPerPallet")).toInt(1);
    if (product.piecesPerPallet < 1) {
        product.piecesPerPallet = 1;
    }
    product.isQuickItem = obj.value(QStringLiteral("isQuickItem")).toBool(false);
    product.restockDays = obj.value(QStringLiteral("restockDays")).toInt(1);
    product.lastRestockedAt =
        textOrEmpty(obj.value(QStringLiteral("lastRestockedAt")).toString());
    return product;
}

core::Customer customerFromJson(const QJsonObject& obj)
{
    core::Customer customer;
    customer.id = obj.value(QStringLiteral("id")).toInt();
    customer.name = textOrEmpty(obj.value(QStringLiteral("name")).toString()).trimmed();
    customer.phone = textOrEmpty(obj.value(QStringLiteral("phone")).toString()).trimmed();
    customer.openingBalanceCents =
        obj.value(QStringLiteral("openingBalanceCents")).toVariant().toLongLong();
    customer.active = obj.value(QStringLiteral("active")).toBool(true);
    return customer;
}

} // namespace

void SyncServer::setRateLimitEnabled(bool enabled)
{
    m_rateLimitEnabled = enabled;
}

bool SyncServer::allowRequest(const QHttpServerRequest& request)
{
    if (!m_rateLimitEnabled) {
        return true;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString peer = request.remoteAddress().toString();

    QMutexLocker locker(&m_rateMutex);
    // Keep the table from growing forever if a peer disappears mid-window.
    if (m_rateBuckets.size() > 256) {
        for (auto it = m_rateBuckets.begin(); it != m_rateBuckets.end();) {
            if (now - it->windowStartMs > 2000) {
                it = m_rateBuckets.erase(it);
            } else {
                ++it;
            }
        }
    }

    RateBucket& bucket = m_rateBuckets[peer];
    if (bucket.windowStartMs == 0 || now - bucket.windowStartMs >= 1000) {
        bucket.windowStartMs = now;
        bucket.count = 0;
    }
    if (bucket.count >= kMaxRequestsPerSecond) {
        return false;
    }
    ++bucket.count;
    return true;
}

bool SyncServer::acceptRequest(const QHttpServerRequest& request,
                               QHttpServerResponder& responder,
                               qsizetype maxBodyBytes)
{
    if (!allowRequest(request)) {
        writeSignedError(responder, QStringLiteral("too many requests"),
                         QHttpServerResponder::StatusCode::TooManyRequests,
                         m_hmacKey);
        return false;
    }
    if (request.body().size() > maxBodyBytes) {
        writeSignedError(responder, QStringLiteral("request body too large"),
                         QHttpServerResponder::StatusCode::PayloadTooLarge,
                         m_hmacKey);
        return false;
    }
    return true;
}

SyncServer::SyncServer(app::data::Database& db, const QByteArray& hmacKey, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_hmacKey(hmacKey)
{
    // /api/sync — receive a batch of operations, verify authenticity, apply each
    // in its own transaction, and return the per-op ACK list.
    m_server.route("/api/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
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
                           writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }
                       if (!result.batchValid) {
                           writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/health — liveness probe used by the phone before sending batches.
    m_server.route("/api/health",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       QJsonObject payload;
                       payload.insert(QStringLiteral("status"), QStringLiteral("ok"));
                       payload.insert(QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/products — serve product catalog to Android client (read-only pull).
    m_server.route("/api/products",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       if (!verifySignedGet(request, QByteArray(), m_hmacKey)) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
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
                           obj.insert(QStringLiteral("palletBarcode"), textOrEmpty(product.palletBarcode));
                           obj.insert(QStringLiteral("piecesPerPallet"), product.piecesPerPallet);
                           obj.insert(QStringLiteral("isQuickItem"), product.isQuickItem);
                           obj.insert(QStringLiteral("restockDays"), product.restockDays);
                           obj.insert(QStringLiteral("lastRestockedAt"), textOrEmpty(product.lastRestockedAt));
                           array.append(obj);
                       }
                       writeSignedJson(responder, QJsonDocument(array), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/products/sync — the phone pushes local product edits. Additive
    // upsert: negative ids are staged rows and get a fresh PC id, while a
    // positive id updates the existing row. Every field travels, and a stock
    // quantity becomes a stock movement so the PC ledger still equals the
    // shelf. GET /api/products is deliberately untouched.
    m_server.route("/api/products/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       const QByteArray body = request.body();
                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       if (!SyncProtocol::constantTimeEquals(
                               signature, SyncProtocol::hmacSha256(body, m_hmacKey))) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QJsonDocument doc = QJsonDocument::fromJson(body);
                       QJsonArray products;
                       if (doc.isArray()) {
                           products = doc.array();
                       } else if (doc.isObject()
                                  && doc.object().value(QStringLiteral("products")).isArray()) {
                           products = doc.object().value(QStringLiteral("products")).toArray();
                       } else {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }

                       if (!m_db.beginWriteTransaction()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       data::ProductRepository repo(m_db);
                       QJsonObject productIdMap;

                       const auto fail = [&](const QString& error) {
                           m_db.rollback();
                           QJsonObject payload;
                           payload.insert(QStringLiteral("ok"), false);
                           payload.insert(QStringLiteral("error"), error);
                           writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                       };

                       for (const QJsonValue& value : products) {
                           if (!value.isObject()) {
                               fail(QStringLiteral("product entry is not an object"));
                               return;
                           }
                           core::Product product = productFromJson(value.toObject());
                           if (product.name.isEmpty()) {
                               fail(QStringLiteral("product name is required"));
                               return;
                           }

                           const int oldId = product.id;
                           std::optional<core::Product> target;
                           if (oldId > 0) {
                               target = repo.findById(oldId);
                           }
                           // A retry of a staged product can arrive after the
                           // first response was lost. A barcode is a natural
                           // key for that case; without one the negative-id
                           // strategy is the same as occasions (at-least-once).
                           if (!target.has_value() && !product.barcode.trimmed().isEmpty()) {
                               target = repo.findByBarcode(product.barcode);
                           }

                           if (!target.has_value()) {
                               core::Product inserted = product;
                               inserted.id = 0;
                               const int newId = repo.save(inserted);
                               if (newId <= 0) {
                                   fail(m_db.lastError());
                                   return;
                               }
                               if (product.quantity != 0) {
                                   repo.adjustStock(newId, product.quantity,
                                                    QStringLiteral("phone product sync"));
                                   if (!m_db.lastError().isEmpty()) {
                                       fail(m_db.lastError());
                                       return;
                                   }
                               }
                               productIdMap.insert(QString::number(oldId), newId);
                               continue;
                           }

                           const int targetId = target->id;
                           core::Product updated = product;
                           updated.id = targetId;
                           // update() deliberately does not touch the quantity
                           // column. The phone's cached absolute quantity is
                           // stale whenever the PC (or another phone) sold in
                           // the meantime, so writing it -- or a delta computed
                           // from it -- would overwrite real sales. Phone sales
                           // already arrive as sale operations with their own
                           // stock movements; a metadata-only edit must leave
                           // the PC ledger alone.
                           if (!repo.update(updated)) {
                               fail(m_db.lastError());
                               return;
                           }
                           if (oldId != targetId) {
                               productIdMap.insert(QString::number(oldId), targetId);
                           }
                       }

                       if (!m_db.commit()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), true);
                       payload.insert(QStringLiteral("productIdMap"), productIdMap);
                       payload.insert(QStringLiteral("products"), products.size());
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/sales — read-only invoice list for the phone. Existing endpoints are
    // untouched: this is additive. Dates are optional and default to today on
    // each side that is missing, so the phone can ask for "my shop, today" with
    // no query string at all.
    m_server.route("/api/sales",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       const QDate today = QDate::currentDate();
                       const QString fromParam = request.query().queryItemValue("from");
                       const QString toParam = request.query().queryItemValue("to");

                       QDate fromDate = QDate::fromString(fromParam, Qt::ISODate);
                       QDate toDate = QDate::fromString(toParam, Qt::ISODate);
                       if (!fromDate.isValid()) {
                           fromDate = today;
                       }
                       if (!toDate.isValid()) {
                           toDate = today;
                       }
                       const QString from = fromDate.toString(Qt::ISODate);
                       const QString to = toDate.toString(Qt::ISODate);

                       if (!verifySignedGet(request, salesSignaturePayload(from, to),
                                            m_hmacKey)) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QDateTime fromDt(fromDate, QTime(0, 0, 0));
                       const QDateTime toDt(toDate, QTime(23, 59, 59, 999));
                       const std::vector<core::Sale> sales =
                           data::SaleRepository(m_db).findBetween(fromDt, toDt);

                       std::vector<int> saleIds;
                       saleIds.reserve(sales.size());
                       for (const core::Sale& sale : sales) {
                           saleIds.push_back(sale.id);
                       }
                       const std::map<int, long long> lineCounts =
                           data::SaleItemRepository(m_db).findLineCountsBySaleIds(saleIds);

                       QJsonArray array;
                       // Newest first: the invoice page opens on the most recent
                       // sale, not the first one of the day.
                       for (auto it = sales.rbegin(); it != sales.rend(); ++it) {
                           const core::Sale& sale = *it;
                           QJsonObject obj;
                           obj.insert(QStringLiteral("id"), sale.id);
                           obj.insert(QStringLiteral("createdAt"),
                                      sale.createdAt.toString(Qt::ISODateWithMs));
                           obj.insert(QStringLiteral("totalCents"),
                                      QString::number(sale.totalCents));
                           obj.insert(QStringLiteral("receiptNumber"),
                                      textOrEmpty(sale.receiptNumber));
                           const auto count = lineCounts.find(sale.id);
                           obj.insert(QStringLiteral("itemsCount"),
                                      count == lineCounts.end() ? 0
                                                                : static_cast<int>(count->second));
                           obj.insert(QStringLiteral("deviceId"), textOrEmpty(sale.deviceId));
                           array.append(obj);
                       }

                       QJsonObject payload;
                       payload.insert(QStringLiteral("sales"), array);
                       payload.insert(QStringLiteral("total"), array.size());
                       payload.insert(QStringLiteral("from"), from);
                       payload.insert(QStringLiteral("to"), to);
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/customers — active customers for the phone. Authenticated with HMAC
    // over an empty body; this endpoint never carries the key in a plain header.
    m_server.route("/api/customers",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       if (!verifySignedGet(request, QByteArray(), m_hmacKey)) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       data::CustomerRepository repo(m_db);
                       QJsonArray array;
                       for (const core::Customer& customer : repo.listActive()) {
                           QJsonObject obj;
                           obj.insert(QStringLiteral("id"), customer.id);
                           obj.insert(QStringLiteral("name"), textOrEmpty(customer.name));
                           obj.insert(QStringLiteral("phone"), textOrEmpty(customer.phone));
                           obj.insert(QStringLiteral("openingBalanceCents"),
                                      static_cast<double>(customer.openingBalanceCents));
                           obj.insert(QStringLiteral("balanceCents"),
                                      static_cast<double>(
                                          repo.balanceCentsFor(customer.id).value_or(0)));
                           obj.insert(QStringLiteral("active"), customer.active);
                           array.append(obj);
                       }
                       writeSignedJson(responder, QJsonDocument(array), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/customers/sync — additive upsert of phone-created customers. Like
    // products and occasions: a negative id is a staged row and gets a PC id, a
    // positive id updates the existing row, and a phone number keys a retry so
    // an at-least-once delivery does not create two customers.
    m_server.route("/api/customers/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       const QByteArray body = request.body();
                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       if (!SyncProtocol::constantTimeEquals(
                               signature, SyncProtocol::hmacSha256(body, m_hmacKey))) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QJsonDocument doc = QJsonDocument::fromJson(body);
                       QJsonArray customers;
                       if (doc.isArray()) {
                           customers = doc.array();
                       } else if (doc.isObject()
                                  && doc.object().value(QStringLiteral("customers")).isArray()) {
                           customers = doc.object().value(QStringLiteral("customers")).toArray();
                       } else {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }

                       if (!m_db.beginWriteTransaction()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       data::CustomerRepository repo(m_db);
                       QJsonObject customerIdMap;

                       const auto fail = [&](const QString& error) {
                           m_db.rollback();
                           QJsonObject payload;
                           payload.insert(QStringLiteral("ok"), false);
                           payload.insert(QStringLiteral("error"), error);
                           writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                       };

                       for (const QJsonValue& value : customers) {
                           if (!value.isObject()) {
                               fail(QStringLiteral("customer entry is not an object"));
                               return;
                           }
                           core::Customer customer = customerFromJson(value.toObject());
                           if (customer.name.isEmpty()) {
                               fail(QStringLiteral("customer name is required"));
                               return;
                           }

                           const int oldId = customer.id;
                           std::optional<core::Customer> target;
                           if (oldId > 0) {
                               target = repo.findById(oldId);
                           }
                           if (!target.has_value() && !customer.phone.isEmpty()) {
                               target = repo.findByPhone(customer.phone);
                           }

                           int newId = 0;
                           if (target.has_value()) {
                               core::Customer updated = *target;
                               updated.name = customer.name;
                               updated.phone = customer.phone;
                               updated.openingBalanceCents = customer.openingBalanceCents;
                               updated.active = customer.active;
                               if (repo.save(updated) == 0) {
                                   fail(m_db.lastError());
                                   return;
                               }
                               newId = updated.id;
                           } else {
                               core::Customer inserted = customer;
                               inserted.id = 0;
                               newId = repo.save(inserted);
                               if (newId <= 0) {
                                   fail(m_db.lastError());
                                   return;
                               }
                           }

                           if (oldId != newId) {
                               customerIdMap.insert(QString::number(oldId), newId);
                           }
                       }

                       if (!m_db.commit()) {
                           fail(m_db.lastError());
                           return;
                       }

                       if (!customers.isEmpty()) {
                           emit syncApplied();
                       }
                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), true);
                       payload.insert(QStringLiteral("customerIdMap"), customerIdMap);
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/occasions — full snapshot of the PC's occasions and their offers.
    // Read-only, authenticated with the same shared key /api/products uses. The
    // phone mirrors this into its own tables so it can invent/apply offers while
    // offline without a round trip.
    m_server.route("/api/occasions",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       if (!verifySignedGet(request, QByteArray(), m_hmacKey)) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QVector<core::Occasion> occasions =
                           data::OccasionRepository(m_db).findAll();
                       QJsonArray occasionArray;
                       for (const core::Occasion& occasion : occasions) {
                           QJsonObject obj;
                           obj.insert(QStringLiteral("id"), occasion.id);
                           obj.insert(QStringLiteral("name"), textOrEmpty(occasion.name));
                           obj.insert(QStringLiteral("startsAt"), textOrEmpty(occasion.startsAt));
                           obj.insert(QStringLiteral("endsAt"), textOrEmpty(occasion.endsAt));
                           obj.insert(QStringLiteral("icon"), textOrEmpty(occasion.icon));
                           obj.insert(QStringLiteral("active"), occasion.active);
                           obj.insert(QStringLiteral("createdAt"), textOrEmpty(occasion.createdAt));
                           obj.insert(QStringLiteral("themeKey"), textOrEmpty(occasion.themeKey));
                           occasionArray.append(obj);
                       }

                       const QVector<core::OccasionOffer> offers =
                           data::OccasionOfferRepository(m_db).findAll();
                       QJsonArray offerArray;
                       for (const core::OccasionOffer& offer : offers) {
                           QJsonObject obj;
                           obj.insert(QStringLiteral("id"), offer.id);
                           obj.insert(QStringLiteral("occasionId"), offer.occasionId);
                           obj.insert(QStringLiteral("productId"), offer.productId);
                           obj.insert(QStringLiteral("offerPriceCents"),
                                      offer.offerPriceCents.has_value()
                                          ? QJsonValue(QString::number(*offer.offerPriceCents))
                                          : QJsonValue(QJsonValue::Null));
                           obj.insert(QStringLiteral("discountPercent"),
                                      offer.discountPercent.has_value()
                                          ? QJsonValue(QString::number(*offer.discountPercent))
                                          : QJsonValue(QJsonValue::Null));
                           obj.insert(QStringLiteral("bonusPieces"),
                                      QJsonValue(QString::number(offer.bonusPieces)));
                           offerArray.append(obj);
                       }

                       // The mode and the forced occasion are part of the same
                       // snapshot: without them a phone in auto mode would run
                       // its own calendar while the PC ran a manual one.
                       const data::SettingRepository settings(m_db);
                       QString mode = settings.value(QStringLiteral("occasion_mode"))
                                          .value_or(QStringLiteral("auto"));
                       if (mode != QStringLiteral("manual") && mode != QStringLiteral("disabled")) {
                           mode = QStringLiteral("auto");
                       }
                       const int activeOccasionId =
                           settings.value(QStringLiteral("active_occasion_id"))
                               .value_or(QStringLiteral("0"))
                               .toInt();

                       QJsonObject payload;
                       payload.insert(QStringLiteral("occasions"), occasionArray);
                       payload.insert(QStringLiteral("offers"), offerArray);
                       payload.insert(QStringLiteral("mode"), mode);
                       payload.insert(QStringLiteral("activeOccasionId"), activeOccasionId);
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/occasions/sync — the phone pushes its occasions and offers back. This
    // is an additive upsert, never a replace: a row the PC has and the phone does
    // not is left alone, so a stale phone snapshot cannot erase PC work. Rows
    // with a positive id are updated in place; rows with an id <= 0 are new and
    // get a fresh PC id, returned in the maps so the phone can adopt it. The phone
    // must use distinct negative ids for its own rows so they never collide.
    m_server.route("/api/occasions/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                           return;
                       }
                       const QByteArray body = request.body();
                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       if (!SyncProtocol::constantTimeEquals(
                               signature, SyncProtocol::hmacSha256(body, m_hmacKey))) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QJsonDocument doc = QJsonDocument::fromJson(body);
                       if (!doc.isObject()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }
                       const QJsonObject root = doc.object();
                       const QJsonArray occasions = root.value(QStringLiteral("occasions")).toArray();
                       const QJsonArray offers = root.value(QStringLiteral("offers")).toArray();
                       const QJsonArray deletedOccasions =
                           root.value(QStringLiteral("deletedOccasionIds")).toArray();
                       const QJsonArray deletedOffers =
                           root.value(QStringLiteral("deletedOfferIds")).toArray();

                       if (!m_db.beginWriteTransaction()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       data::SettingRepository settings(m_db);

                       // Deletions first, so a push that both deletes and re-adds
                       // the same row lands on the re-added state. Only positive
                       // ids are meaningful here: a negative id is a phone-local
                       // row the PC never stored.
                       for (const QJsonValue& value : deletedOffers) {
                           const int id = value.toInt();
                           if (id <= 0) {
                               continue;
                           }
                           QSqlQuery removeOffer(m_db.handle());
                           removeOffer.prepare(
                               QStringLiteral("DELETE FROM occasion_offers WHERE id = ?"));
                           removeOffer.addBindValue(id);
                           if (!removeOffer.exec()) {
                               m_db.rollback();
                               writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                               return;
                           }
                       }
                       for (const QJsonValue& value : deletedOccasions) {
                           const int id = value.toInt();
                           if (id <= 0) {
                               continue;
                           }
                           QSqlQuery removeOffers(m_db.handle());
                           removeOffers.prepare(
                               QStringLiteral("DELETE FROM occasion_offers WHERE occasion_id = ?"));
                           removeOffers.addBindValue(id);
                           if (!removeOffers.exec()) {
                               m_db.rollback();
                               writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                               return;
                           }
                           QSqlQuery removeOccasion(m_db.handle());
                           removeOccasion.prepare(
                               QStringLiteral("DELETE FROM occasions WHERE id = ?"));
                           removeOccasion.addBindValue(id);
                           if (!removeOccasion.exec()) {
                               m_db.rollback();
                               writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                               return;
                           }
                           if (settings.value(QStringLiteral("active_occasion_id"))
                                   .value_or(QString())
                                   == QString::number(id)) {
                               settings.remove(QStringLiteral("active_occasion_id"));
                           }
                       }

                       QJsonObject occasionIdMap;
                       QJsonObject offerIdMap;

                       QSqlQuery upsertOccasion(m_db.handle());
                       upsertOccasion.prepare(
                           QStringLiteral("INSERT INTO occasions "
                                          "(id, name, starts_at, ends_at, icon, active, created_at, theme_key) "
                                          "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                                          "ON CONFLICT(id) DO UPDATE SET name = excluded.name, "
                                          "starts_at = excluded.starts_at, ends_at = excluded.ends_at, "
                                          "icon = excluded.icon, active = excluded.active, "
                                          "created_at = excluded.created_at, theme_key = excluded.theme_key"));
                       QSqlQuery insertOccasion(m_db.handle());
                       insertOccasion.prepare(
                           QStringLiteral("INSERT INTO occasions "
                                          "(name, starts_at, ends_at, icon, active, created_at, theme_key) "
                                          "VALUES (?, ?, ?, ?, ?, ?, ?)"));

                       for (const QJsonValue& value : occasions) {
                           const QJsonObject obj = value.toObject();
                           const int oldId = obj.value(QStringLiteral("id")).toInt();
                           const QString name = textOrEmpty(obj.value(QStringLiteral("name")).toString());
                           const QString startsAt =
                               textOrEmpty(obj.value(QStringLiteral("startsAt")).toString());
                           const QString endsAt =
                               textOrEmpty(obj.value(QStringLiteral("endsAt")).toString());
                           const QString icon = textOrEmpty(obj.value(QStringLiteral("icon")).toString());
                           const bool active = obj.value(QStringLiteral("active")).toBool(true);
                           const QString createdAt =
                               textOrEmpty(obj.value(QStringLiteral("createdAt")).toString());
                           const QString themeKey =
                               textOrEmpty(obj.value(QStringLiteral("themeKey")).toString());

                           if (oldId > 0) {
                               upsertOccasion.addBindValue(oldId);
                               upsertOccasion.addBindValue(name);
                               upsertOccasion.addBindValue(startsAt);
                               upsertOccasion.addBindValue(endsAt);
                               upsertOccasion.addBindValue(icon);
                               upsertOccasion.addBindValue(active ? 1 : 0);
                               upsertOccasion.addBindValue(createdAt);
                               upsertOccasion.addBindValue(themeKey);
                               if (!upsertOccasion.exec()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                           } else {
                               insertOccasion.addBindValue(name);
                               insertOccasion.addBindValue(startsAt);
                               insertOccasion.addBindValue(endsAt);
                               insertOccasion.addBindValue(icon);
                               insertOccasion.addBindValue(active ? 1 : 0);
                               insertOccasion.addBindValue(createdAt);
                               insertOccasion.addBindValue(themeKey);
                               if (!insertOccasion.exec()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                               const int newId = insertOccasion.lastInsertId().toInt();
                               if (oldId != 0) {
                                   occasionIdMap.insert(QString::number(oldId), newId);
                               }
                           }
                       }

                       QSqlQuery upsertOffer(m_db.handle());
                       upsertOffer.prepare(
                           QStringLiteral("INSERT INTO occasion_offers "
                                          "(id, occasion_id, product_id, offer_price_cents, "
                                          "discount_percent, bonus_pieces) "
                                          "VALUES (?, ?, ?, ?, ?, ?) "
                                          "ON CONFLICT(id) DO UPDATE SET occasion_id = excluded.occasion_id, "
                                          "product_id = excluded.product_id, "
                                          "offer_price_cents = excluded.offer_price_cents, "
                                          "discount_percent = excluded.discount_percent, "
                                          "bonus_pieces = excluded.bonus_pieces"));
                       QSqlQuery insertOffer(m_db.handle());
                       insertOffer.prepare(
                           QStringLiteral("INSERT INTO occasion_offers "
                                          "(occasion_id, product_id, offer_price_cents, "
                                          "discount_percent, bonus_pieces) "
                                          "VALUES (?, ?, ?, ?, ?)"));

                       for (const QJsonValue& value : offers) {
                           const QJsonObject obj = value.toObject();
                           const int oldId = obj.value(QStringLiteral("id")).toInt();
                           int occasionId = obj.value(QStringLiteral("occasionId"))
                                                .toVariant()
                                                .toInt();
                           if (occasionId <= 0) {
                               const auto mapped = occasionIdMap.constFind(QString::number(occasionId));
                               if (mapped == occasionIdMap.constEnd()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                               occasionId = mapped->toInt();
                           }
                           const int productId = obj.value(QStringLiteral("productId")).toInt();
                           if (occasionId <= 0 || productId <= 0) {
                               m_db.rollback();
                               writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                               return;
                           }
                           const QVariant offerPrice =
                               optionalLongLong(obj.value(QStringLiteral("offerPriceCents")));
                           const QVariant discount =
                               optionalLongLong(obj.value(QStringLiteral("discountPercent")));
                           const QVariant bonus =
                               optionalLongLong(obj.value(QStringLiteral("bonusPieces")));

                           if (oldId > 0) {
                               upsertOffer.addBindValue(oldId);
                               upsertOffer.addBindValue(occasionId);
                               upsertOffer.addBindValue(productId);
                               upsertOffer.addBindValue(offerPrice);
                               upsertOffer.addBindValue(discount);
                               upsertOffer.addBindValue(bonus);
                               if (!upsertOffer.exec()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                           } else {
                               insertOffer.addBindValue(occasionId);
                               insertOffer.addBindValue(productId);
                               insertOffer.addBindValue(offerPrice);
                               insertOffer.addBindValue(discount);
                               insertOffer.addBindValue(bonus);
                               if (!insertOffer.exec()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                               if (oldId != 0) {
                                   offerIdMap.insert(QString::number(oldId),
                                                     insertOffer.lastInsertId().toInt());
                               }
                           }
                       }

                       // Mode and forced occasion travel with the snapshot so the
                       // two nodes run the same calendar after a push.
                       if (root.contains(QStringLiteral("mode"))) {
                           const QString mode = root.value(QStringLiteral("mode")).toString();
                           if (mode != QStringLiteral("auto")
                               && mode != QStringLiteral("manual")
                               && mode != QStringLiteral("disabled")) {
                               m_db.rollback();
                               writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                               return;
                           }
                           settings.set(QStringLiteral("occasion_mode"), mode);
                       }
                       if (root.contains(QStringLiteral("activeOccasionId"))) {
                           int activeId = root.value(QStringLiteral("activeOccasionId"))
                                              .toVariant()
                                              .toInt();
                           if (activeId < 0) {
                               const auto mapped =
                                   occasionIdMap.constFind(QString::number(activeId));
                               if (mapped == occasionIdMap.constEnd()) {
                                   m_db.rollback();
                                   writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                                   return;
                               }
                               activeId = mapped->toInt();
                           }
                           if (activeId > 0) {
                               settings.set(QStringLiteral("active_occasion_id"),
                                            QString::number(activeId));
                           } else {
                               settings.remove(QStringLiteral("active_occasion_id"));
                           }
                       }

                       if (!m_db.commit()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), true);
                       payload.insert(QStringLiteral("occasionIdMap"), occasionIdMap);
                       payload.insert(QStringLiteral("offerIdMap"), offerIdMap);
                       payload.insert(QStringLiteral("occasions"), occasions.size());
                       payload.insert(QStringLiteral("offers"), offers.size());
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // /api/supplier_invoices — one compressed phone photo per request. The HMAC
    // is over the exact JSON body, like /api/sync. A received image is staging
    // data only: it is written under the PC's app-data folder and inserted with
    // status pending_review. No purchase row is created here (that waits for
    // the operator, and for OCR in a later phase).
    m_server.route("/api/supplier_invoices",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       if (!acceptRequest(request, responder, kMaxImageBodyBytes)) {
                           return;
                       }
                       const QByteArray body = request.body();
                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       if (!SyncProtocol::constantTimeEquals(
                               signature, SyncProtocol::hmacSha256(body, m_hmacKey))) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::Forbidden, m_hmacKey);
                           return;
                       }

                       const QJsonDocument doc = QJsonDocument::fromJson(body);
                       if (!doc.isObject()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }
                       const QJsonObject root = doc.object();
                       const QString rawUuid =
                           textOrEmpty(root.value(QStringLiteral("uuid")).toString()).trimmed();
                       const QString imageBase64 =
                           root.value(QStringLiteral("imageBase64")).toString();
                       const QString createdAt = textOrEmpty(
                           root.value(QStringLiteral("createdAt")).toString());

                       // The uuid becomes a file name, so it must be a real
                       // UUID and not a path fragment supplied by the client.
                       const QUuid parsedUuid = QUuid::fromString(rawUuid);
                       if (parsedUuid.isNull() || imageBase64.isEmpty()) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }
                       const QString uuid = parsedUuid.toString(QUuid::WithoutBraces);

                       data::SupplierInvoiceRepository invoices(m_db);
                       const auto existing = invoices.findByUuid(uuid);
                       if (existing.has_value()) {
                           // Idempotent redelivery: report the row already on
                           // disk instead of writing a second image or row.
                           QJsonObject payload;
                           payload.insert(QStringLiteral("ok"), true);
                           payload.insert(QStringLiteral("alreadyApplied"), true);
                           payload.insert(QStringLiteral("id"), existing->id);
                           payload.insert(QStringLiteral("uuid"), existing->uuid);
                           payload.insert(QStringLiteral("status"), existing->status);
                           writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                           return;
                       }

                       const auto decoded = QByteArray::fromBase64Encoding(
                           imageBase64.toLatin1(),
                           QByteArray::Base64Encoding
                               | QByteArray::AbortOnBase64DecodingErrors);
                       const QByteArray image = decoded.decoded;
                       if (!decoded || image.size() < 2
                           || static_cast<quint8>(image.at(0)) != 0xff
                           || static_cast<quint8>(image.at(1)) != 0xd8) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::BadRequest, m_hmacKey);
                           return;
                       }

                       const QString directory =
                           data::SupplierInvoiceRepository::pcImageDirectory();
                       if (!QDir().mkpath(directory)) {
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }
                       const QString relativePath = QStringLiteral("pc_supplier_invoices/%1.jpg")
                                                        .arg(uuid);
                       const QString absolutePath =
                           QDir(directory).filePath(uuid + QStringLiteral(".jpg"));

                       QFile imageFile(absolutePath);
                       if (!imageFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
                           || imageFile.write(image) != image.size()) {
                           imageFile.close();
                           QFile::remove(absolutePath);
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }
                       imageFile.close();

                       data::SupplierInvoice invoice;
                       invoice.uuid = uuid;
                       invoice.localPath = relativePath;
                       invoice.status = QStringLiteral("pending_review");
                       invoice.createdAt =
                           createdAt.isEmpty()
                               ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
                               : createdAt;
                       const int id = invoices.insert(invoice);
                       if (id <= 0) {
                           // A concurrent delivery of the same uuid can win the
                           // UNIQUE constraint between the check above and this
                           // insert. That row (and its file) is the real result.
                           const auto raced = invoices.findByUuid(uuid);
                           if (raced.has_value()) {
                               QJsonObject payload;
                               payload.insert(QStringLiteral("ok"), true);
                               payload.insert(QStringLiteral("alreadyApplied"), true);
                               payload.insert(QStringLiteral("id"), raced->id);
                               payload.insert(QStringLiteral("uuid"), raced->uuid);
                               payload.insert(QStringLiteral("status"), raced->status);
                               writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                               return;
                           }
                           QFile::remove(absolutePath);
                           writeSignedJson(responder, QJsonDocument(), QHttpServerResponder::StatusCode::InternalServerError, m_hmacKey);
                           return;
                       }

                       emit syncApplied();

                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), true);
                       payload.insert(QStringLiteral("alreadyApplied"), false);
                       payload.insert(QStringLiteral("id"), id);
                       payload.insert(QStringLiteral("uuid"), uuid);
                       payload.insert(QStringLiteral("status"), QStringLiteral("pending_review"));
                       writeSignedJson(responder, QJsonDocument(payload), QHttpServerResponder::StatusCode::Ok, m_hmacKey);
                   });

    // Even an unknown route gets a signed JSON body: the phone can distinguish
    // "the PC answered but the path is wrong" from an unsigned LAN injection.
    m_server.setMissingHandler(
        [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
            if (!acceptRequest(request, responder, kMaxJsonBodyBytes)) {
                return;
            }
            writeSignedError(responder, QStringLiteral("not found"),
                             QHttpServerResponder::StatusCode::NotFound, m_hmacKey);
        });
}
QHttpServer& SyncServer::server()
{
    return m_server;
}

} // namespace app::network