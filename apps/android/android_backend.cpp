#include "android_backend.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkInformation>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>
#include <map>
#include <vector>

#include "core/sale.h"
#include "core/sale_item.h"
#include "data/database.h"
#include "data/device_identity.h"
#include "data/device_ledger_service.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/product_repository.h"
#include "data/sale_item_repository.h"
#include "data/sale_repository.h"
#include "data/setting_repository.h"
#include "data/sync_outbox_repository.h"
#include "network/sync_client.h"
#include "network/sync_coordinator.h"
#include "network/sync_protocol.h"

namespace {

// How many rows refresh() will hand to QML, and why it is a number and not
// "all of them". A shop can hold a thousand products; building a ListView
// delegate for every one of them happens before the first frame is on screen,
// and on a phone that reads as a hang on cold start. 200 rows cover several
// screens of scrolling — more than a first paint ever shows — and the search
// field reaches the rest once the UI is up. Paging can replace the cap later;
// this is the shell.
constexpr int kMaxProducts = 200;

const QString kServerUrlSetting = QStringLiteral("android_server_url");
const QString kSyncKeySetting = QStringLiteral("android_sync_key");
const QString kDeviceNameSetting = QStringLiteral("android_device_name");
const QString kDefaultDeviceName = QStringLiteral("Android");

QString normalizedBase(QString base)
{
    base = base.trimmed();
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    return base;
}

QUrl syncEndpoint(const QString& base)
{
    return QUrl(normalizedBase(base) + QStringLiteral("/api/sync"));
}

// A missing or JSON-null text field must become "" rather than a null QString:
// the products columns are NOT NULL and binding a null variant is exactly what
// turns one sparse row into "insert product" for the whole pull.
QString textOrEmpty(const QJsonValue& value)
{
    const QString text = value.toString();
    return text.isNull() ? QStringLiteral("") : text;
}

// Barcodes are the one nullable text pair. The columns are UNIQUE, so "no
// barcode" has to be SQL NULL -- exactly one blank string would be allowed.
QVariant optionalText(const QJsonValue& value)
{
    const QString text = value.toString();
    return text.trimmed().isEmpty() ? QVariant{} : QVariant{text};
}

// Mirrors the server's optionalLongLong: a missing offer column stays SQL NULL
// rather than becoming a zero that would read as "free" or "0%".
QVariant optionalLongLong(const QJsonValue& value)
{
    if (value.isNull() || value.isUndefined()) {
        return QVariant();
    }
    return QVariant::fromValue(value.toVariant().toLongLong());
}

} // namespace

AndroidBackend::AndroidBackend(app::data::Database& db, QObject* parent)
    : QObject(parent)
    , m_db(db)
{
    loadStoredConnection();
    // Mint (or read back) the stable id this device syncs under. Doing it here,
    // not at first sale, means the Réglages page has something to show before
    // the first sale and the id cannot drift between launches.
    m_deviceId = app::data::DeviceIdentity::ensure(m_db);
    refreshPendingCount();
    refreshLocalSales();
    refreshOccasions();

    // A drained queue is always safe to retry: the server's applied_ops journal
    // makes the same opId idempotent. Anything that was pending when the app was
    // last closed gets another chance on this launch.
    QTimer::singleShot(0, this, [this]() { scheduleFlush(); });

    if (QNetworkInformation::loadDefaultBackend()) {
        if (QNetworkInformation* info = QNetworkInformation::instance()) {
            connect(info, &QNetworkInformation::reachabilityChanged, this,
                    [this](QNetworkInformation::Reachability reachability) {
                        if (reachability != QNetworkInformation::Reachability::Disconnected) {
                            scheduleFlush();
                        }
                    });
        }
    }
}

QVariantList AndroidBackend::products() const
{
    return m_cache;
}

QString AndroidBackend::lastError() const
{
    return m_lastError;
}

void AndroidBackend::setLastError(const QString& error)
{
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    emit lastErrorChanged();
}

void AndroidBackend::setSyncing(bool syncing)
{
    if (m_syncing == syncing) {
        return;
    }
    m_syncing = syncing;
    emit syncingChanged();
}

void AndroidBackend::refreshPendingCount()
{
    const int pending = app::data::SyncOutboxRepository(m_db).countPending();
    if (m_pendingCount == pending) {
        return;
    }
    m_pendingCount = pending;
    emit pendingCountChanged();
}

void AndroidBackend::setServerUrl(const QString& serverUrl)
{
    const QString base = normalizedBase(serverUrl);
    if (m_serverUrl == base) {
        return;
    }
    m_serverUrl = base;
    app::data::SettingRepository(m_db).set(kServerUrlSetting, m_serverUrl);
    emit connectionChanged();
}

void AndroidBackend::setSyncKey(const QString& syncKey)
{
    if (m_syncKey == syncKey) {
        return;
    }
    m_syncKey = syncKey;
    app::data::SettingRepository(m_db).set(kSyncKeySetting, m_syncKey);
    emit connectionChanged();
}

void AndroidBackend::setDeviceName(const QString& deviceName)
{
    const QString trimmed = deviceName.trimmed();
    const QString value = trimmed.isEmpty() ? kDefaultDeviceName : trimmed;
    if (m_deviceName == value) {
        return;
    }
    m_deviceName = value;
    app::data::SettingRepository(m_db).set(kDeviceNameSetting, m_deviceName);
    emit connectionChanged();
}

void AndroidBackend::loadStoredConnection()
{
    app::data::SettingRepository settings(m_db);
    m_serverUrl = normalizedBase(settings.value(kServerUrlSetting).value_or(QString()));
    m_syncKey = settings.value(kSyncKeySetting).value_or(QString());
    m_deviceName = settings.value(kDeviceNameSetting).value_or(kDefaultDeviceName);
    if (m_deviceName.trimmed().isEmpty()) {
        m_deviceName = kDefaultDeviceName;
    }
}

QString AndroidBackend::appVersion() const
{
    return QStringLiteral(MAHALI_VERSION);
}

void AndroidBackend::scheduleFlush()
{
    if (m_flushScheduled) {
        return;
    }
    m_flushScheduled = true;
    // A zero timer keeps the write path immediate while leaving the network
    // attempt out of the QML call that saved the sale.
    QTimer::singleShot(0, this, [this]() {
        m_flushScheduled = false;
        flushOutbox();
    });
}

void AndroidBackend::flushOutbox()
{
    refreshPendingCount();
    if (m_syncing || m_pendingCount == 0) {
        return;
    }
    if (m_serverUrl.isEmpty() || m_syncKey.isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Sale pending: connect to the PC to sync"));
        return;
    }

    const QUrl endpoint = syncEndpoint(m_serverUrl);
    if (!endpoint.isValid() || endpoint.scheme().isEmpty() || endpoint.host().isEmpty()) {
        setLastError(QStringLiteral("invalid server URL"));
        emit syncStatusChanged(QStringLiteral("Sale pending: invalid server URL"));
        return;
    }

    setSyncing(true);
    int permanentFailed = 0;
    QString lastRejection;

    // One batch at a time, never more than SyncClient's 50-op ceiling. A batch
    // that makes no progress stops the loop so a dead LAN does not spin here.
    app::network::SyncCoordinator coordinator(m_db, endpoint, m_syncKey.toUtf8());
    for (int round = 0; round < 20; ++round) {
        const int before = coordinator.pendingCount();
        if (before == 0) {
            break;
        }
        const app::network::SyncDrainResult result = coordinator.drainOnce();
        refreshPendingCount();
        if (!result.attempted) {
            break;
        }
        permanentFailed += result.permanentFailed;
        if (result.permanentFailed > 0 && !result.message.isEmpty()) {
            lastRejection = result.message;
        }
        if (!result.delivered
            || result.errorClass == app::network::SyncErrorClass::Network
            || result.errorClass == app::network::SyncErrorClass::Retry
            || result.keptPending > 0) {
            const QString reason = result.message.isEmpty()
                                       ? QStringLiteral("network unavailable")
                                       : result.message;
            setLastError(reason);
            emit syncStatusChanged(QStringLiteral("Sale pending: %1").arg(reason));
            break;
        }
        if (coordinator.pendingCount() >= before) {
            break;
        }
    }

    setSyncing(false);
    refreshPendingCount();
    if (permanentFailed > 0) {
        setLastError(lastRejection.isEmpty()
                         ? QStringLiteral("the server rejected a sale")
                         : lastRejection);
        emit syncStatusChanged(QStringLiteral("Sale rejected: %1").arg(m_lastError));
    } else if (m_pendingCount == 0) {
        setLastError(QString());
        emit syncStatusChanged(QStringLiteral("Sales synced."));
    }
}

void AndroidBackend::refresh()
{
    app::data::ProductRepository repo(m_db);
    const std::vector<app::core::Product> products = repo.findAll();

    QVariantList rows;
    for (const app::core::Product& product : products) {
        if (rows.size() >= kMaxProducts)
            break;

        QVariantMap row;
        row.insert(QStringLiteral("id"), product.id);
        row.insert(QStringLiteral("barcode"), product.barcode);
        row.insert(QStringLiteral("name"), product.name);
        row.insert(QStringLiteral("salePriceCents"),
                   QVariant::fromValue(static_cast<qlonglong>(product.salePriceCents)));
        row.insert(QStringLiteral("quantity"),
                   QVariant::fromValue(static_cast<qlonglong>(product.quantity)));
        row.insert(QStringLiteral("soldByWeight"), product.soldByWeight);
        rows.append(row);
    }

    m_cache = rows;
    emit productsChanged();
}

void AndroidBackend::refreshLocalSales()
{
    QVariantList rows;
    std::vector<int> saleIds;

    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral(
        "SELECT id, created_at, total_cents, receipt_number, device_id "
        "FROM sales WHERE device_id = ? ORDER BY created_at DESC LIMIT 200"));
    query.addBindValue(m_deviceId);
    if (!query.exec()) {
        setLastError(query.lastError().text());
        m_localSales = QVariantList();
        emit localSalesChanged();
        return;
    }
    while (query.next()) {
        const int id = query.value(0).toInt();
        QVariantMap row;
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("createdAt"), query.value(1).toString());
        row.insert(QStringLiteral("totalCents"),
                   QVariant::fromValue(query.value(2).toLongLong()));
        row.insert(QStringLiteral("receiptNumber"), query.value(3).toString());
        row.insert(QStringLiteral("deviceId"), query.value(4).toString());
        rows.append(row);
        saleIds.push_back(id);
    }

    // One grouped query for the "articles" count, not one per row: a busy day
    // has hundreds of sales and the list is built before it is shown.
    const std::map<int, long long> counts =
        app::data::SaleItemRepository(m_db).findLineCountsBySaleIds(saleIds);
    for (int i = 0; i < rows.size(); ++i) {
        QVariantMap row = rows.at(i).toMap();
        const auto count = counts.find(row.value(QStringLiteral("id")).toInt());
        row.insert(QStringLiteral("itemsCount"),
                   count == counts.end() ? 0 : static_cast<int>(count->second));
        rows[i] = row;
    }

    m_localSales = rows;
    emit localSalesChanged();
}

void AndroidBackend::fetchStoreSales(const QString& fromDate, const QString& toDate)
{
    setLastError(QString());
    if (m_serverUrl.isEmpty() || m_syncKey.isEmpty()) {
        setLastError(QStringLiteral("connection not configured"));
        return;
    }
    if (m_loadingStoreSales) {
        return;
    }

    QDate from = QDate::fromString(fromDate, Qt::ISODate);
    QDate to = QDate::fromString(toDate, Qt::ISODate);
    if (!from.isValid()) {
        from = QDate::currentDate();
    }
    if (!to.isValid()) {
        to = QDate::currentDate();
    }
    const QString fromStr = from.toString(Qt::ISODate);
    const QString toStr = to.toString(Qt::ISODate);

    // The PC authenticates the read with HMAC over the effective day range, so
    // a captured request cannot be replayed against a different window.
    const QByteArray signature = app::network::SyncProtocol::hmacSha256(
        (fromStr + QLatin1Char('|') + toStr).toUtf8(), m_syncKey.toUtf8());

    QUrl url(normalizedBase(m_serverUrl) + QStringLiteral("/api/sales"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("from"), fromStr);
    query.addQueryItem(QStringLiteral("to"), toStr);
    url.setQuery(query);

    m_loadingStoreSales = true;
    emit loadingStoreSalesChanged();

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setRawHeader("X-Mahali-Signature", signature.toHex());
    QNetworkReply* reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager]() {
        reply->deleteLater();
        manager->deleteLater();

        m_loadingStoreSales = false;
        emit loadingStoreSalesChanged();

        if (reply->error() != QNetworkReply::NoError) {
            setLastError(reply->errorString());
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 200) {
            setLastError(QStringLiteral("HTTP %1").arg(status));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject()) {
            setLastError(QStringLiteral("invalid response"));
            return;
        }

        const QJsonArray arr = doc.object().value(QStringLiteral("sales")).toArray();
        QVariantList rows;
        for (const QJsonValue& value : arr) {
            const QJsonObject obj = value.toObject();
            QVariantMap row;
            row.insert(QStringLiteral("id"), obj.value(QStringLiteral("id")).toInt());
            row.insert(QStringLiteral("createdAt"),
                       obj.value(QStringLiteral("createdAt")).toString());
            row.insert(QStringLiteral("totalCents"),
                       QVariant::fromValue(obj.value(QStringLiteral("totalCents"))
                                               .toVariant()
                                               .toLongLong()));
            row.insert(QStringLiteral("receiptNumber"),
                       obj.value(QStringLiteral("receiptNumber")).toString());
            row.insert(QStringLiteral("itemsCount"),
                       obj.value(QStringLiteral("itemsCount")).toInt());
            row.insert(QStringLiteral("deviceId"),
                       obj.value(QStringLiteral("deviceId")).toString());
            rows.append(row);
        }
        m_storeSales = rows;
        emit storeSalesChanged();
    });
}

QVariantList AndroidBackend::saleItems(int saleId) const
{
    QVariantList rows;
    const std::vector<app::core::SaleItem> items =
        app::data::SaleItemRepository(m_db).findBySaleId(saleId);
    app::data::ProductRepository products(m_db);
    for (const app::core::SaleItem& item : items) {
        QString name = QStringLiteral("#%1").arg(item.productId);
        if (const auto product = products.findById(item.productId)) {
            name = product->name;
        }

        long long lineTotal = 0;
        if (item.unitKind == QStringLiteral("weight")) {
            lineTotal = static_cast<long long>(
                std::floor(static_cast<double>(item.unitPriceCents) * item.quantity / 1000.0));
        } else {
            lineTotal = item.unitPriceCents * item.quantity;
        }

        QVariantMap row;
        row.insert(QStringLiteral("productId"), item.productId);
        row.insert(QStringLiteral("name"), name);
        row.insert(QStringLiteral("quantity"), QVariant::fromValue(item.quantity));
        row.insert(QStringLiteral("unitPriceCents"), QVariant::fromValue(item.unitPriceCents));
        row.insert(QStringLiteral("unitKind"), item.unitKind);
        row.insert(QStringLiteral("piecesConsumed"), QVariant::fromValue(item.piecesConsumed));
        row.insert(QStringLiteral("lineTotalCents"), QVariant::fromValue(lineTotal));
        rows.append(row);
    }
    return rows;
}

void AndroidBackend::refreshOccasions()
{
    QVariantList occasions;
    const QVector<app::core::Occasion> rows =
        app::data::OccasionRepository(m_db).findAll();
    for (const app::core::Occasion& occasion : rows) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), occasion.id);
        row.insert(QStringLiteral("name"), occasion.name);
        row.insert(QStringLiteral("startsAt"), occasion.startsAt);
        row.insert(QStringLiteral("endsAt"), occasion.endsAt);
        row.insert(QStringLiteral("icon"), occasion.icon);
        row.insert(QStringLiteral("active"), occasion.active);
        row.insert(QStringLiteral("createdAt"), occasion.createdAt);
        row.insert(QStringLiteral("themeKey"), occasion.themeKey);
        occasions.append(row);
    }

    QVariantList offers;
    app::data::ProductRepository products(m_db);
    const QVector<app::core::OccasionOffer> offerRows =
        app::data::OccasionOfferRepository(m_db).findAll();
    for (const app::core::OccasionOffer& offer : offerRows) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), offer.id);
        row.insert(QStringLiteral("occasionId"), offer.occasionId);
        row.insert(QStringLiteral("productId"), offer.productId);
        row.insert(QStringLiteral("offerPriceCents"),
                   offer.offerPriceCents.has_value()
                       ? QVariant::fromValue(*offer.offerPriceCents)
                       : QVariant());
        row.insert(QStringLiteral("discountPercent"),
                   offer.discountPercent.has_value()
                       ? QVariant::fromValue(*offer.discountPercent)
                       : QVariant());
        row.insert(QStringLiteral("bonusPieces"), QVariant::fromValue(offer.bonusPieces));
        QString name = QStringLiteral("#%1").arg(offer.productId);
        if (const auto product = products.findById(offer.productId)) {
            name = product->name;
        }
        row.insert(QStringLiteral("productName"), name);
        offers.append(row);
    }

    m_occasions = occasions;
    m_occasionOffers = offers;
    emit occasionsChanged();
}

void AndroidBackend::syncOccasions()
{
    if (m_serverUrl.isEmpty() || m_syncKey.isEmpty()) {
        return;
    }

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QUrl url(normalizedBase(m_serverUrl) + QStringLiteral("/api/occasions"));
    QNetworkRequest request(url);
    request.setRawHeader("X-Mahali-Key", m_syncKey.toUtf8());
    QNetworkReply* reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager]() {
        reply->deleteLater();
        manager->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            return;
        }
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject()) {
            return;
        }

        const QJsonArray occasions =
            doc.object().value(QStringLiteral("occasions")).toArray();
        const QJsonArray offers = doc.object().value(QStringLiteral("offers")).toArray();

        if (!m_db.beginWriteTransaction()) {
            return;
        }

        // Upsert, never replace: a phone-created occasion that the PC does not
        // know yet must not be wiped by the next catalog pull.
        QSqlQuery upsertOccasion(m_db.handle());
        upsertOccasion.prepare(
            QStringLiteral("INSERT INTO occasions "
                           "(id, name, starts_at, ends_at, icon, active, created_at, theme_key) "
                           "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                           "ON CONFLICT(id) DO UPDATE SET name = excluded.name, "
                           "starts_at = excluded.starts_at, ends_at = excluded.ends_at, "
                           "icon = excluded.icon, active = excluded.active, "
                           "created_at = excluded.created_at, theme_key = excluded.theme_key"));
        for (const QJsonValue& value : occasions) {
            const QJsonObject obj = value.toObject();
            upsertOccasion.addBindValue(obj.value(QStringLiteral("id")).toInt());
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("name"))));
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("startsAt"))));
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("endsAt"))));
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("icon"))));
            upsertOccasion.addBindValue(obj.value(QStringLiteral("active")).toBool(true) ? 1 : 0);
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("createdAt"))));
            upsertOccasion.addBindValue(textOrEmpty(obj.value(QStringLiteral("themeKey"))));
            if (!upsertOccasion.exec()) {
                m_db.rollback();
                setLastError(upsertOccasion.lastError().text());
                return;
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
        for (const QJsonValue& value : offers) {
            const QJsonObject obj = value.toObject();
            upsertOffer.addBindValue(obj.value(QStringLiteral("id")).toInt());
            upsertOffer.addBindValue(obj.value(QStringLiteral("occasionId")).toInt());
            upsertOffer.addBindValue(obj.value(QStringLiteral("productId")).toInt());
            upsertOffer.addBindValue(optionalLongLong(obj.value(QStringLiteral("offerPriceCents"))));
            upsertOffer.addBindValue(optionalLongLong(obj.value(QStringLiteral("discountPercent"))));
            upsertOffer.addBindValue(optionalLongLong(obj.value(QStringLiteral("bonusPieces"))));
            if (!upsertOffer.exec()) {
                m_db.rollback();
                setLastError(upsertOffer.lastError().text());
                return;
            }
        }

        if (!m_db.commit()) {
            setLastError(m_db.lastError());
            return;
        }
        refreshOccasions();
    });
}

void AndroidBackend::testConnection()
{
    if (m_connectionTesting) {
        return;
    }

    const QString base = normalizedBase(m_serverUrl);
    const QUrl url(base + QStringLiteral("/api/health"));

    auto finish = [this](bool ok, const QString& message) {
        m_connectionTesting = false;
        emit connectionTestingChanged();
        m_lastConnectionTest = message;
        emit lastConnectionTestChanged();
        emit connectionTested(ok, message);
    };

    if (base.isEmpty() || !url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()) {
        finish(false, QStringLiteral("عنوان الخادم غير صالح"));
        return;
    }

    m_connectionTesting = true;
    emit connectionTestingChanged();

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    QNetworkReply* reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager, finish]() {
        reply->deleteLater();
        manager->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            finish(false, reply->errorString());
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 200) {
            finish(false, QStringLiteral("HTTP %1").arg(status));
            return;
        }
        finish(true, QStringLiteral("متصل ✓"));
    });
}

void AndroidBackend::syncNow()
{
    flushOutbox();
    syncProducts();
    syncOccasions();
}

void AndroidBackend::syncProducts()
{
    setLastError(QString());
    const QString base = normalizedBase(m_serverUrl);
    if (base.isEmpty() || m_syncKey.isEmpty()) {
        setLastError(QStringLiteral("connection not configured"));
        emit syncStatusChanged(QStringLiteral("Sync failed: connection not configured"));
        return;
    }

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QUrl url(base + QStringLiteral("/api/products"));
    QNetworkRequest request(url);
    request.setRawHeader("X-Mahali-Key", m_syncKey.toUtf8());

    QNetworkReply* reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager]() {
        reply->deleteLater();
        manager->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            setLastError(reply->errorString());
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }

        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            setLastError(QStringLiteral("HTTP %1")
                             .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()));
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isArray()) {
            setLastError(QStringLiteral("invalid response"));
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }

        const QJsonArray arr = doc.array();
        if (!m_db.beginWriteTransaction()) {
            setLastError(m_db.lastError());
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }

        QSqlQuery clear(m_db.handle());
        if (!clear.exec(QStringLiteral("DELETE FROM products"))) {
            const QString detail = clear.lastError().text();
            qWarning() << "android product sync: clear products failed:" << detail;
            m_db.rollback();
            setLastError(detail);
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(detail));
            return;
        }

        QSqlQuery insert(m_db.handle());
        insert.prepare(QStringLiteral(
            "INSERT INTO products (id, barcode, name, cost_price_cents, sale_price_cents, "
            "quantity, unit, package_size, active, sold_by_weight, package_name, "
            "pieces_per_package, package_barcode, package_cost_cents, "
            "is_quick_item, restock_days, last_restocked_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
        for (const QJsonValue& v : arr) {
            const QJsonObject obj = v.toObject();
            insert.addBindValue(obj.value(QStringLiteral("id")).toInt());
            insert.addBindValue(optionalText(obj.value(QStringLiteral("barcode"))));
            insert.addBindValue(textOrEmpty(obj.value(QStringLiteral("name"))));
            insert.addBindValue(obj.value(QStringLiteral("costPriceCents")).toVariant().toLongLong());
            insert.addBindValue(obj.value(QStringLiteral("salePriceCents")).toVariant().toLongLong());
            insert.addBindValue(obj.value(QStringLiteral("quantity")).toVariant().toLongLong());
            insert.addBindValue(textOrEmpty(obj.value(QStringLiteral("unit"))));
            insert.addBindValue(obj.value(QStringLiteral("packageSize")).toInt(0));
            insert.addBindValue(obj.value(QStringLiteral("active")).toBool() ? 1 : 0);
            insert.addBindValue(obj.value(QStringLiteral("soldByWeight")).toBool() ? 1 : 0);
            insert.addBindValue(textOrEmpty(obj.value(QStringLiteral("packageName"))));
            insert.addBindValue(obj.value(QStringLiteral("piecesPerPackage")).toInt(0));
            insert.addBindValue(optionalText(obj.value(QStringLiteral("packageBarcode"))));
            insert.addBindValue(obj.value(QStringLiteral("packageCostCents")).toVariant().toLongLong());
            insert.addBindValue(obj.value(QStringLiteral("isQuickItem")).toBool() ? 1 : 0);
            insert.addBindValue(obj.value(QStringLiteral("restockDays")).toInt(0));
            insert.addBindValue(textOrEmpty(obj.value(QStringLiteral("lastRestockedAt"))));
            if (!insert.exec()) {
                const QString detail = insert.lastError().text();
                qWarning() << "android product sync: insert failed:" << detail;
                m_db.rollback();
                setLastError(detail);
                emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(detail));
                return;
            }
        }

        if (!m_db.commit()) {
            setLastError(m_db.lastError());
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }

        refresh();
        emit syncStatusChanged(QStringLiteral("Sync successful: %1 products.").arg(arr.size()));
        scheduleFlush();
    });
}

bool AndroidBackend::sendSale(const QVariantList& items, double totalAmount)
{
    setLastError(QString());
    if (items.isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Sale save failed: no items"));
        return false;
    }
    if (!std::isfinite(totalAmount)) {
        emit syncStatusChanged(QStringLiteral("Sale save failed: invalid total"));
        return false;
    }

    QVector<app::core::SaleItem> saleItems;
    saleItems.reserve(items.size());
    for (const QVariant& value : items) {
        const QVariantMap row = value.toMap();
        app::core::SaleItem item;
        item.productId = row.value(QStringLiteral("productId")).toInt();
        if (item.productId <= 0) {
            item.productId = row.value(QStringLiteral("id")).toInt();
        }
        item.quantity = row.value(QStringLiteral("quantity")).toLongLong();
        item.unitPriceCents = row.value(QStringLiteral("unitPriceCents")).toLongLong();
        item.unitKind = row.value(QStringLiteral("unitKind")).toString();
        item.piecesConsumed = row.value(QStringLiteral("piecesConsumed")).toLongLong();

        if (item.productId <= 0 || item.quantity <= 0 || item.unitPriceCents < 0) {
            emit syncStatusChanged(QStringLiteral("Sale save failed: invalid item"));
            return false;
        }
        saleItems.append(item);
    }

    // One transaction writes the sale, its lines, the stock movement, the
    // exactly-once opId and the outbox row. If this succeeds the sale is safe
    // even if the phone dies before the network is touched.
    app::data::DeviceLedgerService ledger(m_db);
    const app::data::DeviceOpResult saved =
        ledger.recordSale(saleItems, /*cashSessionId=*/0, /*adjustmentCents=*/0);
    if (!saved.ok) {
        setLastError(saved.error);
        emit syncStatusChanged(QStringLiteral("Sale save failed: %1").arg(saved.error));
        return false;
    }

    refreshPendingCount();
    // The invoices tab shows "my sales" from this list, so a sale made here
    // appears there without waiting for a network round trip.
    refreshLocalSales();
    emit syncStatusChanged(QStringLiteral("Sale saved locally (#%1)").arg(saved.entityId));
    scheduleFlush();
    return true;
}
