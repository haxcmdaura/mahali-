#include "sync_server.h"

#include <QDate>
#include <QDateTime>
#include <QHttpServerRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QTime>
#include <QVariant>

#include "sync_processor.h"
#include "sync_protocol.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/product_repository.h"
#include "data/setting_repository.h"
#include "data/sale_item_repository.h"
#include "data/sale_repository.h"

namespace app::network {

namespace {

// JSON text fields must never be null: the phone's columns are NOT NULL and a
// null QString serializes as null on some Qt paths. An empty string is the
// "nothing stored" value the schema uses for every text column.
QString textOrEmpty(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

// A read of /api/sales is authenticated with HMAC-SHA256 over the effective
// day range ("from|to"). Binding the signature to the window stops a captured
// request from being replayed against a different one, and both ends can build
// the same string from the dates they act on.
QByteArray salesSignaturePayload(const QString& from, const QString& to)
{
    return (from + QLatin1Char('|') + to).toUtf8();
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

    // /api/sales — read-only invoice list for the phone. Existing endpoints are
    // untouched: this is additive. Dates are optional and default to today on
    // each side that is missing, so the phone can ask for "my shop, today" with
    // no query string at all.
    m_server.route("/api/sales",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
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

                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       const QByteArray expected =
                           SyncProtocol::hmacSha256(salesSignaturePayload(from, to), m_hmacKey);
                       if (signature != expected) {
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::Forbidden);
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
                       responder.write(QJsonDocument(payload),
                                       QHttpServerResponder::StatusCode::Ok);
                   });

    // /api/occasions — full snapshot of the PC's occasions and their offers.
    // Read-only, authenticated with the same shared key /api/products uses. The
    // phone mirrors this into its own tables so it can invent/apply offers while
    // offline without a round trip.
    m_server.route("/api/occasions",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       const QByteArray key = request.value("X-Mahali-Key");
                       if (key != m_hmacKey) {
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::Forbidden);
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
                       responder.write(QJsonDocument(payload),
                                       QHttpServerResponder::StatusCode::Ok);
                   });

    // /api/occasions/sync — the phone pushes its occasions and offers back. This
    // is an additive upsert, never a replace: a row the PC has and the phone does
    // not is left alone, so a stale phone snapshot cannot erase PC work. Rows
    // with a positive id are updated in place; rows with an id <= 0 are new and
    // get a fresh PC id, returned in the maps so the phone can adopt it. The phone
    // must use distinct negative ids for its own rows so they never collide.
    m_server.route("/api/occasions/sync",
                   [this](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                       const QByteArray body = request.body();
                       const QByteArray signature =
                           QByteArray::fromHex(request.value("X-Mahali-Signature"));
                       if (signature
                           != SyncProtocol::hmacSha256(body, m_hmacKey)) {
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::Forbidden);
                           return;
                       }

                       const QJsonDocument doc = QJsonDocument::fromJson(body);
                       if (!doc.isObject()) {
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::BadRequest);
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
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::InternalServerError);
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
                               responder.write(QJsonDocument(),
                                               QHttpServerResponder::StatusCode::BadRequest);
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
                               responder.write(QJsonDocument(),
                                               QHttpServerResponder::StatusCode::BadRequest);
                               return;
                           }
                           QSqlQuery removeOccasion(m_db.handle());
                           removeOccasion.prepare(
                               QStringLiteral("DELETE FROM occasions WHERE id = ?"));
                           removeOccasion.addBindValue(id);
                           if (!removeOccasion.exec()) {
                               m_db.rollback();
                               responder.write(QJsonDocument(),
                                               QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
                                   return;
                               }
                               occasionId = mapped->toInt();
                           }
                           const int productId = obj.value(QStringLiteral("productId")).toInt();
                           if (occasionId <= 0 || productId <= 0) {
                               m_db.rollback();
                               responder.write(QJsonDocument(),
                                               QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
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
                               responder.write(QJsonDocument(),
                                               QHttpServerResponder::StatusCode::BadRequest);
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
                                   responder.write(QJsonDocument(),
                                                   QHttpServerResponder::StatusCode::BadRequest);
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
                           responder.write(QJsonDocument(),
                                           QHttpServerResponder::StatusCode::InternalServerError);
                           return;
                       }

                       QJsonObject payload;
                       payload.insert(QStringLiteral("ok"), true);
                       payload.insert(QStringLiteral("occasionIdMap"), occasionIdMap);
                       payload.insert(QStringLiteral("offerIdMap"), offerIdMap);
                       payload.insert(QStringLiteral("occasions"), occasions.size());
                       payload.insert(QStringLiteral("offers"), offers.size());
                       responder.write(QJsonDocument(payload),
                                       QHttpServerResponder::StatusCode::Ok);
                   });
}
QHttpServer& SyncServer::server()
{
    return m_server;
}

} // namespace app::network