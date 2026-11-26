#include <QtTest/QtTest>

#include <QHostAddress>
#include <QHttpServer>
#include <QHttpServerResponder>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "android_backend.h"
#include "data/database.h"
#include "data/product_repository.h"
#include "network/sync_protocol.h"
#include "network/sync_server.h"

using namespace app;

class AndroidBackendTest : public QObject
{
    Q_OBJECT

private slots:
    void sync_products_without_barcode_reaches_the_phone();
    void sync_products_carries_quick_item_fields();
    void sync_products_tolerates_null_and_missing_fields();
    void sync_failure_reports_the_sql_error();
    void send_sale_surfaces_server_error_message();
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
    backend.syncProducts(QStringLiteral("http://127.0.0.1:%1").arg(port),
                         QStringLiteral("key"));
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
    backend.syncProducts(QStringLiteral("http://127.0.0.1:%1").arg(port),
                         QStringLiteral("key"));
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

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    backend.syncProducts(QStringLiteral("http://127.0.0.1:%1").arg(port),
                         QStringLiteral("key"));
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

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    backend.syncProducts(QStringLiteral("http://127.0.0.1:%1").arg(port),
                         QStringLiteral("key"));
    QVERIFY(statusSpy.wait(5000));
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.takeFirst().at(0).toString();
    QVERIFY2(status.contains(QStringLiteral("UNIQUE constraint")), qPrintable(status));
    QVERIFY2(backend.property("lastError").toString().contains(
                 QStringLiteral("UNIQUE constraint")),
             qPrintable(status));
}

// A 200 only means the PC answered. The sale itself can still be refused in the
// JSON body, and the phone must show that reason instead of "HTTP 200".
void AndroidBackendTest::send_sale_surfaces_server_error_message()
{
    QHttpServer fake;
    fake.route(QStringLiteral("/api/sync"),
               [](const QHttpServerRequest&, QHttpServerResponder&& responder) {
                   QJsonObject error;
                   error.insert(QStringLiteral("opId"), 1);
                   error.insert(QStringLiteral("errorClass"),
                                static_cast<int>(network::SyncErrorClass::Permanent));
                   error.insert(QStringLiteral("message"),
                                QStringLiteral("sale rejected: no open cash session on the PC"));

                   QJsonObject payload;
                   payload.insert(QStringLiteral("ok"), false);
                   payload.insert(QStringLiteral("applied"), QJsonArray());
                   payload.insert(QStringLiteral("errors"), QJsonArray{error});
                   responder.write(QJsonDocument(payload),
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

    QVariantMap item;
    item.insert(QStringLiteral("productId"), 7);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    item.insert(QStringLiteral("unitKind"), QStringLiteral("piece"));
    item.insert(QStringLiteral("piecesConsumed"), 1);

    QSignalSpy statusSpy(&backend, &AndroidBackend::syncStatusChanged);
    const bool ok = backend.sendSale(QVariantList{item}, 1.0,
                                     QStringLiteral("http://127.0.0.1:%1").arg(port),
                                     QStringLiteral("key"));
    QVERIFY(!ok);
    QVERIFY(statusSpy.count() >= 1);
    const QString status = statusSpy.last().at(0).toString();
    QVERIFY2(status.contains(QStringLiteral("no open cash session")), qPrintable(status));
    QVERIFY2(!status.contains(QStringLiteral("HTTP 200")), qPrintable(status));
    QVERIFY2(backend.lastError().contains(QStringLiteral("no open cash session")),
             qPrintable(backend.lastError()));
}

QTEST_GUILESS_MAIN(AndroidBackendTest)
#include "tst_android_backend.moc"
