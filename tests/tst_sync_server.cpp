#include <QtTest/QtTest>

#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QHostAddress>
#include <QDateTime>
#include <QEventLoop>

#include "data/cash_movement_repository.h"
#include "data/date_utils.h"
#include "data/cash_session_repository.h"
#include "data/audit_log_repository.h"
#include "data/customer_repository.h"
#include "data/customer_transaction_repository.h"
#include "data/occasion_offer_repository.h"
#include "data/occasion_repository.h"
#include "data/product_repository.h"
#include "data/purchase_item_repository.h"
#include "data/purchase_repository.h"
#include "data/sale_item_repository.h"
#include "data/sale_repository.h"
#include "data/setting_repository.h"
#include "data/stock_movement_repository.h"
#include "data/supplier_invoice_repository.h"
#include "network/sync_processor.h"
#include "network/sync_protocol.h"
#include "network/sync_server.h"

using namespace app;

namespace {

// Tests exercise the same authenticated path as production: build the JSON,
// sign it, and hand it to process(). The old processJson helper was a second,
// unauthenticated copy of the apply loop.
network::SyncBatchResult processOps(network::SyncProcessor& processor,
                                    const QJsonArray& ops)
{
    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray key = QByteArrayLiteral("test-key");
    return processor.process(body, network::SyncProtocol::hmacSha256(body, key),
                             key);
}

// Adds the timestamp + signature headers the PC now requires on every read.
// `prefix` carries endpoint context, e.g. "from|to|" for /api/sales.
void signGet(QNetworkRequest& request, const QByteArray& prefix,
             const QByteArray& key)
{
    const QByteArray timestamp =
        QByteArray::number(QDateTime::currentSecsSinceEpoch());
    request.setRawHeader("X-Mahali-Timestamp", timestamp);
    request.setRawHeader(
        "X-Mahali-Signature",
        network::SyncProtocol::hmacSha256(prefix + timestamp, key).toHex());
}

// Posts one signed supplier-invoice body and returns the parsed JSON reply.
// The signature covers the exact bytes, as the real phone and endpoint do.
QJsonObject postSupplierInvoice(quint16 port, const QByteArray& key,
                                const QByteArray& json, int* status)
{
    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/supplier_invoices").arg(port)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("X-Mahali-Signature",
                         network::SyncProtocol::hmacSha256(json, key).toHex());

    QNetworkReply* reply = manager.post(request, json);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    if (status != nullptr) {
        *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
    const QJsonObject response = QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    return response;
}

int invoiceRowCount(data::Database& db, const QString& uuid)
{
    QSqlQuery query(db.handle());
    query.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM supplier_invoices WHERE uuid = ?"));
    query.addBindValue(uuid);
    if (!query.exec() || !query.next()) {
        return -1;
    }
    return query.value(0).toInt();
}

} // namespace

class SyncServerTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void hmacValidProcessesBatch();
    void hmacInvalidRejected();
    void emptyBatchRejected();
    void oversizedBatchRejected();
    void oversized_request_rejected();
    void saleAppliesSingleTransaction();
    void package_sale_lands_the_pieces_the_central_definition_says();
    void weight_sale_lands_the_grams_the_central_definition_says();
    void debtAppliesWithoutCashSession();
    void purchaseAddsStockAndCreatesPurchase();
    void paymentRequiresOpenSession();
    void duplicateBatchAppliedOnce();
    void duplicateAcrossBatchAndReplayAppliesOnce();
    void duplicateInsideSingleBatchAppliesOnce();
    void zeroOpIdRejected();
    void emptyDeviceIdRejected();
    void invalidLegacyNumberIsReturnedAsOperationError();
    void sync_audit_actor_uses_device_id();
    void authenticatedReplayAlreadyApplied();
    void occurredAtIsPreserved();
    void invalidOccurredAtIsRefused();
    void httpPostAppliesBatch();
    void syncAppliedSignalEmitted();
    void productsGetRejectsLegacyKeyHeader();
    void productsGetWithSignatureReturnsCatalog();
    void get_sales_requires_hmac();
    void get_sales_rejects_stale_timestamp();
    void get_sales_returns_today_by_default();
    void get_sales_with_from_to_filters();
    void occasionsGetRequiresKey();
    void occasionsGetReturnsTables();
    void occasionsSyncRequiresHmac();
    void sync_server_rejects_bad_hmac_for_products();
    void occasionsSyncInsertsAndMapsNegativeIds();
    void occasionsSyncUpdatesModeAndDeletes();
    void pc_trusts_phone_total_and_occasion();
    void pc_resolves_offers_for_local_sales();
    void phone_sale_rolls_back_on_invalid_payload();
    void supplier_invoice_endpoint_receives_image();
    void supplier_invoice_endpoint_idempotent();
    void supplier_invoice_endpoint_rejects_bad_hmac();
    void cleanup();

private:
    void seedDatabase();
    QJsonObject saleOp(int opId, const QByteArray& deviceId, int productId,
                       long long quantity, long long unitPriceCents);
    QJsonObject saleOpWithUnit(int opId, const QByteArray& deviceId, int productId, long long quantity,
                               long long unitPriceCents, const QString& unitKind, long long piecesConsumed,
                               long long adjustmentCents);
    QJsonObject debtOp(int opId, int customerId, const QByteArray& deviceId, int productId,
                       long long quantity, long long unitPriceCents);
    QJsonObject paymentOp(int opId, int customerId, long long amountCents, const QByteArray& note,
                          const QByteArray& deviceId);

    QTemporaryDir m_dir;
    QString m_dbPath;
    QByteArray m_key;
    QByteArray m_deviceId;
    int m_productId = 0;
    // A carton of 24 sold at 1440 the carton, so 2 cartons are 48 pieces off
    // the shelf and 2880 cents in the drawer.
    int m_packageProductId = 0;
    // A weight product priced at 120000 cents (1200.00) a kilogram, with grams
    // on the shelf, so 250 g is 30000 cents.
    int m_weightProductId = 0;
    int m_customerId = 0;
    int m_openSessionId = 0;
};

void SyncServerTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_dbPath = m_dir.filePath(QStringLiteral("sync.sqlite"));
    m_key = QByteArrayLiteral("test-shared-key");
    m_deviceId = QByteArrayLiteral("device-01");
    seedDatabase();
}

void SyncServerTest::seedDatabase()
{
    QFile::remove(m_dbPath);

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    data::CashSessionRepository sessions(db);
    m_openSessionId = sessions.open(5000);
    QVERIFY(m_openSessionId > 0);

    data::ProductRepository products(db);
    app::core::Product product;
    product.barcode = QStringLiteral("6130000000001");
    product.name = QStringLiteral("سلعة");
    product.costPriceCents = 9500;
    product.salePriceCents = 12000;
    product.unit = QStringLiteral("وحدة");
    product.packageSize = 1;
    m_productId = products.save(product);
    QVERIFY(m_productId > 0);

    app::core::StockMovement inbound;
    inbound.productId = m_productId;
    inbound.delta = 100;
    inbound.reason = QStringLiteral("initial stock");
    inbound.createdAt = QDateTime::currentDateTimeUtc();
    data::StockMovementRepository movements(db);
    QVERIFY(movements.insert(inbound) > 0);

    // A carton product: 24 pieces to the box, 60 cents a piece, so a carton is
    // 1440 cents. Sold by the carton, a line of 2 consumes 48 pieces.
    app::core::Product pack;
    pack.barcode = QStringLiteral("6130000000002");
    pack.name = QStringLiteral("علبة");
    pack.costPriceCents = 40;
    pack.salePriceCents = 60;
    pack.unit = QStringLiteral("قطعة");
    pack.packageSize = 24;
    pack.piecesPerPackage = 24;
    pack.packageBarcode = QStringLiteral("6130000000002c");
    pack.packageCostCents = 960;
    m_packageProductId = products.save(pack);
    QVERIFY(m_packageProductId > 0);
    app::core::StockMovement packStock;
    packStock.productId = m_packageProductId;
    packStock.delta = 100;
    packStock.reason = QStringLiteral("initial stock");
    packStock.createdAt = QDateTime::currentDateTimeUtc();
    QVERIFY(movements.insert(packStock) > 0);

    // A sold-by-weight product: 1200.00 the kilogram, with 100 kg (grams) on the
    // shelf. The shelf figure is in grams, the same unit a weight line carries.
    app::core::Product weighed;
    weighed.barcode = QStringLiteral("6130000000003");
    weighed.name = QStringLiteral("ميزان");
    weighed.costPriceCents = 80000;
    weighed.salePriceCents = 120000;
    weighed.unit = QStringLiteral("kg");
    weighed.soldByWeight = true;
    m_weightProductId = products.save(weighed);
    QVERIFY(m_weightProductId > 0);
    app::core::StockMovement weightStock;
    weightStock.productId = m_weightProductId;
    weightStock.delta = 100000;
    weightStock.reason = QStringLiteral("initial stock");
    weightStock.createdAt = QDateTime::currentDateTimeUtc();
    QVERIFY(movements.insert(weightStock) > 0);

    data::CustomerRepository customers(db);
    app::core::Customer customer;
    customer.name = QStringLiteral("عميل");
    m_customerId = customers.save(customer);
    QVERIFY(m_customerId > 0);
}

void SyncServerTest::cleanup()
{
    seedDatabase();
}

QJsonObject SyncServerTest::saleOp(int opId, const QByteArray& deviceId, int productId,
                                   long long quantity, long long unitPriceCents)
{
    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), QJsonValue(static_cast<double>(quantity)));
    item.insert(QStringLiteral("unitPriceCents"), QJsonValue(static_cast<double>(unitPriceCents)));

    QJsonObject op;
    op.insert(QStringLiteral("opId"), opId);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), QJsonValue(static_cast<double>(quantity * unitPriceCents)));
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("note"), QStringLiteral("sale"));
    op.insert(QStringLiteral("deviceId"), QString::fromUtf8(deviceId));
    op.insert(QStringLiteral("items"), QJsonArray{ item });
    return op;
}

QJsonObject SyncServerTest::saleOpWithUnit(int opId, const QByteArray& deviceId, int productId,
                                           long long quantity, long long unitPriceCents,
                                           const QString& unitKind, long long piecesConsumed,
                                           long long adjustmentCents)
{
    // The same shape a phone now sends: the line names its unit and the pieces
    // it consumes, and the operation carries the adjustment. quantity hits the
    // money math unchanged; piecesConsumed is what the receiving side checks
    // against the central product definition.
    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), QString::number(quantity));
    item.insert(QStringLiteral("unitPriceCents"), QString::number(unitPriceCents));
    item.insert(QStringLiteral("unitKind"), unitKind);
    item.insert(QStringLiteral("piecesConsumed"), QString::number(piecesConsumed));

    QJsonObject op;
    op.insert(QStringLiteral("opId"), opId);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    const long long lineTotal = unitKind == QStringLiteral("weight")
                                    ? (quantity * unitPriceCents) / 1000
                                    : quantity * unitPriceCents;
    op.insert(QStringLiteral("amountCents"), QString::number(lineTotal + adjustmentCents));
    op.insert(QStringLiteral("adjustmentCents"), QString::number(adjustmentCents));
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("note"), QStringLiteral("sale"));
    op.insert(QStringLiteral("deviceId"), QString::fromUtf8(deviceId));
    op.insert(QStringLiteral("items"), QJsonArray{ item });
    return op;
}

QJsonObject SyncServerTest::debtOp(int opId, int customerId, const QByteArray& deviceId, int productId,
                                   long long quantity, long long unitPriceCents)
{
    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), QJsonValue(static_cast<double>(quantity)));
    item.insert(QStringLiteral("unitPriceCents"), QJsonValue(static_cast<double>(unitPriceCents)));

    QJsonObject op;
    op.insert(QStringLiteral("opId"), opId);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::CustomerDebt));
    op.insert(QStringLiteral("entityId"), customerId);
    op.insert(QStringLiteral("amountCents"), QJsonValue(static_cast<double>(quantity * unitPriceCents)));
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("note"), QStringLiteral("debt"));
    op.insert(QStringLiteral("deviceId"), QString::fromUtf8(deviceId));
    op.insert(QStringLiteral("items"), QJsonArray{ item });
    return op;
}

QJsonObject SyncServerTest::paymentOp(int opId, int customerId, long long amountCents,
                                      const QByteArray& note, const QByteArray& deviceId)
{
    QJsonObject op;
    op.insert(QStringLiteral("opId"), opId);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::CustomerPayment));
    op.insert(QStringLiteral("entityId"), customerId);
    op.insert(QStringLiteral("amountCents"), QJsonValue(static_cast<double>(amountCents)));
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("note"), QString::fromUtf8(note));
    op.insert(QStringLiteral("deviceId"), QString::fromUtf8(deviceId));
    op.insert(QStringLiteral("items"), QJsonArray{});
    return op;
}

void SyncServerTest::hmacValidProcessesBatch()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOp(1, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY2(result.hmacValid, qPrintable(QString("HMAC invalid: %1").arg(result.error)));
    QVERIFY2(result.batchValid, qPrintable(QString("Batch invalid: %1").arg(result.error)));
    QCOMPARE(result.applied.size(), 1);
    QVERIFY(result.errors.isEmpty());
    QCOMPARE(result.applied[0].type, QStringLiteral("sale"));
    QCOMPARE(result.applied[0].totalCents, 12000);
    QCOMPARE(result.applied[0].cogsCents, 9500);
}

void SyncServerTest::hmacInvalidRejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOp(1, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, QByteArrayLiteral("wrong-key"));

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(!result.hmacValid);
    QVERIFY(result.applied.isEmpty());
}

void SyncServerTest::emptyBatchRejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    const QByteArray body = QByteArrayLiteral("[]");
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);
    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(!result.batchValid);
    QVERIFY(!result.error.isEmpty());
}

void SyncServerTest::oversizedBatchRejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    for (int i = 0; i < 51; ++i) {
        ops.append(saleOp(i, m_deviceId, m_productId, 1, 12000));
    }

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);
    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(!result.batchValid);
}

void SyncServerTest::oversized_request_rejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    // 20 MB: over the 5 MB JSON cap and deliberately unauthenticated, proving
    // the size gate runs before any HMAC/JSON/DB work.
    const QByteArray body(20 * 1024 * 1024, 'x');
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/sync").arg(port)));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setTransferTimeout(15000);

    QNetworkAccessManager manager;
    QNetworkReply* reply = manager.post(request, body);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
             413);
    reply->deleteLater();
}

void SyncServerTest::saleAppliesSingleTransaction()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOp(1, m_deviceId, m_productId, 2, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(result.batchValid);
    QCOMPARE(result.applied.size(), 1);

    // Sale row exists.
    data::SaleRepository sales(db);
    QVERIFY(sales.findById(result.applied[0].entityId).has_value());

    // Stock went down by 2 from the seeded 100.
    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_productId), 100 - 2);

    // Cash session got +24000 in sale cash.
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 24000);
}

void SyncServerTest::package_sale_lands_the_pieces_the_central_definition_says()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOpWithUnit(101, m_deviceId, m_packageProductId, /*quantity=*/2,
                              /*unitPriceCents=*/1440, QStringLiteral("package"),
                              /*piecesConsumed=*/48, /*adjustmentCents=*/0));

    const network::SyncBatchResult result = processOps(processor, ops);
    QVERIFY2(result.errors.isEmpty(),
             qPrintable(result.errors.empty() ? QStringLiteral("no error")
                                              : result.errors.first().message));
    QCOMPARE(result.applied.size(), 1);
    QCOMPARE(result.applied[0].totalCents, 2880LL);

    // 48 pieces left the shelf, not 2: the carton was consumed at the count the
    // central product defines, not the count of cartons.
    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_packageProductId), 100 - 48);

    data::SaleItemRepository saleItems(db);
    const std::vector<core::SaleItem> lines = saleItems.findBySaleId(result.applied[0].entityId);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines[0].unitKind, QStringLiteral("package"));
    QCOMPARE(lines[0].piecesConsumed, 48LL);
}

void SyncServerTest::weight_sale_lands_the_grams_the_central_definition_says()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOpWithUnit(102, m_deviceId, m_weightProductId, /*quantity=*/250,
                              /*unitPriceCents=*/120000, QStringLiteral("weight"),
                              /*piecesConsumed=*/250, /*adjustmentCents=*/0));

    const network::SyncBatchResult result = processOps(processor, ops);
    QVERIFY2(result.errors.isEmpty(),
             qPrintable(result.errors.empty() ? QStringLiteral("no error")
                                              : result.errors.first().message));
    QCOMPARE(result.applied.size(), 1);
    // 1200.00 the kilogram for 250 g is a quarter of it, 300.00.
    QCOMPARE(result.applied[0].totalCents, 30000LL);

    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_weightProductId), 100000 - 250);

    data::SaleItemRepository saleItems(db);
    const std::vector<core::SaleItem> lines = saleItems.findBySaleId(result.applied[0].entityId);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines[0].unitKind, QStringLiteral("weight"));
    QCOMPARE(lines[0].piecesConsumed, 250LL);
}

void SyncServerTest::debtAppliesWithoutCashSession()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(debtOp(1, m_customerId, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(result.batchValid);
    QCOMPARE(result.applied.size(), 1);

    // No cash movement for a debt-only op.
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 0);
}

void SyncServerTest::purchaseAddsStockAndCreatesPurchase()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonObject item;
    item.insert(QStringLiteral("productId"), m_productId);
    item.insert(QStringLiteral("quantity"), QString::number(2));
    item.insert(QStringLiteral("unitKind"), QStringLiteral("package"));
    item.insert(QStringLiteral("piecesConsumed"), QString::number(24));

    QJsonObject op;
    op.insert(QStringLiteral("opId"), 501);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Purchase));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), QString::number(24000));
    op.insert(QStringLiteral("supplierName"), QStringLiteral("Grossiste Test"));
    op.insert(QStringLiteral("occurredAt"),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QString::fromUtf8(m_deviceId));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    const network::SyncBatchResult result =
        processOps(processor, QJsonArray{op});
    QVERIFY2(result.errors.isEmpty(), qPrintable(
                 result.errors.isEmpty() ? QString() : result.errors.first().message));
    QCOMPARE(result.applied.size(), 1);
    QCOMPARE(result.applied.front().type, QStringLiteral("purchase"));

    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_productId), 100 + 24);

    const auto purchase =
        data::PurchaseRepository(db).findById(result.applied.front().entityId);
    QVERIFY(purchase.has_value());
    QCOMPARE(purchase->totalCents, 24000LL);
    const auto lines =
        data::PurchaseItemRepository(db).findByPurchase(purchase->id);
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.front().piecesReceived, 24LL);
    QCOMPARE(lines.front().unitKind, QStringLiteral("package"));
}

void SyncServerTest::paymentRequiresOpenSession()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(paymentOp(1, m_customerId, 3000, "دفعة", m_deviceId));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY2(!result.applied.empty(),
             qPrintable(QString("payment: applied empty, errors=%1 first=%2 hmacValid=%3 batchValid=%4")
                        .arg(result.errors.size())
                        .arg(result.errors.empty() ? QString("none") : result.errors[0].message)
                        .arg(result.hmacValid)
                        .arg(result.batchValid)));
    QVERIFY(result.hmacValid);
    QVERIFY(result.batchValid);
    QCOMPARE(result.applied.size(), 1);
    QCOMPARE(result.applied[0].type, QStringLiteral("customer_payment"));
    QCOMPARE(result.applied[0].totalCents, 3000);

    // Payment added +3000 to the open session cash.
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 3000);
}

void SyncServerTest::zeroOpIdRejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    QJsonObject bad = saleOp(0, m_deviceId, m_productId, 1, 12000);
    ops.append(bad);

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(result.applied.isEmpty());
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.errors[0].message.contains(QStringLiteral("opId")));

    // Nothing was applied through the unauthenticated shortcut either.
    const network::SyncBatchResult direct = processOps(processor, ops);
    QVERIFY(direct.applied.isEmpty());
    QCOMPARE(direct.errors.size(), 1);
}

void SyncServerTest::emptyDeviceIdRejected()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOp(1, QByteArray(), m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QVERIFY(result.applied.isEmpty());
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.errors[0].message.contains(QStringLiteral("deviceId")));

    const network::SyncBatchResult direct = processOps(processor, ops);
    QVERIFY(direct.applied.isEmpty());
    QCOMPARE(direct.errors.size(), 1);
}

void SyncServerTest::invalidLegacyNumberIsReturnedAsOperationError()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);
    QJsonObject op = paymentOp(71, m_customerId, 100, QByteArrayLiteral("bad amount"), m_deviceId);
    op.insert(QStringLiteral("amountCents"), 100.7);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 1);
    QCOMPARE(result.applied.size(), 0);
    QCOMPARE(result.errors.first().errorClass, network::SyncErrorClass::Permanent);
    QVERIFY2(result.errors.first().message.contains(QStringLiteral("fractional")),
             qPrintable(result.errors.first().message));
}

void SyncServerTest::sync_audit_actor_uses_device_id()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);
    QJsonArray ops;
    ops.append(saleOp(72, m_deviceId, m_productId, 1, 12000));
    ops.append(paymentOp(73, m_customerId, 1000, QByteArrayLiteral("payment"), m_deviceId));

    const network::SyncBatchResult result = processOps(processor, ops);
    QCOMPARE(result.applied.size(), 2);
    QVERIFY(result.errors.isEmpty());

    const auto entries = data::AuditLogRepository(db).findAll();
    QCOMPARE(entries.size(), std::size_t(2));
    for (const core::AuditLogEntry& entry : entries) {
        QCOMPARE(entry.actor, QString::fromUtf8(m_deviceId));
    }
}

void SyncServerTest::authenticatedReplayAlreadyApplied()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    // Apply once via the wire path.
    QJsonArray first;
    first.append(debtOp(5, m_customerId, m_deviceId, m_productId, 1, 12000));
    const QByteArray body = QJsonDocument(first).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);
    const network::SyncBatchResult applied = processor.process(body, signature, m_key);
    QVERIFY(applied.hmacValid);
    QCOMPARE(applied.applied.size(), 1);
    QVERIFY(!applied.applied[0].alreadyApplied);

    // Replay the exact same op through the authenticated entry point:
    // must be reported alreadyApplied, not applied twice. This closes the
    // idempotency gap between the two application paths.
    const network::SyncBatchResult replay = processOps(processor, first);
    QVERIFY(replay.batchValid);
    QCOMPARE(replay.applied.size(), 1);
    QVERIFY(replay.applied[0].alreadyApplied);
    QCOMPARE(replay.applied[0].entityId, applied.applied[0].entityId);
    QCOMPARE(replay.applied[0].totalCents, 12000);

    // Total across both paths: exactly one customer transaction, one stock move.
    data::CustomerTransactionRepository txs(db);
    QCOMPARE(txs.findByCustomerId(m_customerId).size(), 1);
    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_productId), 99);
}

void SyncServerTest::occurredAtIsPreserved()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QDateTime businessTime = QDateTime::fromString(
        QStringLiteral("2026-01-02T03:04:05.000Z"), Qt::ISODateWithMs);
    QVERIFY(businessTime.isValid());

    QJsonObject op = saleOp(91, m_deviceId, m_productId, 1, 12000);
    op.insert(QStringLiteral("occurredAt"), businessTime.toString(Qt::ISODateWithMs));
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    QSqlQuery query(db.handle());
    QVERIFY(query.exec(QStringLiteral("SELECT created_at FROM sales WHERE id = %1")
                           .arg(result.applied[0].entityId)));
    QVERIFY(query.next());
    const auto stored = data::fromIso(query.value(0).toString());
    QVERIFY(stored.has_value());
    // The instant, not the text: the receiver converts UTC to its own local time.
    QCOMPARE(stored->toUTC(), businessTime.toUTC());
}

void SyncServerTest::invalidOccurredAtIsRefused()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonObject op = saleOp(92, m_deviceId, m_productId, 1, 12000);
    op.insert(QStringLiteral("occurredAt"), QStringLiteral("yesterday-ish"));
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.applied.size(), 0);
    QCOMPARE(result.errors.size(), 1);
    QVERIFY2(result.errors[0].message.contains(QStringLiteral("occurredAt")),
             qPrintable(result.errors[0].message));

    QSqlQuery query(db.handle());
    QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM sales")));
    QVERIFY(query.next());
    QCOMPARE(query.value(0).toInt(), 0);
}

void SyncServerTest::httpPostAppliesBatch()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    const quint16 port = server.server().listen(QHostAddress::LocalHost, 0);
    QVERIFY(port != 0);

    QJsonArray ops;
    ops.append(saleOp(7, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    QNetworkAccessManager manager;
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(QStringLiteral("127.0.0.1"));
    url.setPort(port);
    url.setPath(QStringLiteral("/api/sync"));

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("X-Mahali-Signature", signature.toHex());

    QNetworkReply* reply = manager.post(request, body);
    QSignalSpy finished(reply, &QNetworkReply::finished);
    QVERIFY(finished.wait(5000));
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QCOMPARE(status, 200);

    const QJsonDocument replyDoc = QJsonDocument::fromJson(reply->readAll());
    QVERIFY(replyDoc.isObject());
    QVERIFY(replyDoc.object().value(QStringLiteral("ok")).toBool());
    QCOMPARE(replyDoc.object().value(QStringLiteral("applied")).toArray().size(), 1);

    reply->deleteLater();
}

void SyncServerTest::syncAppliedSignalEmitted()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QSignalSpy appliedSpy(&server, &network::SyncServer::syncApplied);

    const quint16 port = server.server().listen(QHostAddress::LocalHost, 0);
    QVERIFY(port != 0);

    QJsonArray ops;
    ops.append(saleOp(4242, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    QNetworkAccessManager manager;
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(QStringLiteral("127.0.0.1"));
    url.setPort(port);
    url.setPath(QStringLiteral("/api/sync"));

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("X-Mahali-Signature", signature.toHex());

    QNetworkReply* reply = manager.post(request, body);
    QSignalSpy finished(reply, &QNetworkReply::finished);
    QVERIFY(finished.wait(5000));
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
    QCOMPARE(appliedSpy.count(), 1);
    reply->deleteLater();
}

void SyncServerTest::duplicateBatchAppliedOnce()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    QJsonArray ops;
    ops.append(saleOp(1, m_deviceId, m_productId, 2, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);

    // First delivery: applied for real.
    const network::SyncBatchResult first = processor.process(body, signature, m_key);
    QVERIFY(first.hmacValid);
    QVERIFY(first.batchValid);
    QCOMPARE(first.applied.size(), 1);
    QVERIFY(!first.applied[0].alreadyApplied);

    const int originalEntityId = first.applied[0].entityId;

    // ACK lost on the device, so the same batch is re-sent with the same opId.
    const network::SyncBatchResult second = processor.process(body, signature, m_key);
    QVERIFY(second.hmacValid);
    QVERIFY(second.batchValid);
    QCOMPARE(second.applied.size(), 1);
    QVERIFY(second.applied[0].alreadyApplied);
    QCOMPARE(second.applied[0].entityId, originalEntityId);
    QCOMPARE(second.applied[0].totalCents, first.applied[0].totalCents);
    QCOMPARE(second.applied[0].cogsCents, first.applied[0].cogsCents);

    // Exactly-once: sale row exists exactly once, stock deducted only once.
    data::SaleRepository sales(db);
    QCOMPARE(sales.countByDeviceId(m_deviceId), 1);
    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_productId), 100 - 2);
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 24000);
}

void SyncServerTest::duplicateAcrossBatchAndReplayAppliesOnce()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    // op 1 then op 2 in one batch...
    QJsonArray firstBatch;
    firstBatch.append(saleOp(1, m_deviceId, m_productId, 1, 12000));
    firstBatch.append(paymentOp(2, m_customerId, 3000, "دفعة", m_deviceId));
    const QByteArray firstBody = QJsonDocument(firstBatch).toJson(QJsonDocument::Compact);
    const QByteArray firstSig = network::SyncProtocol::hmacSha256(firstBody, m_key);
    const network::SyncBatchResult first = processor.process(firstBody, firstSig, m_key);
    QVERIFY(first.hmacValid);
    QCOMPARE(first.applied.size(), 2);

    // ...the device only got the ACK for op 1 and replays op 2 alone.
    QJsonArray replay;
    replay.append(paymentOp(2, m_customerId, 3000, "دفعة", m_deviceId));
    const QByteArray replayBody = QJsonDocument(replay).toJson(QJsonDocument::Compact);
    const QByteArray replaySig = network::SyncProtocol::hmacSha256(replayBody, m_key);
    const network::SyncBatchResult replayResult = processor.process(replayBody, replaySig, m_key);
    QVERIFY(replayResult.hmacValid);
    QVERIFY(replayResult.batchValid);
    QCOMPARE(replayResult.applied.size(), 1);
    QVERIFY(replayResult.applied[0].alreadyApplied);
    QCOMPARE(replayResult.applied[0].entityId, first.applied[1].entityId);
    QCOMPARE(replayResult.applied[0].totalCents, 3000);

    // Exactly-once for the payment too: only one cash movement of +3000.
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 15000);
}

void SyncServerTest::duplicateInsideSingleBatchAppliesOnce()
{
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    // The SAME opId twice inside one batch: the second reference must be
    // deduplicated against the first within the same request.
    QJsonArray ops;
    ops.append(saleOp(9, m_deviceId, m_productId, 1, 12000));
    ops.append(saleOp(9, m_deviceId, m_productId, 1, 12000));

    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray signature = network::SyncProtocol::hmacSha256(body, m_key);
    const network::SyncBatchResult result = processor.process(body, signature, m_key);
    QVERIFY(result.hmacValid);
    QCOMPARE(result.applied.size(), 2);

    QVERIFY(!result.applied[0].alreadyApplied);
    QVERIFY(result.applied[1].alreadyApplied);
    QCOMPARE(result.applied[1].entityId, result.applied[0].entityId);

    // Sale row exists exactly once; stock deducted exactly once.
    data::SaleRepository sales(db);
    QCOMPARE(sales.countByDeviceId(m_deviceId), 1);
    data::StockMovementRepository movements(db);
    QCOMPARE(movements.sumByProductId(m_productId), 99);
    data::CashMovementRepository cash(db);
    QCOMPARE(cash.sumBySessionId(m_openSessionId), 12000);
}

void SyncServerTest::productsGetRejectsLegacyKeyHeader()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    data::CashSessionRepository sessions(db);
    sessions.open(5000);
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("123");
    product.name = QStringLiteral("Test");
    product.salePriceCents = 1000;
    product.costPriceCents = 500;
    products.save(product);

    network::SyncServer server(db, m_key);
    server.server().listen(QHostAddress::LocalHost, 0);
    const quint16 port = server.server().serverPorts().isEmpty() ? 0 : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/api/products").arg(port)));
    // The old scheme sent the HMAC secret itself. It must no longer authorize.
    request.setRawHeader("X-Mahali-Key", m_key);
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
    reply->deleteLater();
}

void SyncServerTest::productsGetWithSignatureReturnsCatalog()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);
    data::CashSessionRepository sessions(db);
    sessions.open(5000);
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("ABC");
    product.name = QStringLiteral("لبن");
    product.salePriceCents = 1200;
    product.costPriceCents = 900;
    product.unit = QStringLiteral("وحدة");
    product.soldByWeight = false;
    product.piecesPerPackage = 1;
    product.packageName.clear();
    const int pid = products.save(product);
    QVERIFY(pid > 0);

    network::SyncServer server(db, m_key);
    server.server().listen(QHostAddress::LocalHost, 0);
    const quint16 port = server.server().serverPorts().isEmpty() ? 0 : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/api/products").arg(port)));
    signGet(request, QByteArray(), m_key);
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QVERIFY(doc.isArray());
    const QJsonArray arr = doc.array();
    QVERIFY(arr.size() >= 1);
    bool found = false;
    for (const QJsonValue& v : arr) {
        const QJsonObject obj = v.toObject();
        if (obj.value(QStringLiteral("name")).toString() == QStringLiteral("لبن")) {
            QCOMPARE(obj.value(QStringLiteral("barcode")).toString(), QStringLiteral("ABC"));
            QCOMPARE(obj.value(QStringLiteral("salePriceCents")).toVariant().toLongLong(), 1200LL);
            QCOMPARE(obj.value(QStringLiteral("costPriceCents")).toVariant().toLongLong(), 900LL);
            QCOMPARE(obj.value(QStringLiteral("soldByWeight")).toBool(), false);
            QCOMPARE(obj.value(QStringLiteral("piecesPerPackage")).toInt(), 1);
            found = true;
            break;
        }
    }
    QVERIFY(found);
    reply->deleteLater();
}

namespace {

QJsonObject fetchSales(QNetworkAccessManager& manager, quint16 port,
                       const QString& query, const QString& from,
                       const QString& to, const QByteArray& key,
                       int* httpStatus)
{
    QUrl url(QStringLiteral("http://127.0.0.1:%1/api/sales").arg(port));
    if (!query.isEmpty()) {
        url.setQuery(query);
    }
    QNetworkRequest request(url);
    if (!key.isEmpty()) {
        signGet(request,
                (from + QLatin1Char('|') + to + QLatin1Char('|')).toUtf8(), key);
    }
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    if (httpStatus != nullptr) {
        *httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    reply->deleteLater();
    return doc.object();
}

} // namespace

void SyncServerTest::get_sales_requires_hmac()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    int status = 0;
    fetchSales(manager, port, QString(), QString(), QString(), QByteArray(), &status);
    QCOMPARE(status, 403);
}

void SyncServerTest::get_sales_rejects_stale_timestamp()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    const QString today = QDate::currentDate().toString(Qt::ISODate);
    const QByteArray stale =
        QByteArray::number(QDateTime::currentSecsSinceEpoch() - 400);
    const QByteArray prefix =
        (today + QLatin1Char('|') + today + QLatin1Char('|')).toUtf8();

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/sales").arg(port)));
    request.setRawHeader("X-Mahali-Timestamp", stale);
    request.setRawHeader(
        "X-Mahali-Signature",
        network::SyncProtocol::hmacSha256(prefix + stale, m_key).toHex());
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
             403);
    reply->deleteLater();
}

void SyncServerTest::get_sales_returns_today_by_default()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    core::Sale sale;
    sale.createdAt = QDateTime::currentDateTime();
    sale.totalCents = 1500;
    sale.deviceId = QStringLiteral("device-today");
    sale.receiptNumber = QStringLiteral("A-2026-0001");
    const int saleId = data::SaleRepository(db).insert(sale);
    QVERIFY(saleId > 0);

    core::SaleItem line;
    line.saleId = saleId;
    line.productId = m_productId;
    line.quantity = 3;
    line.unitPriceCents = 500;
    line.unitCostCents = 300;
    line.unitKind = QStringLiteral("piece");
    line.piecesConsumed = 3;
    QVERIFY(data::SaleItemRepository(db).insert(line) > 0);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    const QString today = QDate::currentDate().toString(Qt::ISODate);
    QNetworkAccessManager manager;
    int status = 0;
    const QJsonObject payload =
        fetchSales(manager, port, QString(), today, today, m_key, &status);
    QCOMPARE(status, 200);
    QCOMPARE(payload.value(QStringLiteral("from")).toString(), today);
    QCOMPARE(payload.value(QStringLiteral("to")).toString(), today);
    QCOMPARE(payload.value(QStringLiteral("total")).toInt(), 1);

    const QJsonArray rows = payload.value(QStringLiteral("sales")).toArray();
    QCOMPARE(rows.size(), 1);
    const QJsonObject row = rows.at(0).toObject();
    QCOMPARE(row.value(QStringLiteral("id")).toInt(), saleId);
    QCOMPARE(row.value(QStringLiteral("receiptNumber")).toString(),
             QStringLiteral("A-2026-0001"));
    QCOMPARE(row.value(QStringLiteral("itemsCount")).toInt(), 1);
    QCOMPARE(row.value(QStringLiteral("deviceId")).toString(),
             QStringLiteral("device-today"));
    QVERIFY(row.value(QStringLiteral("totalCents")).isString());
    QCOMPARE(row.value(QStringLiteral("totalCents")).toString(), QStringLiteral("1500"));
}

void SyncServerTest::get_sales_with_from_to_filters()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    data::SaleRepository sales(db);
    data::SaleItemRepository items(db);

    auto addSale = [&](const QDate& day, long long total, const QString& receipt) -> int {
        core::Sale sale;
        sale.createdAt = QDateTime(day, QTime(10, 0, 0));
        sale.totalCents = total;
        sale.deviceId = QStringLiteral("device-filter");
        sale.receiptNumber = receipt;
        const int id = sales.insert(sale);
        if (id <= 0) {
            return 0;
        }
        for (int i = 0; i < 2; ++i) {
            core::SaleItem line;
            line.saleId = id;
            line.productId = m_productId;
            line.quantity = 1;
            line.unitPriceCents = total / 2;
            line.unitCostCents = 100;
            line.unitKind = QStringLiteral("piece");
            line.piecesConsumed = 1;
            if (items.insert(line) <= 0) {
                return 0;
            }
        }
        return id;
    };

    const int dayOneId = addSale(QDate(2026, 3, 15), 4000, QStringLiteral("A-2026-0301"));
    QVERIFY(dayOneId > 0);
    QVERIFY(addSale(QDate(2026, 3, 16), 7000, QStringLiteral("A-2026-0302")) > 0);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    int status = 0;

    // Only the requested day, even though another day is one row away.
    const QJsonObject dayOne = fetchSales(
        manager, port, QStringLiteral("from=2026-03-15&to=2026-03-15"),
        QStringLiteral("2026-03-15"), QStringLiteral("2026-03-15"), m_key, &status);
    QCOMPARE(status, 200);
    QCOMPARE(dayOne.value(QStringLiteral("total")).toInt(), 1);
    const QJsonArray rows = dayOne.value(QStringLiteral("sales")).toArray();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.at(0).toObject().value(QStringLiteral("id")).toInt(), dayOneId);
    QCOMPARE(rows.at(0).toObject().value(QStringLiteral("itemsCount")).toInt(), 2);

    // A different day is excluded, and the signature is bound to the window:
    // the same date pair signed for the wrong day is refused.
    const QJsonObject dayTwo = fetchSales(
        manager, port, QStringLiteral("from=2026-03-16&to=2026-03-16"),
        QStringLiteral("2026-03-16"), QStringLiteral("2026-03-16"), m_key, &status);
    QCOMPARE(status, 200);
    QCOMPARE(dayTwo.value(QStringLiteral("total")).toInt(), 1);

    fetchSales(manager, port, QStringLiteral("from=2026-03-16&to=2026-03-16"),
               QStringLiteral("2026-03-15"), QStringLiteral("2026-03-15"), m_key,
               &status);
    QCOMPARE(status, 403);
}

void SyncServerTest::occasionsGetRequiresKey()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/occasions").arg(port)));
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
    reply->deleteLater();
}

void SyncServerTest::occasionsGetReturnsTables()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    core::Occasion occasion;
    occasion.name = QStringLiteral("رمضان");
    occasion.startsAt = QStringLiteral("2026-02-17T00:00:00.000");
    occasion.endsAt = QStringLiteral("2026-03-18T23:59:59.999");
    occasion.icon = QStringLiteral("🌙");
    occasion.active = true;
    occasion.createdAt = QStringLiteral("2026-01-01T00:00:00.000");
    occasion.themeKey = QStringLiteral("ramadan");
    const int occasionId = data::OccasionRepository(db).insert(occasion);
    QVERIFY(occasionId > 0);

    core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = m_productId;
    offer.offerPriceCents = 999;
    offer.discountPercent = 10;
    offer.bonusPieces = 2;
    QVERIFY(data::OccasionOfferRepository(db).insert(offer) > 0);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/occasions").arg(port)));
    signGet(request, QByteArray(), m_key);
    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);

    const QJsonObject payload = QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    const QJsonArray occasions = payload.value(QStringLiteral("occasions")).toArray();
    QCOMPARE(occasions.size(), 1);
    const QJsonObject occ = occasions.at(0).toObject();
    QCOMPARE(occ.value(QStringLiteral("id")).toInt(), occasionId);
    QCOMPARE(occ.value(QStringLiteral("name")).toString(), QStringLiteral("رمضان"));
    QCOMPARE(occ.value(QStringLiteral("themeKey")).toString(), QStringLiteral("ramadan"));
    QVERIFY(occ.value(QStringLiteral("active")).toBool());

    const QJsonArray offers = payload.value(QStringLiteral("offers")).toArray();
    QCOMPARE(offers.size(), 1);
    const QJsonObject off = offers.at(0).toObject();
    QCOMPARE(off.value(QStringLiteral("occasionId")).toInt(), occasionId);
    QCOMPARE(off.value(QStringLiteral("productId")).toInt(), m_productId);
    QCOMPARE(off.value(QStringLiteral("offerPriceCents")).toString(), QStringLiteral("999"));
    QCOMPARE(off.value(QStringLiteral("discountPercent")).toString(), QStringLiteral("10"));
    QCOMPARE(off.value(QStringLiteral("bonusPieces")).toString(), QStringLiteral("2"));
}

void SyncServerTest::occasionsSyncRequiresHmac()
{
    QFile::remove(m_dbPath);
    data::Database db(m_dbPath, data::DatabaseMode::Server);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QJsonObject body;
    body.insert(QStringLiteral("occasions"), QJsonArray());
    body.insert(QStringLiteral("offers"), QJsonArray());
    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/occasions/sync").arg(port)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = manager.post(request, json);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
    reply->deleteLater();
}

void SyncServerTest::sync_server_rejects_bad_hmac_for_products()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QJsonObject product;
    product.insert(QStringLiteral("id"), -1);
    product.insert(QStringLiteral("barcode"), QStringLiteral("BAD-HMAC-1"));
    product.insert(QStringLiteral("name"), QStringLiteral("Bad HMAC Product"));
    product.insert(QStringLiteral("salePriceCents"), 100);
    product.insert(QStringLiteral("costPriceCents"), 50);
    product.insert(QStringLiteral("quantity"), 1);
    product.insert(QStringLiteral("unit"), QStringLiteral("piece"));
    product.insert(QStringLiteral("piecesPerPackage"), 1);
    const QJsonArray body{product};
    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/products/sync").arg(port)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader(
        "X-Mahali-Signature",
        network::SyncProtocol::hmacSha256(json, QByteArrayLiteral("wrong-key")).toHex());
    QNetworkReply* reply = manager.post(request, json);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
    reply->deleteLater();

    const auto products =
        data::ProductRepository(db).findAll(data::ProductRepository::Visibility::All);
    for (const core::Product& stored : products) {
        QVERIFY(stored.name != QStringLiteral("Bad HMAC Product"));
    }
}

void SyncServerTest::occasionsSyncInsertsAndMapsNegativeIds()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QNetworkAccessManager manager;
    auto post = [&](const QJsonObject& body, int* status) {
        const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QNetworkRequest request(
            QUrl(QStringLiteral("http://127.0.0.1:%1/api/occasions/sync").arg(port)));
        request.setRawHeader("X-Mahali-Signature",
                             network::SyncProtocol::hmacSha256(json, m_key).toHex());
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply* reply = manager.post(request, json);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        if (status != nullptr) {
            *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        }
        const QJsonObject response = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return response;
    };

    QJsonObject occasion;
    occasion.insert(QStringLiteral("id"), -1);
    occasion.insert(QStringLiteral("name"), QStringLiteral("مناسبة الهاتف"));
    occasion.insert(QStringLiteral("startsAt"), QStringLiteral("2026-05-01T00:00:00.000"));
    occasion.insert(QStringLiteral("endsAt"), QStringLiteral("2026-05-10T23:59:59.999"));
    occasion.insert(QStringLiteral("icon"), QStringLiteral("🎉"));
    occasion.insert(QStringLiteral("active"), true);
    occasion.insert(QStringLiteral("createdAt"), QStringLiteral("2026-04-01T00:00:00.000"));
    occasion.insert(QStringLiteral("themeKey"), QString());

    QJsonObject offer;
    offer.insert(QStringLiteral("id"), -10);
    offer.insert(QStringLiteral("occasionId"), -1);
    offer.insert(QStringLiteral("productId"), m_productId);
    offer.insert(QStringLiteral("offerPriceCents"), QStringLiteral("1500"));
    offer.insert(QStringLiteral("discountPercent"), QJsonValue::Null);
    offer.insert(QStringLiteral("bonusPieces"), QStringLiteral("0"));

    QJsonObject body;
    body.insert(QStringLiteral("occasions"), QJsonArray{occasion});
    body.insert(QStringLiteral("offers"), QJsonArray{offer});

    int status = 0;
    const QJsonObject response = post(body, &status);
    QCOMPARE(status, 200);
    QVERIFY(response.value(QStringLiteral("ok")).toBool());

    const QJsonObject occasionMap =
        response.value(QStringLiteral("occasionIdMap")).toObject();
    const int newOccasionId = occasionMap.value(QStringLiteral("-1")).toInt();
    QVERIFY(newOccasionId > 0);
    const QJsonObject offerMap = response.value(QStringLiteral("offerIdMap")).toObject();
    QVERIFY(offerMap.value(QStringLiteral("-10")).toInt() > 0);

    const auto storedOccasion = data::OccasionRepository(db).findById(newOccasionId);
    QVERIFY(storedOccasion.has_value());
    QCOMPARE(storedOccasion->name, QStringLiteral("مناسبة الهاتف"));

    const auto storedOffers =
        data::OccasionOfferRepository(db).findByOccasionId(newOccasionId);
    QCOMPARE(storedOffers.size(), 1);
    QCOMPARE(storedOffers.front().productId, m_productId);
    QCOMPARE(storedOffers.front().offerPriceCents.value_or(0), 1500LL);

    // A second push updates by the now-positive id instead of inserting again.
    QJsonObject updated = occasion;
    updated.insert(QStringLiteral("id"), newOccasionId);
    updated.insert(QStringLiteral("name"), QStringLiteral("اسم محدّث"));
    QJsonObject updateBody;
    updateBody.insert(QStringLiteral("occasions"), QJsonArray{updated});
    updateBody.insert(QStringLiteral("offers"), QJsonArray());
    post(updateBody, &status);
    QCOMPARE(status, 200);
    const auto updatedStored = data::OccasionRepository(db).findById(newOccasionId);
    QVERIFY(updatedStored.has_value());
    QCOMPARE(updatedStored->name, QStringLiteral("اسم محدّث"));
    QCOMPARE(data::OccasionRepository(db).findAll().size(), 1);
}

void SyncServerTest::occasionsSyncUpdatesModeAndDeletes()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    core::Occasion first;
    first.name = QStringLiteral("تبقى");
    first.startsAt = QStringLiteral("2026-01-01");
    first.endsAt = QStringLiteral("2026-01-31");
    first.active = true;
    first.createdAt = QStringLiteral("2026-01-01T00:00:00.000");
    const int keepId = data::OccasionRepository(db).insert(first);
    QVERIFY(keepId > 0);

    core::Occasion second = first;
    second.name = QStringLiteral("تُحذف");
    const int deleteId = data::OccasionRepository(db).insert(second);
    QVERIFY(deleteId > 0);

    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    QJsonObject body;
    body.insert(QStringLiteral("occasions"), QJsonArray());
    body.insert(QStringLiteral("offers"), QJsonArray());
    body.insert(QStringLiteral("mode"), QStringLiteral("manual"));
    body.insert(QStringLiteral("activeOccasionId"), keepId);
    body.insert(QStringLiteral("deletedOccasionIds"), QJsonArray{deleteId});
    body.insert(QStringLiteral("deletedOfferIds"), QJsonArray());

    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/occasions/sync").arg(port)));
    request.setRawHeader("X-Mahali-Signature",
                         network::SyncProtocol::hmacSha256(json, m_key).toHex());
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = manager.post(request, json);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
    reply->deleteLater();

    const data::SettingRepository settings(db);
    QCOMPARE(settings.value(QStringLiteral("occasion_mode")).value_or(QString()),
             QStringLiteral("manual"));
    QCOMPARE(settings.value(QStringLiteral("active_occasion_id")).value_or(QString()).toInt(),
             keepId);
    QVERIFY(data::OccasionRepository(db).findById(keepId).has_value());
    QVERIFY(!data::OccasionRepository(db).findById(deleteId).has_value());
}

// The PC must keep the phone's already-discounted price and total, and stamp the
// phone's occasion, even though the PC has its own 20% offer for that product.
void SyncServerTest::pc_trusts_phone_total_and_occasion()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);

    core::Occasion occasion;
    occasion.name = QStringLiteral("عرض الحاسوب");
    occasion.startsAt = QDate::currentDate().toString(Qt::ISODate);
    occasion.endsAt = QDate::currentDate().toString(Qt::ISODate);
    occasion.active = true;
    occasion.createdAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    const int occasionId = data::OccasionRepository(db).insert(occasion);
    QVERIFY(occasionId > 0);

    core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = m_productId;
    offer.discountPercent = 20;
    QVERIFY(data::OccasionOfferRepository(db).insert(offer) > 0);

    // The phone sold at 9600 (20% off 12000). If the PC re-priced it, it would
    // apply the 20% again and write 7680.
    QJsonObject op = saleOp(501, m_deviceId, m_productId, 1, 9600);
    op.insert(QStringLiteral("occasionId"), occasionId);

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QVERIFY2(result.errors.isEmpty(),
             result.errors.isEmpty() ? "" : qPrintable(result.errors.front().message));
    QCOMPARE(result.applied.size(), 1);

    const auto sales = data::SaleRepository(db).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().totalCents, 9600LL);
    QCOMPARE(sales.front().occasionId.value_or(0), occasionId);

    const auto lines = data::SaleItemRepository(db).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().unitPriceCents, 9600LL);
}

// A sale recorded on the PC itself still re-prices from the local occasion and
// offers: trustRemotePrices is false by default.
void SyncServerTest::pc_resolves_offers_for_local_sales()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);

    core::Occasion occasion;
    occasion.name = QStringLiteral("عرض محلي");
    occasion.startsAt = QDate::currentDate().toString(Qt::ISODate);
    occasion.endsAt = QDate::currentDate().toString(Qt::ISODate);
    occasion.active = true;
    occasion.createdAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    const int occasionId = data::OccasionRepository(db).insert(occasion);
    QVERIFY(occasionId > 0);

    core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = m_productId;
    offer.discountPercent = 20;
    QVERIFY(data::OccasionOfferRepository(db).insert(offer) > 0);

    data::OccasionRepository occasions(db);
    data::SettingRepository settings(db);
    data::OccasionService service(db, occasions, settings);
    QVERIFY(service.activate(occasionId));

    core::SaleItem item;
    item.productId = m_productId;
    item.quantity = 1;
    item.unitPriceCents = 12000;
    item.unitKind = QStringLiteral("piece");
    item.piecesConsumed = 1;

    data::SaleService sales(db);
    const data::SaleRecordResult result =
        sales.recordSale({item}, m_openSessionId, QStringLiteral("pc-local"), false);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.totalCents, 9600LL);

    const auto rows = data::SaleRepository(db).findAll();
    QCOMPARE(rows.size(), std::size_t(1));
    QCOMPARE(rows.front().totalCents, 9600LL);
    QCOMPARE(rows.front().occasionId.value_or(0), occasionId);
}

void SyncServerTest::phone_sale_rolls_back_on_invalid_payload()
{
    QFile::remove(m_dbPath);
    seedDatabase();

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncProcessor processor(db);

    {
        QJsonObject op = saleOp(601, m_deviceId, m_productId, 1, 12000);
        op.remove(QStringLiteral("amountCents"));
        const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
        QCOMPARE(result.errors.size(), 1);
        QVERIFY2(result.errors.front().message.contains(QStringLiteral("amountCents")),
                 qPrintable(result.errors.front().message));
        QCOMPARE(data::SaleRepository(db).findAll().size(), std::size_t(0));
    }

    {
        QJsonObject op = saleOp(602, m_deviceId, m_productId, 1, 12000);
        op.remove(QStringLiteral("occasionId"));
        const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
        QCOMPARE(result.errors.size(), 1);
        QVERIFY2(result.errors.front().message.contains(QStringLiteral("occasionId")),
                 qPrintable(result.errors.front().message));
        QCOMPARE(data::SaleRepository(db).findAll().size(), std::size_t(0));
    }
}

void SyncServerTest::supplier_invoice_endpoint_receives_image()
{
    // Keep the staging files out of the developer's real app-data folder.
    QStandardPaths::setTestModeEnabled(true);

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    const QString uuid = QStringLiteral("aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee");
    // A JPEG SOI/APP0 prefix is enough for the endpoint's format guard; no
    // decoder runs in this phase.
    const QByteArray image = QByteArray::fromHex("ffd8ffe000104a4649460001010000010001");
    QJsonObject body;
    body.insert(QStringLiteral("uuid"), uuid);
    body.insert(QStringLiteral("imageBase64"), QString::fromLatin1(image.toBase64()));
    body.insert(QStringLiteral("createdAt"), QStringLiteral("2026-12-01T10:11:12.000Z"));
    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);

    int status = 0;
    const QJsonObject response = postSupplierInvoice(port, m_key, json, &status);
    QCOMPARE(status, 200);
    QVERIFY(response.value(QStringLiteral("ok")).toBool());
    QCOMPARE(response.value(QStringLiteral("alreadyApplied")).toBool(), false);
    QCOMPARE(response.value(QStringLiteral("uuid")).toString(), uuid);
    QCOMPARE(response.value(QStringLiteral("status")).toString(),
             QStringLiteral("pending_review"));
    QVERIFY(response.value(QStringLiteral("id")).toInt() > 0);

    data::SupplierInvoiceRepository invoices(db);
    const auto stored = invoices.findByUuid(uuid);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->status, QStringLiteral("pending_review"));
    QCOMPARE(stored->createdAt, QStringLiteral("2026-12-01T10:11:12.000Z"));
    QCOMPARE(stored->localPath,
             QStringLiteral("pc_supplier_invoices/%1.jpg").arg(uuid));

    const QString path = data::SupplierInvoiceRepository::pcImagePath(stored->localPath);
    QVERIFY2(QFileInfo::exists(path), qPrintable(path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), image);
    file.close();
    QFile::remove(path);
}

void SyncServerTest::supplier_invoice_endpoint_idempotent()
{
    QStandardPaths::setTestModeEnabled(true);

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    const QString uuid = QStringLiteral("11111111-2222-3333-4444-555555555555");
    const QByteArray firstImage = QByteArray::fromHex("ffd8ffe000104a4649460001");
    const QByteArray secondImage = QByteArray::fromHex("ffd8ffe000104a4649460002");

    const auto buildBody = [&uuid](const QByteArray& image) {
        QJsonObject body;
        body.insert(QStringLiteral("uuid"), uuid);
        body.insert(QStringLiteral("imageBase64"), QString::fromLatin1(image.toBase64()));
        body.insert(QStringLiteral("createdAt"), QStringLiteral("2026-12-01T12:00:00.000Z"));
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    };

    int firstStatus = 0;
    const QJsonObject first =
        postSupplierInvoice(port, m_key, buildBody(firstImage), &firstStatus);
    QCOMPARE(firstStatus, 200);
    QCOMPARE(first.value(QStringLiteral("alreadyApplied")).toBool(), false);
    const int firstId = first.value(QStringLiteral("id")).toInt();
    QVERIFY(firstId > 0);

    // Redelivery with different bytes must be ignored, not overwrite the first
    // image or insert a second row.
    int secondStatus = 0;
    const QJsonObject second =
        postSupplierInvoice(port, m_key, buildBody(secondImage), &secondStatus);
    QCOMPARE(secondStatus, 200);
    QVERIFY(second.value(QStringLiteral("ok")).toBool());
    QCOMPARE(second.value(QStringLiteral("alreadyApplied")).toBool(), true);
    QCOMPARE(second.value(QStringLiteral("id")).toInt(), firstId);

    QCOMPARE(invoiceRowCount(db, uuid), 1);

    data::SupplierInvoiceRepository invoices(db);
    const auto stored = invoices.findByUuid(uuid);
    QVERIFY(stored.has_value());
    const QString path = data::SupplierInvoiceRepository::pcImagePath(stored->localPath);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), firstImage);
    file.close();
    QFile::remove(path);
}

void SyncServerTest::supplier_invoice_endpoint_rejects_bad_hmac()
{
    QStandardPaths::setTestModeEnabled(true);

    data::Database db(m_dbPath, data::DatabaseMode::Server);
    network::SyncServer server(db, m_key);
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    const QString uuid = QStringLiteral("99999999-8888-7777-6666-555555555555");
    const QByteArray image = QByteArray::fromHex("ffd8ffe000104a4649460001");
    QJsonObject body;
    body.insert(QStringLiteral("uuid"), uuid);
    body.insert(QStringLiteral("imageBase64"), QString::fromLatin1(image.toBase64()));
    body.insert(QStringLiteral("createdAt"), QStringLiteral("2026-12-01T13:00:00.000Z"));
    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);

    QNetworkAccessManager manager;
    QNetworkRequest request(
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/supplier_invoices").arg(port)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("X-Mahali-Signature",
                         network::SyncProtocol::hmacSha256(json,
                                                           QByteArrayLiteral("wrong-key"))
                             .toHex());
    QNetworkReply* reply = manager.post(request, json);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
    reply->deleteLater();

    QCOMPARE(invoiceRowCount(db, uuid), 0);
    const QString path = data::SupplierInvoiceRepository::pcImagePath(
        QStringLiteral("pc_supplier_invoices/%1.jpg").arg(uuid));
    QVERIFY(!QFileInfo::exists(path));
}

QTEST_GUILESS_MAIN(SyncServerTest)
#include "tst_sync_server.moc"
