#include "android_backend.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>

#include <cmath>

#include "core/sync_operation.h"
#include "data/database.h"
#include "data/device_identity.h"
#include "data/product_repository.h"
#include "data/sync_sequence_repository.h"
#include "network/sync_client.h"

namespace {

// How many rows refresh() will hand to QML, and why it is a number and not
// "all of them". A shop can hold a thousand products; building a ListView
// delegate for every one of them happens before the first frame is on screen,
// and on a phone that reads as a hang on cold start. 200 rows cover several
// screens of scrolling — more than a first paint ever shows — and the search
// field reaches the rest once the UI is up. Paging can replace the cap later;
// this is the shell.
constexpr int kMaxProducts = 200;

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

} // namespace

AndroidBackend::AndroidBackend(app::data::Database& db, QObject* parent)
    : QObject(parent)
    , m_db(db)
{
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

void AndroidBackend::syncProducts(const QString& serverUrl, const QString& key)
{
    setLastError(QString());
    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QUrl url(serverUrl + QStringLiteral("/api/products"));
    QNetworkRequest request(url);
    request.setRawHeader("X-Mahali-Key", key.toUtf8());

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
    });
}

bool AndroidBackend::sendSale(const QVariantList& items, double totalAmount,
                              const QString& serverUrl, const QString& syncKey)
{
    setLastError(QString());
    if (items.isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Sale sync failed: no items"));
        return false;
    }
    if (!std::isfinite(totalAmount)) {
        emit syncStatusChanged(QStringLiteral("Sale sync failed: invalid total"));
        return false;
    }

    const QString deviceId = app::data::DeviceIdentity::ensure(m_db);
    if (deviceId.isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Sale sync failed: no device identity"));
        return false;
    }

    app::core::SyncOperation op;
    op.type = app::core::SyncOpType::Sale;
    // The server recomputes a sale total from its own product data; this field
    // only has to be present on the wire. Convert the QML double once, here.
    op.amountCents = qRound64(totalAmount * 100.0);
    op.occurredAt = QDateTime::currentDateTime();
    op.deviceId = deviceId;
    op.note = QStringLiteral("android");

    for (const QVariant& value : items) {
        const QVariantMap row = value.toMap();
        app::core::SyncItem item;
        item.productId = row.value(QStringLiteral("productId")).toInt();
        if (item.productId <= 0) {
            item.productId = row.value(QStringLiteral("id")).toInt();
        }
        item.quantity = row.value(QStringLiteral("quantity")).toLongLong();
        item.unitPriceCents = row.value(QStringLiteral("unitPriceCents")).toLongLong();
        item.unitKind = row.value(QStringLiteral("unitKind")).toString();
        item.piecesConsumed = row.value(QStringLiteral("piecesConsumed")).toLongLong();

        if (item.productId <= 0 || item.quantity <= 0 || item.unitPriceCents < 0) {
            emit syncStatusChanged(QStringLiteral("Sale sync failed: invalid item"));
            return false;
        }
        op.items.append(item);
    }

    // The outbox mints opIds inside a transaction; this direct sender keeps the
    // same durable sequence so an opId can never be reused.
    if (!m_db.beginWriteTransaction()) {
        emit syncStatusChanged(QStringLiteral("Sale sync failed: could not start transaction"));
        return false;
    }
    app::data::SyncSequenceRepository sequence(m_db);
    op.opId = sequence.nextOpId();
    if (op.opId <= 0 || !m_db.commit()) {
        m_db.rollback();
        emit syncStatusChanged(QStringLiteral("Sale sync failed: could not allocate operation id"));
        return false;
    }

    QString base = serverUrl.trimmed();
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    const QUrl endpoint(base + QStringLiteral("/api/sync"));
    if (!endpoint.isValid() || endpoint.scheme().isEmpty() || endpoint.host().isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Sale sync failed: invalid server URL"));
        return false;
    }

    const app::network::SyncSendResult result =
        app::network::SyncClient::sendBatch(endpoint, syncKey.toUtf8(), { op });

    bool acknowledged = false;
    for (const app::network::SyncAck& ack : result.acks) {
        if (ack.ok) {
            acknowledged = true;
            break;
        }
    }

    const bool ok = result.delivered
                    && result.errorClass == app::network::SyncErrorClass::None
                    && acknowledged;
    if (!ok) {
        // The server can accept the HTTP request and still refuse the sale in
        // its JSON body. Surface that operation-level reason, not the status.
        QString reason;
        for (const app::network::SyncAck& ack : result.acks) {
            if (!ack.ok && !ack.message.isEmpty()) {
                reason = ack.message;
                break;
            }
        }
        if (reason.isEmpty()) {
            reason = result.message;
        }
        if (reason.isEmpty()) {
            reason = QStringLiteral("no acknowledgement");
        }
        setLastError(reason);
        emit syncStatusChanged(QStringLiteral("Sale sync failed: %1").arg(reason));
        return false;
    }

    emit syncStatusChanged(QStringLiteral("Sale sent."));
    return true;
}
