#include <QtTest/QtTest>

#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QHttpServer>
#include <QHttpServerResponder>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>

#include "android_backend.h"
#include "data/applied_op_repository.h"
#include "data/cash_session_repository.h"
#include "data/customer_repository.h"
#include "data/customer_transaction_item_repository.h"
#include "data/customer_transaction_repository.h"
#include "data/database.h"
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
#include "data/sync_outbox_repository.h"
#include "network/sync_protocol.h"
#include "network/sync_server.h"
#include "printer_receipt.h"

using namespace app;

namespace {

int seedProduct(data::Database& db, const QString& barcode, long long stock)
{
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = barcode;
    product.name = QStringLiteral("منتج-بيع");
    product.salePriceCents = 100;
    product.costPriceCents = 40;
    const int id = products.save(product);
    if (id > 0) {
        products.adjustStock(id, stock, QStringLiteral("opening"));
    }
    return id;
}

int seedCustomer(data::Database& db, const QString& name, const QString& phone,
                 long long openingBalanceCents = 0, bool active = true)
{
    data::CustomerRepository customers(db);
    core::Customer customer;
    customer.name = name;
    customer.phone = phone;
    customer.openingBalanceCents = openingBalanceCents;
    customer.active = active;
    return customers.save(customer);
}

int seedWeightProduct(data::Database& db, const QString& barcode, const QString& name,
                      long long pricePerKgCents, long long costPerKgCents,
                      long long gramsInStock)
{
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = barcode;
    product.name = name;
    product.soldByWeight = true;
    product.unit = QStringLiteral("غ");
    product.salePriceCents = pricePerKgCents;
    product.costPriceCents = costPerKgCents;
    const int id = products.save(product);
    if (id > 0) {
        // ProductRepository::save writes a new product with quantity 0; the
        // opening shelf count is a stock movement, exactly as on the desktop.
        products.adjustStock(id, gramsInStock, QStringLiteral("opening"));
    }
    return id;
}

QVariantMap weightItem(int productId, long long grams, long long pricePerKgCents)
{
    QVariantMap item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), grams);
    item.insert(QStringLiteral("unitPriceCents"), pricePerKgCents);
    item.insert(QStringLiteral("unitKind"), QStringLiteral("weight"));
    item.insert(QStringLiteral("piecesConsumed"), grams);
    return item;
}

QVariantList oneItem(int productId)
{
    QVariantMap item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    item.insert(QStringLiteral("unitKind"), QStringLiteral("piece"));
    item.insert(QStringLiteral("piecesConsumed"), 1);
    return QVariantList{item};
}

// Creates a product through the phone UI's save path, so the row gets the
// negative id the PC has not assigned yet.
int createPhoneSaleProduct(AndroidBackend& backend, data::Database& db,
                           const QString& barcode)
{
    QVariantMap product;
    product.insert(QStringLiteral("name"), QStringLiteral("Phone Sale Item"));
    product.insert(QStringLiteral("barcode"), barcode);
    product.insert(QStringLiteral("salePriceCents"), 100);
    product.insert(QStringLiteral("costPriceCents"), 40);
    product.insert(QStringLiteral("quantity"), 10);
    product.insert(QStringLiteral("unit"), QStringLiteral("piece"));
    product.insert(QStringLiteral("piecesPerPackage"), 1);
    product.insert(QStringLiteral("soldByWeight"), false);
    if (!backend.saveProduct(product)) {
        return 0;
    }
    const auto rows = data::ProductRepository(db).findAll(
        data::ProductRepository::Visibility::All);
    for (const core::Product& row : rows) {
        if (row.barcode == barcode) {
            return row.id;
        }
    }
    return 0;
}

int pendingCount(AndroidBackend& backend)
{
    return backend.property("pendingCount").toInt();
}

// Minimal PC reply used by the fake QHttpServers: the phone now refuses any
// body whose HMAC does not verify, so test responses must be signed too.
void writeSignedFake(QHttpServerResponder& responder, const QJsonDocument& document,
                     const QByteArray& key = QByteArrayLiteral("key"))
{
    const QByteArray body = document.toJson(QJsonDocument::Compact);
    responder.write(
        body,
        { { QByteArray(app::network::kResponseSignatureHeader),
            app::network::SyncProtocol::hmacSha256(body, key).toHex() } },
        QHttpServerResponder::StatusCode::Ok);
}

void flush(AndroidBackend& backend)
{
    // The drain now runs on a worker thread so the Android UI is never blocked
    // by a nested QEventLoop. Wait for the finished handler to hand control
    // back before the test inspects the database.
    QSignalSpy syncingSpy(&backend, &AndroidBackend::syncingChanged);
    QMetaObject::invokeMethod(&backend, "flushOutbox", Qt::DirectConnection);
    while (backend.syncing()) {
        if (!syncingSpy.wait(8000)) {
            QFAIL("outbox flush did not finish within 8 seconds");
            return;
        }
    }
}

// The backend now reads the PC address and key from its own stored settings,
// so a test pairs first and then calls the argument-free sync/sale methods.
void connectToServer(AndroidBackend& backend, const QString& url,
                     const QString& key = QStringLiteral("key"))
{
    backend.setServerUrl(url);
    backend.setSyncKey(key);
}

quint16 freePort()
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

} // namespace

class AndroidBackendTest : public QObject
{
    Q_OBJECT

private slots:
    void sync_products_without_barcode_reaches_the_phone();
    void sync_products_carries_quick_item_fields();
    void sync_products_tolerates_null_and_missing_fields();
    void sync_failure_reports_the_sql_error();
    void response_is_signed();
    void new_phone_product_pushed_and_remapped();
    void sale_with_negative_product_id_succeeds();
    void remap_updates_pending_sales();
    void remap_updates_pending_purchases();
    void sale_waits_for_product_remap_before_flush();
    void updated_product_syncs_to_pc();
    void send_sale_surfaces_server_error_message();
    void offline_sale_is_saved_locally_and_queued();
    void pending_sale_survives_backend_restart();
    void flush_outbox_syncs_after_server_returns();
    void replayed_pending_sale_does_not_duplicate_on_server();
    void weight_sale_persists_correct_fields();
    void mixed_cart_piece_and_weight_totals_correct();
    void weight_sale_rejected_if_product_not_weighted();
    void sale_allowed_when_local_stock_is_zero();
    void sale_allowed_when_local_stock_insufficient();
    void settings_persist_across_restarts();
    void send_sale_uses_stored_connection();
    void appVersion_returns_non_empty();
    void device_id_is_stable();
    void local_sales_returns_device_only();
    void local_sales_persists_across_restart();
    void fetch_store_sales_requires_connection();
    void fetch_store_sales_loads_from_server();
    void sale_items_returns_empty_for_foreign_sale();
    void sync_occasions_populates_phone();
    void occasions_persist_across_restart();
    void phone_created_occasion_remaps_on_push();
    void sale_applies_offer_discount();
    void toggling_mode_updates_occasion_service();
    void sync_pulls_mode_and_active_from_pc();
    void supplier_invoice_saved_locally();
    void supplier_invoice_upload_pending_on_no_endpoint();
    void supplier_invoice_upload_marks_uploaded_on_success();
    void escpos_receipt_has_layout_and_cut();
    void escpos_receipt_formats_weight_line();
    void escpos_receipt_handles_empty_sale();
    void sync_customers_pulls_from_pc();
    void phone_creates_customer_remaps_on_push();
    void record_customer_debt_queues_correct_payload();
};

// The desktop stores "no barcode" as SQL NULL because products.barcode is
// UNIQUE: a shop with two carton-less items is normal. The server sends those
// rows with an empty barcode string, so binding that string on the phone makes
// the second INSERT hit the UNIQUE constraint and the whole sync fail.
void AndroidBackendTest::sync_products_without_barcode_reaches_the_phone()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    {
        data::ProductRepository products(serverDb);
        core::Product first;
        first.name = QStringLiteral("خبز");
        first.barcode.clear();
        first.salePriceCents = 100;
        first.costPriceCents = 50;
        QVERIFY(products.save(first) > 0);

        core::Product second;
        second.name = QStringLiteral("حليب");
        second.barcode.clear();
        second.salePriceCents = 200;
        second.costPriceCents = 100;
        QVERIFY(products.save(second) > 0);
    }

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    backend.syncProducts();
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.takeFirst().at(0).toString();
    QVERIFY2(status.startsWith(QStringLiteral("Sync successful")), qPrintable(status));

    const auto rows = data::ProductRepository(phoneDb).findAll();
    QCOMPARE(rows.size(), 2);
}

// The products table grew is_quick_item, restock_days and last_restocked_at.
// They exist in the shared schema the phone opens, so the pull has to carry
// them across instead of leaving every synced product on the column defaults.
void AndroidBackendTest::sync_products_carries_quick_item_fields()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    {
        data::ProductRepository products(serverDb);
        core::Product quick;
        quick.barcode = QStringLiteral("Q-1");
        quick.name = QStringLiteral("قهوة");
        quick.costPriceCents = 300;
        quick.salePriceCents = 500;
        quick.unit = QStringLiteral("وحدة");
        quick.packageSize = 12;
        quick.active = false;
        quick.soldByWeight = false;
        quick.packageName = QStringLiteral("علبة");
        quick.piecesPerPackage = 12;
        quick.packageBarcode = QStringLiteral("Q-1c");
        quick.packageCostCents = 2400;
        quick.isQuickItem = true;
        quick.restockDays = 7;
        quick.lastRestockedAt = QStringLiteral("2026-01-02");
        const int quickId = products.save(quick);
        QVERIFY(quickId > 0);
        products.adjustStock(quickId, 4, QStringLiteral("test"));
    }

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    backend.syncProducts();
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.takeFirst().at(0).toString();
    QVERIFY2(status.startsWith(QStringLiteral("Sync successful")), qPrintable(status));

    const auto rows = data::ProductRepository(phoneDb).findAll();
    QCOMPARE(rows.size(), 1);
    const core::Product& synced = rows.front();
    QCOMPARE(synced.barcode, QStringLiteral("Q-1"));
    QCOMPARE(synced.name, QStringLiteral("قهوة"));
    QCOMPARE(synced.costPriceCents, 300LL);
    QCOMPARE(synced.salePriceCents, 500LL);
    QCOMPARE(synced.quantity, 4LL);
    QCOMPARE(synced.unit, QStringLiteral("وحدة"));
    QCOMPARE(synced.packageSize, 12);
    QVERIFY(!synced.active);
    QVERIFY(!synced.soldByWeight);
    QCOMPARE(synced.packageName, QStringLiteral("علبة"));
    QCOMPARE(synced.piecesPerPackage, 12);
    QCOMPARE(synced.packageBarcode, QStringLiteral("Q-1c"));
    QCOMPARE(synced.packageCostCents, 2400LL);
    QVERIFY(synced.isQuickItem);
    QCOMPARE(synced.restockDays, 7);
    QCOMPARE(synced.lastRestockedAt, QStringLiteral("2026-01-02"));
}

// A desktop that predates the newer columns sends no key, and JSON can carry an
// explicit null. Neither may reach a NOT NULL column as SQL NULL: strings fall
// back to "" and numbers to 0. One row is complete, the other is deliberately
// sparse, so both branches are exercised by the same payload.
void AndroidBackendTest::sync_products_tolerates_null_and_missing_fields()
{
    QHttpServer fake;
    fake.route(QStringLiteral("/api/products"),
               [](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                   QJsonObject full;
                   full.insert(QStringLiteral("id"), 1);
                   full.insert(QStringLiteral("barcode"), QStringLiteral("FULL"));
                   full.insert(QStringLiteral("name"), QStringLiteral("كامل"));
                   full.insert(QStringLiteral("costPriceCents"), 100);
                   full.insert(QStringLiteral("salePriceCents"), 200);
                   full.insert(QStringLiteral("quantity"), 3);
                   full.insert(QStringLiteral("unit"), QStringLiteral("وحدة"));
                   full.insert(QStringLiteral("packageSize"), 12);
                   full.insert(QStringLiteral("active"), true);
                   full.insert(QStringLiteral("soldByWeight"), false);
                   full.insert(QStringLiteral("packageName"), QStringLiteral("علبة"));
                   full.insert(QStringLiteral("piecesPerPackage"), 12);
                   full.insert(QStringLiteral("packageBarcode"), QStringLiteral("FULLc"));
                   full.insert(QStringLiteral("packageCostCents"), 900);
                   full.insert(QStringLiteral("isQuickItem"), true);
                   full.insert(QStringLiteral("restockDays"), 5);
                   full.insert(QStringLiteral("lastRestockedAt"), QStringLiteral("2026-02-03"));

                   QJsonObject sparse;
                   sparse.insert(QStringLiteral("id"), 2);
                   sparse.insert(QStringLiteral("barcode"), QStringLiteral("SPARSE"));
                   sparse.insert(QStringLiteral("name"), QStringLiteral("ناقص"));
                   sparse.insert(QStringLiteral("unit"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("packageName"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("packageBarcode"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("piecesPerPackage"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("packageCostCents"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("isQuickItem"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("restockDays"), QJsonValue::Null);
                   sparse.insert(QStringLiteral("lastRestockedAt"), QJsonValue::Null);

                   QJsonArray array;
                   array.append(full);
                   array.append(sparse);
                   writeSignedFake(responder, QJsonDocument(array));
               });
    QVERIFY(fake.listen(QHostAddress::LocalHost, 0));
    const quint16 port = fake.serverPorts().isEmpty() ? 0 : fake.serverPorts().first();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    backend.syncProducts();
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.takeFirst().at(0).toString();
    QVERIFY2(status.startsWith(QStringLiteral("Sync successful")), qPrintable(status));

    const auto rows = data::ProductRepository(phoneDb).findAll();
    QCOMPARE(rows.size(), 2);

    const core::Product* complete = nullptr;
    const core::Product* sparse = nullptr;
    for (const core::Product& row : rows) {
        if (row.barcode == QStringLiteral("FULL")) {
            complete = &row;
        } else if (row.barcode == QStringLiteral("SPARSE")) {
            sparse = &row;
        }
    }
    QVERIFY(complete != nullptr);
    QVERIFY(sparse != nullptr);
    QCOMPARE(complete->packageBarcode, QStringLiteral("FULLc"));
    QCOMPARE(complete->packageCostCents, 900LL);
    QCOMPARE(complete->isQuickItem, true);
    QCOMPARE(complete->lastRestockedAt, QStringLiteral("2026-02-03"));

    QCOMPARE(sparse->unit, QStringLiteral(""));
    QCOMPARE(sparse->packageName, QStringLiteral(""));
    QCOMPARE(sparse->packageBarcode, QStringLiteral(""));
    QCOMPARE(sparse->piecesPerPackage, 0);
    QCOMPARE(sparse->packageCostCents, 0LL);
    QCOMPARE(sparse->isQuickItem, false);
    QCOMPARE(sparse->restockDays, 0);
    QCOMPARE(sparse->lastRestockedAt, QStringLiteral(""));
}

// A SQL failure must reach the phone as the driver's own words, not "insert
// product": the owner has to know which constraint refused the row.
void AndroidBackendTest::sync_failure_reports_the_sql_error()
{
    QHttpServer fake;
    fake.route(QStringLiteral("/api/products"),
               [](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                   QJsonObject row;
                   row.insert(QStringLiteral("id"), 1);
                   row.insert(QStringLiteral("barcode"), QStringLiteral("DUP"));
                   row.insert(QStringLiteral("name"), QStringLiteral("A"));
                   row.insert(QStringLiteral("salePriceCents"), 100);
                   row.insert(QStringLiteral("costPriceCents"), 50);
                   row.insert(QStringLiteral("quantity"), 1);
                   row.insert(QStringLiteral("unit"), QString());
                   row.insert(QStringLiteral("soldByWeight"), false);
                   row.insert(QStringLiteral("piecesPerPackage"), 1);
                   row.insert(QStringLiteral("packageName"), QStringLiteral("كرتونة"));
                   row.insert(QStringLiteral("isQuickItem"), false);
                   row.insert(QStringLiteral("restockDays"), 1);
                   row.insert(QStringLiteral("lastRestockedAt"), QStringLiteral("2026-01-02"));

                   QJsonObject duplicate = row;
                   duplicate.insert(QStringLiteral("id"), 2);
                   duplicate.insert(QStringLiteral("name"), QStringLiteral("B"));

                   QJsonArray array;
                   array.append(row);
                   array.append(duplicate);
                   writeSignedFake(responder, QJsonDocument(array));
               });
    QVERIFY(fake.listen(QHostAddress::LocalHost, 0));
    const quint16 port = fake.serverPorts().isEmpty() ? 0 : fake.serverPorts().first();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    backend.syncProducts();
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.takeFirst().at(0).toString();
    QVERIFY2(status.contains(QStringLiteral("UNIQUE constraint")), qPrintable(status));
    QVERIFY2(backend.property("lastError").toString().contains(
                 QStringLiteral("UNIQUE constraint")),
             qPrintable(status));
}

// A response without the PC's HMAC must never reach the database. A LAN
// attacker who can answer the request cannot forge prices or stock this way.
void AndroidBackendTest::response_is_signed()
{
    QHttpServer fake;
    fake.route(QStringLiteral("/api/products"),
               [](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                   QJsonObject row;
                   row.insert(QStringLiteral("id"), 1);
                   row.insert(QStringLiteral("name"), QStringLiteral("Unsigned"));
                   row.insert(QStringLiteral("barcode"), QStringLiteral("UNSIGNED"));
                   QJsonArray array;
                   array.append(row);
                   // Deliberately unsigned.
                   responder.write(QJsonDocument(array),
                                   QHttpServerResponder::StatusCode::Ok);
               });
    QVERIFY(fake.listen(QHostAddress::LocalHost, 0));
    const quint16 port = fake.serverPorts().isEmpty() ? 0 : fake.serverPorts().first();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    backend.syncProducts();
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(backend.lastError().contains(
        QStringLiteral("invalid server response signature")));

    const auto products = data::ProductRepository(phoneDb).findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(products.size(), std::size_t(0));
}

void AndroidBackendTest::new_phone_product_pushed_and_remapped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QVariantMap product;
    product.insert(QStringLiteral("name"), QStringLiteral("Phone Widget"));
    product.insert(QStringLiteral("barcode"), QStringLiteral("PHONE-1"));
    product.insert(QStringLiteral("costPriceCents"), 1500);
    product.insert(QStringLiteral("salePriceCents"), 2500);
    product.insert(QStringLiteral("quantity"), 7);
    product.insert(QStringLiteral("unit"), QStringLiteral("piece"));
    product.insert(QStringLiteral("piecesPerPackage"), 1);
    product.insert(QStringLiteral("packageName"), QStringLiteral("carton"));
    product.insert(QStringLiteral("soldByWeight"), false);
    QVERIFY2(backend.saveProduct(product), qPrintable(backend.lastError()));

    data::ProductRepository phoneProducts(phoneDb);
    const auto phoneRows = phoneProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(phoneRows.size(), std::size_t(1));
    const core::Product& staged = phoneRows.front();
    QVERIFY(staged.id < 0);
    QCOMPARE(staged.name, QStringLiteral("Phone Widget"));
    QCOMPARE(staged.quantity, 7LL);
    const int negativeId = staged.id;

    QSignalSpy finished(&backend, &AndroidBackend::productSyncFinished);
    backend.syncProductsToPc();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QVERIFY2(finished.takeFirst().at(0).toBool(),
             qPrintable(backend.lastError()));

    data::ProductRepository serverProducts(serverDb);
    const auto serverRows = serverProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(serverRows.size(), std::size_t(1));
    const core::Product& inserted = serverRows.front();
    QVERIFY(inserted.id > 0);
    QCOMPARE(inserted.name, QStringLiteral("Phone Widget"));
    QCOMPARE(inserted.barcode, QStringLiteral("PHONE-1"));
    QCOMPARE(inserted.costPriceCents, 1500LL);
    QCOMPARE(inserted.salePriceCents, 2500LL);
    QCOMPARE(inserted.quantity, 7LL);

    const auto remapped = phoneProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(remapped.size(), std::size_t(1));
    QCOMPARE(remapped.front().id, inserted.id);
    QVERIFY(!phoneProducts.findById(negativeId).has_value());
    QCOMPARE(data::StockMovementRepository(phoneDb).sumByProductId(inserted.id), 7LL);
}

// A standalone phone must be able to sell a product it just created, before
// the PC has ever assigned that product an id.
void AndroidBackendTest::sale_with_negative_product_id_succeeds()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    const int productId = createPhoneSaleProduct(
        backend, phoneDb, QStringLiteral("NEG-SALE-1"));
    QVERIFY(productId < 0);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    QVERIFY2(backend.sendSale(oneItem(productId), 1.0),
             qPrintable(backend.lastError()));
    QVERIFY(statusSpy.count() >= 1);
    QVERIFY2(statusSpy.last().at(0).toString().contains(
                 QStringLiteral("saved locally")),
             qPrintable(statusSpy.last().at(0).toString()));

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    const auto lines =
        data::SaleItemRepository(phoneDb).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().productId, productId);
    QCOMPARE(lines.front().quantity, 1LL);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, 9LL);

    const auto pending = data::SyncOutboxRepository(phoneDb).findPending(10);
    QCOMPARE(pending.size(), std::size_t(1));
    QCOMPARE(pending.front().op.items.size(), 1);
    QCOMPARE(pending.front().op.items.front().productId, productId);
    QCOMPARE(pendingCount(backend), 1);
}

// The queued sale is written with the phone-local negative id. Product sync
// remaps the product, the local sale lines, the stock movements, and the
// pending outbox payload; the PC then receives the sale against its own id.
void AndroidBackendTest::remap_updates_pending_sales()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const int negativeId = createPhoneSaleProduct(
        backend, phoneDb, QStringLiteral("NEG-SALE-2"));
    QVERIFY(negativeId < 0);

    // No connection yet: the sale must be saved and queued, not sent.
    QVERIFY2(backend.sendSale(oneItem(negativeId), 1.0),
             qPrintable(backend.lastError()));
    const auto pending = data::SyncOutboxRepository(phoneDb).findPending(10);
    QCOMPARE(pending.size(), std::size_t(1));
    const int outboxId = pending.front().id;
    QCOMPARE(pending.front().op.items.front().productId, negativeId);

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy finished(&backend, &AndroidBackend::productSyncFinished);
    backend.syncProductsToPc();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QVERIFY2(finished.takeFirst().at(0).toBool(),
             qPrintable(backend.lastError()));

    data::ProductRepository phoneProducts(phoneDb);
    QVERIFY(!phoneProducts.findById(negativeId).has_value());
    const auto remapped = phoneProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(remapped.size(), std::size_t(1));
    const int positiveId = remapped.front().id;
    QVERIFY(positiveId > 0);

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    const auto lines =
        data::SaleItemRepository(phoneDb).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().productId, positiveId);
    QCOMPARE(data::StockMovementRepository(phoneDb).sumByProductId(positiveId),
             9LL);

    const auto rewritten = data::SyncOutboxRepository(phoneDb).findById(outboxId);
    QVERIFY(rewritten.has_value());
    QCOMPARE(rewritten->op.items.size(), 1);
    QCOMPARE(rewritten->op.items.front().productId, positiveId);

    flush(backend);
    QCOMPARE(pendingCount(backend), 0);

    const auto serverSales = data::SaleRepository(serverDb).findAll();
    QCOMPARE(serverSales.size(), std::size_t(1));
    const auto serverLines =
        data::SaleItemRepository(serverDb).findBySaleId(serverSales.front().id);
    QCOMPARE(serverLines.size(), std::size_t(1));
    QCOMPARE(serverLines.front().productId, positiveId);
}

// Draining must never put a negative product id on the wire. A flush called
// while the product is still phone-local pushes the catalog first, then the
// remapped sale.
void AndroidBackendTest::remap_updates_pending_purchases()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const int negativeId = createPhoneSaleProduct(
        backend, phoneDb, QStringLiteral("NEG-BUY-1"));
    QVERIFY(negativeId < 0);

    QVERIFY2(backend.recordPurchase(negativeId, 5, 50.0),
             qPrintable(backend.lastError()));

    const auto pending = data::SyncOutboxRepository(phoneDb).findPending(10);
    QCOMPARE(pending.size(), std::size_t(1));
    const int outboxId = pending.front().id;
    QCOMPARE(pending.front().op.type, core::SyncOpType::Purchase);
    QCOMPARE(pending.front().op.items.front().productId, negativeId);

    const auto before = data::PurchaseRepository(phoneDb).findAll();
    QCOMPARE(before.size(), 1);
    const int purchaseId = before.front().id;
    QCOMPARE(data::PurchaseItemRepository(phoneDb).findByPurchase(purchaseId)
                 .front().productId.value_or(0),
             negativeId);

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy finished(&backend, &AndroidBackend::productSyncFinished);
    backend.syncProductsToPc();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QVERIFY2(finished.takeFirst().at(0).toBool(),
             qPrintable(backend.lastError()));

    data::ProductRepository phoneProducts(phoneDb);
    const auto remapped = phoneProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(remapped.size(), std::size_t(1));
    const int positiveId = remapped.front().id;
    QVERIFY(positiveId > 0);
    QCOMPARE(data::ProductRepository(phoneDb).findById(positiveId)->quantity, 15LL);

    const auto purchaseItem =
        data::PurchaseItemRepository(phoneDb).findByPurchase(purchaseId).front();
    QCOMPARE(purchaseItem.productId.value_or(0), positiveId);

    const auto rewritten = data::SyncOutboxRepository(phoneDb).findById(outboxId);
    QVERIFY(rewritten.has_value());
    QCOMPARE(rewritten->op.items.front().productId, positiveId);
}

void AndroidBackendTest::sale_waits_for_product_remap_before_flush()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const int negativeId = createPhoneSaleProduct(
        backend, phoneDb, QStringLiteral("NEG-SALE-3"));
    QVERIFY(negativeId < 0);
    QVERIFY2(backend.sendSale(oneItem(negativeId), 1.0),
             qPrintable(backend.lastError()));

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    flush(backend);

    QTRY_VERIFY_WITH_TIMEOUT(pendingCount(backend) == 0, 8000);

    data::ProductRepository phoneProducts(phoneDb);
    const auto remapped = phoneProducts.findAll(
        data::ProductRepository::Visibility::All);
    QCOMPARE(remapped.size(), std::size_t(1));
    const int positiveId = remapped.front().id;
    QVERIFY(positiveId > 0);

    const auto serverSales = data::SaleRepository(serverDb).findAll();
    QCOMPARE(serverSales.size(), std::size_t(1));
    const auto serverLines =
        data::SaleItemRepository(serverDb).findBySaleId(serverSales.front().id);
    QCOMPARE(serverLines.size(), std::size_t(1));
    QCOMPARE(serverLines.front().productId, positiveId);
}

void AndroidBackendTest::updated_product_syncs_to_pc()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    int productId = 0;
    {
        data::ProductRepository products(serverDb);
        core::Product product;
        product.name = QStringLiteral("Shared Product");
        product.barcode = QStringLiteral("SHARED-1");
        product.costPriceCents = 100;
        product.salePriceCents = 200;
        product.unit = QStringLiteral("piece");
        product.piecesPerPackage = 1;
        productId = products.save(product);
        QVERIFY(productId > 0);
        products.adjustStock(productId, 5, QStringLiteral("opening"));
    }

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy pullSpy(&backend, &AndroidBackend::syncStatusChanged);
    backend.syncProducts();
    QVERIFY(pullSpy.wait(5000));
    QVERIFY2(pullSpy.takeFirst().at(0).toString().startsWith(
                 QStringLiteral("Sync successful")),
             qPrintable(backend.lastError()));

    // A PC sale after the phone's last pull makes the phone's cached absolute
    // quantity stale. Pushing an edit must not resurrect the sold units.
    data::ProductRepository(serverDb).adjustStock(
        productId, -2, QStringLiteral("pc sale after phone pull"));

    QVariantMap update;
    update.insert(QStringLiteral("id"), productId);
    update.insert(QStringLiteral("name"), QStringLiteral("Shared Product"));
    update.insert(QStringLiteral("barcode"), QStringLiteral("SHARED-1"));
    update.insert(QStringLiteral("costPriceCents"), 100);
    update.insert(QStringLiteral("salePriceCents"), 999);
    update.insert(QStringLiteral("quantity"), 5);
    update.insert(QStringLiteral("unit"), QStringLiteral("piece"));
    update.insert(QStringLiteral("piecesPerPackage"), 1);
    update.insert(QStringLiteral("active"), true);
    QVERIFY2(backend.saveProduct(update), qPrintable(backend.lastError()));

    QSignalSpy pushSpy(&backend, &AndroidBackend::productSyncFinished);
    backend.syncProductsToPc();
    QVERIFY(pushSpy.wait(5000));
    QCOMPARE(pushSpy.count(), 1);
    QVERIFY2(pushSpy.takeFirst().at(0).toBool(), qPrintable(backend.lastError()));

    const auto serverProduct = data::ProductRepository(serverDb).findById(productId);
    QVERIFY(serverProduct.has_value());
    QCOMPARE(serverProduct->salePriceCents, 999LL);
    // The metadata edit lands, but the PC's 5 - 2 = 3 units stay authoritative.
    QCOMPARE(serverProduct->quantity, 3LL);

    const auto phoneProduct = data::ProductRepository(phoneDb).findById(productId);
    QVERIFY(phoneProduct.has_value());
    QCOMPARE(phoneProduct->salePriceCents, 999LL);
}

// A 200 only means the PC answered. The sale itself can still be refused in the
// JSON body, and the phone must show that reason instead of "HTTP 200" once the
// queued operation is flushed.
void AndroidBackendTest::send_sale_surfaces_server_error_message()
{
    QHttpServer fake;
    fake.route(QStringLiteral("/api/sync"),
               [](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                   QJsonObject error;
                   error.insert(QStringLiteral("opId"), 1);
                   error.insert(QStringLiteral("errorClass"),
                                static_cast<int>(network::SyncErrorClass::Retry));
                   error.insert(QStringLiteral("message"),
                                QStringLiteral("sale rejected: no open cash session on the PC"));

                   QJsonObject payload;
                   payload.insert(QStringLiteral("ok"), false);
                   payload.insert(QStringLiteral("applied"), QJsonArray());
                   payload.insert(QStringLiteral("errors"), QJsonArray{error});
                   writeSignedFake(responder, QJsonDocument(payload));
               });
    QVERIFY(fake.listen(QHostAddress::LocalHost, 0));
    const quint16 port = fake.serverPorts().isEmpty() ? 0 : fake.serverPorts().first();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("ERR-1"), 10);
    QVERIFY(productId > 0);
    AndroidBackend backend(phoneDb);

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    const bool ok = backend.sendSale(oneItem(productId), 1.0);
    QVERIFY(ok);
    flush(backend);

    QCOMPARE(pendingCount(backend), 1);
    QVERIFY2(backend.lastError().contains(QStringLiteral("no open cash session")),
             qPrintable(backend.lastError()));
}

// Offline-first: the sale is committed locally with its outbox row before any
// network attempt, so a dead LAN leaves it durable rather than lost.
void AndroidBackendTest::offline_sale_is_saved_locally_and_queued()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("OFF-1"), 10);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(oneItem(productId), 1.0);
    QVERIFY(ok);
    QVERIFY(statusSpy.count() >= 1);
    QVERIFY2(statusSpy.last().at(0).toString().contains(QStringLiteral("saved locally")),
             qPrintable(statusSpy.last().at(0).toString()));

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    const auto lines = data::SaleItemRepository(phoneDb).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().quantity, 1LL);
    QCOMPARE(data::SyncOutboxRepository(phoneDb).countPending(), 1);
    QCOMPARE(pendingCount(backend), 1);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, 9LL);
}

// The outbox lives in the same SQLite file as the sale, so a restart does not
// lose pending work.
void AndroidBackendTest::pending_sale_survives_backend_restart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("phone.sqlite"));
    int productId = 0;
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        productId = seedProduct(phoneDb, QStringLiteral("RST-1"), 10);
        QVERIFY(productId > 0);
        AndroidBackend backend(phoneDb);
        connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
        QVERIFY(backend.sendSale(oneItem(productId), 1.0));
        QCOMPARE(pendingCount(backend), 1);
    }
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        AndroidBackend reopened(phoneDb);
        QCOMPARE(pendingCount(reopened), 1);
        QCOMPARE(data::SaleRepository(phoneDb).findAll().size(), std::size_t(1));
    }
}

// Once the PC is reachable the queue drains without recording a second sale.
void AndroidBackendTest::flush_outbox_syncs_after_server_returns()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("SYNC-1"), 10);
    QVERIFY(productId > 0);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QVERIFY(backend.sendSale(oneItem(productId), 1.0));
    QCOMPARE(pendingCount(backend), 1);

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    QCOMPARE(seedProduct(serverDb, QStringLiteral("SYNC-1"), 10), productId);
    QVERIFY(data::CashSessionRepository(serverDb).open(5000) > 0);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    flush(backend);

    QCOMPARE(pendingCount(backend), 0);
    QCOMPARE(data::SyncOutboxRepository(phoneDb).countPending(), 0);
    QCOMPARE(data::SaleRepository(serverDb).findAll().size(), std::size_t(1));
}

// Simulates an ACK that never reached the phone: the server already applied the
// operation, the outbox row is pending again, and the same opId is replayed.
void AndroidBackendTest::replayed_pending_sale_does_not_duplicate_on_server()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("ACK-1"), 10);
    QVERIFY(productId > 0);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QVERIFY(backend.sendSale(oneItem(productId), 1.0));
    QCOMPARE(pendingCount(backend), 1);

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    QCOMPARE(seedProduct(serverDb, QStringLiteral("ACK-1"), 10), productId);
    QVERIFY(data::CashSessionRepository(serverDb).open(5000) > 0);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    flush(backend);
    QCOMPARE(pendingCount(backend), 0);
    QCOMPARE(data::SaleRepository(serverDb).findAll().size(), std::size_t(1));

    // The response was lost: the durable row is still there, still pending, and
    // still carries the original opId.
    QSqlQuery reset(phoneDb.handle());
    QVERIFY(reset.exec(QStringLiteral("UPDATE sync_outbox SET status = 'pending'")));

    flush(backend);
    QCOMPARE(pendingCount(backend), 0);
    QCOMPARE(data::SaleRepository(serverDb).findAll().size(), std::size_t(1));
    QCOMPARE(data::AppliedOpRepository(serverDb).count(), 1);
}

void AndroidBackendTest::weight_sale_persists_correct_fields()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedWeightProduct(phoneDb, QStringLiteral("W-1"),
                                            QStringLiteral("لوز"), 120000, 100000, 10000);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(QVariantList{weightItem(productId, 250, 120000)},
                                     300.0);
    QVERIFY(ok);

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().totalCents, 30000LL);

    const auto lines = data::SaleItemRepository(phoneDb).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().quantity, 250LL);
    QCOMPARE(lines.front().unitKind, QStringLiteral("weight"));
    QCOMPARE(lines.front().piecesConsumed, 250LL);
    QCOMPARE(lines.front().unitPriceCents, 120000LL);
    QCOMPARE(lines.front().unitCostCents, 100000LL);

    const auto movements = data::StockMovementRepository(phoneDb).findByProductId(productId);
    QVERIFY(!movements.empty());
    QCOMPARE(movements.back().delta, -250LL);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, 9750LL);
}

void AndroidBackendTest::mixed_cart_piece_and_weight_totals_correct()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);

    data::ProductRepository products(phoneDb);
    core::Product piece;
    piece.barcode = QStringLiteral("P-1");
    piece.name = QStringLiteral("قطعة");
    piece.salePriceCents = 500;
    piece.costPriceCents = 200;
    const int pieceId = products.save(piece);
    QVERIFY(pieceId > 0);
    products.adjustStock(pieceId, 10, QStringLiteral("opening"));

    const int weightId = seedWeightProduct(phoneDb, QStringLiteral("W-2"),
                                           QStringLiteral("لوز"), 120000, 100000, 10000);
    QVERIFY(weightId > 0);

    QVariantMap pieceLine;
    pieceLine.insert(QStringLiteral("productId"), pieceId);
    pieceLine.insert(QStringLiteral("quantity"), 2);
    pieceLine.insert(QStringLiteral("unitPriceCents"), 500);
    pieceLine.insert(QStringLiteral("unitKind"), QStringLiteral("piece"));
    pieceLine.insert(QStringLiteral("piecesConsumed"), 2);

    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(
        QVariantList{pieceLine, weightItem(weightId, 250, 120000)}, 310.0);
    QVERIFY(ok);

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().totalCents, 31000LL);
}

void AndroidBackendTest::weight_sale_rejected_if_product_not_weighted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);

    data::ProductRepository products(phoneDb);
    core::Product piece;
    piece.barcode = QStringLiteral("P-2");
    piece.name = QStringLiteral("قطعة");
    piece.salePriceCents = 500;
    piece.costPriceCents = 200;
    const int pieceId = products.save(piece);
    QVERIFY(pieceId > 0);
    products.adjustStock(pieceId, 10, QStringLiteral("opening"));

    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(
        QVariantList{weightItem(pieceId, 250, 500)}, 125.0);

    // The local resolver refuses a weight line for a non-weight product, so
    // nothing is written and no outbox row is queued. The PC applies the same
    // rule even if a malformed payload reached it.
    QVERIFY(!ok);
    QCOMPARE(data::SaleRepository(phoneDb).findAll().size(), std::size_t(0));
    QCOMPARE(data::SyncOutboxRepository(phoneDb).countPending(), 0);
    QVERIFY2(backend.lastError().contains(QStringLiteral("not sold by weight")),
             qPrintable(backend.lastError()));
}

void AndroidBackendTest::sale_allowed_when_local_stock_is_zero()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("ZERO-1"), 0);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(oneItem(productId), 1.0);
    QVERIFY2(ok, qPrintable(backend.lastError()));

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().oversold, true);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, -1LL);
}

void AndroidBackendTest::sale_allowed_when_local_stock_insufficient()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("LOW-1"), 1);
    QVERIFY(productId > 0);

    QVariantMap item = oneItem(productId).front().toMap();
    item.insert(QStringLiteral("quantity"), 5);
    item.insert(QStringLiteral("piecesConsumed"), 5);

    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:1"));
    const bool ok = backend.sendSale(QVariantList{item}, 5.0);
    QVERIFY2(ok, qPrintable(backend.lastError()));

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().oversold, true);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, -4LL);
}

// The settings page has no "save" button: every edit is written through to the
// settings table. Reopening the same database must read back exactly what was
// entered, and the URL is normalized (trailing slash dropped) on the way in.
void AndroidBackendTest::settings_persist_across_restarts()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("phone.sqlite"));
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        AndroidBackend backend(phoneDb);
        backend.setServerUrl(QStringLiteral("http://test:8080/"));
        backend.setSyncKey(QStringLiteral("abc"));
        backend.setDeviceName(QStringLiteral("x"));
        QCOMPARE(backend.serverUrl(), QStringLiteral("http://test:8080"));
        QCOMPARE(backend.syncKey(), QStringLiteral("abc"));
        QCOMPARE(backend.deviceName(), QStringLiteral("x"));
    }
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        AndroidBackend reopened(phoneDb);
        QCOMPARE(reopened.serverUrl(), QStringLiteral("http://test:8080"));
        QCOMPARE(reopened.syncKey(), QStringLiteral("abc"));
        QCOMPARE(reopened.deviceName(), QStringLiteral("x"));
    }
}

// sendSale no longer takes a url/key: it must drain through the connection the
// settings page stored, which is what this proves by syncing to a live server.
void AndroidBackendTest::send_sale_uses_stored_connection()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("STORE-1"), 10);
    QVERIFY(productId > 0);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QVERIFY(backend.sendSale(oneItem(productId), 1.0));
    QCOMPARE(pendingCount(backend), 1);

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    QCOMPARE(seedProduct(serverDb, QStringLiteral("STORE-1"), 10), productId);
    QVERIFY(data::CashSessionRepository(serverDb).open(5000) > 0);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    flush(backend);

    QCOMPARE(pendingCount(backend), 0);
    QCOMPARE(data::SaleRepository(serverDb).findAll().size(), std::size_t(1));
}

void AndroidBackendTest::appVersion_returns_non_empty()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    QVERIFY(!backend.appVersion().isEmpty());
}

void AndroidBackendTest::device_id_is_stable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const QString first = backend.deviceId();
    const QString second = backend.deviceId();
    QVERIFY(!first.isEmpty());
    QCOMPARE(first, second);
}

// "مبيعاتي" is this phone's own sales only. A sale that arrived through sync
// belongs to another device and must not appear in that tab.
void AndroidBackendTest::local_sales_returns_device_only()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("LOCAL-1"), 10);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    QVERIFY(backend.sendSale(oneItem(productId), 1.0));

    core::Sale foreign;
    foreign.createdAt = QDateTime::currentDateTime();
    foreign.totalCents = 999;
    foreign.deviceId = QStringLiteral("other-device");
    foreign.receiptNumber = QStringLiteral("X-0001");
    QVERIFY(data::SaleRepository(phoneDb).insert(foreign) > 0);

    backend.refreshLocalSales();
    const QVariantList rows = backend.localSales();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.front().toMap().value(QStringLiteral("deviceId")).toString(),
             backend.deviceId());
}

void AndroidBackendTest::local_sales_persists_across_restart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("phone.sqlite"));

    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        const int productId = seedProduct(phoneDb, QStringLiteral("KEEP-1"), 10);
        QVERIFY(productId > 0);
        AndroidBackend backend(phoneDb);
        QVERIFY(backend.sendSale(oneItem(productId), 1.0));
        QCOMPARE(backend.localSales().size(), 1);
    }
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        AndroidBackend reopened(phoneDb);
        reopened.refreshLocalSales();
        QCOMPARE(reopened.localSales().size(), 1);
    }
}

void AndroidBackendTest::fetch_store_sales_requires_connection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    backend.fetchStoreSales(QStringLiteral("2026-01-01"), QStringLiteral("2026-01-01"));
    QVERIFY(backend.storeSales().isEmpty());
    QVERIFY(!backend.loadingStoreSales());
    QVERIFY2(backend.lastError().contains(QStringLiteral("connection")),
             qPrintable(backend.lastError()));
}

// Proves the phone builds the same HMAC window the PC verifies, and maps the
// string amounts back to cents: the one place the two sides could silently
// disagree.
void AndroidBackendTest::fetch_store_sales_loads_from_server()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    core::Sale sale;
    sale.createdAt = QDateTime::currentDateTime();
    sale.totalCents = 2500;
    sale.deviceId = QStringLiteral("pc-device");
    sale.receiptNumber = QStringLiteral("A-2026-0042");
    const int saleId = data::SaleRepository(serverDb).insert(sale);
    QVERIFY(saleId > 0);

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy spy(&backend, &AndroidBackend::storeSalesChanged);
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    backend.fetchStoreSales(today, today);
    QVERIFY(spy.wait(5000));
    QCOMPARE(backend.storeSales().size(), 1);

    const QVariantMap row = backend.storeSales().front().toMap();
    QCOMPARE(row.value(QStringLiteral("id")).toInt(), saleId);
    QCOMPARE(row.value(QStringLiteral("receiptNumber")).toString(),
             QStringLiteral("A-2026-0042"));
    QCOMPARE(row.value(QStringLiteral("totalCents")).toLongLong(), 2500LL);
    QCOMPARE(row.value(QStringLiteral("deviceId")).toString(),
             QStringLiteral("pc-device"));
}

void AndroidBackendTest::sale_items_returns_empty_for_foreign_sale()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    // A header that exists on the PC but whose lines never reached this phone:
    // empty means "lines unavailable", which the dialog explains.
    QVERIFY(backend.saleItems(424242).isEmpty());
}

// The phone mirrors the PC's occasions and offers into its own tables, and the
// QML properties read back from those tables (not from the in-memory response).
void AndroidBackendTest::sync_occasions_populates_phone()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    const int productId = seedProduct(serverDb, QStringLiteral("OCC-1"), 10);
    QVERIFY(productId > 0);

    core::Occasion occasion;
    occasion.name = QStringLiteral("رمضان");
    occasion.startsAt = QStringLiteral("2026-02-17T00:00:00.000");
    occasion.endsAt = QStringLiteral("2026-03-18T23:59:59.999");
    occasion.icon = QStringLiteral("🌙");
    occasion.active = true;
    occasion.createdAt = QStringLiteral("2026-01-01T00:00:00.000");
    occasion.themeKey = QStringLiteral("ramadan");
    const int occasionId = data::OccasionRepository(serverDb).insert(occasion);
    QVERIFY(occasionId > 0);

    core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = productId;
    offer.discountPercent = 20;
    offer.bonusPieces = 1;
    QVERIFY(data::OccasionOfferRepository(serverDb).insert(offer) > 0);

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy spy(&backend, &AndroidBackend::occasionsChanged);
    backend.syncOccasions();
    QVERIFY(spy.wait(5000));

    const auto storedOccasions = data::OccasionRepository(phoneDb).findAll();
    QCOMPARE(storedOccasions.size(), 1);
    QCOMPARE(storedOccasions.front().name, QStringLiteral("رمضان"));

    const auto storedOffers = data::OccasionOfferRepository(phoneDb).findAll();
    QCOMPARE(storedOffers.size(), 1);
    QCOMPARE(storedOffers.front().occasionId, occasionId);
    QCOMPARE(storedOffers.front().productId, productId);
    QCOMPARE(storedOffers.front().discountPercent.value_or(0), 20LL);

    QCOMPARE(backend.occasions().size(), 1);
    QCOMPARE(backend.occasionOffers().size(), 1);
    const QVariantMap offerRow = backend.occasionOffers().front().toMap();
    QVERIFY(!offerRow.value(QStringLiteral("productName")).toString().isEmpty());
}

void AndroidBackendTest::occasions_persist_across_restart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("phone.sqlite"));
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        core::Occasion occasion;
        occasion.name = QStringLiteral("عيد");
        occasion.startsAt = QStringLiteral("2026-03-20T00:00:00.000");
        occasion.endsAt = QStringLiteral("2026-03-22T23:59:59.999");
        occasion.createdAt = QStringLiteral("2026-03-01T00:00:00.000");
        QVERIFY(data::OccasionRepository(phoneDb).insert(occasion) > 0);

        AndroidBackend backend(phoneDb);
        QCOMPARE(backend.occasions().size(), 1);
    }
    {
        data::Database phoneDb(path, data::DatabaseMode::Device);
        AndroidBackend reopened(phoneDb);
        QCOMPARE(reopened.occasions().size(), 1);
        QCOMPARE(reopened.occasions().front().toMap().value(QStringLiteral("name")).toString(),
                 QStringLiteral("عيد"));
    }
}

// A phone-created occasion is staged under a negative id; a push asks the PC
// for the real id and rewrites the local row (and its offer's occasion_id).
void AndroidBackendTest::phone_created_occasion_remaps_on_push()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    // Created while offline: the auto-push is a no-op, so the id stays negative.
    const int localId = backend.createOccasion(QStringLiteral("هاتف"),
                                               QStringLiteral("2026-05-01"),
                                               QStringLiteral("2026-05-10"),
                                               QStringLiteral("🎉"),
                                               QStringLiteral("ramadan"));
    QVERIFY(localId < 0);
    const int localOfferId = backend.addOffer(localId, 123, -1, 15);
    QVERIFY(localOfferId < 0);

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy spy(&backend, &AndroidBackend::occasionsChanged);
    backend.pushOccasions();
    QVERIFY(spy.wait(5000));

    const auto phoneOccasions = data::OccasionRepository(phoneDb).findAll();
    QCOMPARE(phoneOccasions.size(), 1);
    QVERIFY(phoneOccasions.front().id > 0);
    const int newId = phoneOccasions.front().id;

    const auto serverOccasions = data::OccasionRepository(serverDb).findAll();
    QCOMPARE(serverOccasions.size(), 1);
    QCOMPARE(serverOccasions.front().id, newId);
    QCOMPARE(serverOccasions.front().name, QStringLiteral("هاتف"));

    const auto phoneOffers = data::OccasionOfferRepository(phoneDb).findAll();
    QCOMPARE(phoneOffers.size(), 1);
    QVERIFY(phoneOffers.front().id > 0);
    QCOMPARE(phoneOffers.front().occasionId, newId);

    const auto serverOffers = data::OccasionOfferRepository(serverDb).findAll();
    QCOMPARE(serverOffers.size(), 1);
    QCOMPARE(serverOffers.front().occasionId, newId);
}

void AndroidBackendTest::sale_applies_offer_discount()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    const int productId = seedProduct(phoneDb, QStringLiteral("OFFER-1"), 10);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    const QDate today = QDate::currentDate();
    const int occasionId = backend.createOccasion(QStringLiteral("عرض"),
                                                  today.toString(Qt::ISODate),
                                                  today.toString(Qt::ISODate),
                                                  QString(), QString());
    QVERIFY(occasionId < 0);
    QVERIFY(backend.addOffer(occasionId, productId, -1, 20) < 0);
    backend.setOccasionMode(QStringLiteral("manual"), occasionId);
    QCOMPARE(backend.currentOccasion().value(QStringLiteral("id")).toInt(), occasionId);

    QVERIFY2(backend.sendSale(oneItem(productId), 1.0), qPrintable(backend.lastError()));

    const auto sales = data::SaleRepository(phoneDb).findAll();
    QCOMPARE(sales.size(), std::size_t(1));
    QCOMPARE(sales.front().totalCents, 80LL);
    QCOMPARE(sales.front().occasionId.value_or(0), occasionId);

    const auto lines = data::SaleItemRepository(phoneDb).findBySaleId(sales.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().unitPriceCents, 80LL);
}

void AndroidBackendTest::toggling_mode_updates_occasion_service()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    const QString today = QDate::currentDate().toString(Qt::ISODate);
    const int occasionId = backend.createOccasion(QStringLiteral("عيد"), today, today,
                                                  QString(), QString());
    QVERIFY(occasionId < 0);

    backend.setOccasionMode(QStringLiteral("auto"), 0);
    QCOMPARE(backend.occasionMode(), QStringLiteral("auto"));
    QCOMPARE(backend.currentOccasion().value(QStringLiteral("id")).toInt(), occasionId);

    backend.setOccasionMode(QStringLiteral("disabled"), 0);
    QCOMPARE(backend.occasionMode(), QStringLiteral("disabled"));
    QVERIFY(backend.currentOccasion().isEmpty());

    backend.setOccasionMode(QStringLiteral("manual"), occasionId);
    QCOMPARE(backend.occasionMode(), QStringLiteral("manual"));
    QCOMPARE(backend.currentOccasion().value(QStringLiteral("id")).toInt(), occasionId);
}

// Before any local override, a pull adopts the PC's mode and forced occasion.
void AndroidBackendTest::sync_pulls_mode_and_active_from_pc()
{
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    const QDate today = QDate::currentDate();
    core::Occasion occasion;
    occasion.name = QStringLiteral("مناسبة الحاسوب");
    occasion.startsAt = today.toString(Qt::ISODate);
    occasion.endsAt = today.toString(Qt::ISODate);
    occasion.active = true;
    occasion.createdAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    const int occasionId = data::OccasionRepository(serverDb).insert(occasion);
    QVERIFY(occasionId > 0);
    data::SettingRepository settings(serverDb);
    settings.set(QStringLiteral("occasion_mode"), QStringLiteral("manual"));
    settings.set(QStringLiteral("active_occasion_id"), QString::number(occasionId));

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, port));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy spy(&backend, &AndroidBackend::occasionsChanged);
    backend.syncOccasions();
    QVERIFY(spy.wait(5000));

    QCOMPARE(backend.occasionMode(), QStringLiteral("manual"));
    QCOMPARE(backend.currentOccasion().value(QStringLiteral("id")).toInt(), occasionId);
}

void AndroidBackendTest::supplier_invoice_saved_locally()
{
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString source = dir.filePath(QStringLiteral("capture.png"));
    QImage image(2000, 1000, QImage::Format_RGB32);
    image.fill(Qt::white);
    QVERIFY(image.save(source, "PNG"));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    const QString uuid = backend.saveSupplierInvoicePhoto(source);
    QVERIFY2(!uuid.isEmpty(), qPrintable(backend.lastError()));

    const auto rows = data::SupplierInvoiceRepository(phoneDb).findAll();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.front().uuid, uuid);
    QCOMPARE(rows.front().status, QStringLiteral("pending"));
    // Stored relative to the invoice folder so a copied app-data folder survives.
    QCOMPARE(rows.front().localPath, uuid + QStringLiteral(".jpg"));

    const QString storedPath =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("supplier_invoices/") + rows.front().localPath);
    QVERIFY(QFileInfo::exists(storedPath));

    QImageReader reader(storedPath);
    const QImage stored = reader.read();
    QVERIFY(!stored.isNull());
    QCOMPARE(stored.width(), 1600);
    QCOMPARE(stored.height(), 800);

    QFile::remove(storedPath);
}

void AndroidBackendTest::supplier_invoice_upload_pending_on_no_endpoint()
{
    QStandardPaths::setTestModeEnabled(true);
    const quint16 port = freePort();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString source = dir.filePath(QStringLiteral("capture.png"));
    QImage image(800, 600, QImage::Format_RGB32);
    image.fill(Qt::white);
    QVERIFY(image.save(source, "PNG"));

    // A server that answers but has no /api/supplier_invoices route: this is
    // the "PC has not shipped the endpoint yet" case the phone must survive.
    // Phase 5.2 added the route to SyncServer, so this test now uses a bare
    // QHttpServer instead of a real SyncServer to keep the 404 scenario.
    QHttpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, port));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const QString uuid = backend.saveSupplierInvoicePhoto(source);
    QVERIFY2(!uuid.isEmpty(), qPrintable(backend.lastError()));

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy finished(&backend, &AndroidBackend::supplierInvoiceUploadFinished);
    backend.uploadSupplierInvoice(uuid);
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);

    const QList<QVariant> args = finished.takeFirst();
    QCOMPARE(args.at(0).toString(), uuid);
    QCOMPARE(args.at(1).toString(), QStringLiteral("pending"));

    const auto stored = data::SupplierInvoiceRepository(phoneDb).findByUuid(uuid);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->status, QStringLiteral("pending"));
    QVERIFY(backend.lastError().contains(QStringLiteral("En attente du PC")));

    QFile::remove(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("supplier_invoices/") + stored->localPath));
}

// The contract the PC endpoint must honour: JSON with uuid, imageBase64 and
// createdAt, signed over the exact body with the stored sync key. A 200 moves
// the local row to uploaded.
void AndroidBackendTest::supplier_invoice_upload_marks_uploaded_on_success()
{
    QStandardPaths::setTestModeEnabled(true);

    QByteArray receivedBody;
    QByteArray receivedSignature;
    bool signatureOk = false;

    QHttpServer fake;
    fake.route(QStringLiteral("/api/supplier_invoices"),
               [&](const QHttpServerRequest& request, QHttpServerResponder&& responder) {
                   receivedBody = request.body();
                   receivedSignature = request.value("X-Mahali-Signature");
                   signatureOk = receivedSignature
                       == network::SyncProtocol::hmacSha256(
                              receivedBody, QByteArrayLiteral("key"))
                              .toHex();

                   QJsonObject payload;
                   payload.insert(QStringLiteral("ok"), true);
                   writeSignedFake(responder, QJsonDocument(payload));
               });
    QVERIFY(fake.listen(QHostAddress::LocalHost, 0));
    const quint16 port = fake.serverPorts().isEmpty() ? 0 : fake.serverPorts().first();
    QVERIFY(port != 0);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString source = dir.filePath(QStringLiteral("capture.png"));
    QImage image(640, 480, QImage::Format_RGB32);
    image.fill(Qt::white);
    QVERIFY(image.save(source, "PNG"));

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    const QString uuid = backend.saveSupplierInvoicePhoto(source);
    QVERIFY2(!uuid.isEmpty(), qPrintable(backend.lastError()));

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy finished(&backend, &AndroidBackend::supplierInvoiceUploadFinished);
    backend.uploadSupplierInvoice(uuid);
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.takeFirst().at(1).toString(), QStringLiteral("uploaded"));

    QVERIFY(signatureOk);

    const QJsonObject sent = QJsonDocument::fromJson(receivedBody).object();
    QCOMPARE(sent.value(QStringLiteral("uuid")).toString(), uuid);
    QVERIFY(!sent.value(QStringLiteral("createdAt")).toString().isEmpty());
    const QByteArray sentImage = QByteArray::fromBase64(
        sent.value(QStringLiteral("imageBase64")).toString().toLatin1());
    QVERIFY(!sentImage.isEmpty());
    QCOMPARE(static_cast<unsigned char>(sentImage.at(0)), 0xff);
    QCOMPARE(static_cast<unsigned char>(sentImage.at(1)), 0xd8);

    const auto stored = data::SupplierInvoiceRepository(phoneDb).findByUuid(uuid);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->status, QStringLiteral("uploaded"));

    QFile::remove(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("supplier_invoices/") + stored->localPath));
}

void AndroidBackendTest::escpos_receipt_has_layout_and_cut()
{
    const QDateTime when(QDate(2026, 12, 3), QTime(14, 5));
    QVector<app::android::ReceiptLine> lines;
    lines.append({QStringLiteral("Coca"), 2, 250, 500,
                  QStringLiteral("piece")});

    const QByteArray bytes = app::android::formatEscPosReceipt(
        QStringLiteral("A-2026-0001"), when, lines, 500);

    QVERIFY(bytes.startsWith(QByteArray::fromHex("1b40"))); // ESC @
    QVERIFY(bytes.endsWith(QByteArray::fromHex("1d564110"))); // GS V A 0x10
    QVERIFY(bytes.contains(QByteArray::fromHex("1b6101"))); // centre
    QVERIFY(bytes.contains(QByteArray::fromHex("1b4501"))); // bold on
    QVERIFY(bytes.contains(QByteArray::fromHex("1b6403"))); // feed
    QVERIFY(bytes.contains("MAHALI"));
    QVERIFY(bytes.contains("A-2026-0001"));
    QVERIFY(bytes.contains("2026-12-03 14:05"));
    QVERIFY(bytes.contains("Coca"));
    QVERIFY(bytes.contains("2 x 2.50"));
    QVERIFY(bytes.contains("TOTAL"));
    QVERIFY(bytes.contains("5.00"));
    QVERIFY(bytes.contains("Merci de votre visite"));
}

void AndroidBackendTest::escpos_receipt_formats_weight_line()
{
    const QDateTime when(QDate(2026, 12, 3), QTime(9, 30));
    QVector<app::android::ReceiptLine> lines;
    lines.append({QStringLiteral("Tomates"), 250, 2000, 500,
                  QStringLiteral("weight")});

    const QByteArray bytes = app::android::formatEscPosReceipt(
        QStringLiteral("A-2026-0002"), when, lines, 500);

    QVERIFY(bytes.contains("Tomates"));
    QVERIFY(bytes.contains("0.250 kg x 20.00"));
    QVERIFY(bytes.contains("5.00"));
    QVERIFY(bytes.endsWith(QByteArray::fromHex("1d564110")));
}

void AndroidBackendTest::escpos_receipt_handles_empty_sale()
{
    const QDateTime when(QDate(2026, 12, 3), QTime(0, 0));
    const QByteArray bytes = app::android::formatEscPosReceipt(
        QStringLiteral("A-2026-0003"), when,
        QVector<app::android::ReceiptLine>{}, 0, QStringLiteral("Merci"));

    QVERIFY(bytes.startsWith(QByteArray::fromHex("1b40")));
    QVERIFY(bytes.endsWith(QByteArray::fromHex("1d564110")));
    QVERIFY(bytes.contains("TOTAL"));
    QVERIFY(bytes.contains("0.00"));
    QVERIFY(bytes.contains("Merci"));
}

void AndroidBackendTest::sync_customers_pulls_from_pc()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    const int activeId = seedCustomer(serverDb, QStringLiteral("Ahmed"),
                                      QStringLiteral("0555000000"), 2500, true);
    QVERIFY(activeId > 0);
    const int inactiveId = seedCustomer(serverDb, QStringLiteral("Archived"),
                                        QStringLiteral("0666000000"), 0, false);
    QVERIFY(inactiveId > 0);

    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);
    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));

    QSignalSpy finished(&backend, &AndroidBackend::customerSyncFinished);
    backend.syncCustomers();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QVERIFY2(finished.takeFirst().at(0).toBool(), qPrintable(backend.lastError()));

    data::CustomerRepository phoneCustomers(phoneDb);
    const auto rows = phoneCustomers.findAll();
    QCOMPARE(rows.size(), std::size_t(1));
    QCOMPARE(rows.front().id, activeId);
    QCOMPARE(rows.front().name, QStringLiteral("Ahmed"));
    QCOMPARE(rows.front().phone, QStringLiteral("0555000000"));
    QCOMPARE(rows.front().openingBalanceCents, 2500LL);
    QVERIFY(rows.front().active);
    QVERIFY(!phoneCustomers.findById(inactiveId).has_value());

    const QVariantList exposed = backend.customers();
    QCOMPARE(exposed.size(), 1);
    const QVariantMap row = exposed.front().toMap();
    QCOMPARE(row.value(QStringLiteral("id")).toInt(), activeId);
    QCOMPARE(row.value(QStringLiteral("balanceCents")).toLongLong(), 2500LL);
}

void AndroidBackendTest::phone_creates_customer_remaps_on_push()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    data::Database serverDb(dir.filePath(QStringLiteral("server.sqlite")),
                            data::DatabaseMode::Server);
    network::SyncServer server(serverDb, QByteArrayLiteral("key"));
    QVERIFY(server.server().listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.server().serverPorts().isEmpty()
                             ? 0
                             : server.server().serverPorts().first();
    QVERIFY(port != 0);

    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);
    AndroidBackend backend(phoneDb);

    QVariantMap customer;
    customer.insert(QStringLiteral("name"), QStringLiteral("Phone Client"));
    customer.insert(QStringLiteral("phone"), QStringLiteral("0777000000"));
    customer.insert(QStringLiteral("openingBalanceCents"), 0);
    customer.insert(QStringLiteral("active"), true);
    QVERIFY2(backend.saveCustomer(customer), qPrintable(backend.lastError()));

    data::CustomerRepository phoneCustomers(phoneDb);
    const auto staged = phoneCustomers.findAll();
    QCOMPARE(staged.size(), std::size_t(1));
    const int negativeId = staged.front().id;
    QVERIFY(negativeId < 0);

    // The debt is queued against the staged customer while the phone is
    // disconnected. Customer sync must rewrite this op's entityId too.
    const int productId = seedProduct(phoneDb, QStringLiteral("CUST-DEBT"), 10);
    QVERIFY(productId > 0);
    const int serverProductId =
        seedProduct(serverDb, QStringLiteral("CUST-DEBT"), 10);
    QCOMPARE(serverProductId, productId);
    QVERIFY2(backend.sendDebtSale(oneItem(productId), 1.0, negativeId),
             qPrintable(backend.lastError()));
    const auto pendingBefore = data::SyncOutboxRepository(phoneDb).findPending(10);
    QCOMPARE(pendingBefore.size(), std::size_t(1));
    const int outboxId = pendingBefore.front().id;
    QCOMPARE(pendingBefore.front().op.entityId, negativeId);

    connectToServer(backend, QStringLiteral("http://127.0.0.1:%1").arg(port));
    QSignalSpy finished(&backend, &AndroidBackend::customerSyncFinished);
    backend.syncCustomers();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.count(), 1);
    QVERIFY2(finished.takeFirst().at(0).toBool(), qPrintable(backend.lastError()));

    data::CustomerRepository serverCustomers(serverDb);
    const auto serverRows = serverCustomers.findAll();
    QCOMPARE(serverRows.size(), std::size_t(1));
    const int positiveId = serverRows.front().id;
    QVERIFY(positiveId > 0);
    QCOMPARE(serverRows.front().name, QStringLiteral("Phone Client"));
    QCOMPARE(serverRows.front().phone, QStringLiteral("0777000000"));

    QVERIFY(!phoneCustomers.findById(negativeId).has_value());
    const auto remapped = phoneCustomers.findAll();
    QCOMPARE(remapped.size(), std::size_t(1));
    QCOMPARE(remapped.front().id, positiveId);
    QCOMPARE(backend.customers().front().toMap().value(QStringLiteral("id")).toInt(),
             positiveId);

    const auto pendingAfter =
        data::SyncOutboxRepository(phoneDb).findById(outboxId);
    QVERIFY(pendingAfter.has_value());
    QCOMPARE(pendingAfter->op.entityId, positiveId);

    // The customer sync completion schedules the queue drain; the PC must
    // receive the credit sale against its own customer and product ids.
    QTRY_COMPARE_WITH_TIMEOUT(pendingCount(backend), 0, 8000);
    const auto serverTransactions =
        data::CustomerTransactionRepository(serverDb).findByCustomerId(positiveId);
    QCOMPARE(serverTransactions.size(), std::size_t(1));
    QCOMPARE(serverTransactions.front().amountCents, 100LL);
}

void AndroidBackendTest::record_customer_debt_queues_correct_payload()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    data::Database phoneDb(dir.filePath(QStringLiteral("phone.sqlite")),
                           data::DatabaseMode::Device);

    const int productId = seedProduct(phoneDb, QStringLiteral("DEBT-1"), 10);
    QVERIFY(productId > 0);

    AndroidBackend backend(phoneDb);
    QVariantMap customer;
    customer.insert(QStringLiteral("name"), QStringLiteral("Debt Client"));
    customer.insert(QStringLiteral("phone"), QStringLiteral("0888000000"));
    customer.insert(QStringLiteral("openingBalanceCents"), 0);
    customer.insert(QStringLiteral("active"), true);
    QVERIFY2(backend.saveCustomer(customer), qPrintable(backend.lastError()));
    const int customerId =
        data::CustomerRepository(phoneDb).findAll().front().id;
    QVERIFY(customerId < 0);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    QVERIFY2(backend.sendDebtSale(oneItem(productId), 1.0, customerId),
             qPrintable(backend.lastError()));
    QVERIFY(statusSpy.count() >= 1);

    const auto transactions =
        data::CustomerTransactionRepository(phoneDb).findByCustomerId(customerId);
    QCOMPARE(transactions.size(), std::size_t(1));
    QCOMPARE(transactions.front().amountCents, 100LL);
    QVERIFY(!transactions.front().receiptNumber.isEmpty());

    const auto lines = data::CustomerTransactionItemRepository(phoneDb)
                           .findByTransactionId(transactions.front().id);
    QCOMPARE(lines.size(), std::size_t(1));
    QCOMPARE(lines.front().productId, productId);
    QCOMPARE(lines.front().quantity, 1LL);
    QCOMPARE(data::ProductRepository(phoneDb).findById(productId)->quantity, 9LL);

    const auto pending = data::SyncOutboxRepository(phoneDb).findPending(10);
    QCOMPARE(pending.size(), std::size_t(1));
    QCOMPARE(pending.front().op.type, core::SyncOpType::CustomerDebt);
    QCOMPARE(pending.front().op.entityId, customerId);
    QCOMPARE(pending.front().op.amountCents, 100LL);
    QCOMPARE(pending.front().op.items.size(), 1);
    QCOMPARE(pending.front().op.items.front().productId, productId);
    QCOMPARE(pendingCount(backend), 1);

    bool foundBalance = false;
    for (const QVariant& value : backend.customers()) {
        const QVariantMap row = value.toMap();
        if (row.value(QStringLiteral("id")).toInt() == customerId) {
            QCOMPARE(row.value(QStringLiteral("balanceCents")).toLongLong(), 100LL);
            foundBalance = true;
        }
    }
    QVERIFY(foundBalance);
}

QTEST_GUILESS_MAIN(AndroidBackendTest)
#include "tst_android_backend.moc"
