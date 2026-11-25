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
#include "network/sync_server.h"

using namespace app;

class AndroidBackendTest : public QObject
{
    Q_OBJECT

private slots:
    void sync_products_without_barcode_reaches_the_phone();
    void sync_products_carries_quick_item_fields();
    void sync_failure_reports_the_sql_error();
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
        quick.salePriceCents = 500;
        quick.costPriceCents = 300;
        quick.isQuickItem = true;
        quick.restockDays = 7;
        quick.lastRestockedAt = QStringLiteral("2026-01-02");
        QVERIFY(products.save(quick) > 0);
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
    QCOMPARE(rows.front().barcode, QStringLiteral("Q-1"));
    QVERIFY(rows.front().isQuickItem);
    QCOMPARE(rows.front().restockDays, 7);
    QCOMPARE(rows.front().lastRestockedAt, QStringLiteral("2026-01-02"));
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

QTEST_GUILESS_MAIN(AndroidBackendTest)
#include "tst_android_backend.moc"
