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
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkInformation>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlError>
#include <QSqlQuery>
#include <QSet>
#include <QRunnable>
#include <QStandardPaths>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <vector>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QPermissions>
#endif

#if defined(Q_OS_ANDROID)
#include <QPointer>
#include <QVideoFrame>
#include <QVideoSink>
#include <atomic>
#if __has_include(<ReadBarcode.h>)
#include <ReadBarcode.h>
#define MAHALI_HAS_ZXING 1
#else
#define MAHALI_HAS_ZXING 0
#endif
#include <QBluetoothAddress>
#include <QBluetoothDeviceDiscoveryAgent>
#include <QBluetoothDeviceInfo>
#include <QBluetoothLocalDevice>
#include <QBluetoothServiceInfo>
#include <QBluetoothSocket>
#include <QBluetoothUuid>
#endif

#include "printer_receipt.h"

#include "core/sale.h"
#include "core/sale_item.h"
#include "data/customer_repository.h"
#include "data/database.h"
#include "data/device_identity.h"
#include "data/device_ledger_service.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/occasion_service.h"
#include "data/product_repository.h"
#include "data/purchase_item_repository.h"
#include "data/purchase_repository.h"
#include "data/sale_item_repository.h"
#include "data/supplier_repository.h"
#include "data/sale_repository.h"
#include "data/setting_repository.h"
#include "data/supplier_invoice_repository.h"
#include "data/sync_outbox_repository.h"
#include "network/sync_client.h"
#include "network/sync_coordinator.h"
#include "network/sync_protocol.h"

// A tiny QRunnable wrapper, so the decoder needs only QtCore. Using
// QtConcurrent here forced an extra Qt module on every Android kit, which is
// exactly the kind of dependency that breaks someone else's build.
class FunctionRunnable : public QRunnable
{
public:
    explicit FunctionRunnable(std::function<void()> function)
        : m_function(std::move(function))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        m_function();
    }

private:
    std::function<void()> m_function;
};

// Decodes frames from the QML VideoSink. The sink emits every preview frame;
// only every fifth one is converted, and the actual ZXing read runs on a
// single-thread pool owned by this scanner. A single in-flight read is enough
// at camera frame rates.
#if defined(Q_OS_ANDROID) && MAHALI_HAS_ZXING
class BarcodeScanner
{
public:
    BarcodeScanner()
    {
        m_pool.setMaxThreadCount(1);
    }

    ~BarcodeScanner()
    {
        // Wait for whatever is already decoding before the members it touches
        // disappear. The queued result callback is removed with m_context.
        stop();
        m_pool.waitForDone();
    }

    void start(QObject* videoSink, std::function<void(const QString&)> callback)
    {
        stop();
        m_callback = std::move(callback);

        auto* sink = qobject_cast<QVideoSink*>(videoSink);
        if (sink == nullptr) {
            return;
        }
        ++m_generation;
        m_sink = sink;
        m_frameCounter = 0;
        m_connection = QObject::connect(
            sink, &QVideoSink::videoFrameChanged, &m_context,
            [this](const QVideoFrame& frame) { onVideoFrame(frame); });
    }

    void stop()
    {
        ++m_generation;
        if (m_connection) {
            QObject::disconnect(m_connection);
            m_connection = {};
        }
        m_sink.clear();
        m_callback = {};
    }

private:
    void onVideoFrame(const QVideoFrame& frame)
    {
        if (!frame.isValid()) {
            return;
        }
        if (++m_frameCounter % 3 != 0) {
            return;
        }
        if (m_decoding.exchange(true)) {
            return;
        }

        const QImage image = frame.toImage();
        if (image.isNull()) {
            m_decoding = false;
            return;
        }

        const quint64 generation = m_generation;
        m_pool.start(new FunctionRunnable([this, image, generation]() {
            QString text;
            QImage working = image;
            // A full-resolution preview is more than ZXing needs and makes the
            // worker expensive; 1280px still resolves a dense QR code.
            if (working.width() > 1280 || working.height() > 1280) {
                working = working.scaled(1280, 1280, Qt::KeepAspectRatio,
                                         Qt::FastTransformation);
            }
            const QImage gray = working.convertToFormat(QImage::Format_Grayscale8);
            ZXing::ReaderOptions options;
            options.setTryHarder(true);
            // A shop phone is often held at an angle and against a reflective
            // label or a dark screen. Rotated, inverted and downscaled passes
            // materially improve first-scan success.
            options.setTryRotate(true);
            options.setTryInvert(true);
            options.setTryDownscale(true);
            const ZXing::Result result = ZXing::ReadBarcode(
                ZXing::ImageView(gray.constBits(), gray.width(), gray.height(),
                                 ZXing::ImageFormat::Lum,
                                 static_cast<int>(gray.bytesPerLine())),
                options);
            if (result.isValid()) {
                text = QString::fromStdString(result.text());
            }

            // Back to the scanner's own thread before touching QObject state or
            // invoking the QML-facing callback.
            QMetaObject::invokeMethod(
                &m_context,
                [this, text, generation]() {
                    m_decoding = false;
                    if (generation != m_generation) {
                        return; // a scan was stopped/restarted while decoding
                    }
                    if (!text.isEmpty() && m_callback) {
                        m_callback(text);
                    }
                },
                Qt::QueuedConnection);
        }));
    }

    QPointer<QVideoSink> m_sink;
    QObject m_context;
    QMetaObject::Connection m_connection;
    QThreadPool m_pool;
    std::atomic_bool m_decoding{false};
    quint64 m_generation = 0;
    int m_frameCounter = 0;
    std::function<void(const QString&)> m_callback;
};
#else
// Desktop tests compile the backend but never open a camera.
class BarcodeScanner
{
public:
    void start(QObject*, std::function<void(const QString&)>) {}
    void stop() {}
};
#endif

namespace {

// How many rows refresh() will hand to QML, and why it is a number and not
// "all of them". A shop can hold a thousand products; building a ListView
// delegate for every one of them happens before the first frame is on screen,
// and on a phone that reads as a hang on cold start. 200 rows cover several
// screens of scrolling — more than a first paint ever shows — and the search
// field reaches the rest once the UI is up. Paging can replace the cap later;
// this is the shell.
constexpr int kMaxProducts = 200;

// No socket is allowed to sit on the UI thread forever. A phone that roams off
// the shop Wi-Fi can otherwise keep a request (and the "sync running" flag tied
// to it) alive until the app is killed.
constexpr int kNetworkTimeoutMs = 15000;

// Written only by the drain thread and read once its finished signal is
// delivered back to the GUI thread, so no locking is needed.
struct FlushOutcome {
    bool attempted = false;
    bool stopped = false;
    int permanentFailed = 0;
    QString lastRejection;
    QString stopMessage;
    QString error;
};

const QString kSetupCompletedSetting = QStringLiteral("app_setup_completed");
const QString kServerUrlSetting = QStringLiteral("android_server_url");
const QString kSyncKeySetting = QStringLiteral("android_sync_key");
const QString kDeviceNameSetting = QStringLiteral("android_device_name");
const QString kDefaultDeviceName = QStringLiteral("Android");
const QString kOccasionModeSetting = QStringLiteral("occasion_mode");
const QString kActiveOccasionSetting = QStringLiteral("active_occasion_id");
const QString kOccasionOverrideSetting = QStringLiteral("android_occasion_mode_override");
const QString kDeletedOccasionsSetting = QStringLiteral("android_deleted_occasions");
const QString kDeletedOffersSetting = QStringLiteral("android_deleted_offers");
// A small durable dirty set: product ids whose fields/stock the phone changed
// and the PC has not accepted yet. Negative staged ids are always sent, so this
// mainly covers edits to products the PC already knows.
const QString kDirtyProductIdsSetting = QStringLiteral("android_dirty_product_ids");
const QString kDirtyCustomerIdsSetting = QStringLiteral("android_dirty_customer_ids");
const QString kCustomerBalanceBaseSetting = QStringLiteral("android_customer_balance_base");
const QString kPrinterAddressSetting = QStringLiteral("android_printer_address");
const QString kPrinterNameSetting = QStringLiteral("android_printer_name");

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

// HMAC-authenticated GET. The secret never travels on the wire: the signature
// covers a UTC timestamp plus an endpoint-specific prefix (the sales day range)
// and the server rejects a stamp outside its short acceptance window. This is
// the exact payload the PC's verifySignedGet() rebuilds.
void signGetRequest(QNetworkRequest& request, const QByteArray& prefix,
                    const QByteArray& key)
{
    const QByteArray timestamp =
        QByteArray::number(QDateTime::currentSecsSinceEpoch());
    request.setRawHeader("X-Mahali-Timestamp", timestamp);
    request.setRawHeader(
        "X-Mahali-Signature",
        app::network::SyncProtocol::hmacSha256(prefix + timestamp, key).toHex());
}

// A response is data only after its HMAC verifies. Reading the body here also
// guarantees every caller parses exactly the bytes that were signed.
bool takeSignedResponse(QNetworkReply* reply, const QByteArray& key,
                        QByteArray* body)
{
    *body = reply->readAll();
    const QByteArray signature = QByteArray::fromHex(
        reply->rawHeader(app::network::kResponseSignatureHeader));
    return app::network::SyncProtocol::constantTimeEquals(
        signature, app::network::SyncProtocol::hmacSha256(*body, key));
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

QSet<int> readDirtyProductIds(app::data::Database& db)
{
    QSet<int> ids;
    const QString raw = app::data::SettingRepository(db)
                            .value(kDirtyProductIdsSetting)
                            .value_or(QString());
    for (const QString& part : raw.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool ok = false;
        const int id = part.toInt(&ok);
        if (ok && id != 0) {
            ids.insert(id);
        }
    }
    return ids;
}

void writeDirtyProductIds(app::data::Database& db, const QSet<int>& ids)
{
    app::data::SettingRepository settings(db);
    if (ids.isEmpty()) {
        settings.remove(kDirtyProductIdsSetting);
        return;
    }
    QStringList parts;
    parts.reserve(ids.size());
    for (int id : ids) {
        parts.append(QString::number(id));
    }
    parts.sort();
    settings.set(kDirtyProductIdsSetting, parts.join(QLatin1Char(',')));
}

void markProductDirty(app::data::Database& db, int productId)
{
    if (productId == 0) {
        return;
    }
    QSet<int> ids = readDirtyProductIds(db);
    ids.insert(productId);
    writeDirtyProductIds(db, ids);
}

QSet<int> readDirtyCustomerIds(app::data::Database& db)
{
    QSet<int> ids;
    const QString raw = app::data::SettingRepository(db)
                            .value(kDirtyCustomerIdsSetting)
                            .value_or(QString());
    for (const QString& part : raw.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool ok = false;
        const int id = part.toInt(&ok);
        if (ok && id != 0) {
            ids.insert(id);
        }
    }
    return ids;
}

void writeDirtyCustomerIds(app::data::Database& db, const QSet<int>& ids)
{
    app::data::SettingRepository settings(db);
    if (ids.isEmpty()) {
        settings.remove(kDirtyCustomerIdsSetting);
        return;
    }
    QStringList parts;
    parts.reserve(ids.size());
    for (int id : ids) {
        parts.append(QString::number(id));
    }
    parts.sort();
    settings.set(kDirtyCustomerIdsSetting, parts.join(QLatin1Char(',')));
}

void markCustomerDirty(app::data::Database& db, int customerId)
{
    if (customerId == 0) {
        return;
    }
    QSet<int> ids = readDirtyCustomerIds(db);
    ids.insert(customerId);
    writeDirtyCustomerIds(db, ids);
}

// The PC's balance is a snapshot, not a local ledger. Persisting it keeps a
// pulled customer's figure correct across a restart before the next pull.
void writeCustomerBalances(app::data::Database& db,
                           const QHash<int, long long>& balances)
{
    app::data::SettingRepository settings(db);
    if (balances.isEmpty()) {
        settings.remove(kCustomerBalanceBaseSetting);
        return;
    }
    QJsonObject encoded;
    for (auto it = balances.cbegin(); it != balances.cend(); ++it) {
        encoded.insert(QString::number(it.key()), QString::number(it.value()));
    }
    settings.set(kCustomerBalanceBaseSetting,
                 QString::fromUtf8(QJsonDocument(encoded).toJson(QJsonDocument::Compact)));
}

void readCustomerBalances(app::data::Database& db,
                          QHash<int, long long>& balances)
{
    const QString raw = app::data::SettingRepository(db)
                            .value(kCustomerBalanceBaseSetting)
                            .value_or(QString());
    const QJsonObject encoded = QJsonDocument::fromJson(raw.toUtf8()).object();
    for (auto it = encoded.begin(); it != encoded.end(); ++it) {
        bool ok = false;
        const int id = it.key().toInt(&ok);
        if (ok && id != 0) {
            balances.insert(id, it.value().toString().toLongLong());
        }
    }
}

app::core::Product productFromMap(const QVariantMap& data)
{
    app::core::Product product;
    product.id = data.value(QStringLiteral("id")).toInt();
    product.barcode = data.value(QStringLiteral("barcode")).toString();
    product.name = data.value(QStringLiteral("name")).toString().trimmed();
    product.costPriceCents = data.value(QStringLiteral("costPriceCents")).toLongLong();
    product.salePriceCents = data.value(QStringLiteral("salePriceCents")).toLongLong();
    product.quantity = data.value(QStringLiteral("quantity")).toLongLong();
    product.unit = data.value(QStringLiteral("unit")).toString();
    product.packageSize = data.value(QStringLiteral("packageSize")).toInt();
    product.active = data.value(QStringLiteral("active"), true).toBool();
    product.soldByWeight = data.value(QStringLiteral("soldByWeight"), false).toBool();
    product.packageName = data.value(QStringLiteral("packageName")).toString();
    product.piecesPerPackage = data.value(QStringLiteral("piecesPerPackage"),
                                          data.value(QStringLiteral("packageSize"), 1))
                                   .toInt();
    if (product.piecesPerPackage < 1) {
        product.piecesPerPackage = 1;
    }
    product.packageSize = product.piecesPerPackage;
    product.packageBarcode = data.value(QStringLiteral("packageBarcode")).toString();
    product.packageCostCents = data.value(QStringLiteral("packageCostCents")).toLongLong();
    product.palletBarcode = data.value(QStringLiteral("palletBarcode")).toString();
    product.piecesPerPallet = data.value(QStringLiteral("piecesPerPallet"), 1).toInt();
    if (product.piecesPerPallet < 1) {
        product.piecesPerPallet = 1;
    }
    product.isQuickItem = data.value(QStringLiteral("isQuickItem"), false).toBool();
    product.restockDays = data.value(QStringLiteral("restockDays"), 1).toInt();
    product.lastRestockedAt = data.value(QStringLiteral("lastRestockedAt")).toString();
    return product;
}

QJsonObject productToJson(const app::core::Product& product)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), product.id);
    obj.insert(QStringLiteral("barcode"), product.barcode);
    obj.insert(QStringLiteral("name"), product.name);
    obj.insert(QStringLiteral("costPriceCents"),
               static_cast<double>(product.costPriceCents));
    obj.insert(QStringLiteral("salePriceCents"),
               static_cast<double>(product.salePriceCents));
    obj.insert(QStringLiteral("quantity"), static_cast<double>(product.quantity));
    obj.insert(QStringLiteral("unit"), product.unit);
    obj.insert(QStringLiteral("packageSize"), product.packageSize);
    obj.insert(QStringLiteral("active"), product.active);
    obj.insert(QStringLiteral("soldByWeight"), product.soldByWeight);
    obj.insert(QStringLiteral("packageName"), product.packageName);
    obj.insert(QStringLiteral("piecesPerPackage"), product.piecesPerPackage);
    obj.insert(QStringLiteral("packageBarcode"), product.packageBarcode);
    obj.insert(QStringLiteral("packageCostCents"),
               static_cast<double>(product.packageCostCents));
    obj.insert(QStringLiteral("palletBarcode"), product.palletBarcode);
    obj.insert(QStringLiteral("piecesPerPallet"), product.piecesPerPallet);
    obj.insert(QStringLiteral("isQuickItem"), product.isQuickItem);
    obj.insert(QStringLiteral("restockDays"), product.restockDays);
    obj.insert(QStringLiteral("lastRestockedAt"), product.lastRestockedAt);
    return obj;
}

// A queued sale whose lines still point at a phone-local product cannot be
// drained: the PC has no row for that id yet. The product push has to finish
// (and rewrite the payload) first, otherwise the PC would reject the sale as an
// unknown product and the op would be marked permanently failed.
bool hasPendingOpWithNegativeProductId(app::data::Database& db)
{
    const std::vector<app::core::SyncOutboxEntry> pending =
        app::data::SyncOutboxRepository(db).findPending(1000);
    for (const app::core::SyncOutboxEntry& entry : pending) {
        for (const app::core::SyncItem& item : entry.op.items) {
            if (item.productId <= 0) {
                return true;
            }
        }
    }
    return false;
}

// A CustomerDebt/CustomerPayment op carries the customer id in entityId. A
// negative value is a phone-created customer; it must be pushed and remapped
// before the op is allowed onto the wire.
bool hasPendingOpWithNegativeCustomerId(app::data::Database& db)
{
    const std::vector<app::core::SyncOutboxEntry> pending =
        app::data::SyncOutboxRepository(db).findPending(1000);
    for (const app::core::SyncOutboxEntry& entry : pending) {
        const app::core::SyncOpType type = entry.op.type;
        if ((type == app::core::SyncOpType::CustomerDebt
             || type == app::core::SyncOpType::CustomerPayment)
            && entry.op.entityId <= 0) {
            return true;
        }
    }
    return false;
}

bool rewritePendingOutboxCustomerIds(app::data::Database& db,
                                     const QHash<int, int>& idMap)
{
    if (idMap.isEmpty()) {
        return true;
    }

    QVector<QPair<int, QByteArray>> rows;
    {
        QSqlQuery select(db.handle());
        if (!select.exec(QStringLiteral(
                "SELECT id, op_json FROM sync_outbox WHERE status = 'pending'"))) {
            return false;
        }
        while (select.next()) {
            rows.append(qMakePair(select.value(0).toInt(), select.value(1).toByteArray()));
        }
    }

    for (const auto& row : rows) {
        const QJsonDocument doc = QJsonDocument::fromJson(row.second);
        if (!doc.isObject()) {
            continue;
        }
        QJsonObject op = doc.object();
        const int type = op.value(QStringLiteral("type")).toInt();
        if (type != static_cast<int>(app::core::SyncOpType::CustomerDebt)
            && type != static_cast<int>(app::core::SyncOpType::CustomerPayment)) {
            continue;
        }
        const int oldCustomerId = op.value(QStringLiteral("entityId")).toInt();
        const auto mapped = idMap.constFind(oldCustomerId);
        if (mapped == idMap.constEnd() || mapped.value() <= 0) {
            continue;
        }
        op.insert(QStringLiteral("entityId"), mapped.value());
        QSqlQuery update(db.handle());
        update.prepare(QStringLiteral("UPDATE sync_outbox SET op_json = ? WHERE id = ?"));
        update.addBindValue(QJsonDocument(op).toJson(QJsonDocument::Compact));
        update.addBindValue(row.first);
        if (!update.exec()) {
            return false;
        }
    }
    return true;
}

bool rewritePendingOutboxProductIds(app::data::Database& db,
                                    const QHash<int, int>& idMap)
{
    if (idMap.isEmpty()) {
        return true;
    }

    QVector<QPair<int, QByteArray>> rows;
    {
        QSqlQuery select(db.handle());
        if (!select.exec(QStringLiteral(
                "SELECT id, op_json FROM sync_outbox WHERE status = 'pending'"))) {
            return false;
        }
        while (select.next()) {
            rows.append(qMakePair(select.value(0).toInt(), select.value(1).toByteArray()));
        }
    }

    for (const auto& row : rows) {
        const QJsonDocument doc = QJsonDocument::fromJson(row.second);
        if (!doc.isObject()) {
            continue;
        }
        QJsonObject op = doc.object();
        QJsonArray items = op.value(QStringLiteral("items")).toArray();
        bool changed = false;
        for (int i = 0; i < items.size(); ++i) {
            QJsonObject item = items.at(i).toObject();
            const int productId = item.value(QStringLiteral("productId")).toInt();
            const auto mapped = idMap.constFind(productId);
            if (mapped != idMap.constEnd() && mapped.value() > 0) {
                item.insert(QStringLiteral("productId"), mapped.value());
                items[i] = item;
                changed = true;
            }
        }
        if (!changed) {
            continue;
        }
        op.insert(QStringLiteral("items"), items);
        QSqlQuery update(db.handle());
        update.prepare(QStringLiteral(
            "UPDATE sync_outbox SET op_json = ? WHERE id = ?"));
        update.addBindValue(QJsonDocument(op).toJson(QJsonDocument::Compact));
        update.addBindValue(row.first);
        if (!update.exec()) {
            return false;
        }
    }
    return true;
}

} // namespace

AndroidBackend::AndroidBackend(app::data::Database& db, QObject* parent)
    : QObject(parent)
    , m_db(db)
{
    m_barcodeScanner = std::make_unique<BarcodeScanner>();
    loadStoredConnection();
    // Mint (or read back) the stable id this device syncs under. Doing it here,
    // not at first sale, means the Réglages page has something to show before
    // the first sale and the id cannot drift between launches.
    m_deviceId = app::data::DeviceIdentity::ensure(m_db);
    refreshPendingCount();
    refreshLocalSales();
    refreshSupplierInvoices();
    refreshOccasions();
    refreshCustomers();
    refreshRecentPurchases();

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

    // syncNow() pushes products first. Continuing from the finished signal is
    // what keeps a queued sale of a phone-created product from reaching the PC
    // before that product's negative id has been remapped.
    connect(this, &AndroidBackend::productSyncFinished, this, [this](bool ok) {
        if (m_syncNowPending) {
            m_syncNowPending = false;
            // Customers come before the outbox drain so a debt against a
            // phone-created customer carries a PC id. If that push is still
            // running, flushOutbox defers the debt via the negative-customer
            // guard and customerSyncFinished retries it.
            syncCustomers();
            flushOutbox();
            syncProducts();
            syncOccasions();
            return;
        }
        // A standalone sale saved before its product reached the PC waits for
        // this remap. Once every queued line has a PC id, retry; a negative
        // customer is handled by the customer push next.
        if (ok) {
            refreshPendingCount();
            if (m_pendingCount > 0
                && !hasPendingOpWithNegativeProductId(m_db)) {
                scheduleFlush();
            }
        }
    });

    connect(this, &AndroidBackend::customerSyncFinished, this, [this](bool) {
        // Even a failed pull must not hold up sales that do not depend on a
        // customer. A debt still pointing at a negative customer keeps the
        // queue parked until the next successful push.
        refreshPendingCount();
        if (m_pendingCount > 0
            && !hasPendingOpWithNegativeCustomerId(m_db)) {
            scheduleFlush();
        }
    });
}

AndroidBackend::~AndroidBackend()
{
    if (m_barcodeScanner) {
        m_barcodeScanner->stop();
    }
    if (m_flushThread != nullptr) {
        m_flushThread->wait();
    }
}

QVariantList AndroidBackend::products() const
{
    return m_cache;
}

int AndroidBackend::unsyncedProductCount() const
{
    QSet<int> dirty = readDirtyProductIds(m_db);
    int count = 0;
    const std::vector<app::core::Product> products =
        app::data::ProductRepository(m_db).findAll(
            app::data::ProductRepository::Visibility::All);
    for (const app::core::Product& product : products) {
        if (product.id < 0) {
            ++count;
            // A staged row is already counted; do not count its dirty marker
            // again as a second, distinct product.
            dirty.remove(product.id);
        }
    }
    return count + dirty.size();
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
    m_printerAddress = settings.value(kPrinterAddressSetting).value_or(QString());
    m_printerName = settings.value(kPrinterNameSetting).value_or(QString());
    if (m_printerName.trimmed().isEmpty()) {
        m_printerName = m_printerAddress;
    }
    m_customerBalanceBase.clear();
    readCustomerBalances(m_db, m_customerBalanceBase);
    // New installs default to false. An install upgraded from an older build
    // that already had a PC URL is treated as completed, so the welcome screen
    // does not interrupt a shop that is already paired.
    const auto setupChoice = settings.value(kSetupCompletedSetting);
    m_setupCompleted = setupChoice.has_value()
        ? (*setupChoice == QStringLiteral("1"))
        : !m_serverUrl.isEmpty();
}

void AndroidBackend::completeSetup(bool standaloneMode)
{
    app::data::SettingRepository settings(m_db);
    settings.set(kSetupCompletedSetting, QStringLiteral("1"));

    if (standaloneMode) {
        // Empty URL is the single switch the QML pages read to hide every
        // sync/pull/push control. The sync key is kept in case the owner later
        // re-enables a PC connection from Settings.
        setServerUrl(QString());
    }

    if (m_setupCompleted) {
        return;
    }
    m_setupCompleted = true;
    emit setupCompletedChanged();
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

    // A sale of a phone-created product, or a debt against a phone-created
    // customer, carries a negative id until the relevant push remaps it. Push
    // first and leave the queue untouched; the finished handlers retry once the
    // payload is safe.
    const bool negativeProducts = hasPendingOpWithNegativeProductId(m_db);
    const bool negativeCustomers = hasPendingOpWithNegativeCustomerId(m_db);
    if (m_productSyncRunning || m_customerSyncRunning) {
        // One push at a time: the running push's finished handler will retry
        // this drain. Products go first because a debt line can reference a
        // phone-created product as well as a phone-created customer.
        return;
    }
    if (negativeProducts) {
        emit syncStatusChanged(QStringLiteral("Sale pending: syncing products first"));
        syncProductsToPc();
        return;
    }
    if (negativeCustomers) {
        emit syncStatusChanged(QStringLiteral("Sale pending: syncing customers first"));
        syncCustomers();
        return;
    }

    setSyncing(true);

    // Draining is blocking (SyncClient waits on a reply), so it must not run on
    // the GUI thread: a paused or malicious PC would freeze QML inside the
    // nested event loop. The worker opens its own connection to the same device
    // database, which is what makes cross-thread SQLite use legal.
    const QString databasePath = m_db.filePath();
    const QByteArray hmacKey = m_syncKey.toUtf8();
    auto outcome = std::make_shared<FlushOutcome>();

    QThread* thread = QThread::create(
        [databasePath, endpoint, hmacKey, outcome]() {
            try {
                app::data::Database workerDb(databasePath,
                                             app::data::DatabaseMode::Device);
                app::network::SyncCoordinator coordinator(workerDb, endpoint,
                                                          hmacKey);
                // One batch at a time, never more than SyncClient's 50-op
                // ceiling. A batch that makes no progress stops the loop so a
                // dead LAN does not spin here.
                for (int round = 0; round < 20; ++round) {
                    const int before = coordinator.pendingCount();
                    if (before == 0) {
                        break;
                    }
                    const app::network::SyncDrainResult result =
                        coordinator.drainOnce();
                    outcome->attempted = true;
                    if (!result.attempted) {
                        break;
                    }
                    outcome->permanentFailed += result.permanentFailed;
                    if (result.permanentFailed > 0 && !result.message.isEmpty()) {
                        outcome->lastRejection = result.message;
                    }
                    if (!result.delivered
                        || result.errorClass
                               == app::network::SyncErrorClass::Network
                        || result.errorClass
                               == app::network::SyncErrorClass::Retry
                        || result.keptPending > 0) {
                        outcome->stopped = true;
                        outcome->stopMessage =
                            result.message.isEmpty()
                                ? QStringLiteral("network unavailable")
                                : result.message;
                        break;
                    }
                    if (coordinator.pendingCount() >= before) {
                        break;
                    }
                }
            } catch (const std::exception& error) {
                outcome->error = QString::fromUtf8(error.what());
            }
        });

    m_flushThread = thread;
    thread->setParent(this);
    connect(thread, &QThread::finished, this,
            [this, thread, outcome]() {
                m_flushThread = nullptr;
                thread->deleteLater();

                if (!outcome->error.isEmpty()) {
                    setLastError(outcome->error);
                    emit syncStatusChanged(
                        QStringLiteral("Sale pending: %1").arg(outcome->error));
                }
                if (outcome->stopped) {
                    setLastError(outcome->stopMessage);
                    emit syncStatusChanged(QStringLiteral("Sale pending: %1")
                                               .arg(outcome->stopMessage));
                }

                refreshPendingCount();
                if (outcome->permanentFailed > 0) {
                    setLastError(outcome->lastRejection.isEmpty()
                                     ? QStringLiteral("the server rejected a sale")
                                     : outcome->lastRejection);
                    emit syncStatusChanged(
                        QStringLiteral("Sale rejected: %1").arg(m_lastError));
                } else if (outcome->error.isEmpty() && !outcome->stopped
                           && m_pendingCount == 0) {
                    setLastError(QString());
                    emit syncStatusChanged(QStringLiteral("Sales synced."));
                }
                setSyncing(false);
            });
    thread->start();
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
        row.insert(QStringLiteral("costPriceCents"),
                   QVariant::fromValue(static_cast<qlonglong>(product.costPriceCents)));
        row.insert(QStringLiteral("effectivePriceCents"),
                   QVariant::fromValue(static_cast<qlonglong>(effectiveCents)));
        row.insert(QStringLiteral("hasOffer"), hasOffer);
        row.insert(QStringLiteral("bonusPieces"),
                   QVariant::fromValue(static_cast<qlonglong>(bonusPieces)));
        row.insert(QStringLiteral("quantity"),
                   QVariant::fromValue(static_cast<qlonglong>(product.quantity)));
        row.insert(QStringLiteral("soldByWeight"), product.soldByWeight);
        row.insert(QStringLiteral("unit"), product.unit);
        row.insert(QStringLiteral("packageSize"), product.packageSize);
        row.insert(QStringLiteral("active"), product.active);
        row.insert(QStringLiteral("packageName"), product.packageName);
        row.insert(QStringLiteral("piecesPerPackage"), product.piecesPerPackage);
        row.insert(QStringLiteral("packageBarcode"), product.packageBarcode);
        row.insert(QStringLiteral("packageCostCents"),
                   QVariant::fromValue(static_cast<qlonglong>(product.packageCostCents)));
        row.insert(QStringLiteral("palletBarcode"), product.palletBarcode);
        row.insert(QStringLiteral("piecesPerPallet"), product.piecesPerPallet);
        row.insert(QStringLiteral("isQuickItem"), product.isQuickItem);
        row.insert(QStringLiteral("restockDays"), product.restockDays);
        row.insert(QStringLiteral("lastRestockedAt"), product.lastRestockedAt);
        rows.append(row);
    }

    m_cache = rows;
    emit productsChanged();
}

bool AndroidBackend::saveProduct(const QVariantMap& productData)
{
    setLastError(QString());
    app::core::Product product = productFromMap(productData);
    if (product.name.isEmpty()) {
        setLastError(QStringLiteral("product name is required"));
        return false;
    }

    app::data::ProductRepository repo(m_db);
    const int requestedId = product.id;
    if (requestedId == 0) {
        product.id = 0;
        const long long opening = qMax<long long>(0, product.quantity);
        const int newId = repo.insertWithNegativeId(product);
        if (newId == 0) {
            setLastError(m_db.lastError().isEmpty() ? QStringLiteral("product insert failed")
                                                    : m_db.lastError());
            return false;
        }
        if (opening > 0) {
            repo.adjustStock(newId, opening, QStringLiteral("opening"));
            if (!m_db.lastError().isEmpty()) {
                setLastError(m_db.lastError());
                return false;
            }
        }
        markProductDirty(m_db, newId);
        refresh();
        return true;
    }

    const auto current = repo.findById(requestedId);
    if (!current.has_value()) {
        setLastError(QStringLiteral("product %1 is not on this phone").arg(requestedId));
        return false;
    }
    product.id = requestedId;
    if (!repo.update(product)) {
        setLastError(m_db.lastError().isEmpty() ? QStringLiteral("product update failed")
                                                : m_db.lastError());
        return false;
    }
    if (productData.contains(QStringLiteral("quantity"))) {
        const long long delta = product.quantity - current->quantity;
        if (delta != 0) {
            repo.adjustStock(requestedId, delta, QStringLiteral("product edit"));
            if (!m_db.lastError().isEmpty()) {
                setLastError(m_db.lastError());
                return false;
            }
        }
    }
    markProductDirty(m_db, requestedId);
    refresh();
    return true;
}

bool AndroidBackend::adjustStock(int productId, long long delta, const QString& reason)
{
    setLastError(QString());
    app::data::ProductRepository repo(m_db);
    if (!repo.findById(productId).has_value()) {
        setLastError(QStringLiteral("product %1 is not on this phone").arg(productId));
        return false;
    }
    if (delta == 0) {
        return true;
    }
    repo.adjustStock(productId, delta,
                     reason.trimmed().isEmpty() ? QStringLiteral("phone stock") : reason);
    if (!m_db.lastError().isEmpty()) {
        setLastError(m_db.lastError());
        return false;
    }
    markProductDirty(m_db, productId);
    refresh();
    return true;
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
    const QByteArray signaturePrefix =
        (fromStr + QLatin1Char('|') + toStr + QLatin1Char('|')).toUtf8();

    QUrl url(normalizedBase(m_serverUrl) + QStringLiteral("/api/sales"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("from"), fromStr);
    query.addQueryItem(QStringLiteral("to"), toStr);
    url.setQuery(query);

    m_loadingStoreSales = true;
    emit loadingStoreSalesChanged();

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setTransferTimeout(kNetworkTimeoutMs);
    signGetRequest(request, signaturePrefix, m_syncKey.toUtf8());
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
        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            setLastError(QStringLiteral("invalid server response signature"));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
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
    request.setTransferTimeout(kNetworkTimeoutMs);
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
                    QByteArray responseBody;
                    if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
                        invoices.updateStatus(uuid, QStringLiteral("pending"));
                        refreshSupplierInvoices();
                        setLastError(
                            QStringLiteral("invalid server response signature"));
                        emit syncStatusChanged(
                            QStringLiteral("Facture en attente du PC"));
                        emit supplierInvoiceUploadFinished(
                            uuid, QStringLiteral("pending"));
                        return;
                    }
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

void AndroidBackend::startBarcodeScan(QObject* videoSink)
{
    if (!m_barcodeScanner) {
        return;
    }
    m_barcodeScanner->start(videoSink, [this](const QString& text) {
        emit barcodeDetected(text);
    });
}

void AndroidBackend::stopBarcodeScan()
{
    if (m_barcodeScanner) {
        m_barcodeScanner->stop();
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

bool AndroidBackend::printerConnected() const
{
#ifdef Q_OS_ANDROID
    return m_printerSocket != nullptr
        && m_printerSocket->state() == QBluetoothSocket::SocketState::ConnectedState;
#else
    return false;
#endif
}

void AndroidBackend::setPrinterStatus(const QString& status)
{
    if (m_printerStatus == status) {
        return;
    }
    m_printerStatus = status;
    emit printerStatusChanged(m_printerStatus);
}

void AndroidBackend::requestBluetoothPermission(std::function<void()> onGranted)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    QCoreApplication* application = QCoreApplication::instance();
    if (application == nullptr) {
        setPrinterStatus(QStringLiteral("Bluetooth indisponible"));
        return;
    }
    const QBluetoothPermission permission;
    if (application->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        onGranted();
        return;
    }
    application->requestPermission(
        permission, this, [this, onGranted](const QPermission& result) {
            if (result.status() != Qt::PermissionStatus::Granted) {
                setPrinterStatus(QStringLiteral("Permission Bluetooth refusée"));
                emit printersFound(QVariantList{});
                return;
            }
            onGranted();
        });
#else
    Q_UNUSED(onGranted);
    setPrinterStatus(
        QStringLiteral("Impression Bluetooth disponible uniquement sur Android"));
    emit printersFound(QVariantList{});
#endif
}

void AndroidBackend::scanPrinters()
{
    requestBluetoothPermission([this]() { startPrinterScan(); });
}

void AndroidBackend::startPrinterScan()
{
#ifdef Q_OS_ANDROID
    QBluetoothLocalDevice local;
    if (!local.isValid()) {
        m_foundPrinters.clear();
        emit foundPrintersChanged();
        emit printersFound(m_foundPrinters);
        setPrinterStatus(QStringLiteral("Aucun adaptateur Bluetooth"));
        return;
    }
    if (local.hostMode() == QBluetoothLocalDevice::HostPoweredOff) {
        m_foundPrinters.clear();
        emit foundPrintersChanged();
        emit printersFound(m_foundPrinters);
        setPrinterStatus(
            QStringLiteral("Activez le Bluetooth pour rechercher une imprimante"));
        return;
    }

    m_foundPrinters.clear();
    // Devices already connected to this phone are the ones most likely to be
    // the shop's printer, so they are listed immediately while the scan runs.
    for (const QBluetoothAddress& address : local.connectedDevices()) {
        addFoundPrinter(address.toString(), QString());
    }
    emit foundPrintersChanged();
    emit printersFound(m_foundPrinters);

    if (m_discoveryAgent == nullptr) {
        m_discoveryAgent = new QBluetoothDeviceDiscoveryAgent(this);
        connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered,
                this, [this](const QBluetoothDeviceInfo& info) {
                    addFoundPrinter(info.address().toString(), info.name());
                });
        connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::finished, this,
                [this]() {
                    emit foundPrintersChanged();
                    emit printersFound(m_foundPrinters);
                    setPrinterStatus(
                        m_foundPrinters.isEmpty()
                            ? QStringLiteral("Aucune imprimante trouvée. Vérifiez qu'elle est allumée et appairée.")
                            : QStringLiteral("Recherche terminée"));
                });
        connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::errorOccurred,
                this, [this](QBluetoothDeviceDiscoveryAgent::Error) {
                    setPrinterStatus(QStringLiteral("Recherche Bluetooth échouée: %1")
                                         .arg(m_discoveryAgent != nullptr
                                                  ? m_discoveryAgent->errorString()
                                                  : QStringLiteral("inconnue")));
                });
    }
    if (m_discoveryAgent->isActive()) {
        m_discoveryAgent->stop();
    }
    setPrinterStatus(QStringLiteral("Recherche d'imprimantes…"));
    m_discoveryAgent->start(QBluetoothDeviceDiscoveryAgent::ClassicMethod);
#else
    setPrinterStatus(
        QStringLiteral("Impression Bluetooth disponible uniquement sur Android"));
    emit printersFound(QVariantList{});
#endif
}

void AndroidBackend::addFoundPrinter(const QString& address, const QString& name)
{
    if (address.trimmed().isEmpty()) {
        return;
    }
    const QString displayName = name.trimmed().isEmpty() ? address : name.trimmed();
    for (int i = 0; i < m_foundPrinters.size(); ++i) {
        QVariantMap existing = m_foundPrinters.at(i).toMap();
        if (existing.value(QStringLiteral("address")).toString() != address) {
            continue;
        }
        // Discovery often reports a paired device first by address and then
        // again with its advertised name; upgrade the row instead of duplicating.
        if (existing.value(QStringLiteral("name")).toString() == address
            && displayName != address) {
            existing.insert(QStringLiteral("name"), displayName);
            m_foundPrinters[i] = existing;
            emit foundPrintersChanged();
            emit printersFound(m_foundPrinters);
        }
        return;
    }
    QVariantMap printer;
    printer.insert(QStringLiteral("name"), displayName);
    printer.insert(QStringLiteral("address"), address);
    m_foundPrinters.append(printer);
    emit foundPrintersChanged();
    emit printersFound(m_foundPrinters);
}

void AndroidBackend::connectToPrinter(const QString& address)
{
    const QString trimmed = address.trimmed();
    if (trimmed.isEmpty()) {
        setPrinterStatus(QStringLiteral("Adresse d'imprimante invalide"));
        return;
    }
    requestBluetoothPermission(
        [this, trimmed]() { connectToPrinterNow(trimmed); });
}

void AndroidBackend::connectToPrinterNow(const QString& address)
{
#ifdef Q_OS_ANDROID
    const QBluetoothAddress bluetoothAddress(address);
    if (bluetoothAddress.isNull()) {
        setPrinterStatus(QStringLiteral("Adresse Bluetooth invalide"));
        return;
    }
    ensurePrinterSocket();
    if (m_printerSocket == nullptr) {
        setPrinterStatus(QStringLiteral("Impossible de créer le socket Bluetooth"));
        return;
    }
    if (m_printerSocket->state() != QBluetoothSocket::SocketState::UnconnectedState) {
        m_printerSocket->abort();
    }

    m_printerAddress = address;
    QString name = address;
    for (const QVariant& value : m_foundPrinters) {
        const QVariantMap printer = value.toMap();
        if (printer.value(QStringLiteral("address")).toString() == address) {
            name = printer.value(QStringLiteral("name")).toString();
            break;
        }
    }
    m_printerName = name;
    emit printerChanged();
    setPrinterStatus(QStringLiteral("Connexion à %1…").arg(name));
    m_printerSocket->connectToService(
        bluetoothAddress,
        QBluetoothUuid(QStringLiteral(
            "00001101-0000-1000-8000-00805F9B34FB")));
#else
    Q_UNUSED(address);
    setPrinterStatus(
        QStringLiteral("Impression Bluetooth disponible uniquement sur Android"));
#endif
}

void AndroidBackend::ensurePrinterSocket()
{
#ifdef Q_OS_ANDROID
    if (m_printerSocket != nullptr) {
        return;
    }
    m_printerSocket =
        new QBluetoothSocket(QBluetoothServiceInfo::RfcommProtocol, this);
    connect(m_printerSocket, &QBluetoothSocket::connected, this, [this]() {
        app::data::SettingRepository settings(m_db);
        settings.set(kPrinterAddressSetting, m_printerAddress);
        settings.set(kPrinterNameSetting, m_printerName);
        emit printerChanged();
        setPrinterStatus(QStringLiteral("Imprimante connectée"));
        if (!m_pendingReceipt.isEmpty()) {
            writePendingReceipt();
        }
    });
    connect(m_printerSocket, &QBluetoothSocket::disconnected, this, [this]() {
        emit printerChanged();
        if (m_printing) {
            m_printing = false;
            setPrinterStatus(QStringLiteral("Connexion à l'imprimante perdue"));
        } else {
            setPrinterStatus(QStringLiteral("Imprimante déconnectée"));
        }
    });
    connect(m_printerSocket, &QBluetoothSocket::errorOccurred, this,
            [this](QBluetoothSocket::SocketError) {
                m_printing = false;
                m_pendingReceipt.clear();
                emit printerChanged();
                setPrinterStatus(QStringLiteral("Erreur imprimante: %1")
                                     .arg(m_printerSocket != nullptr
                                              ? m_printerSocket->errorString()
                                              : QStringLiteral("inconnue")));
            });
    connect(m_printerSocket, &QBluetoothSocket::bytesWritten, this,
            [this](qint64) {
                if (m_printing && m_printerSocket != nullptr
                    && m_printerSocket->bytesToWrite() == 0) {
                    m_printing = false;
                    setPrinterStatus(QStringLiteral("Ticket imprimé"));
                }
            });
#endif
}

void AndroidBackend::printReceipt(int saleId)
{
    if (saleId <= 0) {
        setPrinterStatus(QStringLiteral("Ticket introuvable"));
        return;
    }
    const std::optional<app::core::Sale> sale =
        app::data::SaleRepository(m_db).findById(saleId);
    if (!sale.has_value()) {
        setPrinterStatus(QStringLiteral("Ticket introuvable"));
        return;
    }

    QVector<app::android::ReceiptLine> lines;
    app::data::ProductRepository products(m_db);
    for (const app::core::SaleItem& item :
         app::data::SaleItemRepository(m_db).findBySaleId(saleId)) {
        const std::optional<app::core::Product> product =
            products.findById(item.productId);
        app::android::ReceiptLine line;
        line.name = product.has_value()
                        ? product->name
                        : QStringLiteral("Article #%1").arg(item.productId);
        line.quantity = item.quantity;
        line.unitPriceCents = item.unitPriceCents;
        line.unitKind = item.unitKind;
        line.lineTotalCents =
            item.unitKind == QLatin1String("weight")
                ? item.unitPriceCents * item.quantity / 1000
                : item.unitPriceCents * item.quantity;
        lines.append(line);
    }

    m_pendingReceipt = app::android::formatEscPosReceipt(
        sale->receiptNumber, sale->createdAt, lines, sale->totalCents,
        QStringLiteral("Merci de votre visite"));
    m_pendingPrintSaleId = saleId;

#ifdef Q_OS_ANDROID
    if (m_printerAddress.trimmed().isEmpty()) {
        m_pendingReceipt.clear();
        m_pendingPrintSaleId = 0;
        setPrinterStatus(QStringLiteral(
            "Aucune imprimante configurée. Choisissez-en une dans Réglages."));
        return;
    }
    if (printerConnected()) {
        writePendingReceipt();
    } else {
        setPrinterStatus(QStringLiteral("Connexion à l'imprimante…"));
        // Goes through the public method so a restarted app re-requests the
        // Android 12 Bluetooth permission before touching the socket.
        connectToPrinter(m_printerAddress);
    }
#else
    m_pendingReceipt.clear();
    m_pendingPrintSaleId = 0;
    setPrinterStatus(
        QStringLiteral("Impression Bluetooth disponible uniquement sur Android"));
#endif
}

void AndroidBackend::writePendingReceipt()
{
#ifdef Q_OS_ANDROID
    if (m_printerSocket == nullptr
        || m_printerSocket->state() != QBluetoothSocket::SocketState::ConnectedState
        || m_pendingReceipt.isEmpty()) {
        return;
    }
    const QByteArray payload = m_pendingReceipt;
    m_pendingReceipt.clear();
    m_printing = true;
    setPrinterStatus(QStringLiteral("Impression en cours…"));

    qint64 offset = 0;
    while (offset < payload.size()) {
        const qint64 written = m_printerSocket->write(
            payload.constData() + offset, payload.size() - offset);
        if (written <= 0) {
            m_printing = false;
            setPrinterStatus(QStringLiteral("Échec de l'impression: %1")
                                 .arg(m_printerSocket->errorString()));
            return;
        }
        offset += written;
    }
    m_pendingPrintSaleId = 0;

    // Safety net: bytesWritten normally arrives once the RFCOMM buffer drains.
    // If the platform reports no further writes, do not leave the UI saying
    // "Impression en cours…" forever.
    QTimer::singleShot(3000, this, [this]() {
        if (m_printing && m_printerSocket != nullptr
            && m_printerSocket->bytesToWrite() == 0) {
            m_printing = false;
            setPrinterStatus(QStringLiteral("Ticket imprimé"));
        }
    });
#endif
}

void AndroidBackend::disconnectPrinter()
{
#ifdef Q_OS_ANDROID
    if (m_printerSocket != nullptr
        && m_printerSocket->state() != QBluetoothSocket::SocketState::UnconnectedState) {
        m_printerSocket->disconnectFromService();
    }
#endif
    m_pendingReceipt.clear();
    m_pendingPrintSaleId = 0;
    m_printing = false;
    setPrinterStatus(QStringLiteral("Imprimante déconnectée"));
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
    request.setTransferTimeout(kNetworkTimeoutMs);
    signGetRequest(request, QByteArray(), m_syncKey.toUtf8());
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
        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            setLastError(QStringLiteral("invalid server response signature"));
            emit syncStatusChanged(
                QStringLiteral("Occasion sync failed: invalid server response signature"));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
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
    request.setTransferTimeout(kNetworkTimeoutMs);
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
        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            setLastError(QStringLiteral("invalid server response signature"));
            emit syncStatusChanged(
                QStringLiteral("Occasion sync failed: invalid server response signature"));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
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
    request.setTransferTimeout(kNetworkTimeoutMs);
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
        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            finish(false, QStringLiteral("invalid server response signature"));
            return;
        }
        finish(true, QStringLiteral("متصل ✓"));
    });
}

void AndroidBackend::refreshCustomers()
{
    QVariantList rows;
    app::data::CustomerRepository repo(m_db);
    for (const app::core::Customer& customer : repo.findAll()) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), customer.id);
        row.insert(QStringLiteral("name"), customer.name);
        row.insert(QStringLiteral("phone"), customer.phone);
        row.insert(QStringLiteral("openingBalanceCents"),
                   static_cast<qlonglong>(customer.openingBalanceCents));
        const long long balance = m_customerBalanceBase.contains(customer.id)
                                      ? m_customerBalanceBase.value(customer.id)
                                      : repo.balanceCentsFor(customer.id).value_or(0);
        row.insert(QStringLiteral("balanceCents"), static_cast<qlonglong>(balance));
        row.insert(QStringLiteral("active"), customer.active);
        rows.append(row);
    }
    m_customers = rows;
    emit customersChanged();
}

bool AndroidBackend::saveCustomer(const QVariantMap& customerData)
{
    setLastError(QString());
    app::core::Customer customer;
    customer.id = customerData.value(QStringLiteral("id")).toInt();
    customer.name = customerData.value(QStringLiteral("name")).toString().trimmed();
    customer.phone = customerData.value(QStringLiteral("phone")).toString().trimmed();
    customer.openingBalanceCents =
        customerData.value(QStringLiteral("openingBalanceCents")).toLongLong();
    customer.active = customerData.value(QStringLiteral("active"), true).toBool();

    if (customer.name.isEmpty()) {
        setLastError(QStringLiteral("customer name is required"));
        return false;
    }

    app::data::CustomerRepository repo(m_db);
    if (customer.id == 0) {
        if (repo.insertWithNegativeId(customer) == 0) {
            setLastError(m_db.lastError().isEmpty() ? QStringLiteral("customer insert failed")
                                                    : m_db.lastError());
            return false;
        }
    } else {
        if (!repo.findById(customer.id).has_value()) {
            setLastError(QStringLiteral("customer %1 is not on this phone").arg(customer.id));
            return false;
        }
        if (repo.save(customer) == 0) {
            setLastError(m_db.lastError().isEmpty() ? QStringLiteral("customer update failed")
                                                    : m_db.lastError());
            return false;
        }
        if (customer.id > 0) {
            markCustomerDirty(m_db, customer.id);
        }
    }

    refreshCustomers();
    return true;
}

bool AndroidBackend::sendDebtSale(const QVariantList& items, double totalAmount,
                                  int customerId)
{
    setLastError(QString());
    if (!std::isfinite(totalAmount)) {
        emit syncStatusChanged(QStringLiteral("Debt save failed: invalid total"));
        return false;
    }
    if (customerId == 0) {
        emit syncStatusChanged(QStringLiteral("Debt save failed: customer is required"));
        return false;
    }
    if (!app::data::CustomerRepository(m_db).findById(customerId).has_value()) {
        emit syncStatusChanged(QStringLiteral("Debt save failed: unknown customer"));
        return false;
    }
    if (items.isEmpty()) {
        emit syncStatusChanged(QStringLiteral("Debt save failed: no items"));
        return false;
    }

    QVector<app::core::SaleItem> saleItems;
    saleItems.reserve(items.size());
    for (const QVariant& value : items) {
        const QVariantMap row = value.toMap();
        app::core::SaleItem item;
        item.productId = row.value(QStringLiteral("productId")).toInt();
        if (item.productId == 0) {
            item.productId = row.value(QStringLiteral("id")).toInt();
        }
        item.quantity = row.value(QStringLiteral("quantity")).toLongLong();
        item.unitPriceCents = row.value(QStringLiteral("unitPriceCents")).toLongLong();
        item.unitKind = row.value(QStringLiteral("unitKind")).toString();
        item.piecesConsumed = row.value(QStringLiteral("piecesConsumed")).toLongLong();

        // Negative ids are phone-local products/customers; the remap rewrites
        // both the row and the queued debt before the PC sees it.
        if (item.productId == 0 || item.quantity <= 0 || item.unitPriceCents < 0) {
            emit syncStatusChanged(QStringLiteral("Debt save failed: invalid item"));
            return false;
        }
        saleItems.append(item);
    }

    app::data::DeviceLedgerService ledger(m_db);
    const app::data::DeviceOpResult saved =
        ledger.recordCustomerDebt(customerId, saleItems, /*adjustmentCents=*/0);
    if (!saved.ok) {
        setLastError(saved.error);
        emit syncStatusChanged(QStringLiteral("Debt save failed: %1").arg(saved.error));
        return false;
    }

    if (m_customerBalanceBase.contains(customerId)) {
        m_customerBalanceBase[customerId] += saved.totalCents;
        writeCustomerBalances(m_db, m_customerBalanceBase);
    }
    refreshCustomers();
    refreshPendingCount();
    emit syncStatusChanged(QStringLiteral("Debt saved locally (#%1)").arg(saved.entityId));
    scheduleFlush();
    return true;
}

bool AndroidBackend::recordPurchase(int productId, long long piecesConsumed,
                                    double totalCost)
{
    setLastError(QString());
    if (productId == 0 || piecesConsumed <= 0) {
        setLastError(QStringLiteral("invalid purchase line"));
        emit syncStatusChanged(QStringLiteral("Achat refusé : ligne invalide"));
        return false;
    }
    if (!std::isfinite(totalCost) || totalCost < 0.0
        || totalCost > static_cast<double>(std::numeric_limits<long long>::max()) / 100.0) {
        setLastError(QStringLiteral("invalid purchase total"));
        emit syncStatusChanged(QStringLiteral("Achat refusé : coût invalide"));
        return false;
    }
    const long long totalCostCents = std::llround(totalCost * 100.0);

    app::data::DeviceLedgerService ledger(m_db);
    const app::data::DeviceOpResult saved =
        ledger.recordPurchase(productId, piecesConsumed, totalCostCents);
    if (!saved.ok) {
        setLastError(saved.error);
        emit syncStatusChanged(QStringLiteral("Achat échoué : %1").arg(saved.error));
        return false;
    }

    refresh();
    refreshRecentPurchases();
    refreshPendingCount();
    emit syncStatusChanged(QStringLiteral("Achat enregistré (#%1)").arg(saved.entityId));
    scheduleFlush();
    return true;
}

void AndroidBackend::refreshRecentPurchases()
{
    QVariantList rows;
    app::data::SupplierRepository suppliers(m_db);
    QHash<int, QString> supplierNames;
    const auto records = app::data::PurchaseRepository(m_db).findAll();
    for (const app::core::Purchase& purchase : records) {
        if (rows.size() >= 50) {
            break;
        }
        const auto items =
            app::data::PurchaseItemRepository(m_db).findByPurchase(purchase.id);
        long long pieces = 0;
        QString productName;
        for (const app::core::PurchaseItem& item : items) {
            pieces += item.piecesReceived > 0 ? item.piecesReceived : item.quantity;
            if (productName.isEmpty()) {
                productName = item.description;
            }
        }
        if (productName.isEmpty()) {
            productName = QStringLiteral("—");
        }
        if (!supplierNames.contains(purchase.supplierId)) {
            const auto supplier = suppliers.findById(purchase.supplierId);
            supplierNames.insert(purchase.supplierId,
                                 supplier.has_value() ? supplier->name : QString());
        }
        QVariantMap row;
        row.insert(QStringLiteral("id"), purchase.id);
        row.insert(QStringLiteral("date"), purchase.purchasedAt);
        row.insert(QStringLiteral("productName"), productName);
        row.insert(QStringLiteral("supplierName"), supplierNames.value(purchase.supplierId));
        row.insert(QStringLiteral("pieces"), QVariant::fromValue(pieces));
        row.insert(QStringLiteral("totalCents"),
                   QVariant::fromValue(purchase.totalCents));
        rows.append(row);
    }
    m_recentPurchases = rows;
    emit purchasesChanged();
}

void AndroidBackend::syncCustomers()
{
    setLastError(QString());
    if (m_customerSyncRunning) {
        emit customerSyncFinished(false);
        return;
    }
    const QString base = normalizedBase(m_serverUrl);
    if (base.isEmpty() || m_syncKey.isEmpty()) {
        setLastError(QStringLiteral("connection not configured"));
        emit syncStatusChanged(
            QStringLiteral("Customer sync failed: connection not configured"));
        emit customerSyncFinished(false);
        return;
    }

    m_customerSyncRunning = true;

    const QSet<int> dirty = readDirtyCustomerIds(m_db);
    QSet<int> sentIds;
    QJsonArray payload;
    app::data::CustomerRepository repo(m_db);
    for (const app::core::Customer& customer : repo.findAll()) {
        if (customer.id >= 0 && !dirty.contains(customer.id)) {
            continue;
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), customer.id);
        obj.insert(QStringLiteral("name"), customer.name);
        obj.insert(QStringLiteral("phone"), customer.phone);
        obj.insert(QStringLiteral("openingBalanceCents"),
                   static_cast<double>(customer.openingBalanceCents));
        obj.insert(QStringLiteral("active"), customer.active);
        payload.append(obj);
        sentIds.insert(customer.id);
    }

    if (payload.isEmpty()) {
        pullCustomers();
        return;
    }

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    const QUrl url(base + QStringLiteral("/api/customers/sync"));
    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QNetworkRequest request(url);
    request.setTransferTimeout(kNetworkTimeoutMs);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader(
        "X-Mahali-Signature",
        app::network::SyncProtocol::hmacSha256(body, m_syncKey.toUtf8()).toHex());
    QNetworkReply* reply = manager->post(request, body);

    const auto fail = [this](const QString& message) {
        setLastError(message);
        m_customerSyncRunning = false;
        emit syncStatusChanged(
            QStringLiteral("Customer sync failed: %1").arg(message));
        emit customerSyncFinished(false);
    };

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, manager, sentIds, fail]() {
                reply->deleteLater();
                manager->deleteLater();

                if (reply->error() != QNetworkReply::NoError) {
                    fail(reply->errorString());
                    return;
                }
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()
                    != 200) {
                    fail(QStringLiteral("HTTP %1")
                             .arg(reply->attribute(
                                      QNetworkRequest::HttpStatusCodeAttribute)
                                      .toInt()));
                    return;
                }

                QByteArray responseBody;
                if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
                    fail(QStringLiteral("invalid server response signature"));
                    return;
                }
                const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
                if (!doc.isObject()
                    || !doc.object().value(QStringLiteral("ok")).toBool()) {
                    fail(QStringLiteral("customer push rejected"));
                    return;
                }

                const QJsonObject responseMap =
                    doc.object().value(QStringLiteral("customerIdMap")).toObject();
                QHash<int, int> idMap;
                for (auto it = responseMap.begin(); it != responseMap.end(); ++it) {
                    bool oldOk = false;
                    const int oldId = it.key().toInt(&oldOk);
                    const int newId = it.value().toInt();
                    if (oldOk && newId > 0 && oldId != newId) {
                        idMap.insert(oldId, newId);
                    }
                }

                if (!m_db.beginWriteTransaction()) {
                    fail(m_db.lastError());
                    return;
                }

                app::data::CustomerRepository customerRepo(m_db);
                for (auto it = idMap.begin(); it != idMap.end(); ++it) {
                    if (!customerRepo.remapId(it.key(), it.value())) {
                        const QString error =
                            m_db.lastError().isEmpty()
                                ? QStringLiteral("customer id remap failed")
                                : m_db.lastError();
                        m_db.rollback();
                        fail(error);
                        return;
                    }
                }

                if (!rewritePendingOutboxCustomerIds(m_db, idMap)) {
                    const QString error =
                        m_db.lastError().isEmpty()
                            ? QStringLiteral("debt queue remap failed")
                            : m_db.lastError();
                    m_db.rollback();
                    fail(error);
                    return;
                }

                QSet<int> remaining = readDirtyCustomerIds(m_db);
                for (int sentId : sentIds) {
                    remaining.remove(sentId);
                    const auto mapped = idMap.constFind(sentId);
                    if (mapped != idMap.constEnd()) {
                        remaining.remove(mapped.value());
                    }
                }
                writeDirtyCustomerIds(m_db, remaining);

                if (!m_db.commit()) {
                    const QString error = m_db.lastError();
                    m_db.rollback();
                    fail(error);
                    return;
                }

                refreshCustomers();
                pullCustomers();
            });
}

void AndroidBackend::pullCustomers()
{
    const QString base = normalizedBase(m_serverUrl);
    if (base.isEmpty() || m_syncKey.isEmpty()) {
        setLastError(QStringLiteral("connection not configured"));
        m_customerSyncRunning = false;
        emit syncStatusChanged(
            QStringLiteral("Customer sync failed: connection not configured"));
        emit customerSyncFinished(false);
        return;
    }

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    const QUrl url(base + QStringLiteral("/api/customers"));
    QNetworkRequest request(url);
    request.setTransferTimeout(kNetworkTimeoutMs);
    signGetRequest(request, QByteArray(), m_syncKey.toUtf8());
    QNetworkReply* reply = manager->get(request);

    const auto fail = [this](const QString& message) {
        setLastError(message);
        m_customerSyncRunning = false;
        emit syncStatusChanged(
            QStringLiteral("Customer sync failed: %1").arg(message));
        emit customerSyncFinished(false);
    };

    connect(reply, &QNetworkReply::finished, this, [this, reply, manager, fail]() {
        reply->deleteLater();
        manager->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            fail(reply->errorString());
            return;
        }
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            fail(QStringLiteral("HTTP %1")
                     .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()));
            return;
        }

        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            fail(QStringLiteral("invalid server response signature"));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
        QJsonArray customers;
        if (doc.isArray()) {
            customers = doc.array();
        } else if (doc.isObject()
                   && doc.object().value(QStringLiteral("customers")).isArray()) {
            customers = doc.object().value(QStringLiteral("customers")).toArray();
        } else {
            fail(QStringLiteral("invalid customer response"));
            return;
        }

        if (!m_db.beginWriteTransaction()) {
            fail(m_db.lastError());
            return;
        }

        const QSet<int> dirty = readDirtyCustomerIds(m_db);
        app::data::CustomerRepository repo(m_db);
        QHash<int, long long> balances;
        for (const QJsonValue& value : customers) {
            if (!value.isObject()) {
                continue;
            }
            const QJsonObject obj = value.toObject();
            const int id = obj.value(QStringLiteral("id")).toInt();
            if (id <= 0 || dirty.contains(id)) {
                continue;
            }

            app::core::Customer customer;
            customer.id = id;
            customer.name =
                obj.value(QStringLiteral("name")).toString().trimmed();
            customer.phone =
                obj.value(QStringLiteral("phone")).toString().trimmed();
            customer.openingBalanceCents =
                obj.value(QStringLiteral("openingBalanceCents")).toVariant().toLongLong();
            customer.active = obj.value(QStringLiteral("active")).toBool(true);
            if (customer.name.isEmpty()) {
                continue;
            }

            if (repo.findById(id).has_value()) {
                if (repo.save(customer) == 0) {
                    const QString error = m_db.lastError();
                    m_db.rollback();
                    fail(error);
                    return;
                }
            } else if (repo.insertWithId(customer, id) == 0) {
                const QString error = m_db.lastError();
                m_db.rollback();
                fail(error);
                return;
            }
            balances.insert(
                id, obj.value(QStringLiteral("balanceCents")).toVariant().toLongLong());
        }

        if (!m_db.commit()) {
            const QString error = m_db.lastError();
            m_db.rollback();
            fail(error);
            return;
        }

        m_customerBalanceBase = balances;
        writeCustomerBalances(m_db, m_customerBalanceBase);
        refreshCustomers();
        m_customerSyncRunning = false;
        setLastError(QString());
        emit syncStatusChanged(
            QStringLiteral("Customers synced from PC: %1.").arg(balances.size()));
        emit customerSyncFinished(true);
    });
}

void AndroidBackend::syncNow()
{
    if (m_syncNowPending) {
        return;
    }
    m_syncNowPending = true;
    // Push local product rows first; productSyncFinished continues with the
    // outbox, the catalog pull and occasions.
    syncProductsToPc();
}

void AndroidBackend::syncProductsToPc()
{
    setLastError(QString());
    if (m_productSyncRunning) {
        emit productSyncFinished(false);
        return;
    }

    const QString base = normalizedBase(m_serverUrl);
    if (base.isEmpty() || m_syncKey.isEmpty()) {
        setLastError(QStringLiteral("connection not configured"));
        emit syncStatusChanged(QStringLiteral("Product sync failed: connection not configured"));
        emit productSyncFinished(false);
        return;
    }

    const QSet<int> dirty = readDirtyProductIds(m_db);
    const std::vector<app::core::Product> all =
        app::data::ProductRepository(m_db).findAll(
            app::data::ProductRepository::Visibility::All);
    QJsonArray products;
    QSet<int> sentIds;
    for (const app::core::Product& product : all) {
        if (product.id <= 0 || dirty.contains(product.id)) {
            products.append(productToJson(product));
            sentIds.insert(product.id);
        }
    }

    if (products.isEmpty()) {
        emit productSyncFinished(true);
        return;
    }

    m_productSyncRunning = true;
    const QByteArray body = QJsonDocument(products).toJson(QJsonDocument::Compact);
    const QByteArray signature =
        app::network::SyncProtocol::hmacSha256(body, m_syncKey.toUtf8());

    QNetworkAccessManager* manager = new QNetworkAccessManager(this);
    QUrl url(base + QStringLiteral("/api/products/sync"));
    QNetworkRequest request(url);
    request.setTransferTimeout(kNetworkTimeoutMs);
    request.setRawHeader("X-Mahali-Signature", signature.toHex());
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply* reply = manager->post(request, body);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, manager, sentIds]() {
                reply->deleteLater();
                manager->deleteLater();
                m_productSyncRunning = false;

                if (reply->error() != QNetworkReply::NoError) {
                    setLastError(reply->errorString());
                    emit syncStatusChanged(
                        QStringLiteral("Product sync failed: %1").arg(m_lastError));
                    emit productSyncFinished(false);
                    return;
                }
                const int status =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status != 200) {
                    setLastError(QStringLiteral("HTTP %1").arg(status));
                    emit syncStatusChanged(
                        QStringLiteral("Product sync failed: %1").arg(m_lastError));
                    emit productSyncFinished(false);
                    return;
                }

                QByteArray responseBody;
                if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
                    setLastError(QStringLiteral("invalid server response signature"));
                    emit syncStatusChanged(
                        QStringLiteral("Product sync failed: invalid server response signature"));
                    emit productSyncFinished(false);
                    return;
                }
                const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
                if (!doc.isObject() || !doc.object().value(QStringLiteral("ok")).toBool()) {
                    setLastError(QStringLiteral("product sync rejected"));
                    emit syncStatusChanged(QStringLiteral("Product sync failed"));
                    emit productSyncFinished(false);
                    return;
                }

                const QJsonObject responseMap =
                    doc.object().value(QStringLiteral("productIdMap")).toObject();
                QHash<int, int> idMap;
                for (auto it = responseMap.begin(); it != responseMap.end(); ++it) {
                    bool oldOk = false;
                    const int oldId = it.key().toInt(&oldOk);
                    const int newId = it.value().toInt();
                    if (oldOk && newId > 0 && oldId != newId) {
                        idMap.insert(oldId, newId);
                    }
                }

                if (!m_db.beginWriteTransaction()) {
                    setLastError(m_db.lastError());
                    emit productSyncFinished(false);
                    return;
                }

                app::data::ProductRepository repo(m_db);
                for (auto it = idMap.begin(); it != idMap.end(); ++it) {
                    if (!repo.remapId(it.key(), it.value())) {
                        const QString error = m_db.lastError().isEmpty()
                                                  ? QStringLiteral("product id remap failed")
                                                  : m_db.lastError();
                        m_db.rollback();
                        setLastError(error);
                        emit syncStatusChanged(
                            QStringLiteral("Product sync failed: %1").arg(error));
                        emit productSyncFinished(false);
                        return;
                    }
                }

                if (!rewritePendingOutboxProductIds(m_db, idMap)) {
                    const QString error = m_db.lastError().isEmpty()
                                              ? QStringLiteral("sale queue remap failed")
                                              : m_db.lastError();
                    m_db.rollback();
                    setLastError(error);
                    emit syncStatusChanged(
                        QStringLiteral("Product sync failed: %1").arg(error));
                    emit productSyncFinished(false);
                    return;
                }

                QSet<int> remaining = readDirtyProductIds(m_db);
                for (int sentId : sentIds) {
                    remaining.remove(sentId);
                    const auto mapped = idMap.constFind(sentId);
                    if (mapped != idMap.constEnd()) {
                        remaining.remove(mapped.value());
                    }
                }
                writeDirtyProductIds(m_db, remaining);

                if (!m_db.commit()) {
                    const QString error = m_db.lastError();
                    m_db.rollback();
                    setLastError(error);
                    emit productSyncFinished(false);
                    return;
                }

                refresh();
                setLastError(QString());
                emit syncStatusChanged(
                    QStringLiteral("Products synced: %1.").arg(sentIds.size()));
                emit productSyncFinished(true);
                scheduleFlush();
            });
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
    request.setTransferTimeout(kNetworkTimeoutMs);
    signGetRequest(request, QByteArray(), m_syncKey.toUtf8());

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

        QByteArray responseBody;
        if (!takeSignedResponse(reply, m_syncKey.toUtf8(), &responseBody)) {
            setLastError(QStringLiteral("invalid server response signature"));
            emit syncStatusChanged(QStringLiteral("Sync failed: %1").arg(m_lastError));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(responseBody);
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

        const QSet<int> dirty = readDirtyProductIds(m_db);
        QSqlQuery upsert(m_db.handle());
        // Additive, not a wipe: phone-created negative rows and dirty local
        // edits must survive the catalog pull. A PC row whose id is dirty is
        // skipped until the phone has pushed that edit.
        upsert.prepare(QStringLiteral(
            "INSERT INTO products (id, barcode, name, cost_price_cents, sale_price_cents, "
            "quantity, unit, package_size, active, sold_by_weight, package_name, "
            "pieces_per_package, package_barcode, package_cost_cents, "
            "is_quick_item, restock_days, last_restocked_at, pallet_barcode, "
            "pieces_per_pallet) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(id) DO UPDATE SET "
            "barcode = excluded.barcode, name = excluded.name, "
            "cost_price_cents = excluded.cost_price_cents, "
            "sale_price_cents = excluded.sale_price_cents, "
            "quantity = excluded.quantity, unit = excluded.unit, "
            "package_size = excluded.package_size, active = excluded.active, "
            "sold_by_weight = excluded.sold_by_weight, "
            "package_name = excluded.package_name, "
            "pieces_per_package = excluded.pieces_per_package, "
            "package_barcode = excluded.package_barcode, "
            "package_cost_cents = excluded.package_cost_cents, "
            "is_quick_item = excluded.is_quick_item, "
            "restock_days = excluded.restock_days, "
            "last_restocked_at = excluded.last_restocked_at, "
            "pallet_barcode = excluded.pallet_barcode, "
            "pieces_per_pallet = excluded.pieces_per_pallet"));
        for (const QJsonValue& v : arr) {
            const QJsonObject obj = v.toObject();
            const int id = obj.value(QStringLiteral("id")).toInt();
            if (id <= 0 || dirty.contains(id)) {
                continue;
            }
            upsert.addBindValue(id);
            upsert.addBindValue(optionalText(obj.value(QStringLiteral("barcode"))));
            upsert.addBindValue(textOrEmpty(obj.value(QStringLiteral("name"))));
            upsert.addBindValue(obj.value(QStringLiteral("costPriceCents")).toVariant().toLongLong());
            upsert.addBindValue(obj.value(QStringLiteral("salePriceCents")).toVariant().toLongLong());
            upsert.addBindValue(obj.value(QStringLiteral("quantity")).toVariant().toLongLong());
            upsert.addBindValue(textOrEmpty(obj.value(QStringLiteral("unit"))));
            upsert.addBindValue(obj.value(QStringLiteral("packageSize")).toInt(0));
            upsert.addBindValue(obj.value(QStringLiteral("active")).toBool() ? 1 : 0);
            upsert.addBindValue(obj.value(QStringLiteral("soldByWeight")).toBool() ? 1 : 0);
            upsert.addBindValue(textOrEmpty(obj.value(QStringLiteral("packageName"))));
            upsert.addBindValue(obj.value(QStringLiteral("piecesPerPackage")).toInt(0));
            upsert.addBindValue(optionalText(obj.value(QStringLiteral("packageBarcode"))));
            upsert.addBindValue(obj.value(QStringLiteral("packageCostCents")).toVariant().toLongLong());
            upsert.addBindValue(obj.value(QStringLiteral("isQuickItem")).toBool() ? 1 : 0);
            upsert.addBindValue(obj.value(QStringLiteral("restockDays")).toInt(0));
            upsert.addBindValue(textOrEmpty(obj.value(QStringLiteral("lastRestockedAt"))));
            upsert.addBindValue(optionalText(obj.value(QStringLiteral("palletBarcode"))));
            upsert.addBindValue(obj.value(QStringLiteral("piecesPerPallet")).toInt(1));
            if (!upsert.exec()) {
                const QString detail = upsert.lastError().text();
                qWarning() << "android product sync: upsert failed:" << detail;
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
        if (item.productId == 0) {
            item.productId = row.value(QStringLiteral("id")).toInt();
        }
        item.quantity = row.value(QStringLiteral("quantity")).toLongLong();
        item.unitPriceCents = row.value(QStringLiteral("unitPriceCents")).toLongLong();
        item.unitKind = row.value(QStringLiteral("unitKind")).toString();
        item.piecesConsumed = row.value(QStringLiteral("piecesConsumed")).toLongLong();

        // A negative id is a product created on this phone that the PC has not
        // seen yet. It is a first-class local product: the ledger records the
        // sale against it, and the product sync remap rewrites the queued sale
        // to the PC id before the outbox is drained. Only id 0 means "no
        // product", which is genuinely invalid.
        if (item.productId == 0 || item.quantity <= 0 || item.unitPriceCents < 0) {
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

    m_lastSaleId = saved.entityId;
    emit lastSaleIdChanged();
    refreshPendingCount();
    // The invoices tab shows "my sales" from this list, so a sale made here
    // appears there without waiting for a network round trip.
    refreshLocalSales();
    emit syncStatusChanged(QStringLiteral("Sale saved locally (#%1)").arg(saved.entityId));
    scheduleFlush();
    return true;
}
