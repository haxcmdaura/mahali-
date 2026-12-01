#include "android_backend.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkInformation>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

#include <cmath>
#include <map>
#include <vector>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QPermissions>
#endif

#if defined(Q_OS_ANDROID)
#include <QVideoFrame>
#include <QVideoSink>
#endif

#include "core/sale.h"
#include "core/sale_item.h"
#include "data/database.h"
#include "data/device_identity.h"
#include "data/device_ledger_service.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/occasion_service.h"
#include "data/product_repository.h"
#include "data/sale_item_repository.h"
#include "data/sale_repository.h"
#include "data/setting_repository.h"
#include "data/supplier_invoice_repository.h"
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
const QString kOccasionModeSetting = QStringLiteral("occasion_mode");
const QString kActiveOccasionSetting = QStringLiteral("active_occasion_id");
const QString kOccasionOverrideSetting = QStringLiteral("android_occasion_mode_override");
const QString kDeletedOccasionsSetting = QStringLiteral("android_deleted_occasions");
const QString kDeletedOffersSetting = QStringLiteral("android_deleted_offers");

QString normalizedOccasionMode(QString mode)
{
    mode = mode.trimmed().toLower();
    if (mode == QStringLiteral("manual") || mode == QStringLiteral("disabled")) {
        return mode;
    }
    return QStringLiteral("auto");
}

// Deletion ids are kept as a small CSV setting so a delete made offline still
// reaches the PC after a restart; the push clears the list once it lands.
void appendDeletedId(app::data::SettingRepository& settings, const QString& key, int id)
{
    if (id <= 0) {
        return;
    }
    QStringList ids = settings.value(key).value_or(QString())
                          .split(QLatin1Char(','), Qt::SkipEmptyParts);
    const QString text = QString::number(id);
    if (!ids.contains(text)) {
        ids.append(text);
    }
    settings.set(key, ids.join(QLatin1Char(',')));
}

QJsonArray readDeletedIds(app::data::SettingRepository& settings, const QString& key)
{
    QJsonArray array;
    const QStringList ids = settings.value(key).value_or(QString())
                                .split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& id : ids) {
        bool ok = false;
        const int value = id.toInt(&ok);
        if (ok && value > 0) {
            array.append(value);
        }
    }
    return array;
}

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

QUrl supplierInvoiceEndpoint(const QString& base)
{
    return QUrl(normalizedBase(base) + QStringLiteral("/api/supplier_invoices"));
}

QString supplierInvoiceDirectory()
{
    const QString root =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(root).filePath(QStringLiteral("supplier_invoices"));
}

QString supplierInvoiceCaptureDirectory()
{
    const QString root =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return QDir(root).filePath(QStringLiteral("supplier_invoice_captures"));
}

QString localPathFromInput(const QString& input)
{
    if (input.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        return QUrl(input).toLocalFile();
    }
    return input;
}

// Stored paths are relative to the invoice folder so a copied app-data
// directory stays valid; rows written by older builds may hold an absolute path.
QString resolveSupplierInvoicePath(const QString& storedPath)
{
    if (storedPath.isEmpty()) {
        return storedPath;
    }
    if (QFileInfo(storedPath).isAbsolute()) {
        return storedPath;
    }
    return QDir(supplierInvoiceDirectory()).filePath(storedPath);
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
    refreshSupplierInvoices();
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

bool AndroidBackend::stillCaptureSafe() const
{
#if !defined(Q_OS_ANDROID)
    return true;
#elif QT_VERSION >= QT_VERSION_CHECK(6, 6, 2)
    // Fixed in 6.6.2 and in every later minor release.
    return true;
#elif QT_VERSION >= QT_VERSION_CHECK(6, 5, 5) \
    && QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
    // Fixed by the 6.5.5 patch release.
    return true;
#else
    // 6.5.3 (the current Android kit) and 6.6.0/6.6.1 unbox a null
    // CONTROL_AF_STATE in QtCamera2.process() during still capture. The QML
    // side grabs a preview frame instead of calling ImageCapture there.
    return false;
#endif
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

    // Price the cart from the same occasion the sale will be resolved against,
    // so an offer shows the moment a product is added instead of only when the
    // sale is saved. One query for the whole occasion, not one per product.
    app::data::OccasionRepository occasionRepo(m_db);
    app::data::SettingRepository settings(m_db);
    app::data::OccasionService occasionService(m_db, occasionRepo, settings);
    const std::optional<app::core::Occasion> occasion = occasionService.current();
    std::map<int, app::core::OccasionOffer> offers;
    if (occasion) {
        for (const app::core::OccasionOffer& offer :
             app::data::OccasionOfferRepository(m_db).findByOccasionId(occasion->id)) {
            offers.emplace(offer.productId, offer);
        }
    }

    QVariantList rows;
    for (const app::core::Product& product : products) {
        if (rows.size() >= kMaxProducts)
            break;

        long long effectiveCents = product.salePriceCents;
        bool hasOffer = false;
        long long bonusPieces = 0;
        const auto offer = offers.find(product.id);
        if (offer != offers.end()) {
            hasOffer = true;
            bonusPieces = offer->second.bonusPieces;
            if (offer->second.offerPriceCents && *offer->second.offerPriceCents >= 0) {
                effectiveCents = *offer->second.offerPriceCents;
            } else if (offer->second.discountPercent
                       && *offer->second.discountPercent > 0) {
                const long long percent = qBound(0LL, *offer->second.discountPercent, 100LL);
                effectiveCents = product.salePriceCents
                                 - (product.salePriceCents * percent / 100);
            }
        }

        QVariantMap row;
        row.insert(QStringLiteral("id"), product.id);
        row.insert(QStringLiteral("barcode"), product.barcode);
        row.insert(QStringLiteral("name"), product.name);
        row.insert(QStringLiteral("salePriceCents"),
                   QVariant::fromValue(static_cast<qlonglong>(product.salePriceCents)));
        row.insert(QStringLiteral("effectivePriceCents"),
                   QVariant::fromValue(static_cast<qlonglong>(effectiveCents)));
        row.insert(QStringLiteral("hasOffer"), hasOffer);
        row.insert(QStringLiteral("bonusPieces"),
                   QVariant::fromValue(static_cast<qlonglong>(bonusPieces)));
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

void AndroidBackend::refreshSupplierInvoices()
{
    QVariantList rows;
    const QVector<app::data::SupplierInvoice> invoices =
        app::data::SupplierInvoiceRepository(m_db).findAll();
    for (const app::data::SupplierInvoice& invoice : invoices) {
        QVariantMap row;
        row.insert(QStringLiteral("uuid"), invoice.uuid);
        row.insert(QStringLiteral("localPath"), invoice.localPath);
        row.insert(QStringLiteral("imageUrl"),
                   QUrl::fromLocalFile(resolveSupplierInvoicePath(invoice.localPath))
                       .toString());
        row.insert(QStringLiteral("status"), invoice.status);
        row.insert(QStringLiteral("createdAt"), invoice.createdAt);
        rows.append(row);
    }
    m_supplierInvoices = rows;
    emit supplierInvoicesChanged();
}

QString AndroidBackend::supplierInvoiceCapturePath()
{
    const QString directory = supplierInvoiceCaptureDirectory();
    if (!QDir().mkpath(directory)) {
        setLastError(QStringLiteral("cannot create invoice cache directory"));
        return QString();
    }
    // ImageCapture.captureToFile takes a plain file path, not a file:// URL.
    return QDir(directory).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)
                                    + QStringLiteral(".jpg"));
}

QString AndroidBackend::saveSupplierInvoicePhoto(const QString& sourcePath)
{
    setLastError(QString());
    const QString source = localPathFromInput(sourcePath);
    if (source.isEmpty() || !QFileInfo::exists(source)) {
        setLastError(QStringLiteral("invoice photo is missing"));
        return QString();
    }

    QImageReader reader(source);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        setLastError(QStringLiteral("invoice photo could not be read: %1")
                         .arg(reader.errorString()));
        return QString();
    }

    const QString uuid = saveSupplierInvoiceImage(image);
    if (uuid.isEmpty()) {
        return QString();
    }

    const QString captureRoot =
        QDir(supplierInvoiceCaptureDirectory()).absolutePath() + QDir::separator();
    if (QFileInfo(source).absoluteFilePath().startsWith(captureRoot)) {
        QFile::remove(source);
    }
    return uuid;
}

QString AndroidBackend::saveSupplierInvoiceFrame(QObject* videoSink)
{
    setLastError(QString());
#if defined(Q_OS_ANDROID)
    auto* sink = qobject_cast<QVideoSink*>(videoSink);
    if (sink == nullptr) {
        setLastError(QStringLiteral("camera preview is not ready"));
        return QString();
    }
    const QVideoFrame frame = sink->videoFrame();
    if (!frame.isValid()) {
        setLastError(QStringLiteral("camera preview is not ready"));
        return QString();
    }

    // QVideoFrame::toImage() already applies rotationAngle() and mirrored(),
    // so the JPEG matches the preview without a second transform.
    const QImage image = frame.toImage();
    if (image.isNull()) {
        setLastError(QStringLiteral("camera preview could not be read"));
        return QString();
    }
    return saveSupplierInvoiceImage(image);
#else
    Q_UNUSED(videoSink);
    setLastError(QStringLiteral("camera preview capture is only available on Android"));
    return QString();
#endif
}

QString AndroidBackend::saveSupplierInvoiceImage(const QImage& sourceImage)
{
    if (sourceImage.isNull()) {
        setLastError(QStringLiteral("invoice image is empty"));
        return QString();
    }

    QImage image = sourceImage;
    if (image.width() > 1600 || image.height() > 1600) {
        image = image.scaled(1600, 1600, Qt::KeepAspectRatio,
                             Qt::SmoothTransformation);
    }
    if (image.hasAlphaChannel()) {
        image = image.convertToFormat(QImage::Format_RGB32);
    }

    const QString directory = supplierInvoiceDirectory();
    if (!QDir().mkpath(directory)) {
        setLastError(QStringLiteral("cannot create invoice directory"));
        return QString();
    }
    const QString uuid =
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString destination =
        QDir(directory).filePath(uuid + QStringLiteral(".jpg"));

    QImageWriter writer(destination, QByteArrayLiteral("jpeg"));
    writer.setQuality(80);
    if (!writer.write(image)) {
        QFile::remove(destination);
        setLastError(QStringLiteral("invoice photo could not be saved: %1")
                         .arg(writer.errorString()));
        return QString();
    }

    app::data::SupplierInvoice invoice;
    invoice.uuid = uuid;
    invoice.localPath = uuid + QStringLiteral(".jpg");
    invoice.status = QStringLiteral("pending");
    invoice.createdAt =
        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    if (app::data::SupplierInvoiceRepository(m_db).insert(invoice) == 0) {
        QFile::remove(destination);
        setLastError(QStringLiteral("invoice record could not be saved"));
        return QString();
    }

    refreshSupplierInvoices();
    return uuid;
}

void AndroidBackend::uploadSupplierInvoice(const QString& uuid)
{
    setLastError(QString());
    app::data::SupplierInvoiceRepository invoices(m_db);
    const std::optional<app::data::SupplierInvoice> invoice =
        invoices.findByUuid(uuid);
    if (!invoice.has_value()) {
        setLastError(QStringLiteral("invoice not found"));
        emit supplierInvoiceUploadFinished(uuid, QStringLiteral("pending"));
        return;
    }

    if (m_serverUrl.isEmpty() || m_syncKey.isEmpty()) {
        invoices.updateStatus(uuid, QStringLiteral("pending"));
        setLastError(QStringLiteral("En attente du PC"));
        emit syncStatusChanged(QStringLiteral("Facture en attente du PC"));
        emit supplierInvoiceUploadFinished(uuid, QStringLiteral("pending"));
        return;
    }

    QFile imageFile(resolveSupplierInvoicePath(invoice->localPath));
    if (!imageFile.open(QIODevice::ReadOnly)) {
        setLastError(QStringLiteral("invoice photo is missing"));
        emit supplierInvoiceUploadFinished(uuid, QStringLiteral("pending"));
        return;
    }
    const QByteArray image = imageFile.readAll();
    imageFile.close();

    QJsonObject payload;
    payload.insert(QStringLiteral("uuid"), uuid);
    payload.insert(QStringLiteral("imageBase64"),
                   QString::fromLatin1(image.toBase64()));
    payload.insert(QStringLiteral("createdAt"), invoice->createdAt);
    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    const QByteArray signature =
        app::network::SyncProtocol::hmacSha256(body, m_syncKey.toUtf8());

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QNetworkRequest request(supplierInvoiceEndpoint(m_serverUrl));
    request.setRawHeader("X-Mahali-Signature", signature.toHex());
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply* reply = manager->post(request, body);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, manager, uuid, invoices]() mutable {
                reply->deleteLater();
                manager->deleteLater();

                const int status =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status >= 200 && status < 300) {
                    invoices.updateStatus(uuid, QStringLiteral("uploaded"));
                    refreshSupplierInvoices();
                    setLastError(QString());
                    emit syncStatusChanged(QStringLiteral("Facture envoyée au PC"));
                    emit supplierInvoiceUploadFinished(uuid, QStringLiteral("uploaded"));
                    return;
                }

                invoices.updateStatus(uuid, QStringLiteral("pending"));
                refreshSupplierInvoices();
                if (status == 404) {
                    setLastError(QStringLiteral("En attente du PC"));
                    emit syncStatusChanged(QStringLiteral("Facture en attente du PC"));
                } else if (reply->error() != QNetworkReply::NoError) {
                    setLastError(reply->errorString());
                    emit syncStatusChanged(QStringLiteral("Facture en attente du PC"));
                } else {
                    setLastError(QStringLiteral("HTTP %1").arg(status));
                    emit syncStatusChanged(QStringLiteral("Facture en attente du PC"));
                }
                emit supplierInvoiceUploadFinished(uuid, QStringLiteral("pending"));
            });
}

void AndroidBackend::uploadPendingSupplierInvoices()
{
    QStringList uuids;
    const QVector<app::data::SupplierInvoice> invoices =
        app::data::SupplierInvoiceRepository(m_db).findAll();
    for (const app::data::SupplierInvoice& invoice : invoices) {
        if (invoice.status == QStringLiteral("pending")
            || invoice.status == QStringLiteral("upload_failed")) {
            uuids.append(invoice.uuid);
        }
    }
    for (const QString& uuid : uuids) {
        uploadSupplierInvoice(uuid);
    }
}

void AndroidBackend::requestCameraPermission()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    QCoreApplication* application = QCoreApplication::instance();
    if (application == nullptr) {
        emit cameraPermissionGranted(false);
        return;
    }
    const QCameraPermission permission;
    if (application->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        emit cameraPermissionGranted(true);
        return;
    }
    application->requestPermission(
        permission, this, [this](const QPermission& result) {
            emit cameraPermissionGranted(result.status()
                                         == Qt::PermissionStatus::Granted);
        });
#else
    emit cameraPermissionGranted(true);
#endif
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
    // The active occasion can change offer prices, so the product cache (which
    // carries effectivePriceCents) is refreshed with it.
    refresh();
}

QString AndroidBackend::occasionMode() const
{
    app::data::SettingRepository settings(m_db);
    return normalizedOccasionMode(
        settings.value(kOccasionModeSetting).value_or(QStringLiteral("auto")));
}

QVariantMap AndroidBackend::currentOccasion() const
{
    QVariantMap row;
    app::data::OccasionRepository occasions(m_db);
    app::data::SettingRepository settings(m_db);
    app::data::OccasionService service(m_db, occasions, settings);
    if (const std::optional<app::core::Occasion> occasion = service.current()) {
        row.insert(QStringLiteral("id"), occasion->id);
        row.insert(QStringLiteral("name"), occasion->name);
        row.insert(QStringLiteral("icon"), occasion->icon);
        row.insert(QStringLiteral("startsAt"), occasion->startsAt);
        row.insert(QStringLiteral("endsAt"), occasion->endsAt);
        row.insert(QStringLiteral("themeKey"), occasion->themeKey);
    }
    return row;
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

        // A phone that has not been locally overridden follows the PC's mode and
        // forced occasion. Once the user touches the toggle on the phone, the
        // override flag keeps a later pull from silently reverting it.
        app::data::SettingRepository settings(m_db);
        if (settings.value(kOccasionOverrideSetting).value_or(QStringLiteral("0"))
            != QStringLiteral("1")) {
            const QJsonObject root = doc.object();
            if (root.contains(QStringLiteral("mode"))) {
                settings.set(kOccasionModeSetting,
                             normalizedOccasionMode(
                                 root.value(QStringLiteral("mode")).toString()));
            }
            if (root.contains(QStringLiteral("activeOccasionId"))) {
                const int active =
                    root.value(QStringLiteral("activeOccasionId")).toVariant().toInt();
                if (active > 0) {
                    settings.set(kActiveOccasionSetting, QString::number(active));
                } else {
                    settings.remove(kActiveOccasionSetting);
                }
            }
        }

        if (!m_db.commit()) {
            setLastError(m_db.lastError());
            return;
        }
        refreshOccasions();
    });
}

int AndroidBackend::createOccasion(const QString& name, const QString& startsAt,
                                   const QString& endsAt, const QString& icon,
                                   const QString& themeKey)
{
    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty()) {
        setLastError(QStringLiteral("occasion name is required"));
        return 0;
    }
    app::core::Occasion occasion;
    occasion.name = trimmedName;
    occasion.startsAt = startsAt.trimmed();
    occasion.endsAt = endsAt.trimmed();
    occasion.icon = icon;
    occasion.active = true;
    occasion.createdAt = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    occasion.themeKey = themeKey;

    const int id = app::data::OccasionRepository(m_db).insertWithNegativeId(occasion);
    if (id == 0) {
        setLastError(m_db.lastError());
        return 0;
    }
    refreshOccasions();
    pushOccasions();
    return id;
}

bool AndroidBackend::updateOccasion(int id, const QString& name, const QString& startsAt,
                                    const QString& endsAt, const QString& icon,
                                    const QString& themeKey, bool active)
{
    app::core::Occasion occasion;
    occasion.id = id;
    occasion.name = name.trimmed();
    occasion.startsAt = startsAt.trimmed();
    occasion.endsAt = endsAt.trimmed();
    occasion.icon = icon;
    occasion.active = active;
    occasion.themeKey = themeKey;
    if (occasion.name.isEmpty()) {
        setLastError(QStringLiteral("occasion name is required"));
        return false;
    }
    if (!app::data::OccasionRepository(m_db).update(occasion)) {
        setLastError(m_db.lastError());
        return false;
    }
    refreshOccasions();
    pushOccasions();
    return true;
}

bool AndroidBackend::deleteOccasion(int id)
{
    if (id == 0) {
        return false;
    }
    if (!m_db.beginWriteTransaction()) {
        setLastError(m_db.lastError());
        return false;
    }
    // Track only rows the PC knows. A negative id never left this phone, so
    // there is nothing for the PC to delete.
    app::data::SettingRepository settings(m_db);
    appendDeletedId(settings, kDeletedOccasionsSetting, id);
    if (!app::data::OccasionOfferRepository(m_db).removeByOccasionId(id)
        || !app::data::OccasionRepository(m_db).remove(id)) {
        m_db.rollback();
        setLastError(m_db.lastError());
        return false;
    }
    if (!m_db.commit()) {
        setLastError(m_db.lastError());
        return false;
    }
    refreshOccasions();
    pushOccasions();
    return true;
}

int AndroidBackend::addOffer(int occasionId, int productId, int offerPriceCents,
                             int discountPercent)
{
    if (occasionId == 0 || productId <= 0
        || (offerPriceCents < 0 && discountPercent < 0)) {
        setLastError(QStringLiteral("invalid offer"));
        return 0;
    }
    app::core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = productId;
    if (offerPriceCents >= 0) {
        offer.offerPriceCents = offerPriceCents;
    }
    if (discountPercent >= 0) {
        offer.discountPercent = discountPercent;
    }
    const int id = app::data::OccasionOfferRepository(m_db).insertWithNegativeId(offer);
    if (id == 0) {
        setLastError(m_db.lastError());
        return 0;
    }
    refreshOccasions();
    pushOccasions();
    return id;
}

bool AndroidBackend::updateOffer(int offerId, int occasionId, int productId,
                                 int offerPriceCents, int discountPercent)
{
    if (offerId == 0 || occasionId == 0 || productId <= 0
        || (offerPriceCents < 0 && discountPercent < 0)) {
        setLastError(QStringLiteral("invalid offer"));
        return false;
    }
    app::core::OccasionOffer offer;
    offer.id = offerId;
    offer.occasionId = occasionId;
    offer.productId = productId;
    if (offerPriceCents >= 0) {
        offer.offerPriceCents = offerPriceCents;
    }
    if (discountPercent >= 0) {
        offer.discountPercent = discountPercent;
    }
    if (!app::data::OccasionOfferRepository(m_db).update(offer)) {
        setLastError(m_db.lastError());
        return false;
    }
    refreshOccasions();
    pushOccasions();
    return true;
}

bool AndroidBackend::removeOffer(int offerId)
{
    if (offerId == 0) {
        return false;
    }
    if (!m_db.beginWriteTransaction()) {
        setLastError(m_db.lastError());
        return false;
    }
    app::data::SettingRepository settings(m_db);
    appendDeletedId(settings, kDeletedOffersSetting, offerId);
    if (!app::data::OccasionOfferRepository(m_db).remove(offerId)) {
        m_db.rollback();
        setLastError(m_db.lastError());
        return false;
    }
    if (!m_db.commit()) {
        setLastError(m_db.lastError());
        return false;
    }
    refreshOccasions();
    pushOccasions();
    return true;
}

void AndroidBackend::setOccasionMode(const QString& mode, int activeOccasionId)
{
    const QString normalized = normalizedOccasionMode(mode);
    if (!m_db.beginWriteTransaction()) {
        setLastError(m_db.lastError());
        return;
    }
    app::data::SettingRepository settings(m_db);
    settings.set(kOccasionModeSetting, normalized);
    // A negative id is a valid staged occasion: it must be remembered so the
    // manual mode works offline and the push can map it to the PC's id.
    if (activeOccasionId != 0) {
        settings.set(kActiveOccasionSetting, QString::number(activeOccasionId));
    } else {
        settings.remove(kActiveOccasionSetting);
    }
    // A deliberate local choice must survive the next pull. followPcOccasionMode
    // is the way back to mirroring the PC.
    settings.set(kOccasionOverrideSetting, QStringLiteral("1"));
    if (!m_db.commit()) {
        m_db.rollback();
        setLastError(m_db.lastError());
        return;
    }
    refreshOccasions();
    pushOccasions();
}

void AndroidBackend::followPcOccasionMode()
{
    app::data::SettingRepository settings(m_db);
    settings.set(kOccasionOverrideSetting, QStringLiteral("0"));
    syncOccasions();
}

void AndroidBackend::pushOccasions()
{
    if (m_serverUrl.isEmpty() || m_syncKey.isEmpty()) {
        return;
    }

    app::data::SettingRepository settings(m_db);
    const QString mode =
        normalizedOccasionMode(settings.value(kOccasionModeSetting)
                                   .value_or(QStringLiteral("auto")));
    const int activeId =
        settings.value(kActiveOccasionSetting).value_or(QStringLiteral("0")).toInt();

    QJsonArray occasions;
    for (const app::core::Occasion& occasion :
         app::data::OccasionRepository(m_db).findAll()) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), occasion.id);
        obj.insert(QStringLiteral("name"), occasion.name);
        obj.insert(QStringLiteral("startsAt"), occasion.startsAt);
        obj.insert(QStringLiteral("endsAt"), occasion.endsAt);
        obj.insert(QStringLiteral("icon"), occasion.icon);
        obj.insert(QStringLiteral("active"), occasion.active);
        obj.insert(QStringLiteral("createdAt"), occasion.createdAt);
        obj.insert(QStringLiteral("themeKey"), occasion.themeKey);
        occasions.append(obj);
    }

    QJsonArray offers;
    for (const app::core::OccasionOffer& offer :
         app::data::OccasionOfferRepository(m_db).findAll()) {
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
        offers.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("occasions"), occasions);
    root.insert(QStringLiteral("offers"), offers);
    root.insert(QStringLiteral("mode"), mode);
    root.insert(QStringLiteral("activeOccasionId"), activeId);
    root.insert(QStringLiteral("deletedOccasionIds"),
                readDeletedIds(settings, kDeletedOccasionsSetting));
    root.insert(QStringLiteral("deletedOfferIds"),
                readDeletedIds(settings, kDeletedOffersSetting));

    const QByteArray body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    const QByteArray signature =
        app::network::SyncProtocol::hmacSha256(body, m_syncKey.toUtf8());

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QUrl url(normalizedBase(m_serverUrl) + QStringLiteral("/api/occasions/sync"));
    QNetworkRequest request(url);
    request.setRawHeader("X-Mahali-Signature", signature.toHex());
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = manager->post(request, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager]() {
        reply->deleteLater();
        manager->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            setLastError(reply->errorString());
            return;
        }
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            setLastError(QStringLiteral("occasion push failed: HTTP %1")
                             .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                                      .toInt()));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject() || !doc.object().value(QStringLiteral("ok")).toBool()) {
            setLastError(QStringLiteral("occasion push rejected"));
            return;
        }
        const QJsonObject occasionMap =
            doc.object().value(QStringLiteral("occasionIdMap")).toObject();
        const QJsonObject offerMap =
            doc.object().value(QStringLiteral("offerIdMap")).toObject();

        if (!m_db.beginWriteTransaction()) {
            setLastError(m_db.lastError());
            return;
        }
        app::data::SettingRepository settings(m_db);

        // Negative ids the PC just resolved become the real ids. Offers that
        // pointed at a staged occasion follow it before their own ids change.
        for (auto it = occasionMap.begin(); it != occasionMap.end(); ++it) {
            bool oldOk = false;
            const int oldId = it.key().toInt(&oldOk);
            const int newId = it.value().toInt();
            if (!oldOk || oldId >= 0 || newId <= 0) {
                continue;
            }
            QSqlQuery updateOccasion(m_db.handle());
            updateOccasion.prepare(
                QStringLiteral("UPDATE occasions SET id = ? WHERE id = ?"));
            updateOccasion.addBindValue(newId);
            updateOccasion.addBindValue(oldId);
            if (!updateOccasion.exec()) {
                m_db.rollback();
                setLastError(updateOccasion.lastError().text());
                return;
            }
            QSqlQuery updateOffers(m_db.handle());
            updateOffers.prepare(
                QStringLiteral("UPDATE occasion_offers SET occasion_id = ? WHERE occasion_id = ?"));
            updateOffers.addBindValue(newId);
            updateOffers.addBindValue(oldId);
            if (!updateOffers.exec()) {
                m_db.rollback();
                setLastError(updateOffers.lastError().text());
                return;
            }
            if (settings.value(kActiveOccasionSetting).value_or(QString())
                == QString::number(oldId)) {
                settings.set(kActiveOccasionSetting, QString::number(newId));
            }
        }

        for (auto it = offerMap.begin(); it != offerMap.end(); ++it) {
            bool oldOk = false;
            const int oldId = it.key().toInt(&oldOk);
            const int newId = it.value().toInt();
            if (!oldOk || oldId >= 0 || newId <= 0) {
                continue;
            }
            QSqlQuery updateOffer(m_db.handle());
            updateOffer.prepare(
                QStringLiteral("UPDATE occasion_offers SET id = ? WHERE id = ?"));
            updateOffer.addBindValue(newId);
            updateOffer.addBindValue(oldId);
            if (!updateOffer.exec()) {
                m_db.rollback();
                setLastError(updateOffer.lastError().text());
                return;
            }
        }

        settings.remove(kDeletedOccasionsSetting);
        settings.remove(kDeletedOffersSetting);
        // The PC now carries the same mode this phone just pushed, so the local
        // override has done its job and future pulls may follow the PC again.
        settings.set(kOccasionOverrideSetting, QStringLiteral("0"));

        if (!m_db.commit()) {
            m_db.rollback();
            setLastError(m_db.lastError());
            return;
        }
        setLastError(QString());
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
