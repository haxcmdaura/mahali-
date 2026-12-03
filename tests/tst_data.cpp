#include <QtTest/QtTest>

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <limits>
#include <optional>
#include <stdexcept>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QMap>
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QVariant>
#include <QMessageLogContext>
#include <QRegularExpression>
#include <QTime>

#include "barcode_utils.h"
#include "database.h"
#include "applied_op_repository.h"
#include "schema_migrations.h"
#include "product_repository.h"
#include "sale_repository.h"
#include "sale_item_repository.h"
#include "sale_service.h"
#include "customer_repository.h"
#include "customer_transaction_repository.h"
#include "customer_transaction_item_repository.h"
#include "supplier_repository.h"
#include "supplier_payment_repository.h"
#include "supplier_payment_service.h"
#include "supplier_return_repository.h"
#include "supplier_return_item_repository.h"
#include "purchase_repository.h"
#include "payment_repository.h"
#include "payment_service.h"
#include "audit_log_repository.h"
#include "expense_repository.h"
#include "owner_drawing_repository.h"
#include "stock_movement_repository.h"
#include "cash_session_repository.h"
#include "cash_movement_repository.h"
#include "cash_drawer.h"
#include "cash_entry_service.h"
#include "user_repository.h"
#include "admin_secret_repository.h"
#include "device_repository.h"
#include "audit_log_repository.h"
#include "report_service.h"
#include "daily_report_service.h"
#include "setting_repository.h"
#include "zakat_history_repository.h"
#include "service_invoice_repository.h"
#include "occasion_repository.h"
#include "occasion_service.h"
#include "occasion_offer_repository.h"
#include "quick_item_service.h"
#include "core/hijri_utils.h"
#include "core/i18n.h"
#include "core/zakat_notifier.h"
#include "sync_outbox_repository.h"
#include "device_ledger_service.h"
#include "device_identity.h"
#include "sync_key.h"
#include "network/sync_processor.h"
#include "date_utils.h"
#include "sale_rules.h"

using namespace app;

// SyncProcessor only exposes the authenticated entry point now; tests build a
// correctly signed batch instead of calling a second, unauthenticated loop.
network::SyncBatchResult processOps(network::SyncProcessor& processor,
                                    const QJsonArray& ops)
{
    const QByteArray body = QJsonDocument(ops).toJson(QJsonDocument::Compact);
    const QByteArray key = QByteArrayLiteral("test-key");
    return processor.process(body, network::SyncProtocol::hmacSha256(body, key),
                             key);
}

// The window the reversal tests read back. One hour either side of startup,
// wide enough to cover the whole run: the suite shares a single database, so a
// test cannot assume it is looking at an empty ledger and has to count relative
// to what is already there.
const QDateTime g_reversalWindowFrom = QDateTime::currentDateTime().addSecs(-3600);
const QDateTime g_reversalWindowTo = QDateTime::currentDateTime().addSecs(3600);

class DataLayerTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void schemaContainsAllTables();
    void backupTo_copies_rows_and_schema_version();
    void backupTo_refuses_existing_destination();
    void opening_corrupt_database_throws_quick_check_error();
    void begin_write_transaction_commits_and_rolls_back();
    void begin_write_transaction_blocks_another_writer();
    void productSaveAndFind();
    void product_visibility_filter();
    void product_repository_round_trips_package_fields();
    void quick_items_roundtrip();
    void quick_items_require_explicit_flag();
    void quick_item_restock_due_reports_sold_and_resets_date();
    void two_products_without_barcode();
    void barcode_with_value_still_unique();
    void normalize_barcode_azerty();
    void read_null_barcode_returns_empty();
    void sold_by_weight_persists();
    void legacy_products_migration();
    void update_average_cost_from_zero();
    void product_delete_allowed_when_unused();
    void product_delete_blocked_after_sale();
    void product_delete_allowed_after_stock_movement();
    void product_delete_blocked_after_supplier_return();
    void product_delete_reports_failure_on_a_missing_row();
    void stockInvariantIsDerived();
    void stock_movement_reference_roundtrip();
    void saleInsertAndItems();
    void sale_and_transaction_carry_source_and_recorded_at();
    void customerTransactionAndItems();
    void sale_with_adjustment();
    void sync_sale_preserves_business_time_and_marks_source();
    void manual_late_entry_keeps_past_business_time();
    void pos_sale_created_and_recorded_times_are_close();
    void customer_debt_with_adjustment();
    void customer_debt_refuses_insufficient_stock_without_writing_anything();
    void sale_without_adjustment_unchanged();
    void adjustment_migration_adds_the_column_to_a_legacy_ledger();
    void product_packages_migration_adds_columns_to_a_legacy_ledger();
    void migration_14_backfills_pieces_per_package_from_package_size();
    void weight_products_migration_drops_the_package_fields();
    void customer_balance_uses_opening_and_transactions();
    void reverse_customer_debt_offsets_the_ledger_and_returns_stock();
    void reverse_customer_debt_touches_no_cash();
    void reverse_customer_debt_refuses_a_second_reversal();
    void reverse_customer_debt_refuses_a_payment_row();
    void reverse_customer_debt_refuses_a_missing_sale();
    void reverse_refuses_a_line_with_pieces_consumed_zero();
    void unique_indexes_reject_a_second_reversal();
    void unique_indexes_never_reject_an_ordinary_row();
    void audit_row_is_written_by_the_service_not_the_caller();
    void audit_row_rolls_back_with_the_movement_it_describes();
    void recordSale_rolls_back_when_the_price_override_audit_cannot_be_written();
    void migration_skips_the_index_when_the_ledger_holds_a_duplicate();
    void migration_failure_does_not_stamp_the_schema_version();
    void migration_is_atomic_and_backs_up_before_upgrading();
    void migration_does_not_start_when_pre_migration_backup_fails();
    void newer_schema_is_refused_without_touching_the_file();
    void migrated_v1_schema_matches_a_fresh_install();
    void cash_movements_carry_correct_reference();
    void close_validation_detects_violations();
    void cash_reference_migration_keeps_legacy_null_and_adds_index();
    void customer_active_filter();
    void paymentInsert();
    void expenseAndDrawingInsert();
    void reverse_expense_returns_true_on_success();
    void reverse_expense_returns_false_on_missing();
    void reverse_expense_refuses_a_second_reversal();
    void reverse_owner_drawing_returns_false_on_missing();
    void reverse_owner_drawing_returns_true_on_success();
    void cash_session_repo_rejects_zero_open();
    void openAuto_creates_session_with_zero_float();
    void openAuto_respects_unique_index();
    void openAuto_open_still_rejects_zero();
    void sync_sale_without_session_creates_auto_session();
    void sync_sale_uses_existing_session_when_present();
    void sync_sale_rolls_back_auto_session_on_apply_failure();
    void auto_session_opened_at_matches_local_format();
    void auto_session_opened_at_within_business_day();
    void cash_session_repo_rejects_negative_close();
    void close_returns_false_for_missing_session();
    void open_refuses_when_session_already_open();
    void close_is_idempotent();
    void schema_has_single_open_index();
    void open_twice_via_repo_fails();
    void legacy_db_with_two_open_sessions_still_opens();
    void device_ledger_rejects_empty_device_id();
    void cashSessionLifecycle();
    void settingsRoundTrip();
    void zakat_year_calculation();
    void report_net_zero_after_reverse_sale();
    void report_net_zero_after_reverse_debt();
    void report_includes_credit_sales();
    void report_excludes_reversed_credit_cogs();
    void report_sets_cogs_overflow_flag_on_a_bad_item();
    void report_leaves_cogs_overflow_flag_false_on_clean_input();
    void should_notify_does_not_claim_year();
    void zakat_history_roundtrip();
    void service_invoice_roundtrip();
    void appendOnlyGuard();
    void journalModeMatchesDatabaseRole();
    void pruneOnlyExpiredAcknowledgedOutboxRows();
    void appliedOpsJournalPrunesBoundedly();
    void invalid_outbox_payload_is_permanently_failed_with_error();
    void user_pin_roundtrip();
    void admin_master_roundtrip();
    void verify_master_rejects_wrong_password();
    void language_setting_persists();
    void repository_error_is_recorded();
    void last_error_clears_on_success();
    void reverseSale_returns_error_on_missing_sale();
    void payment_reverse_returns_false_on_missing();
    void payment_reverse_refuses_a_second_reversal();
    void refund_customer_payment_refuses_a_second_refund();
    void reverseSale_refuses_double_reversal();
    void overflow_guard();
    void resolve_sale_items_marks_package_line_and_prices_it();
    void record_sale_of_a_package_line_stores_resolved_fields();
    void cogs_negation_refuses_llong_min_instead_of_wrapping();
    void overflow_guard_cogs();
    void cogs_guard_allows_negative_quantity();
    void supplier_new_fields_roundtrip();
    void supplier_list_active_excludes_inactive();
    void supplier_balance_from_purchases_and_payments();
    void supplier_payment_roundtrip();
    void supplier_payment_find_by_supplier();
    void supplier_payment_find_by_purchase();
    void supplier_payment_schema_exists();
    void supplier_return_roundtrip();
    void supplier_return_item_roundtrip();
    void supplier_return_find_by_supplier();
    void supplier_returns_schema_exists();
    void occasion_roundtrip();
    void occasion_service_activate_deactivate();
    void occasion_service_activate_reactivates_inactive();
    void occasion_mode_state_machine();
    void occasion_current_uses_system_date_and_latest_start();
    void hijri_calendar_known_dates_and_ranges();
    void occasion_service_auto_uses_hijri_calendar();
    void occasion_offer_schema_v17_exists();
    void occasion_offer_repository_roundtrip();
    void occasion_offer_price_overrides_sale_price();
    void occasion_offer_discount_percent_applies_to_sale_price();
    void occasion_offer_bonus_pieces_increase_pieces_consumed();
    void findBetween_includes_boundary_days();
    void receipt_number_migration_adds_columns_and_backfills();
    void receipt_number_mints_sequentially_within_a_year();
    void receipt_number_shared_between_cash_and_credit();
    void receipt_number_not_minted_on_reversal();
    void totalCentsFor_divides_weight_quantity_by_a_thousand();
    void record_sale_of_a_weight_line_uses_grams_for_stock();
    void reverse_sale_of_a_weight_line_returns_the_same_grams();
    void stockValueCents_divides_weight_products_by_a_thousand();
    void stockValueCents_zero_when_only_an_empty_weight_product();
    void daily_report_uses_grams_for_a_weight_line();
    void daily_report_uses_pieces_for_a_package_line();
    void update_average_cost_refuses_overflow();
    void sync_key_mints_random_on_absent();
    void sync_key_keeps_existing_value();
    void sync_key_remints_on_empty_value();
    void old_customers_schema_without_opening_balance_cents();
    void resolve_sale_items_warns_on_pieces_consumed_drift();
    void resolve_sale_items_silent_when_claim_matches();
    void resolve_sale_items_rejects_unknown_unit();
    void resolve_sale_items_rejects_piece_for_a_weight_product();
    void resolve_sale_items_rejects_weight_for_a_normal_product();
    void resolve_sale_items_rejects_package_for_a_weight_product();
    void resolve_sale_items_rejects_stock_shared_by_duplicate_lines();
    void resolve_sale_items_accepts_duplicate_lines_that_fit_together();
    void resolve_sale_items_allow_oversold_ignores_aggregate_stock();
    void resolve_sale_items_skips_stock_check_for_no_barcode();
    void resolve_sale_items_sums_pieces_across_mixed_units();
    void record_customer_debt_rejects_piece_for_weight_product();
    void record_customer_debt_rejects_duplicate_lines_over_stock();

private:
    QTemporaryDir m_dir;
    std::unique_ptr<data::Database> m_db;
};

void DataLayerTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_db = std::make_unique<data::Database>(m_dir.filePath(QStringLiteral("test.sqlite")));
}

void DataLayerTest::schemaContainsAllTables()
{
    const QStringList expected = {
        QStringLiteral("products"), QStringLiteral("sales"), QStringLiteral("sale_items"),
        QStringLiteral("customers"), QStringLiteral("customer_transactions"),
        QStringLiteral("customer_transaction_items"), QStringLiteral("suppliers"),
        QStringLiteral("purchases"), QStringLiteral("purchase_items"),
        QStringLiteral("supplier_payments"), QStringLiteral("supplier_returns"),
        QStringLiteral("supplier_return_items"), QStringLiteral("payments"),
        QStringLiteral("expenses"), QStringLiteral("owner_drawings"),
        QStringLiteral("stock_movements"), QStringLiteral("cash_sessions"),
        QStringLiteral("cash_movements"), QStringLiteral("users"), QStringLiteral("devices"),
        QStringLiteral("audit_log"), QStringLiteral("settings"),
        QStringLiteral("sync_outbox"), QStringLiteral("applied_ops"), QStringLiteral("sync_sequence"),
        QStringLiteral("admin_secrets"), QStringLiteral("zakat_history"),
    };

    QSqlQuery query(m_db->handle());
    QVERIFY(query.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='table'")));

    QStringList actual;
    while (query.next()) {
        actual << query.value(0).toString();
    }

    for (const QString& table : expected) {
        QVERIFY2(actual.contains(table), qPrintable(QStringLiteral("missing table: %1").arg(table)));
    }

    QSqlQuery trigger(m_db->handle());
    QVERIFY(trigger.exec(
        QStringLiteral("SELECT name FROM sqlite_master WHERE type='trigger' AND name='trg_stock_after_insert'")));
    QVERIFY(trigger.next());
}

void DataLayerTest::backupTo_copies_rows_and_schema_version()
{
    const QString sourcePath = m_dir.filePath(QStringLiteral("backup-source.sqlite"));
    const QString backupPath = m_dir.filePath(QStringLiteral("backup-copy.sqlite"));
    QFile::remove(sourcePath);
    QFile::remove(backupPath);

    data::Database source(sourcePath);
    data::ProductRepository products(source);

    core::Product product;
    product.name = QStringLiteral("Backup product");
    product.costPriceCents = 100;
    product.salePriceCents = 150;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("purchase"));

    data::CashSessionRepository sessions(source);
    const int sessionId = sessions.open(1000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    const data::SaleRecordResult sale =
        data::SaleService(source).recordSale({item}, sessionId, "desktop", false);
    QVERIFY2(sale.ok, qPrintable(sale.error));

    QVERIFY2(source.backupTo(backupPath), qPrintable(source.lastError()));
    QVERIFY(QFileInfo::exists(backupPath));

    data::Database copy(backupPath);
    const auto countRows = [](data::Database& db, const QString& table) {
        QSqlQuery query(db.handle());
        if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) || !query.next()) {
            return -1LL;
        }
        return query.value(0).toLongLong();
    };

    for (const QString& table : {QStringLiteral("products"), QStringLiteral("sales"),
                                 QStringLiteral("stock_movements")}) {
        QCOMPARE(countRows(copy, table), countRows(source, table));
    }
    QCOMPARE(data::readSchemaVersion(copy.handle()), data::readSchemaVersion(source.handle()));
    QCOMPARE(data::readSchemaVersion(copy.handle()), data::kSchemaVersion);
}

void DataLayerTest::backupTo_refuses_existing_destination()
{
    const QString destinationPath = m_dir.filePath(QStringLiteral("backup-existing.sqlite"));
    QFile destination(destinationPath);
    QVERIFY(destination.open(QIODevice::WriteOnly));
    const QByteArray original = QByteArrayLiteral("keep me");
    QCOMPARE(destination.write(original), original.size());
    destination.close();

    QVERIFY(!m_db->backupTo(destinationPath));
    QVERIFY(!m_db->lastError().isEmpty());

    QVERIFY(destination.open(QIODevice::ReadOnly));
    QCOMPARE(destination.readAll(), original);
}

void DataLayerTest::opening_corrupt_database_throws_quick_check_error()
{
    const QString path = m_dir.filePath(QStringLiteral("corrupt-open.sqlite"));
    QFile::remove(path);

    qint64 pageSize = 0;
    qint64 pageCount = 0;
    {
        data::Database valid(path);
        QSqlQuery insert(valid.handle());
        QVERIFY(insert.prepare(QStringLiteral("INSERT INTO products (name) VALUES (?)")));
        for (int i = 0; i < 200; ++i) {
            insert.bindValue(0, QString(1000, QLatin1Char('x')) + QString::number(i));
            QVERIFY(insert.exec());
        }

        QSqlQuery pageSizeQuery(valid.handle());
        QVERIFY(pageSizeQuery.exec(QStringLiteral("PRAGMA page_size")));
        QVERIFY(pageSizeQuery.next());
        pageSize = pageSizeQuery.value(0).toLongLong();

        QSqlQuery pageCountQuery(valid.handle());
        QVERIFY(pageCountQuery.exec(QStringLiteral("PRAGMA page_count")));
        QVERIFY(pageCountQuery.next());
        pageCount = pageCountQuery.value(0).toLongLong();
    }
    QVERIFY(pageSize > 0);
    QVERIFY(pageCount > 1);

    bool healthyOpened = true;
    try {
        data::Database healthy(path);
    } catch (const std::exception&) {
        healthyOpened = false;
    }
    QVERIFY2(healthyOpened, "a healthy database failed to open");

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.seek((pageCount - 1) * pageSize));
    const QByteArray garbage(512, '\xA5');
    QCOMPARE(file.write(garbage), garbage.size());
    file.close();

    bool threw = false;
    QString message;
    try {
        data::Database corrupt(path);
    } catch (const std::exception& e) {
        threw = true;
        message = QString::fromUtf8(e.what());
    }
    QVERIFY2(threw, "a corrupt database opened without an integrity error");
    QVERIFY2(message.contains(QStringLiteral("quick_check"), Qt::CaseInsensitive),
             qPrintable(message));
}

void DataLayerTest::begin_write_transaction_commits_and_rolls_back()
{
    const QString path = m_dir.filePath(QStringLiteral("begin-write-commit.sqlite"));
    QFile::remove(path);
    data::Database db(path, data::DatabaseMode::Server);
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    QVERIFY2(db.beginWriteTransaction(), qPrintable(db.lastError()));
    QSqlQuery insert(db.handle());
    QVERIFY(insert.exec(
        QStringLiteral("INSERT INTO settings (key, value) VALUES ('t13_commit', 'kept')")));
    QVERIFY2(db.commit(), qPrintable(db.lastError()));

    QSqlQuery afterCommit(db.handle());
    QVERIFY(afterCommit.exec(
        QStringLiteral("SELECT COUNT(*) FROM settings WHERE key = 't13_commit'")));
    QVERIFY(afterCommit.next());
    QCOMPARE(afterCommit.value(0).toInt(), 1);

    QVERIFY2(db.beginWriteTransaction(), qPrintable(db.lastError()));
    QSqlQuery insertThenRollback(db.handle());
    QVERIFY(insertThenRollback.exec(
        QStringLiteral("INSERT INTO settings (key, value) VALUES ('t13_rollback', 'gone')")));
    QVERIFY2(db.rollback(), qPrintable(db.lastError()));

    QSqlQuery afterRollback(db.handle());
    QVERIFY(afterRollback.exec(
        QStringLiteral("SELECT COUNT(*) FROM settings WHERE key = 't13_rollback'")));
    QVERIFY(afterRollback.next());
    QCOMPARE(afterRollback.value(0).toInt(), 0);
}

void DataLayerTest::begin_write_transaction_blocks_another_writer()
{
    const QString path = m_dir.filePath(QStringLiteral("begin-write-lock.sqlite"));
    QFile::remove(path);
    data::Database first(path, data::DatabaseMode::Server);
    QVERIFY2(first.lastError().isEmpty(), qPrintable(first.lastError()));
    data::Database second(path, data::DatabaseMode::Server);
    QVERIFY2(second.lastError().isEmpty(), qPrintable(second.lastError()));

    QVERIFY2(first.beginWriteTransaction(), qPrintable(first.lastError()));
    QSqlQuery held(first.handle());
    QVERIFY(held.exec(
        QStringLiteral("INSERT INTO settings (key, value) VALUES ('t13_lock', 'first')")));

    QElapsedTimer timer;
    timer.start();
    QVERIFY(!second.beginWriteTransaction());
    const qint64 waited = timer.elapsed();
    QVERIFY2(waited >= 4000, qPrintable(QStringLiteral("gave up after %1 ms").arg(waited)));
    QVERIFY2(second.lastError().contains(QStringLiteral("locked"), Qt::CaseInsensitive),
             qPrintable(second.lastError()));
    QVERIFY2(!second.lastError().contains(QStringLiteral("snapshot"), Qt::CaseInsensitive),
             qPrintable(second.lastError()));

    QVERIFY2(first.commit(), qPrintable(first.lastError()));
    QVERIFY2(second.beginWriteTransaction(), qPrintable(second.lastError()));
    QSqlQuery secondWrite(second.handle());
    QVERIFY(secondWrite.exec(
        QStringLiteral("UPDATE settings SET value = 'second' WHERE key = 't13_lock'")));
    QVERIFY2(second.commit(), qPrintable(second.lastError()));

    QSqlQuery stored(second.handle());
    QVERIFY(stored.exec(QStringLiteral("SELECT value FROM settings WHERE key = 't13_lock'")));
    QVERIFY(stored.next());
    QCOMPARE(stored.value(0).toString(), QStringLiteral("second"));
}

void DataLayerTest::productSaveAndFind()
{
    data::ProductRepository repo(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000001");
    product.name = QStringLiteral("حليب");
    product.costPriceCents = 9500;
    product.salePriceCents = 12000;
    product.unit = QStringLiteral("وحدة");
    product.packageSize = 1;
    const int id = repo.save(product);
    QVERIFY(id > 0);

    const auto found = repo.findByBarcode(QStringLiteral("6130000000001"));
    QVERIFY(found.has_value());
    QCOMPARE(found->id, id);
    QCOMPARE(found->name, QStringLiteral("حليب"));
    QCOMPARE(found->salePriceCents, 12000LL);
    QCOMPARE(found->quantity, 0LL);

    QVERIFY(!repo.findByBarcode(QStringLiteral("9999999999999")).has_value());
}

// The packaging columns have to survive a save and come back unchanged, and the
// two rules save() enforces on them -- the carton is never empty, never smaller
// than one piece -- have to hold for a caller that never sets them.
void DataLayerTest::product_repository_round_trips_package_fields()
{
    data::ProductRepository repo(*m_db);

    // A full carton, with its own barcode and its own cost. package_cost_cents is
    // 140000 rather than a clean division of the piece price on purpose: the point
    // of keeping it is that it is what the supplier invoiced and is not reworked
    // into a piece price, so a test that divided would not catch it doing so.
    core::Product cartoned;
    cartoned.barcode = QStringLiteral("1234567890123");
    cartoned.name = QStringLiteral("بسكويت");
    cartoned.salePriceCents = 6000;
    cartoned.costPriceCents = 4000;
    cartoned.quantity = 0;
    cartoned.packageName = QStringLiteral("كرتونة");
    cartoned.piecesPerPackage = 24;
    cartoned.packageBarcode = QStringLiteral("1234567890123c");
    cartoned.packageCostCents = 140000;
    const int id = repo.save(cartoned);
    QVERIFY(id > 0);

    const auto found = repo.findById(id);
    QVERIFY(found.has_value());
    QCOMPARE(found->barcode, QStringLiteral("1234567890123"));
    QCOMPARE(found->name, QStringLiteral("بسكويت"));
    QCOMPARE(found->salePriceCents, 6000LL);
    QCOMPARE(found->costPriceCents, 4000LL);
    QCOMPARE(found->packageName, QStringLiteral("كرتونة"));
    QCOMPARE(found->piecesPerPackage, 24);
    QCOMPARE(found->packageBarcode, QStringLiteral("1234567890123c"));
    QCOMPARE(found->packageCostCents, 140000LL);

    // An UPDATE goes through the same four columns, so the carton a product was
    // saved with is still there after the product is edited.
    core::Product edited = *found;
    edited.salePriceCents = 6500;
    QVERIFY(repo.save(edited) == id);
    const auto reread = repo.findById(id);
    QVERIFY(reread.has_value());
    QCOMPARE(reread->salePriceCents, 6500LL);
    QCOMPARE(reread->piecesPerPackage, 24);
    QCOMPARE(reread->packageCostCents, 140000LL);

    // A carton cannot hold zero pieces: the figure comes back as 1 because that is
    // the smallest count of anything, and a 0 left to stand here would be divided
    // into a carton price further down.
    core::Product floored;
    floored.barcode = QStringLiteral("1234567890124");
    floored.name = QStringLiteral("زيت");
    floored.piecesPerPackage = 0;
    const int floorId = repo.save(floored);
    QVERIFY(floorId > 0);
    const auto flooredBack = repo.findById(floorId);
    QVERIFY(flooredBack.has_value());
    QCOMPARE(flooredBack->piecesPerPackage, 1);

    // The same floor holds on the way through an edit, not only on the way in.
    core::Product refloored = *flooredBack;
    refloored.piecesPerPackage = -5;
    QVERIFY(repo.save(refloored) == floorId);
    const auto reflooredBack = repo.findById(floorId);
    QVERIFY(reflooredBack.has_value());
    QCOMPARE(reflooredBack->piecesPerPackage, 1);

    // A blank carton name is not stored blank. save() writes the column on every
    // call, so the column's own DEFAULT would never get the chance, and a product
    // with no name for its carton at all is not a state the form can produce.
    core::Product unnamed;
    unnamed.barcode = QStringLiteral("1234567890125");
    unnamed.name = QStringLiteral("سكر");
    unnamed.packageName = QStringLiteral("");
    const int unnamedId = repo.save(unnamed);
    QVERIFY(unnamedId > 0);
    const auto unnamedBack = repo.findById(unnamedId);
    QVERIFY(unnamedBack.has_value());
    QCOMPARE(unnamedBack->packageName, QStringLiteral("كرتونة"));

    // The barcode of a carton that has none is stored as SQL NULL, and reads back
    // as the empty string -- how products.barcode already behaves. Only the C++
    // value is promised here: whether the column holds NULL or '' is the storage
    // detail the loader is there to hide.
    core::Product noCartonBarcode;
    noCartonBarcode.barcode = QStringLiteral("1234567890126");
    noCartonBarcode.name = QStringLiteral("ملح");
    noCartonBarcode.packageBarcode = QStringLiteral("");
    const int noBarcodeId = repo.save(noCartonBarcode);
    QVERIFY(noBarcodeId > 0);
    const auto noBarcodeBack = repo.findById(noBarcodeId);
    QVERIFY(noBarcodeBack.has_value());
    QCOMPARE(noBarcodeBack->packageBarcode, QStringLiteral(""));

    // Whitespace is blank too, the same rule barcodeVariant() applies to a product
    // barcode. A stray space would otherwise be a barcode no scanner would ever read.
    core::Product spacedBarcode = *noBarcodeBack;
    spacedBarcode.packageBarcode = QStringLiteral("   ");
    QVERIFY(repo.save(spacedBarcode) == noBarcodeId);
    const auto spacedBack = repo.findById(noBarcodeId);
    QVERIFY(spacedBack.has_value());
    QCOMPARE(spacedBack->packageBarcode, QStringLiteral(""));

    // The legacy path: a product saved with nothing but a barcode, a name and a
    // price, which is what every caller wrote before the packaging columns existed.
    // The struct's own defaults are what reach the database, so it must come back
    // saying what a product with no carton on it says.
    core::Product legacy;
    legacy.barcode = QStringLiteral("1234567890127");
    legacy.name = QStringLiteral("أرز");
    legacy.salePriceCents = 3000;
    legacy.costPriceCents = 2500;
    const int legacyId = repo.save(legacy);
    QVERIFY(legacyId > 0);
    const auto legacyBack = repo.findById(legacyId);
    QVERIFY(legacyBack.has_value());
    QCOMPARE(legacyBack->piecesPerPackage, 1);
    QCOMPARE(legacyBack->packageName, QStringLiteral("كرتونة"));
    QCOMPARE(legacyBack->packageCostCents, 0LL);
    QCOMPARE(legacyBack->packageBarcode, QStringLiteral(""));
}

// An import from another till leaves rows whose name is not a name at all --
// "12345", "---", or nothing. They are kept in the table and stay sellable by
// scanning, but they are not browsed for, so findAll() hides them by default.
void DataLayerTest::product_visibility_filter()
{
    // Its own database: m_db is shared by every test in this class, so counting
    // absolute rows would be counting what the tests before this one left behind.
    const QString path = m_dir.filePath(QStringLiteral("visibility.sqlite"));
    QFile::remove(path);
    data::Database own_db(path);
    data::ProductRepository repo(own_db);

    struct Seed {
        QString barcode;
        QString name;
    };
    const QVector<Seed> seeds = {
        {QStringLiteral("111"), QStringLiteral("Coca")},     // a name: visible
        {QStringLiteral("222"), QStringLiteral("12345")},    // digits only: hidden
        // The empty name is an empty string, not a null one: products.name is
        // NOT NULL, and an import that has no name writes '' rather than NULL.
        {QStringLiteral("333"), QStringLiteral("")},        // empty: hidden
        {QStringLiteral("444"), QStringLiteral("منتج")},  // Arabic: visible
        {QStringLiteral("555"), QStringLiteral("123 456")},  // digits and a space: hidden
    };
    for (const Seed& seed : seeds) {
        core::Product product;
        product.barcode = seed.barcode;
        product.name = seed.name;
        product.unit = QStringLiteral("وحدة");
        product.packageSize = 1;
        QVERIFY(repo.save(product) > 0);
    }

    using Visibility = data::ProductRepository::Visibility;

    // Two of the five names hold a Unicode letter.
    QCOMPARE(static_cast<int>(repo.findAll(Visibility::Visible).size()), 2);
    QCOMPARE(static_cast<int>(repo.findAll(Visibility::All).size()), 5);

    // No argument means Visible, which is what the pages call.
    QCOMPARE(static_cast<int>(repo.findAll().size()), 2);

    // A hidden row is hidden from a list, not gone: it is still found by
    // barcode, so scanning it at the till still sells it.
    const auto hidden = repo.findByBarcode(QStringLiteral("222"));
    QVERIFY(hidden.has_value());
    QCOMPARE(hidden->name, QStringLiteral("12345"));
}

void DataLayerTest::quick_items_roundtrip()
{
    data::ProductRepository repo(*m_db);

    core::Product scanned;
    scanned.barcode = QStringLiteral("123");
    scanned.name = QStringLiteral("حليب");
    QVERIFY(repo.save(scanned) > 0);

    // Quick items carry no barcode, stored as NULL: UNIQUE would reject a
    // second blank string but allows any number of NULLs.
    core::Product bread;
    bread.barcode = QString();  // null -> "no barcode"
    bread.name = QStringLiteral("خبز");
    bread.isQuickItem = true;
    const int breadId = repo.save(bread);
    QVERIFY(breadId > 0);

    core::Product water;
    water.barcode = QString();
    water.name = QStringLiteral("ماء");
    water.isQuickItem = true;
    const int waterId = repo.save(water);
    QVERIFY(waterId > 0);

    const auto quick = repo.findQuickItems();
    QCOMPARE(quick.size(), std::size_t(2));
    for (const auto& product : quick) {
        QVERIFY(product.barcode.isNull());
        QVERIFY(product.active);
    }

    // The barcoded product is not a quick item.
    for (const auto& product : quick) {
        QVERIFY(product.id != scanned.id);
    }

    const auto byName = repo.findQuickItemsByName(QStringLiteral("خبز"));
    QCOMPARE(byName.size(), std::size_t(1));
    QCOMPARE(byName.front().id, breadId);
    QCOMPARE(byName.front().name, QStringLiteral("خبز"));

    // A name that matches no quick item returns nothing.
    QVERIFY(repo.findQuickItemsByName(QStringLiteral("حليب")).empty());

    // A LIKE wildcard typed by the user is matched literally, not as a pattern.
    QVERIFY(repo.findQuickItemsByName(QStringLiteral("%")).empty());

    // Inactive quick items drop out of the listing.
    repo.setActive(waterId, false);
    QCOMPARE(repo.findQuickItems().size(), std::size_t(1));
    QCOMPARE(repo.findQuickItems().front().id, breadId);
}

void DataLayerTest::quick_items_require_explicit_flag()
{
    const QString path = m_dir.filePath(QStringLiteral("quick_items_explicit.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository repo(db);

    core::Product explicitQuick;
    explicitQuick.barcode = QString();
    explicitQuick.name = QStringLiteral("خبز");
    explicitQuick.isQuickItem = true;
    explicitQuick.restockDays = 3;
    const int quickId = repo.save(explicitQuick);
    QVERIFY(quickId > 0);

    const auto stored = repo.findById(quickId);
    QVERIFY(stored.has_value());
    QVERIFY2(stored->isQuickItem, "the explicit quick-item flag must round-trip");
    QCOMPARE(stored->restockDays, 3);
    QCOMPARE(stored->lastRestockedAt, QDate::currentDate().toString(Qt::ISODate));

    core::Product plainNoBarcode;
    plainNoBarcode.barcode = QString();
    plainNoBarcode.name = QStringLiteral("منتج بلا باركود");
    plainNoBarcode.isQuickItem = false;
    const int plainId = repo.save(plainNoBarcode);
    QVERIFY(plainId > 0);

    const auto quick = repo.findQuickItems();
    QCOMPARE(quick.size(), std::size_t(1));
    QCOMPARE(quick.front().id, quickId);
    for (const core::Product& product : quick) {
        QVERIFY(product.id != plainId);
    }
}

void DataLayerTest::quick_item_restock_due_reports_sold_and_resets_date()
{
    const QString path = m_dir.filePath(QStringLiteral("quick_item_restocks.sqlite"));
    QFile::remove(path);
    data::Database db(path);

    data::ProductRepository repo(db);
    core::Product bread;
    bread.barcode = QString();
    bread.name = QStringLiteral("خبز");
    bread.salePriceCents = 100;
    bread.costPriceCents = 50;
    bread.isQuickItem = true;
    bread.restockDays = 3;
    bread.lastRestockedAt = QDate::currentDate().addDays(-4).toString(Qt::ISODate);
    const int productId = repo.save(bread);
    QVERIFY(productId > 0);

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitKind = QStringLiteral("piece");
    item.unitPriceCents = 100;
    const data::SaleRecordResult result =
        data::SaleService(db).recordSale({item}, sessionId, QStringLiteral("dev"),
                                         /*allowOversold=*/false);
    QVERIFY2(result.ok, qPrintable(result.error));

    data::QuickItemService service(db);
    const QVector<data::DueRestock> due = service.getDueRestocks();
    QCOMPARE(due.size(), 1);
    QCOMPARE(due.first().productName, QStringLiteral("خبز"));
    QCOMPARE(due.first().quantitySold, 2LL);

    const auto stored = repo.findById(productId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->lastRestockedAt, QDate::currentDate().toString(Qt::ISODate));
    QVERIFY(service.getDueRestocks().isEmpty());
}

void DataLayerTest::two_products_without_barcode()
{
    data::ProductRepository repo(*m_db);

    core::Product first;
    first.barcode = QString();
    first.name = QStringLiteral("منتج بلا باركود أول");
    const int firstId = repo.save(first);
    QVERIFY2(firstId > 0, qPrintable(m_db->lastError()));

    core::Product second;
    second.barcode = QString();
    second.name = QStringLiteral("منتج بلا باركود ثانٍ");
    const int secondId = repo.save(second);
    QVERIFY2(secondId > 0, qPrintable(m_db->lastError()));

    QVERIFY(secondId != firstId);

    // The blank-but-not-null default is treated the same way, which is the case
    // the products page actually sends when its field is left empty.
    core::Product third;
    QVERIFY(third.barcode.isEmpty());
    third.name = QStringLiteral("منتج بحقل باركود فارغ");
    QVERIFY2(repo.save(third) > 0, qPrintable(m_db->lastError()));
}

void DataLayerTest::normalize_barcode_azerty()
{
    // Digits that arrive untouched stay untouched.
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("610300661059")),
             QStringLiteral("610300661059"));
    QCOMPARE(core::normalizeScannedBarcode(QString()), QString());

    // A name is not a scan: the AZERTY number row shares letters with
    // everyday French, so those must never be rewritten.
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("ABC")), QStringLiteral("ABC"));
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("Crème")), QStringLiteral("Crème"));
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("Café")), QStringLiteral("Café"));
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("Pâté")), QStringLiteral("Pâté"));

    // 610300661059 as an AZERTY scanner really sends it: 6->-, 1->&, 0->à,
    // 3->", 5->(, 9->ç.
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("-&à\"àà--&à(ç")),
             QStringLiteral("610300661059"));

    // The whole row, one symbol per key, mapped position by position.
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("&é\"'(-è_çà")),
             QStringLiteral("1234567890"));
    QCOMPARE(core::normalizeScannedBarcode(QStringLiteral("-&\"à\"\"\"-àà(-àç")),
             QStringLiteral("61303336005609"));

    // Each of the ten keys, digit by digit.
    const QString azertyRow = QStringLiteral("&é\"'(-è_çà");
    for (int key = 0; key < 10; ++key) {
        const QChar symbol = azertyRow.at(key);
        const QChar digit = QLatin1Char('0' + (key + 1) % 10);
        QCOMPARE(core::normalizeScannedBarcode(QString(symbol)), QString(digit));
    }
}

void DataLayerTest::barcode_with_value_still_unique()
{
    data::ProductRepository repo(*m_db);

    core::Product first;
    first.barcode = QStringLiteral("BC-UNIQUE-1");
    first.name = QStringLiteral("المنتج الأول");
    QVERIFY(repo.save(first) > 0);

    core::Product duplicate;
    duplicate.barcode = QStringLiteral("BC-UNIQUE-1");
    duplicate.name = QStringLiteral("المنتج المكرر");
    QCOMPARE(repo.save(duplicate), 0);
    QVERIFY(m_db->lastError().contains(QStringLiteral("UNIQUE"), Qt::CaseInsensitive));

    // A real barcode does not collide with the products that have none.
    core::Product other;
    other.barcode = QStringLiteral("BC-UNIQUE-2");
    other.name = QStringLiteral("منتج بباركود آخر");
    QVERIFY(repo.save(other) > 0);
}

void DataLayerTest::read_null_barcode_returns_empty()
{
    data::ProductRepository repo(*m_db);

    core::Product product;
    product.barcode = QString();
    product.name = QStringLiteral("منتج بلا باركود");
    const int id = repo.save(product);
    QVERIFY(id > 0);

    const auto found = repo.findById(id);
    QVERIFY(found.has_value());
    QVERIFY(found->barcode.isEmpty());
    QVERIFY(found->barcode.isNull());
}

void DataLayerTest::sold_by_weight_persists()
{
    data::ProductRepository repo(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("7788990011223");
    product.name = QStringLiteral("لحم");
    product.soldByWeight = true;
    const int id = repo.save(product);
    QVERIFY(id > 0);

    const auto found = repo.findById(id);
    QVERIFY(found.has_value());
    QVERIFY(found->soldByWeight);

    repo.setSoldByWeight(id, false);
    const auto cleared = repo.findById(id);
    QVERIFY(cleared.has_value());
    QVERIFY(!cleared->soldByWeight);

    repo.setSoldByWeight(id, true);
    const auto restored = repo.findById(id);
    QVERIFY(restored.has_value());
    QVERIFY(restored->soldByWeight);

    // Defaults to false for a product that never set it.
    core::Product plain;
    plain.barcode = QStringLiteral("5566778899001");
    plain.name = QStringLiteral("أرز");
    const int plainId = repo.save(plain);
    QVERIFY(plainId > 0);
    const auto plainFound = repo.findById(plainId);
    QVERIFY(plainFound.has_value());
    QVERIFY(!plainFound->soldByWeight);
}

// Every other test starts from a fresh schema, where products is already
// nullable and only an ADD COLUMN is needed. This one seeds a database in the
// pre-feature shape (barcode NOT NULL, no sold_by_weight) to cover the table
// rebuild, the trigger swap and the row copy.
void DataLayerTest::legacy_products_migration()
{
    const QString path = m_dir.filePath(QStringLiteral("legacy.sqlite"));
    const QString connection = QStringLiteral("legacy_seed");
    {
        QSqlDatabase seed = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        seed.setDatabaseName(path);
        QVERIFY(seed.open());
        {
            QSqlQuery create(seed);
            // The old products table: barcode was mandatory.
            QVERIFY(create.exec(QStringLiteral(
                "CREATE TABLE products ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "barcode TEXT UNIQUE NOT NULL,"
                "name TEXT NOT NULL,"
                "cost_price_cents INTEGER NOT NULL DEFAULT 0,"
                "sale_price_cents INTEGER NOT NULL DEFAULT 0,"
                "quantity INTEGER NOT NULL DEFAULT 0,"
                "unit TEXT NOT NULL DEFAULT '',"
                "package_size INTEGER NOT NULL DEFAULT 1,"
                "active INTEGER NOT NULL DEFAULT 1)")));
            // A child table holding a foreign key, and the trigger that is
            // declared on stock_movements but writes to products.
            QVERIFY(create.exec(QStringLiteral(
                "CREATE TABLE stock_movements ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "product_id INTEGER NOT NULL REFERENCES products(id),"
                "delta INTEGER NOT NULL,"
                "reason TEXT NOT NULL,"
                "created_at TEXT NOT NULL,"
                "reversed_id INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(create.exec(QStringLiteral(
                "CREATE TRIGGER trg_stock_after_insert AFTER INSERT ON stock_movements BEGIN "
                "UPDATE products SET quantity = quantity + NEW.delta WHERE id = NEW.product_id; END")));
            QVERIFY(create.exec(QStringLiteral(
                "INSERT INTO products (id, barcode, name, quantity) VALUES (1, '111', 'قديم', 4)")));
            QVERIFY(create.exec(QStringLiteral(
                "INSERT INTO stock_movements (product_id, delta, reason, created_at) "
                "VALUES (1, 3, 'opening', '2026-01-01')")));
        }
        seed.close();
    }
    QSqlDatabase::removeDatabase(connection);
    QVERIFY(QFile::exists(path));

    data::Database db(path);
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    // The swap added the column and made barcode nullable, keeping the data.
    bool hasWeightColumn = false;
    {
        QSqlQuery info(db.handle());
        QVERIFY(info.exec(QStringLiteral("PRAGMA table_info(products)")));
        while (info.next()) {
            if (info.value(1).toString() == QStringLiteral("barcode")) {
                QCOMPARE(info.value(3).toInt(), 0);
            }
            if (info.value(1).toString() == QStringLiteral("sold_by_weight")) {
                hasWeightColumn = true;
                QCOMPARE(info.value(3).toInt(), 1);
            }
        }
    }
    QVERIFY(hasWeightColumn);

    data::ProductRepository repo(db);
    const auto migrated = repo.findById(1);
    QVERIFY(migrated.has_value());
    QCOMPARE(migrated->barcode, QStringLiteral("111"));
    QCOMPARE(migrated->name, QStringLiteral("قديم"));
    QVERIFY(!migrated->soldByWeight);

    // The trigger survived the swap and still drives the quantity.
    repo.adjustStock(1, 2, QStringLiteral("restock"));
    const auto restocked = repo.findById(1);
    QVERIFY(restocked.has_value());
    QCOMPARE(restocked->quantity, 9LL);

    // Nothing dangles: the child table still resolves its foreign key.
    {
        QSqlQuery check(db.handle());
        QVERIFY(check.exec(QStringLiteral("PRAGMA foreign_key_check")));
        QVERIFY(!check.next());
    }

    // Quick items are finally insertable on the migrated database.
    core::Product first;
    first.barcode = QString();
    first.name = QStringLiteral("خبز");
    first.isQuickItem = true;
    const int firstId = repo.save(first);
    QVERIFY(firstId > 0);
    core::Product second;
    second.barcode = QString();
    second.name = QStringLiteral("ماء");
    second.isQuickItem = true;
    const int secondId = repo.save(second);
    QVERIFY(secondId > 0);
    QCOMPARE(repo.findQuickItems().size(), std::size_t(2));

    // Re-opening is idempotent: the migration sees the finished schema and
    // leaves the data alone.
    {
        data::Database reopened(path);
        QVERIFY2(reopened.lastError().isEmpty(), qPrintable(reopened.lastError()));
        data::ProductRepository reopenedRepo(reopened);
        const auto again = reopenedRepo.findById(1);
        QVERIFY(again.has_value());
        QCOMPARE(again->quantity, 9LL);
        QCOMPARE(reopenedRepo.findQuickItems().size(), std::size_t(2));
    }
}

void DataLayerTest::stockInvariantIsDerived()
{
    data::ProductRepository productRepo(*m_db);
    data::StockMovementRepository movementRepo(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000002");
    product.name = QStringLiteral("سكر");
    product.costPriceCents = 8500;
    product.salePriceCents = 10000;
    const int id = productRepo.save(product);
    QVERIFY(id > 0);

    productRepo.adjustStock(id, 100, QStringLiteral("purchase"));
    productRepo.adjustStock(id, -3, QStringLiteral("sale"));

    const auto reloaded = productRepo.findById(id);
    QVERIFY(reloaded.has_value());
    QCOMPARE(reloaded->quantity, 97LL);
    QCOMPARE(movementRepo.sumByProductId(id), 97LL);
    QVERIFY(m_db->verifyStockConsistency());

    core::StockMovement movement;
    movement.productId = id;
    movement.delta = -7;
    movement.reason = QStringLiteral("manual_adjustment");
    movementRepo.insert(movement);

    const auto after = productRepo.findById(id);
    QVERIFY(after.has_value());
    QCOMPARE(after->quantity, 90LL);
    QVERIFY(m_db->verifyStockConsistency());
}

void DataLayerTest::update_average_cost_from_zero()
{
    // updateAverageCost() called directly, with no purchase around it, because
    // PurchaseService always hands it a non-zero oldQty. Starting from an empty
    // shelf is the case the service cannot produce on its own, and it is the one
    // that divides by whatever the first purchase brought in.
    data::ProductRepository products(*m_db);

    core::Product product;
    product.name = QStringLiteral("دقيق");
    const int id = products.save(product);
    QVERIFY(id > 0);
    // save() starts a product at zero on both fields, so this is the state the
    // first purchase of a product that was never stocked arrives in.
    const auto created = products.findById(id);
    QVERIFY(created.has_value());
    QCOMPARE(created->quantity, 0LL);
    QCOMPARE(created->costPriceCents, 0LL);

    // Nothing on the shelf, 50 at 3000: the average is the first price paid,
    // since the old level carries no weight to weigh it against.
    QVERIFY(products.updateAverageCost(id, 0, 0, 50, 3000));
    const auto first = products.findById(id);
    QVERIFY(first.has_value());
    QCOMPARE(first->costPriceCents, 3000LL);

    // 50 more at 5000 on top of 50 at 3000: (50*3000 + 50*5000) / 100.
    QVERIFY(products.updateAverageCost(id, 50, 3000, 50, 5000));
    const auto second = products.findById(id);
    QVERIFY(second.has_value());
    QCOMPARE(second->costPriceCents, 4000LL);

    // oldQty 50 with addedQty -100 lands on newQty -50, which the guard treats
    // the same as zero: there is no ratio left to weigh, so the stored cost is
    // left alone rather than rewritten from a negative one. Returns do not go
    // through here in practice, which is exactly why the guard matters.
    QVERIFY2(products.updateAverageCost(id, 50, 4000, -100, 1000),
             "a level below zero is a no-op, not a failure");
    const auto third = products.findById(id);
    QVERIFY(third.has_value());
    QCOMPARE(third->costPriceCents, 4000LL);

    // addedQty exactly -oldQty lands on newQty == 0, the boundary the guard is
    // written against. One cent short of the divisor the average would be
    // undefined, so this is the case worth pinning down: it has to be caught as
    // a no-op rather than divide by zero.
    QVERIFY2(products.updateAverageCost(id, 50, 4000, -50, 1000),
             "a level at exactly zero is a no-op, not a failure");
    const auto fourth = products.findById(id);
    QVERIFY(fourth.has_value());
    QCOMPARE(fourth->costPriceCents, 4000LL);
}

// A product nothing has ever been done to is erasable. save() writes the row and
// nothing else -- no movement, no document -- so this is the case the delete
// exists for.
void DataLayerTest::product_delete_allowed_when_unused()
{
    data::ProductRepository products(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000701");
    product.name = QStringLiteral("ماء معدني");
    product.salePriceCents = 1500;
    const int id = products.save(product);
    QVERIFY(id > 0);

    QVERIFY(products.canDeletePermanently(id));
    QVERIFY(products.removePermanently(id));
    QVERIFY2(!products.findById(id).has_value(), "the row is gone, not deactivated");
}

// Once the product has been on a document, erasing it would take the meaning out
// of that document's quantities and unit costs, so it stays and is deactivated
// instead. The delete refuses rather than silently orphaning the sale line.
void DataLayerTest::product_delete_blocked_after_sale()
{
    data::ProductRepository products(*m_db);
    data::SaleRepository sales(*m_db);
    data::SaleItemRepository items(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000702");
    product.name = QStringLiteral("عصير");
    product.salePriceCents = 2500;
    const int id = products.save(product);
    QVERIFY(id > 0);

    core::Sale sale;
    sale.totalCents = 2500;
    sale.deviceId = QStringLiteral("PHONE_01");
    const int saleId = sales.insert(sale);
    QVERIFY(saleId > 0);

    core::SaleItem item;
    item.saleId = saleId;
    item.productId = id;
    item.quantity = 1;
    item.unitPriceCents = 2500;
    item.unitCostCents = 1800;
    QVERIFY(items.insert(item) > 0);

    QVERIFY2(!products.canDeletePermanently(id), "a sale line is a document behind the product");
    QVERIFY2(!products.removePermanently(id), "the delete refuses where the check said no");
    const auto still = products.findById(id);
    QVERIFY2(still.has_value(), "the product is still there, to be deactivated instead");
    QCOMPARE(still->salePriceCents, 2500LL);
}

// A stock movement is the product's own count trail rather than a document
// somebody else reads, so it does not block: it goes with the row. Pinned here
// because it is the one table canDeletePermanently() does not count, and a
// movement is exactly what editing the quantity in the grid leaves behind.
void DataLayerTest::product_delete_allowed_after_stock_movement()
{
    data::ProductRepository products(*m_db);
    data::StockMovementRepository movements(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000703");
    product.name = QStringLiteral("عسل");
    product.salePriceCents = 4000;
    const int id = products.save(product);
    QVERIFY(id > 0);

    core::StockMovement movement;
    movement.productId = id;
    movement.delta = 3;
    movement.reason = QStringLiteral("manual_adjustment");
    QVERIFY(movements.insert(movement) > 0);

    QVERIFY2(products.canDeletePermanently(id), "a movement is a trail, not a document");
    QVERIFY(products.removePermanently(id));
    QVERIFY(!products.findById(id).has_value());

    // The movement went with it: products(id) is the movements' foreign key, so
    // leaving one behind would be a row pointing at nothing.
    QVERIFY2(movements.findByProductId(id).empty(), "the movements are deleted with the product");
}

// supplier_return_items carries a foreign key to products(id) like the other
// three, so a product that has only been returned to a supplier is behind a
// document too. Left out of the check, the DELETE would fail at the driver and
// the caller would be told nothing about why.
void DataLayerTest::product_delete_blocked_after_supplier_return()
{
    data::ProductRepository products(*m_db);
    data::SupplierRepository suppliers(*m_db);
    data::SupplierReturnRepository returns(*m_db);
    data::SupplierReturnItemRepository items(*m_db);

    core::Supplier supplier;
    supplier.name = QStringLiteral("موزع");
    supplier.active = true;
    const int supplierId = suppliers.save(supplier);
    QVERIFY(supplierId > 0);

    core::Product product;
    product.barcode = QStringLiteral("6130000000704");
    product.name = QStringLiteral("معجون");
    product.salePriceCents = 900;
    const int id = products.save(product);
    QVERIFY(id > 0);

    core::SupplierReturn header;
    header.supplierId = supplierId;
    header.amountCents = 900;
    header.returnedAt = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    header.createdAt = header.returnedAt;
    const int returnId = returns.insert(header);
    QVERIFY(returnId > 0);

    core::SupplierReturnItem item;
    item.returnId = returnId;
    item.productId = id;
    item.quantity = 1;
    item.unitPriceCents = 900;
    item.totalCents = 900;
    QVERIFY(items.insert(item) > 0);

    QVERIFY(!products.canDeletePermanently(id));
    QVERIFY(!products.removePermanently(id));
    QVERIFY(products.findById(id).has_value());
}

// A DELETE that matches nothing does not fail, so "no such row" has to be told
// apart from "erased" by hand. Without it a typo'd id would read as a success.
void DataLayerTest::product_delete_reports_failure_on_a_missing_row()
{
    data::ProductRepository products(*m_db);
    QVERIFY(!products.removePermanently(999999999));
}

void DataLayerTest::stock_movement_reference_roundtrip()
{
    data::ProductRepository productRepo(*m_db);
    data::StockMovementRepository movementRepo(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000099");
    product.name = QStringLiteral("ماء معدني");
    product.costPriceCents = 1000;
    product.salePriceCents = 1500;
    const int productId = productRepo.save(product);
    QVERIFY(productId > 0);

    core::StockMovement movement;
    movement.productId = productId;
    movement.delta = 12;
    movement.reason = QStringLiteral("purchase");
    movement.reference = QStringLiteral("Test #1");
    const int movementId = movementRepo.insert(movement);
    QVERIFY(movementId > 0);

    // The reference is what tells a reader whether the stock came from a
    // purchase, a sale or a correction, so it has to survive the round trip.
    const auto stored = movementRepo.findById(movementId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->reference, QStringLiteral("Test #1"));
    QCOMPARE(stored->reason, QStringLiteral("purchase"));
    QCOMPARE(stored->delta, 12LL);

    const auto byProduct = movementRepo.findByProductId(productId);
    QCOMPARE(byProduct.size(), std::size_t(1));
    QCOMPARE(byProduct[0].reference, QStringLiteral("Test #1"));

    // A movement with nothing to point at still reads back as an empty string,
    // not a null one, so the UI never has to guard the label.
    core::StockMovement bare;
    bare.productId = productId;
    bare.delta = -2;
    bare.reason = QStringLiteral("manual_adjustment");
    const int bareId = movementRepo.insert(bare);
    QVERIFY(bareId > 0);
    const auto bareStored = movementRepo.findById(bareId);
    QVERIFY(bareStored.has_value());
    QVERIFY(bareStored->reference.isEmpty());
}

void DataLayerTest::saleInsertAndItems()
{
    data::ProductRepository productRepo(*m_db);
    data::SaleRepository saleRepo(*m_db);
    data::SaleItemRepository itemRepo(*m_db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000003");
    product.name = QStringLiteral("قهوة");
    product.costPriceCents = 3000;
    product.salePriceCents = 5000;
    const int productId = productRepo.save(product);

    core::Sale sale;
    sale.totalCents = 10000;
    sale.deviceId = QStringLiteral("PHONE_01");
    const int saleId = saleRepo.insert(sale);
    QVERIFY(saleId > 0);

    core::SaleItem item;
    item.saleId = saleId;
    item.productId = productId;
    item.quantity = 2;
    item.unitPriceCents = 5000;
    item.unitCostCents = 3000;
    const int itemId = itemRepo.insert(item);
    QVERIFY(itemId > 0);

    const auto items = itemRepo.findBySaleId(saleId);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items[0].quantity, 2LL);
    QCOMPARE(items[0].unitCostCents, 3000LL);

    const auto foundSale = saleRepo.findById(saleId);
    QVERIFY(foundSale.has_value());
    QCOMPARE(foundSale->totalCents, 10000LL);
}

// createdAt is the business time, recorded_at is when this database wrote the
// row, and source says which path wrote it. A synced row must keep both times
// exactly as the sender stated them instead of collapsing them into one.
void DataLayerTest::sale_and_transaction_carry_source_and_recorded_at()
{
    data::Database db(m_dir.filePath(QStringLiteral("time-source.sqlite")));
    const QDateTime businessTime(QDate(2026, 3, 4), QTime(5, 6, 7, 80));
    const QString recordedAt = QStringLiteral("2026-03-05T08:09:10.123");

    core::Sale sale;
    sale.createdAt = businessTime;
    sale.recordedAt = recordedAt;
    sale.source = QStringLiteral("sync");
    sale.totalCents = 1234;
    sale.deviceId = QStringLiteral("phone-1");
    const int saleId = data::SaleRepository(db).insert(sale);
    QVERIFY(saleId > 0);

    const auto storedSale = data::SaleRepository(db).findById(saleId);
    QVERIFY(storedSale.has_value());
    QCOMPARE(storedSale->source, QStringLiteral("sync"));
    QCOMPARE(storedSale->createdAt, businessTime);
    QCOMPARE(storedSale->recordedAt, recordedAt);

    // A caller that states neither still gets the safe pair: local source and a
    // recorded_at stamped by the repository at insert time.
    core::Sale localSale;
    localSale.totalCents = 99;
    localSale.deviceId = QStringLiteral("till");
    const int localId = data::SaleRepository(db).insert(localSale);
    QVERIFY(localId > 0);
    const auto storedLocal = data::SaleRepository(db).findById(localId);
    QVERIFY(storedLocal.has_value());
    QCOMPARE(storedLocal->source, QStringLiteral("pos"));
    QVERIFY(!storedLocal->recordedAt.isEmpty());

    core::Customer customer;
    customer.name = QStringLiteral("زبون");
    const int customerId = data::CustomerRepository(db).save(customer);
    QVERIFY(customerId > 0);

    core::CustomerTransaction transaction;
    transaction.customerId = customerId;
    transaction.amountCents = 5000;
    transaction.createdAt = businessTime;
    transaction.recordedAt = recordedAt;
    transaction.source = QStringLiteral("sync");
    const int txId = data::CustomerTransactionRepository(db).insert(transaction);
    QVERIFY(txId > 0);

    const auto storedTransaction =
        data::CustomerTransactionRepository(db).findById(txId);
    QVERIFY(storedTransaction.has_value());
    QCOMPARE(storedTransaction->source, QStringLiteral("sync"));
    QCOMPARE(storedTransaction->createdAt, businessTime);
    QCOMPARE(storedTransaction->recordedAt, recordedAt);
}

void DataLayerTest::customerTransactionAndItems()
{
    data::CustomerRepository customerRepo(*m_db);
    data::CustomerTransactionRepository txRepo(*m_db);
    data::CustomerTransactionItemRepository itemRepo(*m_db);

    core::Customer customer;
    customer.name = QStringLiteral("محمد");
    const int customerId = customerRepo.save(customer);
    QVERIFY(customerId > 0);

    core::CustomerTransaction tx;
    tx.customerId = customerId;
    tx.amountCents = 70000;
    const int txId = txRepo.insert(tx);
    QVERIFY(txId > 0);

    core::CustomerTransactionItem item;
    item.customerTransactionId = txId;
    item.productId = 1;
    item.quantity = 1;
    item.unitPriceCents = 70000;
    item.unitCostCents = 50000;
    itemRepo.insert(item);

    const auto items = itemRepo.findByTransactionId(txId);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items[0].unitCostCents, 50000LL);

    const auto txs = txRepo.findByCustomerId(customerId);
    QCOMPARE(txs.size(), 1);
    QCOMPARE(txs[0].amountCents, 70000LL);
}

namespace {

// One product at 100 sold for, bought for 40, ten on the shelf, and an open till.
// Shared by the three adjustment cases below so each of them states only what it
// is actually about.
struct AdjustmentFixture {
    data::Database db;
    int productId = 0;
    int sessionId = 0;

    explicit AdjustmentFixture(const QString& path)
        : db(path)
    {
        core::Product product;
        product.name = QStringLiteral("منتج-أج");
        product.salePriceCents = 100;
        product.costPriceCents = 40;
        data::ProductRepository products(db);
        productId = products.save(product);
        products.adjustStock(productId, 10, QStringLiteral("opening"));
        sessionId = data::CashSessionRepository(db).open(100000);
    }

    // Quantity 1 at the product's own price: the line the adjustment is added to.
    core::SaleItem one() const
    {
        core::SaleItem item;
        item.productId = productId;
        item.quantity = 1;
        item.unitPriceCents = 100;
        return item;
    }
};

} // namespace

// An adjustment is what the cashier changed about the invoice as a whole. It has
// to reach both the amount recorded and the row that records it, because the total
// is what the till is reconciled against and the column is the only thing that
// says why it does not add up to the lines.
void DataLayerTest::sale_with_adjustment()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("sale_with_adjustment.sqlite")));
    QVERIFY(f.sessionId > 0);

    data::SaleService sales(f.db);
    const data::SaleRecordResult recorded =
        sales.recordSale({f.one()}, f.sessionId, QStringLiteral("actor"),
                         /*allowOversold=*/false, /*applyToken=*/nullptr, /*adjustmentCents=*/50);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));

    // 100 on the line, 50 added by hand, 150 charged.
    QCOMPARE(recorded.totalCents, 150LL);
    // And the cost is untouched: a surcharge does not make the goods dearer to
    // have sold, so folding it into the cost would turn a surcharge into a margin.
    QCOMPARE(recorded.cogsCents, 40LL);

    const std::optional<core::Sale> stored =
        data::SaleRepository(f.db).findById(recorded.saleId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->totalCents, 150LL);
    QCOMPARE(stored->adjustmentCents, 50LL);
}

// Adversarial test 1: a sale that arrived over sync carries the other device's
// business time (T1), is marked as coming from sync, and still records the time
// this database accepted it (T2, now) instead of collapsing the two.
void DataLayerTest::sync_sale_preserves_business_time_and_marks_source()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("sync-time-source.sqlite")));
    QVERIFY(f.sessionId > 0);

    const QString t1 = QStringLiteral("2023-10-01T10:00:00");
    const QDateTime t1Time = QDateTime::fromString(t1, Qt::ISODate);
    QVERIFY(t1Time.isValid());
    const QDateTime t2Before = QDateTime::currentDateTime();

    QJsonObject item;
    item.insert(QStringLiteral("productId"), f.productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);

    QJsonObject op;
    op.insert(QStringLiteral("opId"), 1);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), t1);
    op.insert(QStringLiteral("deviceId"), QStringLiteral("phone-adversarial"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(f.db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    const auto stored = data::SaleRepository(f.db).findById(result.applied[0].entityId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->createdAt, t1Time);
    QCOMPARE(stored->source, QStringLiteral("sync"));

    const auto t2 = data::fromIso(stored->recordedAt);
    QVERIFY(t2.has_value());
    QVERIFY(t2->toSecsSinceEpoch() >= t2Before.toSecsSinceEpoch());
    QVERIFY(t2->toSecsSinceEpoch() <= QDateTime::currentDateTime().toSecsSinceEpoch());
}

// Adversarial test 2: a late entry is deliberately back-dated. It must keep the
// operator's chosen business time, call itself manual_late rather than pos, and
// still record that this database wrote it afterwards.
void DataLayerTest::manual_late_entry_keeps_past_business_time()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("manual-late.sqlite")));
    QVERIFY(f.sessionId > 0);

    const QString t1 = QStringLiteral("2023-10-01T10:00:00");
    const QDateTime t1Time = QDateTime::fromString(t1, Qt::ISODate);
    QVERIFY(t1Time.isValid());

    const data::SaleRecordResult recorded =
        data::SaleService(f.db).recordSale(
            {f.one()}, f.sessionId, QStringLiteral("cashier"), /*allowOversold=*/false,
            /*applyToken=*/nullptr, /*adjustmentCents=*/0, /*overrides=*/{}, t1,
            QStringLiteral("manual_late"));
    QVERIFY2(recorded.ok, qPrintable(recorded.error));

    const auto stored = data::SaleRepository(f.db).findById(recorded.saleId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->source, QStringLiteral("manual_late"));
    QCOMPARE(stored->createdAt, t1Time);
    const auto t2 = data::fromIso(stored->recordedAt);
    QVERIFY(t2.has_value());
    QVERIFY(t2->toSecsSinceEpoch() > t1Time.toSecsSinceEpoch());
}

// Adversarial test 3: a normal till sale has no back-dating, so its business
// time and its recorded time must be the same moment within a few seconds.
void DataLayerTest::pos_sale_created_and_recorded_times_are_close()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("pos-live-time.sqlite")));
    QVERIFY(f.sessionId > 0);

    const data::SaleRecordResult recorded =
        data::SaleService(f.db).recordSale(
            {f.one()}, f.sessionId, QStringLiteral("cashier"), /*allowOversold=*/false);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));

    const auto stored = data::SaleRepository(f.db).findById(recorded.saleId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->source, QStringLiteral("pos"));
    const auto recordedAt = data::fromIso(stored->recordedAt);
    QVERIFY(recordedAt.has_value());
    QVERIFY(qAbs(stored->createdAt.secsTo(*recordedAt)) < 5);
}

// The same adjustment on a credit sale. The customer's ledger is the other place a
// cashier used to have to work around a round figure, by rewriting a price.
void DataLayerTest::customer_debt_with_adjustment()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("debt_with_adjustment.sqlite")));

    core::Customer customer;
    customer.name = QStringLiteral("زبون-أج");
    data::CustomerRepository customers(f.db);
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    data::SaleService sales(f.db);
    const data::SaleRecordResult recorded =
        sales.recordCustomerDebt(customerId, {f.one()}, QStringLiteral("actor"),
                                 /*allowOversold=*/false, /*applyToken=*/nullptr,
                                 /*adjustmentCents=*/50);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));
    QCOMPARE(recorded.totalCents, 150LL);
    QCOMPARE(recorded.cogsCents, 40LL);

    const std::optional<core::CustomerTransaction> stored =
        data::CustomerTransactionRepository(f.db).findById(recorded.saleId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->amountCents, 150LL);
    QCOMPARE(stored->adjustmentCents, 50LL);

    // What the customer is said to owe is the charged amount, not the line sum:
    // an invoice that adds up to less than the balance is not an invoice.
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 150LL); };
}

// A credit sale must not be written when the shelf cannot cover it. The stock
// check lives inside resolveSaleItems, so the sale has to be opened before that
// call: a refusal after the check still has to leave nothing behind, and a
// concurrent write must not be able to slip in between the read and the write.
void DataLayerTest::customer_debt_refuses_insufficient_stock_without_writing_anything()
{
    const QString path = m_dir.filePath(QStringLiteral("debt_insufficient_stock.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000663");
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 1200;
    product.costPriceCents = 1000;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 1, QStringLiteral("opening"));

    core::Customer customer;
    customer.name = QStringLiteral("زبون-نقص");
    data::CustomerRepository customers(db);
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitPriceCents = 1200;

    const auto rows = [&db](const QString& table) {
        QSqlQuery query(db.handle());
        if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) || !query.next()) {
            return -1LL;
        }
        return query.value(0).toLongLong();
    };
    QCOMPARE(rows(QStringLiteral("stock_movements")), 1LL);

    const data::SaleRecordResult refused =
        data::SaleService(db).recordCustomerDebt(customerId, {item}, QStringLiteral("dev"),
                                                 /*allowOversold=*/false);
    QVERIFY(!refused.ok);
    QVERIFY2(refused.error.contains(QStringLiteral("insufficient stock")),
             qPrintable(refused.error));
    QCOMPARE(refused.saleId, 0);
    QCOMPARE(refused.totalCents, 0LL);
    QCOMPARE(refused.cogsCents, 0LL);

    QCOMPARE(rows(QStringLiteral("customer_transactions")), 0LL);
    QCOMPARE(rows(QStringLiteral("customer_transaction_items")), 0LL);
    QCOMPARE(rows(QStringLiteral("stock_movements")), 1LL);
    QCOMPARE(rows(QStringLiteral("audit_log")), 0LL);
    const auto stored = products.findById(productId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->quantity, 1LL);
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 0LL); };
}

// Every caller that existed before the adjustment parameter does still compile and
// does still record what it recorded: 0 on the row, and a total of the lines.
void DataLayerTest::sale_without_adjustment_unchanged()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("sale_without_adjustment.sqlite")));
    QVERIFY(f.sessionId > 0);

    data::SaleService sales(f.db);
    // No adjustment argument at all, the way the sync processor and the dialogs
    // call it.
    const data::SaleRecordResult recorded =
        sales.recordSale({f.one()}, f.sessionId, QStringLiteral("actor"), /*allowOversold=*/false);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));
    QCOMPARE(recorded.totalCents, 100LL);

    const std::optional<core::Sale> stored =
        data::SaleRepository(f.db).findById(recorded.saleId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->totalCents, 100LL);
    QCOMPARE(stored->adjustmentCents, 0LL);

    // And on the credit ledger too, for the same reason.
    core::Customer customer;
    customer.name = QStringLiteral("زبون-بلا-أج");
    data::CustomerRepository customers(f.db);
    const int customerId = customers.save(customer);
    const data::SaleRecordResult debt =
        sales.recordCustomerDebt(customerId, {f.one()}, QStringLiteral("actor"),
                                 /*allowOversold=*/false);
    QVERIFY2(debt.ok, qPrintable(debt.error));
    QCOMPARE(debt.totalCents, 100LL);

    const std::optional<core::CustomerTransaction> storedTx =
        data::CustomerTransactionRepository(f.db).findById(debt.saleId);
    QVERIFY(storedTx.has_value());
    QCOMPARE(storedTx->amountCents, 100LL);
    QCOMPARE(storedTx->adjustmentCents, 0LL);
}

// The other half of the feature: a database opened by an older build has no
// adjustment column at all, and the migration has to add it without touching a
// single figure that is already in the ledger.
void DataLayerTest::adjustment_migration_adds_the_column_to_a_legacy_ledger()
{
    const QString path = m_dir.filePath(QStringLiteral("adjustment_migration.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("adjustment_migration_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        // Both ledgers as they were before the feature: no adjustment column.
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE sales (id INTEGER PRIMARY KEY, created_at TEXT NOT NULL, "
            "total_cents INTEGER NOT NULL, device_id TEXT NOT NULL, "
            "oversold INTEGER NOT NULL DEFAULT 0, reversed_sale_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE customer_transactions (id INTEGER PRIMARY KEY, customer_id INTEGER NOT NULL, "
            "amount_cents INTEGER NOT NULL, created_at TEXT NOT NULL, "
            "reversed_transaction_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO sales VALUES (1, '2026-10-01T00:00:00.000', 900, 'dev', 0, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO customer_transactions VALUES "
            "(1, 1, 900, '2026-10-01T00:00:00.000', 0)")));
        // One below this build, so exactly the adjustment migration is pending.
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 11")));
        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    {
        QSqlDatabase migratedDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        migratedDb.setDatabaseName(path);
        QVERIFY(migratedDb.open());
        data::runSchemaMigrations(migratedDb);
        // Run twice: SQLite has no ADD COLUMN IF NOT EXISTS, so a migration that
        // did not look before it altered would fail on every open after the first.
        data::runSchemaMigrations(migratedDb);

        for (const QString& table : {QStringLiteral("sales"), QStringLiteral("customer_transactions")}) {
            QSqlQuery columns(migratedDb);
            QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table)));
            bool found = false;
            while (columns.next()) {
                found = found || columns.value(1).toString() == QStringLiteral("adjustment_cents");
            }
            QVERIFY2(found, qPrintable(QStringLiteral("no adjustment_cents on %1").arg(table)));
        }

        // The rows that were there before still say what they said: a total that has
        // not moved, and an adjustment that is genuinely zero rather than unknown.
        QSqlQuery sales(migratedDb);
        QVERIFY(sales.exec(QStringLiteral("SELECT total_cents, adjustment_cents FROM sales WHERE id = 1")));
        QVERIFY(sales.next());
        QCOMPARE(sales.value(0).toLongLong(), 900LL);
        QCOMPARE(sales.value(1).toLongLong(), 0LL);

        QSqlQuery txs(migratedDb);
        QVERIFY(txs.exec(QStringLiteral(
            "SELECT amount_cents, adjustment_cents FROM customer_transactions WHERE id = 1")));
        QVERIFY(txs.next());
        QCOMPARE(txs.value(0).toLongLong(), 900LL);
        QCOMPARE(txs.value(1).toLongLong(), 0LL);

        QCOMPARE(data::readSchemaVersion(migratedDb), data::kSchemaVersion);
        migratedDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}


// Cartons on a ledger that has never heard of them: the five tables as they were
// before the packaging work, each holding a row whose quantity was a count of
// pieces.
void DataLayerTest::product_packages_migration_adds_columns_to_a_legacy_ledger()
{
    const QString path = m_dir.filePath(QStringLiteral("product_packages_migration.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("product_packages_migration_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY, barcode TEXT UNIQUE, "
            "name TEXT NOT NULL, cost_price_cents INTEGER NOT NULL DEFAULT 0, "
            "sale_price_cents INTEGER NOT NULL DEFAULT 0, quantity INTEGER NOT NULL DEFAULT 0, "
            "unit TEXT NOT NULL DEFAULT '', package_size INTEGER NOT NULL DEFAULT 1, "
            "active INTEGER NOT NULL DEFAULT 1, sold_by_weight INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE sales (id INTEGER PRIMARY KEY, created_at TEXT NOT NULL, "
            "total_cents INTEGER NOT NULL, adjustment_cents INTEGER NOT NULL DEFAULT 0, "
            "device_id TEXT NOT NULL, oversold INTEGER NOT NULL DEFAULT 0, "
            "reversed_sale_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE sale_items (id INTEGER PRIMARY KEY, sale_id INTEGER NOT NULL, "
            "product_id INTEGER NOT NULL, quantity INTEGER NOT NULL, "
            "unit_price_cents INTEGER NOT NULL, unit_cost_cents INTEGER NOT NULL, "
            "reversed_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE customer_transactions (id INTEGER PRIMARY KEY, customer_id INTEGER NOT NULL, "
            "amount_cents INTEGER NOT NULL, created_at TEXT NOT NULL, "
            "reversed_transaction_id INTEGER NOT NULL DEFAULT 0, "
            "adjustment_cents INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE customer_transaction_items (id INTEGER PRIMARY KEY, "
            "customer_transaction_id INTEGER NOT NULL, product_id INTEGER NOT NULL, "
            "quantity INTEGER NOT NULL, unit_price_cents INTEGER NOT NULL, "
            "unit_cost_cents INTEGER NOT NULL, reversed_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE purchases (id INTEGER PRIMARY KEY, supplier_id INTEGER NOT NULL, "
            "created_at TEXT NOT NULL, total_cents INTEGER NOT NULL, method TEXT NOT NULL DEFAULT 'cash', "
            "initial_payment_cents INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE purchase_items (id INTEGER PRIMARY KEY, purchase_id INTEGER NOT NULL, "
            "product_id INTEGER, description TEXT NOT NULL DEFAULT '', quantity INTEGER NOT NULL, "
            "unit TEXT NOT NULL DEFAULT 'piece', unit_price_cents INTEGER NOT NULL, "
            "total_cents INTEGER NOT NULL, reversed_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE supplier_returns (id INTEGER PRIMARY KEY, supplier_id INTEGER NOT NULL, "
            "created_at TEXT NOT NULL, total_cents INTEGER NOT NULL)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE supplier_return_items (id INTEGER PRIMARY KEY, return_id INTEGER NOT NULL, "
            "product_id INTEGER, quantity INTEGER NOT NULL, unit_price_cents INTEGER NOT NULL, "
            "total_cents INTEGER NOT NULL)")));

        // One row each, on the tables that have to read back as more than zero
        // pieces. The quantities are deliberately unlike each other so a backfill
        // that copied the wrong table's figure could not pass by accident.
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO products VALUES (1, '6221001', 'Cola', 750, 1000, 24, 'piece', 12, 1, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO sales VALUES (1, '2026-10-01T00:00:00.000', 5000, 0, 'dev', 0, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO sale_items VALUES (1, 1, 1, 5, 1000, 750, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO customer_transactions VALUES (1, 1, 3000, '2026-10-01T00:00:00.000', 0, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO customer_transaction_items VALUES (1, 1, 1, 3, 1000, 750, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO purchases VALUES (1, 1, '2026-10-01T00:00:00.000', 4500, 'cash', 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO purchase_items VALUES (1, 1, 1, 'Cola', 24, 'piece', 750, 18000, 0)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO supplier_returns VALUES (1, 1, '2026-10-01T00:00:00.000', 1500)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO supplier_return_items VALUES (1, 1, 1, 2, 750, 1500)")));

        // One below this build, so exactly the packaging migration is pending.
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 12")));
        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    {
        QSqlDatabase migratedDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        migratedDb.setDatabaseName(path);
        QVERIFY(migratedDb.open());
        data::runSchemaMigrations(migratedDb);
        // Run twice: SQLite has no ADD COLUMN IF NOT EXISTS, so a migration that
        // did not look before it altered would fail on every open after the first.
        data::runSchemaMigrations(migratedDb);

        // Every column the packaging work promised, on every table that promised it.
        const QHash<QString, QStringList> expected = {
            {QStringLiteral("products"),
             {QStringLiteral("package_name"), QStringLiteral("pieces_per_package"),
              QStringLiteral("package_barcode"), QStringLiteral("package_cost_cents")}},
            {QStringLiteral("sale_items"),
             {QStringLiteral("unit_kind"), QStringLiteral("pieces_consumed")}},
            {QStringLiteral("customer_transaction_items"),
             {QStringLiteral("unit_kind"), QStringLiteral("pieces_consumed")}},
            {QStringLiteral("purchase_items"),
             {QStringLiteral("unit_kind"), QStringLiteral("pieces_received")}},
            {QStringLiteral("supplier_return_items"),
             {QStringLiteral("unit_kind"), QStringLiteral("pieces_consumed")}},
        };
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            QSqlQuery columns(migratedDb);
            QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(%1)").arg(it.key())));
            QStringList found;
            while (columns.next()) {
                found << columns.value(1).toString();
            }
            for (const QString& column : it.value()) {
                QVERIFY2(found.contains(column),
                         qPrintable(QStringLiteral("no %1 on %2").arg(column, it.key())));
            }
        }

        // The product row kept everything it had, and migration 14 copies the old
        // package_size figure into pieces_per_package, because leaving it at 1 would
        // have recorded a tray of twelve as a single piece and the first carton sale
        // would have emptied one piece off a shelf holding twelve. The old
        // expectation of 1 was correct only before migration 14 existed; it recorded
        // the gap this migration closes.
        QSqlQuery product(migratedDb);
        QVERIFY(product.exec(QStringLiteral(
            "SELECT name, package_size, pieces_per_package, package_name, package_barcode, "
            "package_cost_cents FROM products WHERE id = 1")));
        QVERIFY(product.next());
        QCOMPARE(product.value(0).toString(), QStringLiteral("Cola"));
        QCOMPARE(product.value(1).toInt(), 12);
        QCOMPARE(product.value(2).toInt(), 12);
        QCOMPARE(product.value(3).toString(), QString::fromUtf8("كرتونة"));
        QVERIFY(product.value(4).isNull());
        QCOMPARE(product.value(5).toLongLong(), 0LL);

        // The backfill is the whole point of these columns. A row that predates them
        // reads 0 pieces, and 0 is a figure the stock arithmetic believes: a sale
        // of 5 would empty nothing on the next count and then some. Each row gets
        // its own quantity back, and each says 'piece', which is the truth about
        // every row that existed before cartons could be sold.
        struct Backfilled {
            QString table;
            QString column;
            long long quantity;
            long long pieces;
        };
        for (const Backfilled& row : {
                 Backfilled{QStringLiteral("sale_items"), QStringLiteral("pieces_consumed"), 5, 5},
                 Backfilled{QStringLiteral("customer_transaction_items"),
                            QStringLiteral("pieces_consumed"), 3, 3},
                 Backfilled{QStringLiteral("purchase_items"), QStringLiteral("pieces_received"), 24, 24},
                 Backfilled{QStringLiteral("supplier_return_items"),
                            QStringLiteral("pieces_consumed"), 2, 2},
             }) {
            QSqlQuery line(migratedDb);
            QVERIFY(line.exec(QStringLiteral("SELECT %1, %2 FROM %3 WHERE id = 1")
                                  .arg(row.column, row.column, row.table)));
            QVERIFY(line.next());
            QCOMPARE(line.value(0).toLongLong(), row.quantity);
            QCOMPARE(line.value(1).toLongLong(), row.pieces);

            QSqlQuery unit(migratedDb);
            QVERIFY(unit.exec(QStringLiteral("SELECT unit_kind FROM %1 WHERE id = 1").arg(row.table)));
            QVERIFY(unit.next());
            QCOMPARE(unit.value(0).toString(), QStringLiteral("piece"));
        }

        // A second run of a migration that reads before it writes leaves the
        // backfilled figures alone: they are no longer zero, so they are no longer
        // rewritten, and the rows above would read as zeroes if the guard were not
        // there.
        // Pinned to the literal rather than to kSchemaVersion, which would make the
        // assertion true whatever the stamp was and stop it testing anything. The
        // figure moves with every new migration, which is the whole point: a bump
        // that forgot to actually stamp this database would leave it one short.
        QCOMPARE(data::readSchemaVersion(migratedDb), 21);
        migratedDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

// Migration 13 gave products a carton size that started at 1 and never copied the
// tray figure a shop had already typed into package_size. So a product the shop
// had described as a dozen read back as holding one piece, and the first carton
// sold from it would have taken a single piece off the shelf and left eleven
// behind. Migration 14 copies the old figure across.
//
// The three rows below are the three cases that have to be told apart: the tray
// figure with nothing in the new column, a product that is one piece either way
// and must not be written at all, and a product whose new column has been set by
// hand to something the old column disagrees with, which is the shop's answer and
// not an oversight.
void DataLayerTest::migration_14_backfills_pieces_per_package_from_package_size()
{
    const QString path = m_dir.filePath(QStringLiteral("backfill_pieces_per_package.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("backfill_pieces_per_package_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        // The post-migration-13 shape: the packaging columns are already there,
        // which is the whole point -- this migration has nothing to add.
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY, barcode TEXT UNIQUE, "
            "name TEXT NOT NULL, cost_price_cents INTEGER NOT NULL DEFAULT 0, "
            "sale_price_cents INTEGER NOT NULL DEFAULT 0, quantity INTEGER NOT NULL DEFAULT 0, "
            "unit TEXT NOT NULL DEFAULT '', package_size INTEGER NOT NULL DEFAULT 1, "
            "active INTEGER NOT NULL DEFAULT 1, sold_by_weight INTEGER NOT NULL DEFAULT 0, "
            "package_name TEXT NOT NULL DEFAULT 'كرتونة', "
            "pieces_per_package INTEGER NOT NULL DEFAULT 1, package_barcode TEXT, "
            "package_cost_cents INTEGER NOT NULL DEFAULT 0)")));
        // A: the tray the shop described, never copied across.
        // B: one piece either way -- nothing to copy.
        // C: the new column already set by hand, and the old one disagrees.
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO products (id, name, package_size, pieces_per_package) VALUES "
            "(1, 'Cola', 12, 1), (2, 'Water', 1, 1), (3, 'Juice', 6, 4)")));
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 13")));

        data::runSchemaMigrations(legacyDb);

        QSqlQuery after(legacyDb);
        QVERIFY(after.exec(QStringLiteral(
            "SELECT id, pieces_per_package FROM products ORDER BY id")));
        // Copied across, because only the old column had a figure in it.
        QVERIFY(after.next());
        QCOMPARE(after.value(0).toInt(), 1);
        QCOMPARE(after.value(1).toInt(), 12);
        // Left alone: package_size is 1, so there was never a tray figure to copy
        // and writing the new column would only have restated its default.
        QVERIFY(after.next());
        QCOMPARE(after.value(0).toInt(), 2);
        QCOMPARE(after.value(1).toInt(), 1);
        // Left alone: the shop set this one. Its new column is not the default, so
        // overwriting it with the old column's 6 would throw away a decision.
        QVERIFY(after.next());
        QCOMPARE(after.value(0).toInt(), 3);
        QCOMPARE(after.value(1).toInt(), 4);
        QVERIFY(!after.next());

        // Pinned to the literal for the same reason as the package migration test:
        // it must move with each new migration, or it stops testing the stamp.
        QCOMPARE(data::readSchemaVersion(legacyDb), 21);

        // A second run changes nothing. The first run moved row 1's new column off
        // the default, so the guard's WHERE clause no longer matches it, and the two
        // rows it does not match were never in scope.
        data::runSchemaMigrations(legacyDb);

        QSqlQuery again(legacyDb);
        QVERIFY(again.exec(QStringLiteral(
            "SELECT pieces_per_package FROM products ORDER BY id")));
        const std::vector<int> expected = {12, 1, 4};
        for (const int want : expected) {
            QVERIFY(again.next());
            QCOMPARE(again.value(0).toInt(), want);
        }
        QVERIFY(!again.next());
        // Still stamped after the second, idempotent run.
        QCOMPARE(data::readSchemaVersion(legacyDb), 21);

        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}


// Before B4 the product dialog wrote the carton fields whether or not the product
// was sold by weight, so a product priced and stocked by the kilogram still
// carried a carton barcode ("5c"), a carton name and a carton size. Nothing reads
// those fields on a weight product now, but a row that holds a value a future
// reader might trust has to be cleared. The three rows below are the cases that
// have to be told apart: a weight product carrying all four stale values, a piece
// product that must be left exactly as it is, and a weight product already at the
// defaults, which the guard's WHERE excludes so a second run changes nothing.
void DataLayerTest::weight_products_migration_drops_the_package_fields()
{
    const QString path = m_dir.filePath(QStringLiteral("weight_products_drop_package.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("weight_products_drop_package_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        // The post-migration-13 shape: this migration has nothing to add, only
        // rows to clean.
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY, barcode TEXT UNIQUE, "
            "name TEXT NOT NULL, cost_price_cents INTEGER NOT NULL DEFAULT 0, "
            "sale_price_cents INTEGER NOT NULL DEFAULT 0, quantity INTEGER NOT NULL DEFAULT 0, "
            "unit TEXT NOT NULL DEFAULT '', package_size INTEGER NOT NULL DEFAULT 1, "
            "active INTEGER NOT NULL DEFAULT 1, sold_by_weight INTEGER NOT NULL DEFAULT 0, "
            "package_name TEXT NOT NULL DEFAULT 'كرتونة', "
            "pieces_per_package INTEGER NOT NULL DEFAULT 1, package_barcode TEXT, "
            "package_cost_cents INTEGER NOT NULL DEFAULT 0)")));
        // A: a weight product carrying every stale carton value.
        // B: a piece product, whose carton is real and must survive untouched.
        // C: a weight product already clean, so there is nothing to write.
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO products (id, name, sold_by_weight, package_name, "
            "pieces_per_package, package_barcode, package_cost_cents) VALUES "
            "(1, 'لوز', 1, 'كرتونة', 12, '5c', 500), "
            "(2, 'زيت', 0, 'كرتونة', 24, '7c', 1200), "
            "(3, 'فستق', 1, '', 1, NULL, 0)")));
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 15")));

        data::runSchemaMigrations(legacyDb);

        QSqlQuery after(legacyDb);
        QVERIFY(after.exec(QStringLiteral(
            "SELECT id, sold_by_weight, package_barcode, package_name, "
            "pieces_per_package, package_cost_cents FROM products ORDER BY id")));
        // Cleared: the carton barcode, name, size and cost are all gone.
        QVERIFY(after.next());
        QCOMPARE(after.value(1).toInt(), 1);
        QVERIFY(after.value(2).isNull());
        QCOMPARE(after.value(3).toString(), QString());
        QCOMPARE(after.value(4).toInt(), 1);
        QCOMPARE(after.value(5).toInt(), 0);
        // Untouched: sold_by_weight is 0, so the WHERE never matched it.
        QVERIFY(after.next());
        QCOMPARE(after.value(1).toInt(), 0);
        QCOMPARE(after.value(2).toString(), QStringLiteral("7c"));
        QCOMPARE(after.value(3).toString(), QStringLiteral("كرتونة"));
        QCOMPARE(after.value(4).toInt(), 24);
        QCOMPARE(after.value(5).toInt(), 1200);
        // Untouched: already at the defaults, so there was nothing to clear.
        QVERIFY(after.next());
        QCOMPARE(after.value(1).toInt(), 1);
        QVERIFY(after.value(2).isNull());
        QCOMPARE(after.value(3).toString(), QString());
        QCOMPARE(after.value(4).toInt(), 1);
        QCOMPARE(after.value(5).toInt(), 0);
        QVERIFY(!after.next());

        // Pinned to the literal for the same reason as the other migration tests:
        // it must move with each new migration, or it stops testing the stamp.
        QCOMPARE(data::readSchemaVersion(legacyDb), 21);

        // A second run changes nothing. Row 1 no longer matches the guard because
        // its values are already the defaults, and the rows it does not match were
        // never in scope.
        data::runSchemaMigrations(legacyDb);

        QSqlQuery again(legacyDb);
        QVERIFY(again.exec(QStringLiteral(
            "SELECT package_barcode, package_name, pieces_per_package, package_cost_cents "
            "FROM products WHERE id = 1")));
        QVERIFY(again.next());
        QVERIFY(again.value(0).isNull());
        QCOMPARE(again.value(1).toString(), QString());
        QCOMPARE(again.value(2).toInt(), 1);
        QCOMPARE(again.value(3).toInt(), 0);
        QCOMPARE(data::readSchemaVersion(legacyDb), 21);

        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}


// A helper that puts one credit sale on a ledger, so the reversal cases below
// each start from the same shape: a positive transaction, its items, and the
// stock already gone out.
namespace {

// The ledger row is built through SaleService::recordCustomerDebt, not through the
// repository: a direct write leaves pieces_consumed at 0, and the reversal then
// refuses rather than returning the goods to the shelf.
struct DebtFixture {
    data::Database db;
    int customerId = 0;
    int productId = 0;
    int transactionId = 0;

    explicit DebtFixture(const QString& path)
        : db(path)
    {
        core::Product product;
        product.name = QStringLiteral("شاي");
        product.salePriceCents = 7000;
        product.costPriceCents = 5000;
        data::ProductRepository products(db);
        productId = products.save(product);
        products.adjustStock(productId, 10, QStringLiteral("opening"));

        core::Customer customer;
        customer.name = QStringLiteral("زبون");
        customerId = data::CustomerRepository(db).save(customer);

        core::SaleItem item;
        item.productId = productId;
        item.quantity = 2;
        item.unitPriceCents = 7000;
        item.unitCostCents = 5000;
        const data::SaleRecordResult booked =
            data::SaleService(db).recordCustomerDebt(customerId, {item}, QStringLiteral("dev"),
                                                     /*allowOversold=*/false);
        Q_UNUSED(booked)
        transactionId = data::CustomerTransactionRepository(db).findByCustomerId(customerId).back().id;
    }

    long long stock()
    {
        const auto product = data::ProductRepository(db).findById(productId);
        return product.has_value() ? product->quantity : -1;
    }

    long long cashSum()
    {
        return data::CashMovementRepository(db).sumBySessionId(1);
    }
};

} // namespace

void DataLayerTest::reverse_customer_debt_offsets_the_ledger_and_returns_stock()
{
    // The defect this covers: a credit sale could be taken on the ledger and never
    // given back. Cancelling it is what puts the goods back and takes the amount
    // off the customer's debt, and until now there was no way to do it.
    DebtFixture f(m_dir.filePath(QStringLiteral("reverse_customer_debt.sqlite")));
    QVERIFY(f.transactionId > 0);
    const long long stockBefore = f.stock();
    { auto _v = data::CustomerRepository(f.db).balanceCentsFor(f.customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 14000LL); }

    data::SaleService sales(f.db);
    const data::SaleReverseResult result = sales.reverseCustomerDebt(f.transactionId);
    QVERIFY2(result.ok, qPrintable(result.error));

    // The debt is gone, and it is gone because of a negative row against the
    // original rather than because the original was edited away.
    { auto _v = data::CustomerRepository(f.db).balanceCentsFor(f.customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 0LL); }
    const auto txs = data::CustomerTransactionRepository(f.db).findByCustomerId(f.customerId);
    QCOMPARE(txs.size(), std::size_t(2));
    QCOMPARE(txs[1].amountCents, -14000LL);
    QCOMPARE(txs[1].reversedTransactionId, f.transactionId);
    QCOMPARE(txs[0].amountCents, 14000LL);

    // The goods came back.
    QCOMPARE(f.stock(), stockBefore + 2);

    // And the reversal carries its own items, so the quantity that came back and
    // the amount taken off cannot drift apart.
    data::CustomerTransactionItemRepository items(f.db);
    QCOMPARE(items.findByTransactionId(txs[1].id).size(), std::size_t(1));
    QCOMPARE(items.findByTransactionId(txs[1].id)[0].quantity, -2LL);
    QCOMPARE(items.findByTransactionId(txs[1].id)[0].reversedId,
             items.findByTransactionId(f.transactionId)[0].id);
}

void DataLayerTest::reverse_customer_debt_touches_no_cash()
{
    // A credit sale put no money in the drawer, so cancelling it must take none
    // out. A refund written here would show the till short by the whole sale for
    // goods that were never in it — the drawer would not reconcile at close and
    // there would be no receipt to explain the gap.
    DebtFixture f(m_dir.filePath(QStringLiteral("reverse_customer_debt_no_cash.sqlite")));
    data::CashMovementRepository movements(f.db);
    const long long before = f.cashSum();

    data::SaleService sales(f.db);
    const data::SaleReverseResult result = sales.reverseCustomerDebt(f.transactionId);
    QVERIFY2(result.ok, qPrintable(result.error));

    QCOMPARE(f.cashSum(), before);
    QCOMPARE(movements.findBySessionId(1).size(), std::size_t(0));
}

void DataLayerTest::reverse_customer_debt_refuses_a_second_reversal()
{
    // Nothing stops the same sale being cancelled twice, and
    // reversed_transaction_id has no unique index, so the guard has to be a
    // lookup — inside the transaction, so the check and the row it guards commit
    // as one. Without it the ledger takes the amount off twice and the customer
    // appears to owe money in the other direction.
    DebtFixture f(m_dir.filePath(QStringLiteral("reverse_customer_debt_twice.sqlite")));
    data::SaleService sales(f.db);
    QVERIFY(sales.reverseCustomerDebt(f.transactionId).ok);
    const long long stockAfterFirst = f.stock();

    const data::SaleReverseResult second = sales.reverseCustomerDebt(f.transactionId);
    QVERIFY(!second.ok);
    QVERIFY2(!second.error.isEmpty(), "a refusal has to say why");

    // Nothing moved the second time.
    { auto _v = data::CustomerRepository(f.db).balanceCentsFor(f.customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 0LL); }
    QCOMPARE(f.stock(), stockAfterFirst);
    QCOMPARE(data::CustomerTransactionRepository(f.db)
                 .findByCustomerId(f.customerId)
                 .size(),
             std::size_t(2));
}

void DataLayerTest::reverse_customer_debt_refuses_a_payment_row()
{
    // Settling a debt writes a negative row on the same ledger. Cancelling one
    // would book the amount off again, so the customer would see their repayment
    // credited back to them — a debt in the other direction where none exists.
    DebtFixture f(m_dir.filePath(QStringLiteral("reverse_customer_debt_payment.sqlite")));
    data::CustomerTransactionRepository transactions(f.db);
    core::CustomerTransaction repayment;
    repayment.customerId = f.customerId;
    repayment.amountCents = -5000;
    const int repaymentId = transactions.insert(repayment);
    QVERIFY(repaymentId > 0);

    data::SaleService sales(f.db);
    const data::SaleReverseResult result = sales.reverseCustomerDebt(repaymentId);
    QVERIFY(!result.ok);

    // Untouched: the repayment still stands.
    { auto _v = data::CustomerRepository(f.db).balanceCentsFor(f.customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 9000LL); }
    QCOMPARE(transactions.findByCustomerId(f.customerId).size(), std::size_t(2));
}

void DataLayerTest::reverse_customer_debt_refuses_a_missing_sale()
{
    // 999999 is not a row anyone inserted. The call used to have no way to say
    // so, and a caller that checked nothing went on to report success.
    DebtFixture f(m_dir.filePath(QStringLiteral("reverse_customer_debt_missing.sqlite")));
    data::SaleService sales(f.db);
    const data::SaleReverseResult result = sales.reverseCustomerDebt(999999);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    QCOMPARE(data::CustomerTransactionRepository(f.db)
                 .findByCustomerId(f.customerId)
                 .size(),
             std::size_t(1));
    { auto _v = data::CustomerRepository(f.db).balanceCentsFor(f.customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 14000LL); }
}

// A reversal puts back what the sale took, so it needs the sale to have recorded
// what that was. A line whose pieces_consumed is zero cannot say, and returning
// stock on the strength of it would put pieces on the shelf that were never off
// it — the shelf count would drift up by exactly the sale, and nothing else would
// ever correct it. So the reversal refuses, and says which rows are at fault.
void DataLayerTest::reverse_refuses_a_line_with_pieces_consumed_zero()
{
    const QString path = m_dir.filePath(QStringLiteral("reverse_pieces_consumed_zero.sqlite"));
    QFile::remove(path);
    data::Database ownDb(path);
    data::ProductRepository products(ownDb);

    core::Product product;
    product.name = QStringLiteral("شاي");
    product.salePriceCents = 7000;
    product.costPriceCents = 5000;
    const int productId = products.save(product);
    products.adjustStock(productId, 10, QStringLiteral("opening"));

    data::CashSessionRepository sessions(ownDb);
    const int sessionId = sessions.open(100000);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    const data::SaleRecordResult sold = data::SaleService(ownDb).recordSale(
        {item}, sessionId, QStringLiteral("dev"), /*allowOversold=*/false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    // The service recorded the sale correctly — this zeroes the column behind its
    // back, which is what a pre-migration row or a caller bypassing the service
    // would leave behind. There is no CHECK constraint to stop it.
    QSqlQuery zero(ownDb.handle());
    zero.prepare(QStringLiteral("UPDATE sale_items SET pieces_consumed = 0 WHERE sale_id = ?"));
    zero.addBindValue(sold.saleId);
    QVERIFY2(zero.exec(), qPrintable(zero.lastError().text()));

    const long long stockBefore = products.findById(productId)->quantity;
    QCOMPARE(stockBefore, 8LL);

    const data::SaleReverseResult result =
        data::SaleService(ownDb).reverseSale(sold.saleId, sessionId);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    // The message has to carry enough for a developer to find the row: the sale
    // and the item. An error that only said "refused" would leave the repair to
    // a search of every line on the till.
    QVERIFY2(result.error.contains(QString::number(sold.saleId)), qPrintable(result.error));

    // Nothing came back, and no reversal row or mirrored line was written: the
    // refusal happens before any of that, so the ledger is left as it was.
    QCOMPARE(products.findById(productId)->quantity, stockBefore);
    QSqlQuery reversals(ownDb.handle());
    reversals.prepare(QStringLiteral("SELECT COUNT(*) FROM sales WHERE reversed_sale_id = ?"));
    reversals.addBindValue(sold.saleId);
    QVERIFY2(reversals.exec(), qPrintable(reversals.lastError().text()));
    QVERIFY(reversals.next());
    QCOMPARE(reversals.value(0).toInt(), 0);
}


// The five reversal ledgers, and how to put one ordinary row and two reversal
// rows into each by hand. Raw SQL on purpose: the point of these cases is what
// the database does with the write, and going through a repository would have
// its own guards in the way.
namespace {

struct ReversalTable {
    const char* index;
    const char* table;
    const char* reversedColumn;
    const char* originalInsert;
    const char* reversalInsert;
};

const ReversalTable kReversalTables[] = {
    {"uq_payments_one_reversal", "payments", "reversed_id",
     "INSERT INTO payments (customer_id, amount_cents, created_at, reversed_id) VALUES (1, 1000, '2024-01-01T00:00:00.000', 0)",
     "INSERT INTO payments (customer_id, amount_cents, created_at, reversed_id) VALUES (1, -1000, '2024-01-02T00:00:00.000', %1)"},
    {"uq_expenses_one_reversal", "expenses", "reversed_id",
     "INSERT INTO expenses (created_at, label, amount_cents, reversed_id) VALUES ('2024-01-01T00:00:00.000', 'x', 1000, 0)",
     "INSERT INTO expenses (created_at, label, amount_cents, reversed_id) VALUES ('2024-01-02T00:00:00.000', 'y', -1000, %1)"},
    {"uq_owner_drawings_one_reversal", "owner_drawings", "reversed_id",
     "INSERT INTO owner_drawings (created_at, amount_cents, reversed_id) VALUES ('2024-01-01T00:00:00.000', 1000, 0)",
     "INSERT INTO owner_drawings (created_at, amount_cents, reversed_id) VALUES ('2024-01-02T00:00:00.000', -1000, %1)"},
    {"uq_sales_one_reversal", "sales", "reversed_sale_id",
     "INSERT INTO sales (created_at, total_cents, device_id, reversed_sale_id) VALUES ('2024-01-01T00:00:00.000', 1000, 'dev', 0)",
     "INSERT INTO sales (created_at, total_cents, device_id, reversed_sale_id) VALUES ('2024-01-02T00:00:00.000', -1000, 'dev', %1)"},
    {"uq_customer_transactions_one_reversal", "customer_transactions", "reversed_transaction_id",
     "INSERT INTO customer_transactions (customer_id, amount_cents, created_at, reversed_transaction_id) VALUES (1, 1000, '2024-01-01T00:00:00.000', 0)",
     "INSERT INTO customer_transactions (customer_id, amount_cents, created_at, reversed_transaction_id) VALUES (1, -1000, '2024-01-02T00:00:00.000', %1)"},
};

long long lastInsertId(const QSqlDatabase& db)
{
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("SELECT last_insert_rowid()")) || !query.next()) {
        return 0;
    }
    return query.value(0).toLongLong();
}

} // namespace

void DataLayerTest::unique_indexes_reject_a_second_reversal()
{
    // The service guards are the first line and speak the operator's language.
    // These indexes are the second: for the writer nobody remembered to change,
    // the database itself refuses the write rather than letting a till gain the
    // same money back twice.
    for (const ReversalTable& spec : kReversalTables) {
        const QString originalSql = QString::fromLatin1(spec.originalInsert);
        const QString reversalSql = QString::fromLatin1(spec.reversalInsert);

        QSqlQuery original(m_db->handle());
        QVERIFY2(original.exec(originalSql), qPrintable(original.lastError().text()));
        const long long originalId = lastInsertId(m_db->handle());
        QVERIFY(originalId > 0);

        QSqlQuery first(m_db->handle());
        QVERIFY2(first.exec(reversalSql.arg(originalId)),
                 qPrintable(QStringLiteral("%1: first reversal refused").arg(QLatin1StringView(spec.index))));

        // Second reversal of the same original: this is the write the index
        // exists to stop.
        QSqlQuery second(m_db->handle());
        QVERIFY2(!second.exec(reversalSql.arg(originalId)),
                 qPrintable(QStringLiteral("%1 let a second reversal through: %2")
                                .arg(QLatin1StringView(spec.index), originalSql)));
        QVERIFY(!second.lastError().text().isEmpty());
    }
}

void DataLayerTest::unique_indexes_never_reject_an_ordinary_row()
{
    // The whole reason the indexes are partial. "Not a reversal" is 0, and it
    // sits on every ordinary row in every one of these tables — a second sale,
    // a second expense, the first payment of every customer. A plain unique
    // index on the column would refuse the second of each and take the shop's
    // daily work with it.
    for (const ReversalTable& spec : kReversalTables) {
        const QString originalSql = QString::fromLatin1(spec.originalInsert);
        for (int i = 0; i < 3; ++i) {
            QSqlQuery query(m_db->handle());
            QVERIFY2(query.exec(originalSql),
                     qPrintable(QStringLiteral("ordinary row %1 in %2 refused: %3")
                                    .arg(i)
                                    .arg(QLatin1StringView(spec.table), query.lastError().text())));
        }

        // And two different originals can each be reversed once: the rule is per
        // original, not per table.
        QSqlQuery a(m_db->handle());
        QVERIFY(a.exec(originalSql));
        const long long firstId = lastInsertId(m_db->handle());
        QSqlQuery b(m_db->handle());
        QVERIFY(b.exec(originalSql));
        const long long secondId = lastInsertId(m_db->handle());
        QVERIFY(firstId != secondId);

        QSqlQuery reversalA(m_db->handle());
        QVERIFY2(reversalA.exec(QString::fromLatin1(spec.reversalInsert).arg(firstId)),
                 qPrintable(QStringLiteral("%1: first reversal refused").arg(QLatin1StringView(spec.index))));
        QSqlQuery reversalB(m_db->handle());
        QVERIFY2(reversalB.exec(QString::fromLatin1(spec.reversalInsert).arg(secondId)),
                 qPrintable(QStringLiteral("%1: reversal of a second original refused")
                                .arg(QLatin1StringView(spec.index))));
    }
}

void DataLayerTest::migration_skips_the_index_when_the_ledger_holds_a_duplicate()
{
    // A shop that already has a double reversal must still be able to open its
    // till. The migration reports the duplicate and leaves that one index off, so
    // the service checks keep protecting the ledger and the log says plainly what
    // the database is not protecting. Refusing to open — or worse, quietly
    // deleting a row to make the index fit — would be the wrong trade: the books
    // are append-only, and a row removed to satisfy an index takes the record of a
    // real event with it.
    const QString path = m_dir.filePath(QStringLiteral("legacy_duplicate.sqlite"));
    const QString connection = QStringLiteral("legacy-duplicate");

    // Built with a plain SQLite handle before any of this build's code touches
    // it, which is how a database from an older version actually arrives: at
    // version 0, holding rows nobody has checked.
    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(path);
        QVERIFY(legacy.open());
        QSqlQuery create(legacy);
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE customers (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL,"
            " opening_balance_cents INTEGER NOT NULL DEFAULT 0, active INTEGER NOT NULL DEFAULT 1)")));
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE payments (id INTEGER PRIMARY KEY AUTOINCREMENT, customer_id INTEGER NOT NULL,"
            " amount_cents INTEGER NOT NULL, created_at TEXT NOT NULL, note TEXT NOT NULL DEFAULT '',"
            " reversed_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(create.exec(QStringLiteral("INSERT INTO customers (name) VALUES ('x')")));
        QVERIFY(create.exec(QString::fromLatin1(kReversalTables[0].originalInsert)));
        const QString reversalSql = QString::fromLatin1(kReversalTables[0].reversalInsert);
        // Two reversals of the same original: the state the migration has to
        // decide what to do about.
        QVERIFY(create.exec(reversalSql.arg(1)));
        QVERIFY(create.exec(reversalSql.arg(1)));
        legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    // Opening it is the migration running. This must not throw.
    data::Database db(path);

    // Both duplicate rows are still there. Nothing was deleted to make room for
    // the index, and the books still balance the way they did.
    QSqlQuery duplicates(db.handle());
    QVERIFY(duplicates.exec(QStringLiteral(
        "SELECT COUNT(*) FROM payments WHERE reversed_id <> 0")));
    QVERIFY(duplicates.next());
    QCOMPARE(duplicates.value(0).toInt(), 2);

    // That one index was left off, and only that one. A duplicate in one ledger
    // must not cost the shop the protection on the other four.
    for (int i = 0; i < 5; ++i) {
        QSqlQuery indexList(db.handle());
        QVERIFY(indexList.exec(QStringLiteral("PRAGMA index_list(%1)")
                                    .arg(QLatin1StringView(kReversalTables[i].table))));
        bool present = false;
        while (indexList.next()) {
            present = present
                || indexList.value(1).toString() == QLatin1StringView(kReversalTables[i].index);
        }
        QCOMPARE(present, i != 0);
    }

    // The allowed warning is not a failed migration: the skipped index still
    // leaves the database stamped at the version this build applied.
    QCOMPARE(data::readSchemaVersion(db.handle()), data::kSchemaVersion);

    // And the ordinary work still goes through on the ledger whose index is off,
    // which is the state the warning describes.
    QSqlQuery ordinary(db.handle());
    QVERIFY(ordinary.exec(QString::fromLatin1(kReversalTables[0].originalInsert)));
    QVERIFY(ordinary.exec(QString::fromLatin1(kReversalTables[0].originalInsert)));
}


void DataLayerTest::migration_failure_does_not_stamp_the_schema_version()
{
    const QString path = m_dir.filePath(QStringLiteral("migration_failure.sqlite"));
    const QString connection = QStringLiteral("migration-failure");

    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(path);
        QVERIFY(legacy.open());
        QSqlQuery create(legacy);
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " sold_by_weight INTEGER NOT NULL DEFAULT 0, package_barcode TEXT,"
            " package_name TEXT NOT NULL DEFAULT '',"
            " pieces_per_package INTEGER NOT NULL DEFAULT 1,"
            " package_cost_cents INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TRIGGER fail_weight_cleanup BEFORE UPDATE ON products"
            " BEGIN SELECT RAISE(ABORT, 'injected migration failure'); END")));
        QVERIFY(create.exec(QStringLiteral(
            "INSERT INTO products (sold_by_weight, package_barcode, package_name,"
            " pieces_per_package, package_cost_cents)"
            " VALUES (1, '5c', 'carton', 5, 500)")));
        QVERIFY(create.exec(QStringLiteral("PRAGMA user_version = 15")));
        legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    db.setDatabaseName(path);
    QVERIFY(db.open());

    bool threw = false;
    try {
        data::runSchemaMigrations(db);
    } catch (const std::runtime_error& error) {
        threw = true;
        const QString message = QString::fromUtf8(error.what());
        QVERIFY2(message.contains(QStringLiteral("16")), qPrintable(message));
        QVERIFY2(message.contains(QStringLiteral("weight"), Qt::CaseInsensitive),
                 qPrintable(message));
    }
    QVERIFY2(threw, "a failing migration must abort instead of stamping the schema version");
    QCOMPARE(data::readSchemaVersion(db), 15);
    {
        QSqlQuery row(db);
        QVERIFY(row.exec(QStringLiteral("SELECT package_barcode FROM products")));
        QVERIFY(row.next());
        QCOMPARE(row.value(0).toString(), QStringLiteral("5c"));
    }
    db.close();
    QSqlDatabase::removeDatabase(connection);
}

void DataLayerTest::migration_is_atomic_and_backs_up_before_upgrading()
{
    const QString path = m_dir.filePath(QStringLiteral("atomic_migration.sqlite"));
    QFile::remove(path);
    const QString connection = QStringLiteral("atomic-migration");
    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(path);
        QVERIFY(legacy.open());
        QSqlQuery create(legacy);
        // The shape before cartons: products has no package columns yet, and
        // sale_items has neither unit_kind nor pieces_consumed.
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " barcode TEXT UNIQUE, name TEXT NOT NULL,"
            " cost_price_cents INTEGER NOT NULL DEFAULT 0,"
            " sale_price_cents INTEGER NOT NULL DEFAULT 0,"
            " quantity INTEGER NOT NULL DEFAULT 0,"
            " unit TEXT NOT NULL DEFAULT '',"
            " package_size INTEGER NOT NULL DEFAULT 1,"
            " active INTEGER NOT NULL DEFAULT 1,"
            " sold_by_weight INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE sale_items (id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " sale_id INTEGER NOT NULL, product_id INTEGER NOT NULL,"
            " quantity INTEGER NOT NULL, unit_price_cents INTEGER NOT NULL,"
            " unit_cost_cents INTEGER NOT NULL,"
            " reversed_id INTEGER NOT NULL DEFAULT 0)")));
        // Still before migration 12, so the adjustment column has to be added by
        // the migration that completes before 13 fails.
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE sales (id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " created_at TEXT NOT NULL, total_cents INTEGER NOT NULL,"
            " device_id TEXT NOT NULL, oversold INTEGER NOT NULL DEFAULT 0,"
            " reversed_sale_id INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(create.exec(QStringLiteral(
            "INSERT INTO products (id, name, quantity) VALUES (1, 'Cola', 10)")));
        QVERIFY(create.exec(QStringLiteral(
            "INSERT INTO sale_items (sale_id, product_id, quantity, unit_price_cents,"
            " unit_cost_cents) VALUES (1, 1, 2, 100, 50)")));
        // Migration 13 adds the line columns and then backfills them; aborting
        // the backfill is what leaves the earlier ALTERs uncommitted.
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TRIGGER fail_sale_item_backfill BEFORE UPDATE ON sale_items"
            " BEGIN SELECT RAISE(ABORT, 'injected backfill failure'); END")));
        QVERIFY(create.exec(QStringLiteral("PRAGMA user_version = 11")));
        legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    bool threw = false;
    try {
        data::Database db(path);
    } catch (const std::runtime_error& error) {
        threw = true;
        const QString message = QString::fromUtf8(error.what());
        QVERIFY2(message.contains(QStringLiteral("13")), qPrintable(message));
        QVERIFY2(message.contains(QStringLiteral("product packages"), Qt::CaseInsensitive),
                 qPrintable(message));
    }
    QVERIFY2(threw, "the injected migration failure must abort opening the database");

    {
        QSqlDatabase check = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        check.setDatabaseName(path);
        QVERIFY(check.open());
        QCOMPARE(data::readSchemaVersion(check), 12);
        {
            QSqlQuery columns(check);
            QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(sales)")));
            bool hasAdjustment = false;
            while (columns.next()) {
                hasAdjustment = hasAdjustment
                                || columns.value(1).toString()
                                       == QStringLiteral("adjustment_cents");
            }
            QVERIFY2(hasAdjustment, "migration 12 did not commit before 13 failed");
        }
        {
            QSqlQuery columns(check);
            QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(products)")));
            bool hasPackageName = false;
            while (columns.next()) {
                hasPackageName = hasPackageName
                                 || columns.value(1).toString()
                                        == QStringLiteral("package_name");
            }
            QVERIFY2(!hasPackageName, "a failed migration left its products ALTER committed");
        }
        {
            QSqlQuery columns(check);
            QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(sale_items)")));
            bool hasPiecesConsumed = false;
            while (columns.next()) {
                hasPiecesConsumed = hasPiecesConsumed
                                    || columns.value(1).toString()
                                           == QStringLiteral("pieces_consumed");
            }
            QVERIFY2(!hasPiecesConsumed,
                     "a failed migration left its sale_items ALTER committed");
        }
        check.close();
    }
    QSqlDatabase::removeDatabase(connection);

    const QDir backupDirectory(
        QFileInfo(path).absoluteDir().filePath(QStringLiteral("backups")));
    const QStringList backups =
        backupDirectory.entryList(QStringList() << QStringLiteral("pre-migration-v11-*.sqlite"),
                                  QDir::Files);
    QCOMPARE(backups.size(), 1);
    const QString backupPath = backupDirectory.filePath(backups.first());
    {
        QSqlDatabase backup = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        backup.setDatabaseName(backupPath);
        backup.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        QVERIFY(backup.open());
        QCOMPARE(data::readSchemaVersion(backup), 11);
        QSqlQuery columns(backup);
        QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(products)")));
        bool hasPackageName = false;
        while (columns.next()) {
            hasPackageName = hasPackageName
                             || columns.value(1).toString() == QStringLiteral("package_name");
        }
        QVERIFY2(!hasPackageName, "the pre-migration backup is not the old schema");
        backup.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void DataLayerTest::migration_does_not_start_when_pre_migration_backup_fails()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    const QString path = work.filePath(QStringLiteral("blocked_migration_backup.sqlite"));
    const QString connection = QStringLiteral("blocked-migration-backup");
    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(path);
        QVERIFY(legacy.open());
        QSqlQuery create(legacy);
        QVERIFY(create.exec(QStringLiteral(
            "CREATE TABLE products (id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " barcode TEXT UNIQUE, name TEXT NOT NULL,"
            " cost_price_cents INTEGER NOT NULL DEFAULT 0,"
            " sale_price_cents INTEGER NOT NULL DEFAULT 0,"
            " quantity INTEGER NOT NULL DEFAULT 0,"
            " unit TEXT NOT NULL DEFAULT '',"
            " package_size INTEGER NOT NULL DEFAULT 1,"
            " active INTEGER NOT NULL DEFAULT 1,"
            " sold_by_weight INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(create.exec(QStringLiteral("PRAGMA user_version = 12")));
        legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    // A file where the backup directory has to go makes mkpath fail without
    // depending on filesystem permissions.
    QFile blocker(QFileInfo(path).absoluteDir().filePath(QStringLiteral("backups")));
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    blocker.close();

    bool threw = false;
    try {
        data::Database db(path);
    } catch (const std::runtime_error& error) {
        threw = true;
        const QString message = QString::fromUtf8(error.what());
        QVERIFY2(message.contains(QStringLiteral("pre-migration backup"), Qt::CaseInsensitive),
                 qPrintable(message));
    }
    QVERIFY2(threw, "a failed pre-migration backup must stop the upgrade");

    {
        QSqlDatabase check = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        check.setDatabaseName(path);
        QVERIFY(check.open());
        QCOMPARE(data::readSchemaVersion(check), 12);
        QSqlQuery columns(check);
        QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(products)")));
        bool hasPackageName = false;
        while (columns.next()) {
            hasPackageName = hasPackageName
                             || columns.value(1).toString() == QStringLiteral("package_name");
        }
        QVERIFY2(!hasPackageName, "a migration ran despite the failed backup");
        check.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void DataLayerTest::newer_schema_is_refused_without_touching_the_file()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    const QString path = work.filePath(QStringLiteral("newer_schema.sqlite"));
    {
        data::Database db(path);
        QSqlQuery stamp(db.handle());
        QVERIFY(stamp.exec(
            QStringLiteral("PRAGMA user_version = %1").arg(data::kSchemaVersion + 1)));
    }

    const auto digest = [](const QString& filePath) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            return QByteArray();
        }
        return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
    };
    const QByteArray before = digest(path);
    QVERIFY(!before.isEmpty());

    bool threw = false;
    try {
        data::Database db(path);
    } catch (const std::runtime_error& error) {
        threw = true;
        const QString message = QString::fromUtf8(error.what());
        QVERIFY2(message.contains(QStringLiteral("newer"), Qt::CaseInsensitive),
                 qPrintable(message));
        QVERIFY2(message.contains(QStringLiteral("أحدث")), qPrintable(message));
    }
    QVERIFY2(threw, "a database from a newer schema must not open");
    QCOMPARE(digest(path), before);
}

void DataLayerTest::migrated_v1_schema_matches_a_fresh_install()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    const QString legacyPath = work.filePath(QStringLiteral("v1-schema.sqlite"));
    const QString freshPath = work.filePath(QStringLiteral("fresh-schema.sqlite"));

    const QString connection = QStringLiteral("v1-schema-fixture");
    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(legacyPath);
        QVERIFY(legacy.open());

        QFile fixture(QStringLiteral(MAHALI_TEST_FIXTURES_DIR "/schema_v1.sql"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly | QIODevice::Text),
                 qPrintable(fixture.fileName()));
        const QStringList lines =
            QString::fromUtf8(fixture.readAll()).split(QLatin1Char('\n'));
        int statements = 0;
        for (const QString& line : lines) {
            const QString sql = line.trimmed();
            if (sql.isEmpty() || sql.startsWith(QLatin1String("--"))) {
                continue;
            }
            QSqlQuery statement(legacy);
            QVERIFY2(statement.exec(sql),
                     qPrintable(QStringLiteral("v1 fixture failed: %1 (%2)")
                                    .arg(sql, statement.lastError().text())));
            ++statements;
        }
        QVERIFY2(statements > 0, "the v1 fixture must execute at least one statement");

        QSqlQuery version(legacy);
        QVERIFY(version.exec(QStringLiteral("PRAGMA user_version")));
        QVERIFY(version.next());
        QCOMPARE(version.value(0).toInt(), 1);
        legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    data::Database migrated(legacyPath);
    QCOMPARE(data::readSchemaVersion(migrated.handle()), data::kSchemaVersion);

    data::Database fresh(freshPath);
    QCOMPARE(data::readSchemaVersion(fresh.handle()), data::kSchemaVersion);

    const auto objects = [](const QSqlDatabase& db) {
        QStringList found;
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral(
                "SELECT type, name FROM sqlite_master "
                "WHERE type IN ('table', 'index', 'trigger') "
                "AND name NOT LIKE 'sqlite_%' ORDER BY type, name"))) {
            return QStringList{
                QStringLiteral("objects query failed: %1").arg(query.lastError().text())};
        }
        while (query.next()) {
            found << QStringLiteral("%1:%2")
                         .arg(query.value(0).toString(), query.value(1).toString());
        }
        return found;
    };

    const auto definitions = [](const QSqlDatabase& db) {
        QStringList found;
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral(
                "SELECT type, name, sql FROM sqlite_master "
                "WHERE type IN ('index', 'trigger') "
                "AND name NOT LIKE 'sqlite_%' ORDER BY type, name"))) {
            return QStringList{
                QStringLiteral("definitions query failed: %1").arg(query.lastError().text())};
        }
        while (query.next()) {
            found << QStringLiteral("%1:%2:%3")
                         .arg(query.value(0).toString(), query.value(1).toString(),
                              query.value(2).toString().simplified());
        }
        return found;
    };

    const auto columns = [](const QSqlDatabase& db) {
        QStringList found;
        QSqlQuery tables(db);
        if (!tables.exec(QStringLiteral(
                "SELECT name FROM sqlite_master "
                "WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name"))) {
            return QStringList{
                QStringLiteral("tables query failed: %1").arg(tables.lastError().text())};
        }
        while (tables.next()) {
            const QString table = tables.value(0).toString();
            QSqlQuery info(db);
            if (!info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
                return QStringList{QStringLiteral("table_info failed for %1: %2")
                                       .arg(table, info.lastError().text())};
            }
            QMap<QString, QString> byName;
            while (info.next()) {
                const QString defaultValue =
                    info.value(4).isNull() ? QStringLiteral("<null>")
                                           : info.value(4).toString();
                byName.insert(
                    info.value(1).toString(),
                    QStringLiteral("type=%1 notnull=%2 default=%3")
                        .arg(info.value(2).toString(),
                             QString::number(info.value(3).toInt()), defaultValue));
            }
            for (auto it = byName.cbegin(); it != byName.cend(); ++it) {
                found << QStringLiteral("%1.%2 %3").arg(table, it.key(), it.value());
            }
        }
        return found;
    };

    QCOMPARE(objects(migrated.handle()), objects(fresh.handle()));
    QCOMPARE(definitions(migrated.handle()), definitions(fresh.handle()));
    QCOMPARE(columns(migrated.handle()), columns(fresh.handle()));
}

void DataLayerTest::audit_row_is_written_by_the_service_not_the_caller()
{
    // The audit rows used to be written by the page that asked for the movement,
    // after the service had already committed. A log that records an expense the
    // transaction never kept is worse than no log: it is believed. These cases
    // check both halves — the service writes the row itself, and it goes away
    // with the movement it describes.
    data::Database db(m_dir.filePath(QStringLiteral("audit_in_service.sqlite")));
    const int sessionId = data::CashSessionRepository(db).open(10000);
    QVERIFY(sessionId > 0);

    // Nothing but the service has been asked to do anything, and a row is there
    // already — so the entry did not come from a page.
    data::CashEntryService entries(db);
    QVERIFY(entries.recordExpense(QStringLiteral("كهرباء"), 1500, sessionId).ok);

    data::AuditLogRepository audit(db);
    const auto logged = audit.findAll();
    QCOMPARE(logged.size(), std::size_t(1));
    QCOMPARE(logged[0].action, QStringLiteral("expense"));
    QVERIFY2(logged[0].target.contains(QStringLiteral("expense #")),
             "the target has to name the entry the operator would look up");

    // A second operation logs its own line rather than appending to the first:
    // the count is what an auditor counts.
    QVERIFY(entries.recordDrawing(QStringLiteral("سحب"), 2000, sessionId).ok);
    QCOMPARE(audit.findAll().size(), std::size_t(2));

    // And the reversal is audited by the service too, on the same transaction as
    // the money coming back into the till.
    QVERIFY(entries.reverseExpense(1, sessionId).ok);
    const auto afterReversal = audit.findAll();
    QCOMPARE(afterReversal.size(), std::size_t(3));
    QCOMPARE(afterReversal[2].action, QStringLiteral("entry_reversal"));
}

void DataLayerTest::audit_row_rolls_back_with_the_movement_it_describes()
{
    // The failure the UI-written log could not catch: the service refuses, so the
    // movement never happened, and no audit row may claim that it did. The
    // database is left holding exactly what it held before the attempt.
    data::Database db(m_dir.filePath(QStringLiteral("audit_rollback.sqlite")));
    const int sessionId = data::CashSessionRepository(db).open(10000);
    QVERIFY(sessionId > 0);
    data::AuditLogRepository audit(db);
    QCOMPARE(audit.findAll().size(), std::size_t(0));

    data::CashEntryService entries(db);
    // A session that was closed after the page was built: the operator clicked
    // save on a till nobody is counting any more.
    QVERIFY(data::CashSessionRepository(db).close(sessionId, 10000, 10000, 0));

    const data::CashEntryResult refused = entries.recordExpense(QStringLiteral("كهرباء"), 1500, sessionId);
    QVERIFY(!refused.ok);
    QVERIFY(!refused.error.isEmpty());

    // Nothing at all: no expense, no cash movement, and above all no audit row
    // pointing at one.
    QCOMPARE(audit.findAll().size(), std::size_t(0));
    QCOMPARE(data::ExpenseRepository(db)
                 .findBetween(QDateTime(QDate::currentDate(), QTime(0, 0, 0)),
                              QDateTime::currentDateTime())
                 .size(),
             std::size_t(0));
    QCOMPARE(data::CashMovementRepository(db).sumBySessionId(sessionId), 0LL);
}

// A cashier editing a line's price is a movement of its own, and the row that
// records it has to commit or roll back with the sale it explains. If that row
// cannot be written -- a locked table, a full disk -- the sale must not be kept:
// money moved at a price nobody wrote down is the one thing an override log exists
// to prevent. The failure is forced with a trigger that refuses that one action and
// leaves every other write of the sale alone, so what the test sees is the rollback
// rather than a database that never worked.
void DataLayerTest::recordSale_rolls_back_when_the_price_override_audit_cannot_be_written()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("override_audit_failure.sqlite")));
    QVERIFY(f.sessionId > 0);

    data::ProductRepository products(f.db);
    const long long quantityBefore = products.findById(f.productId)->quantity;

    QSqlQuery trigger(f.db.handle());
    QVERIFY2(trigger.exec(QStringLiteral(
                 "CREATE TRIGGER fail_price_override_audit BEFORE INSERT ON audit_log "
                 "WHEN NEW.action = 'price_override' "
                 "BEGIN SELECT RAISE(ABORT, 'forced price override audit failure'); END")),
             qPrintable(trigger.lastError().text()));

    data::PriceOverride priceOverride;
    priceOverride.productId = f.productId;
    priceOverride.productName = QStringLiteral("منتج-أج");
    priceOverride.originalPriceCents = 100;
    priceOverride.overridePriceCents = 75;

    data::SaleService sales(f.db);
    const data::SaleRecordResult recorded =
        sales.recordSale({f.one()}, f.sessionId, QStringLiteral("actor"),
                         /*allowOversold=*/false, /*applyToken=*/nullptr, /*adjustmentCents=*/0,
                         {priceOverride});

    QVERIFY(!recorded.ok);
    QVERIFY(!recorded.error.isEmpty());
    QVERIFY2(recorded.error.contains(QStringLiteral("audit")), qPrintable(recorded.error));

    // Nothing the sale would have written survives the refusal: no row to sell, no
    // goods off the shelf, and no override row to explain a movement that did not
    // happen.
    QSqlQuery salesCount(f.db.handle());
    QVERIFY(salesCount.exec(QStringLiteral("SELECT COUNT(*) FROM sales")));
    QVERIFY(salesCount.next());
    QCOMPARE(salesCount.value(0).toInt(), 0);
    QCOMPARE(products.findById(f.productId)->quantity, quantityBefore);

    int overrides = 0;
    for (const auto& entry : data::AuditLogRepository(f.db).findAll()) {
        if (entry.action == QLatin1String("price_override")) {
            ++overrides;
        }
    }
    QCOMPARE(overrides, 0);
}

void DataLayerTest::customer_balance_uses_opening_and_transactions()
{
    // Dedicated DB: the balance is an absolute figure, so anything already in
    // the suite-wide ledger would move the expected number.
    data::Database db(m_dir.filePath(QStringLiteral("customer_balance.sqlite")));
    data::CustomerRepository customers(db);

    core::Customer customer;
    customer.name = QStringLiteral("Amine");
    customer.openingBalanceCents = 10000;
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    // The opening figure has to come back on its own before anything is
    // recorded against the account, or a carried-in balance is silently lost.
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 10000LL); };

    data::CustomerTransactionRepository transactions(db);
    core::CustomerTransaction debt;
    debt.customerId = customerId;
    debt.amountCents = 50000;
    QVERIFY(transactions.insert(debt) > 0);

    // 10000 opening + 50000 credit, still nothing paid off.
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 60000LL); };

    data::PaymentRepository payments(db);
    core::Payment payment;
    payment.customerId = customerId;
    payment.amountCents = 20000;
    QVERIFY(payments.insert(payment) > 0);
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 40000LL); };

    // A reversal is written as a negative row against the original, which is
    // what reversed_transaction_id / reversed_id are for. Summing the raw
    // signs — rather than only the positive ones — is what makes it land: a
    // filter on amount_cents > 0 would drop this row and leave the cancelled
    // credit sale still standing.
    core::CustomerTransaction reversal;
    reversal.customerId = customerId;
    reversal.amountCents = -50000;
    reversal.reversedTransactionId = 1;
    QVERIFY(transactions.insert(reversal) > 0);
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, -10000LL); };

    core::Payment refund;
    refund.customerId = customerId;
    refund.amountCents = -20000;
    refund.reversedId = 1;
    QVERIFY(payments.insert(refund) > 0);
    { auto _v = customers.balanceCentsFor(customerId); QVERIFY(_v.has_value()); QCOMPARE(*_v, 10000LL); };
}

void DataLayerTest::customer_active_filter()
{
    // Dedicated DB, for the same reason as above: listActive() has to return
    // exactly the two rows written here.
    data::Database db(m_dir.filePath(QStringLiteral("customer_active.sqlite")));
    data::CustomerRepository customers(db);

    core::Customer activeCustomer;
    activeCustomer.name = QStringLiteral("Actif");
    activeCustomer.active = true;
    QVERIFY(customers.save(activeCustomer) > 0);

    core::Customer inactiveCustomer;
    inactiveCustomer.name = QStringLiteral("Inactif");
    inactiveCustomer.active = false;
    const int inactiveId = customers.save(inactiveCustomer);
    QVERIFY(inactiveId > 0);

    const QVector<core::Customer> active = customers.listActive();
    QCOMPARE(active.size(), 1);
    QCOMPARE(active[0].name, QStringLiteral("Actif"));

    // setActive() reports whether a row actually changed, like the supplier
    // equivalent does: re-setting a flag to the value it already holds touches
    // no row, so it answers false. Callers treat that as "nothing to do", not
    // as a failure, which is why the toggles below always flip the other way.
    QVERIFY(customers.setActive(inactiveId, true));
    QCOMPARE(customers.listActive().size(), 2);

    // Closing an account hides it from the list without losing it: the row is
    // still there, still carrying its opening balance, so the history stays
    // readable afterwards.
    QVERIFY(customers.setActive(inactiveId, false));
    QCOMPARE(customers.listActive().size(), 1);
    const auto reloaded = customers.findById(inactiveId);
    QVERIFY(reloaded.has_value());
    QCOMPARE(reloaded->openingBalanceCents, 0LL);
    QCOMPARE(reloaded->active, false);
}

void DataLayerTest::paymentInsert()
{
    data::CustomerRepository customerRepo(*m_db);
    data::PaymentRepository paymentRepo(*m_db);

    core::Customer customer;
    customer.name = QStringLiteral("خالد");
    const int customerId = customerRepo.save(customer);

    core::Payment payment;
    payment.customerId = customerId;
    payment.amountCents = 50000;
    const int paymentId = paymentRepo.insert(payment);
    QVERIFY(paymentId > 0);

    const auto payments = paymentRepo.findByCustomerId(customerId);
    QCOMPARE(payments.size(), 1);
    QCOMPARE(payments[0].amountCents, 50000LL);
}

void DataLayerTest::expenseAndDrawingInsert()
{
    data::ExpenseRepository expenseRepo(*m_db);
    data::OwnerDrawingRepository drawingRepo(*m_db);

    core::Expense expense;
    expense.label = QStringLiteral("كهرباء");
    expense.amountCents = 5000;
    const int expenseId = expenseRepo.insert(expense);
    QVERIFY(expenseId > 0);

    core::OwnerDrawing drawing;
    drawing.note = QStringLiteral("سحب شخصي");
    drawing.amountCents = 20000;
    const int drawingId = drawingRepo.insert(drawing);
    QVERIFY(drawingId > 0);
}

void DataLayerTest::reverse_expense_returns_true_on_success()
{
    data::ExpenseRepository expenseRepo(*m_db);

    core::Expense expense;
    expense.label = QStringLiteral("كهرباء");
    expense.amountCents = 5000;
    const int expenseId = expenseRepo.insert(expense);
    QVERIFY(expenseId > 0);

    // The table is shared with the rest of the suite, so this counts relative to
    // what is already there rather than assuming an empty ledger.
    const int before = expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size();

    // The whole point of the bool: a caller that ignored it had no way to tell a
    // written reversal from a silently dropped one.
    QVERIFY(expenseRepo.reverse(expenseId));

    const auto all = expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo);
    QCOMPARE(all.size(), before + 1);

    // The mirrored row: same label, opposite sign, pointing back at the original.
    const core::Expense* mirrored = nullptr;
    for (const core::Expense& row : all) {
        if (row.reversedId == expenseId) {
            mirrored = &row;
        }
    }
    QVERIFY2(mirrored != nullptr, "no mirrored row was written");
    QCOMPARE(mirrored->amountCents, -5000LL);
    QCOMPARE(mirrored->label, expense.label);

    // The original keeps its own amount: a reversal adds a row, it does not
    // rewrite history.
    const auto original = expenseRepo.findById(expenseId);
    QVERIFY(original.has_value());
    QCOMPARE(original->amountCents, 5000LL);
}

void DataLayerTest::reverse_expense_returns_false_on_missing()
{
    data::ExpenseRepository expenseRepo(*m_db);

    const int before = expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size();
    // 99999 is not a row anyone inserted: the old void signature returned here
    // with no signal at all, and the caller went on to report success.
    QVERIFY(!expenseRepo.reverse(99999));
    QCOMPARE(expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), before);
}

void DataLayerTest::reverse_expense_refuses_a_second_reversal()
{
    data::ExpenseRepository expenseRepo(*m_db);

    core::Expense expense;
    expense.label = QStringLiteral("ماء");
    expense.amountCents = 3000;
    const int expenseId = expenseRepo.insert(expense);
    QVERIFY(expenseId > 0);

    const int before = expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size();
    QVERIFY(expenseRepo.reverse(expenseId));
    QCOMPARE(expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), before + 1);

    // Reversing the same entry twice used to succeed and write a second mirrored
    // row, which returned the money to the till twice.
    QVERIFY(!expenseRepo.reverse(expenseId));
    QCOMPARE(expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), before + 1);

    // And the mirrored row cannot itself be reversed: that would cancel the
    // cancellation.
    const auto all = expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo);
    int mirroredId = 0;
    for (const core::Expense& row : all) {
        if (row.reversedId == expenseId) {
            mirroredId = row.id;
        }
    }
    QVERIFY(mirroredId != 0);
    QVERIFY(!expenseRepo.reverse(mirroredId));
    QCOMPARE(expenseRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), before + 1);
}

void DataLayerTest::reverse_owner_drawing_returns_true_on_success()
{
    data::OwnerDrawingRepository drawingRepo(*m_db);

    core::OwnerDrawing drawing;
    drawing.note = QStringLiteral("سحب شخصي");
    drawing.amountCents = 20000;
    const int drawingId = drawingRepo.insert(drawing);
    QVERIFY(drawingId > 0);

    const int before = drawingRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size();
    QVERIFY(drawingRepo.reverse(drawingId));

    const auto all = drawingRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo);
    QCOMPARE(all.size(), before + 1);

    const core::OwnerDrawing* mirrored = nullptr;
    for (const core::OwnerDrawing& row : all) {
        if (row.reversedId == drawingId) {
            mirrored = &row;
        }
    }
    QVERIFY2(mirrored != nullptr, "no mirrored row was written");
    QCOMPARE(mirrored->amountCents, -20000LL);
    QCOMPARE(mirrored->note, drawing.note);
}

void DataLayerTest::reverse_owner_drawing_returns_false_on_missing()
{
    data::OwnerDrawingRepository drawingRepo(*m_db);

    const int before = drawingRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size();
    QVERIFY(!drawingRepo.reverse(99999));
    QCOMPARE(drawingRepo.findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), before);
}

// The repository exposes no row count, and the whole point of these tests is
// that a refused call writes nothing, so the counts are read straight from the
// table. countOpenCashSessions mirrors the status = 'open' condition that
// findOpen() uses.
int countCashSessions(const data::Database& db)
{
    QSqlQuery query(db.handle());
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM cash_sessions"));
    if (!query.exec() || !query.next()) {
        return -1;
    }
    return query.value(0).toInt();
}

int countOpenCashSessions(const data::Database& db)
{
    QSqlQuery query(db.handle());
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM cash_sessions WHERE status = 'open'"));
    if (!query.exec() || !query.next()) {
        return -1;
    }
    return query.value(0).toInt();
}

// PRAGMA index_list reports one row per index: seq, name, unique, origin, partial.
bool cashSessionIndexExists(const data::Database& db, const QString& name, bool* isUnique = nullptr,
                            bool* isPartial = nullptr)
{
    QSqlQuery query(db.handle());
    if (!query.exec(QStringLiteral("PRAGMA index_list(cash_sessions)"))) {
        return false;
    }
    while (query.next()) {
        if (query.value(1).toString() != name) {
            continue;
        }
        if (isUnique) {
            *isUnique = query.value(2).toInt() == 1;
        }
        if (isPartial) {
            *isPartial = query.value(4).toInt() == 1;
        }
        return true;
    }
    return false;
}

void DataLayerTest::cash_session_repo_rejects_zero_open()
{
    data::CashSessionRepository sessionRepo(*m_db);

    const int before = countCashSessions(*m_db);
    QVERIFY(before >= 0);

    // Zero is a valid long long and a plausible typo at every call site, so the
    // repository has to be the one that says no. It used to write the row.
    QCOMPARE(sessionRepo.open(0), 0);
    QCOMPARE(countCashSessions(*m_db), before);

    // Negative, on the same reasoning.
    QCOMPARE(sessionRepo.open(-5000), 0);
    QCOMPARE(countCashSessions(*m_db), before);

    // And a real float still opens, so the guard is not simply refusing
    // everything.
    const int sessionId = sessionRepo.open(5000);
    QVERIFY(sessionId > 0);
    QCOMPARE(countCashSessions(*m_db), before + 1);
    const auto opened = sessionRepo.findById(sessionId);
    QVERIFY(opened.has_value());
    QCOMPARE(opened->id, sessionId);
    QCOMPARE(opened->status, QStringLiteral("open"));
    QCOMPARE(opened->openingFloatCents, 5000LL);
    QVERIFY(sessionRepo.findOpen().has_value());

    // The suite shares one database, so hand it back the way it was found:
    // leaving a session open here would make every later findOpen() lie.
    QVERIFY(sessionRepo.close(sessionId, 5000, 5000, 0));
    QVERIFY(!sessionRepo.findOpen().has_value());
}

void DataLayerTest::cash_session_repo_rejects_negative_close()
{
    data::CashSessionRepository sessionRepo(*m_db);

    const int sessionId = sessionRepo.open(5000);
    QVERIFY(sessionId > 0);
    QVERIFY(sessionRepo.findOpen().has_value());

    // Nothing was counted, so the day must not end. This used to write the row
    // and book a 5000 deficit against the till.
    QVERIFY(!sessionRepo.close(sessionId, -100, 5000, -5100));
    QVERIFY(sessionRepo.findOpen().has_value());
    const auto stillOpen = sessionRepo.findById(sessionId);
    QVERIFY(stillOpen.has_value());
    QCOMPARE(stillOpen->status, QStringLiteral("open"));

    // Zero is refused for the same reason.
    QVERIFY(!sessionRepo.close(sessionId, 0, 5000, -5000));
    QVERIFY(sessionRepo.findOpen().has_value());

    // A genuine shortfall is still allowed through: a negative variance is a
    // real result, not an invalid amount, and refusing it would make a short
    // till impossible to close at all.
    QVERIFY(sessionRepo.close(sessionId, 100, 5000, -4900));
    QVERIFY(!sessionRepo.findOpen().has_value());
    const auto closed = sessionRepo.findById(sessionId);
    QVERIFY(closed.has_value());
    QCOMPARE(closed->status, QStringLiteral("closed"));
    QCOMPARE(closed->varianceCents, -4900LL);
}

void DataLayerTest::close_returns_false_for_missing_session()
{
    data::CashSessionRepository sessionRepo(*m_db);

    const int sessionId = sessionRepo.open(5000);
    QVERIFY(sessionId > 0);
    const int before = countCashSessions(*m_db);

    // An UPDATE matching nothing is still a successful statement, so this used to
    // return true for an id that was never there.
    QVERIFY(!sessionRepo.close(99999, 5000, 0, 0));

    // A refused close must leave every other row exactly as it was.
    QCOMPARE(countCashSessions(*m_db), before);
    const auto untouched = sessionRepo.findById(sessionId);
    QVERIFY(untouched.has_value());
    QCOMPARE(untouched->status, QStringLiteral("open"));
    QCOMPARE(untouched->closingCountedCents, 0LL);
    QCOMPARE(untouched->varianceCents, 0LL);
    QVERIFY(!untouched->closedAt.isValid());
    QVERIFY(sessionRepo.findOpen().has_value());

    // The real one still closes normally.
    QVERIFY(sessionRepo.close(sessionId, 5000, 5000, 0));
    QVERIFY(!sessionRepo.findOpen().has_value());
}

void DataLayerTest::open_refuses_when_session_already_open()
{
    data::CashSessionRepository sessionRepo(*m_db);

    // Earlier tests in this suite each leave a closed row behind, so the total
    // is only meaningful relative to where it started.
    const int rowsBefore = countCashSessions(*m_db);
    QCOMPARE(countOpenCashSessions(*m_db), 0);

    const int sessionId = sessionRepo.open(5000);
    QVERIFY(sessionId > 0);
    QCOMPARE(countOpenCashSessions(*m_db), 1);
    QCOMPARE(countCashSessions(*m_db), rowsBefore + 1);

    // A second open row would be invisible: findOpen() has no ORDER BY, so the
    // app would read one session at random and strand the other's movements.
    QCOMPARE(sessionRepo.open(3000), 0);
    QCOMPARE(countOpenCashSessions(*m_db), 1);
    QCOMPARE(countCashSessions(*m_db), rowsBefore + 1);

    // The survivor is the one that was opened first, untouched.
    const auto open = sessionRepo.findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->id, sessionId);
    QCOMPARE(open->openingFloatCents, 5000LL);

    // And the day can now be closed, which is what frees the till again.
    QVERIFY(sessionRepo.close(sessionId, 5000, 5000, 0));
    QCOMPARE(countOpenCashSessions(*m_db), 0);

    // With no session open, opening is allowed again.
    const int next = sessionRepo.open(3000);
    QVERIFY(next > 0);
    QVERIFY(sessionRepo.close(next, 3000, 3000, 0));
}

void DataLayerTest::openAuto_creates_session_with_zero_float()
{
    data::Database db(m_dir.filePath(QStringLiteral("auto-session-open.sqlite")));
    data::CashSessionRepository sessions(db);

    const int id = sessions.openAuto(QStringLiteral("2026-11-26T10:00:00.000Z"));
    QVERIFY(id > 0);

    const auto stored = sessions.findById(id);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->openingFloatCents, 0LL);
    QCOMPARE(stored->status, QStringLiteral("open"));
    QCOMPARE(stored->openedAt,
             QDateTime::fromString(QStringLiteral("2026-11-26T10:00:00.000Z"),
                                   Qt::ISODateWithMs));
    const auto open = sessions.findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->id, id);
}

void DataLayerTest::openAuto_respects_unique_index()
{
    data::Database db(m_dir.filePath(QStringLiteral("auto-session-unique.sqlite")));
    data::CashSessionRepository sessions(db);

    const int first = sessions.openAuto(QStringLiteral("2026-11-26T10:00:00.000Z"));
    QVERIFY(first > 0);

    // The partial UNIQUE index on status='open' is the guard: no pre-check.
    QCOMPARE(sessions.openAuto(QStringLiteral("2026-11-26T11:00:00.000Z")), 0);

    const auto open = sessions.findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->id, first);
    QCOMPARE(open->openingFloatCents, 0LL);
}

void DataLayerTest::openAuto_open_still_rejects_zero()
{
    data::Database db(m_dir.filePath(QStringLiteral("auto-session-open-zero.sqlite")));
    data::CashSessionRepository sessions(db);

    QCOMPARE(sessions.open(0), 0);
    QVERIFY(!sessions.findOpen().has_value());
}

void DataLayerTest::sync_sale_without_session_creates_auto_session()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-auto-session.sqlite")));
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("AUTO-1");
    product.name = QStringLiteral("منتج-تلقائي");
    product.salePriceCents = 100;
    product.costPriceCents = 40;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("opening"));
    QVERIFY(!data::CashSessionRepository(db).findOpen().has_value());

    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    QJsonObject op;
    op.insert(QStringLiteral("opId"), 1);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QStringLiteral("auto-device"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    const auto open = data::CashSessionRepository(db).findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->openingFloatCents, 0LL);

    QSqlQuery movement(db.handle());
    movement.prepare(QStringLiteral(
        "SELECT session_id, amount_cents FROM cash_movements "
        "WHERE ref_type = 'sale' AND ref_id = ?"));
    movement.addBindValue(result.applied[0].entityId);
    QVERIFY(movement.exec());
    QVERIFY(movement.next());
    QCOMPARE(movement.value(0).toInt(), open->id);
    QCOMPARE(movement.value(1).toLongLong(), 100LL);
    QCOMPARE(data::SaleRepository(db).findAll().size(), std::size_t(1));
}

void DataLayerTest::auto_session_opened_at_matches_local_format()
{
    data::Database db(m_dir.filePath(QStringLiteral("auto-session-opened-format.sqlite")));
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("FMT-1");
    product.name = QStringLiteral("منتج-صيغة");
    product.salePriceCents = 100;
    product.costPriceCents = 40;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("opening"));

    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    QJsonObject op;
    op.insert(QStringLiteral("opId"), 11);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QStringLiteral("format-device"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    const auto open = data::CashSessionRepository(db).findOpen();
    QVERIFY(open.has_value());

    QSqlQuery raw(db.handle());
    raw.prepare(QStringLiteral("SELECT opened_at FROM cash_sessions WHERE id = ?"));
    raw.addBindValue(open->id);
    QVERIFY(raw.exec());
    QVERIFY(raw.next());
    const QString openedAtText = raw.value(0).toString();

    QVERIFY2(!openedAtText.endsWith(QLatin1Char('Z')), qPrintable(openedAtText));
    QVERIFY(openedAtText.contains(QLatin1Char('T')));
    QCOMPARE(openedAtText.length(), 23);
    const auto parsed = data::fromIso(openedAtText);
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->timeSpec(), Qt::LocalTime);
}

void DataLayerTest::auto_session_opened_at_within_business_day()
{
    data::Database db(m_dir.filePath(QStringLiteral("auto-session-business-day.sqlite")));
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("FMT-2");
    product.name = QStringLiteral("منتج-يوم");
    product.salePriceCents = 100;
    product.costPriceCents = 40;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("opening"));

    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    QJsonObject op;
    op.insert(QStringLiteral("opId"), 12);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QStringLiteral("format-device"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    const auto open = data::CashSessionRepository(db).findOpen();
    QVERIFY(open.has_value());

    QSqlQuery rawOpen(db.handle());
    rawOpen.prepare(QStringLiteral("SELECT opened_at FROM cash_sessions WHERE id = ?"));
    rawOpen.addBindValue(open->id);
    QVERIFY(rawOpen.exec());
    QVERIFY(rawOpen.next());
    const QString openedAtText = rawOpen.value(0).toString();

    QSqlQuery rawSale(db.handle());
    rawSale.prepare(QStringLiteral("SELECT created_at FROM sales WHERE id = ?"));
    rawSale.addBindValue(result.applied[0].entityId);
    QVERIFY(rawSale.exec());
    QVERIFY(rawSale.next());
    const QString saleCreatedAtText = rawSale.value(0).toString();

    QCOMPARE(openedAtText.length(), saleCreatedAtText.length());
    QCOMPARE(openedAtText.contains(QLatin1Char('Z')), false);
    QCOMPARE(saleCreatedAtText.contains(QLatin1Char('Z')), false);

    // The first 13 characters are YYYY-MM-DDTHH:; a UTC-vs-local mistake shifts
    // the hour and fails here before the seconds tolerance is even reached.
    QCOMPARE(openedAtText.left(13), saleCreatedAtText.left(13));

    const auto opened = data::fromIso(openedAtText);
    const auto created = data::fromIso(saleCreatedAtText);
    QVERIFY(opened.has_value());
    QVERIFY(created.has_value());
    QCOMPARE(opened->timeSpec(), Qt::LocalTime);
    QCOMPARE(created->timeSpec(), Qt::LocalTime);
    QVERIFY(qAbs(opened->secsTo(*created)) < 5);
}

void DataLayerTest::sync_sale_uses_existing_session_when_present()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-existing-session.sqlite")));
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("AUTO-2");
    product.name = QStringLiteral("منتج-جلسة");
    product.salePriceCents = 100;
    product.costPriceCents = 40;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("opening"));

    data::CashSessionRepository sessions(db);
    const int manualId = sessions.open(5000);
    QVERIFY(manualId > 0);

    QJsonObject item;
    item.insert(QStringLiteral("productId"), productId);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    QJsonObject op;
    op.insert(QStringLiteral("opId"), 2);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QStringLiteral("auto-device"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.errors.size(), 0);
    QCOMPARE(result.applied.size(), 1);

    const auto open = sessions.findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->id, manualId);
    QCOMPARE(open->openingFloatCents, 5000LL);

    QSqlQuery count(db.handle());
    QVERIFY(count.exec(QStringLiteral("SELECT COUNT(*) FROM cash_sessions")));
    QVERIFY(count.next());
    QCOMPARE(count.value(0).toInt(), 1);
}

void DataLayerTest::sync_sale_rolls_back_auto_session_on_apply_failure()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-auto-session-failure.sqlite")));
    QVERIFY(!data::CashSessionRepository(db).findOpen().has_value());

    QJsonObject item;
    item.insert(QStringLiteral("productId"), 999999);
    item.insert(QStringLiteral("quantity"), 1);
    item.insert(QStringLiteral("unitPriceCents"), 100);
    QJsonObject op;
    op.insert(QStringLiteral("opId"), 3);
    op.insert(QStringLiteral("type"), static_cast<int>(core::SyncOpType::Sale));
    op.insert(QStringLiteral("entityId"), 0);
    op.insert(QStringLiteral("amountCents"), 100);
    op.insert(QStringLiteral("occasionId"), 0);
    op.insert(QStringLiteral("occurredAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    op.insert(QStringLiteral("deviceId"), QStringLiteral("auto-device"));
    op.insert(QStringLiteral("items"), QJsonArray{item});

    network::SyncProcessor processor(db);
    const network::SyncBatchResult result = processOps(processor, QJsonArray{op});
    QCOMPARE(result.applied.size(), 0);
    QCOMPARE(result.errors.size(), 1);

    QVERIFY(!data::CashSessionRepository(db).findOpen().has_value());
    QCOMPARE(data::SaleRepository(db).findAll().size(), std::size_t(0));
}

// Captures warnings while a database is opened, so the degraded path in
// createSingleOpenSessionIndex() can be asserted rather than merely read.
QStringList g_capturedWarnings;
QtMessageHandler g_previousHandler = nullptr;

void captureWarningHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (type == QtWarningMsg) {
        g_capturedWarnings << message;
    }
    if (g_previousHandler) {
        g_previousHandler(type, context, message);
    }
}

// Builds a database shaped like one written by an older build: the same table,
// no single-open index, and two sessions still open — the state that makes the
// index impossible to create.
void createLegacyDbWithTwoOpenSessions(const QString& path)
{
    const QString connectionName = QStringLiteral("legacy_open_sessions");
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setDatabaseName(path);
    QVERIFY(db.open());

    QSqlQuery create(db);
    QVERIFY(create.exec(QStringLiteral(
        "CREATE TABLE cash_sessions ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "opened_at TEXT NOT NULL,"
        "opening_float_cents INTEGER NOT NULL,"
        "closed_at TEXT NULL,"
        "closing_counted_cents INTEGER NULL,"
        "expected_cents INTEGER NULL,"
        "variance_cents INTEGER NULL,"
        "status TEXT NOT NULL DEFAULT 'open')")));
    QVERIFY(create.exec(QStringLiteral(
        "INSERT INTO cash_sessions (opened_at, opening_float_cents, status) "
        "VALUES ('2026-01-01T08:00:00.000', 5000, 'open'), ('2026-01-01T16:00:00.000', 3000, 'open')")));

    db.close();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(connectionName);
}

void DataLayerTest::legacy_db_with_two_open_sessions_still_opens()
{
    const QString path = m_dir.filePath(QStringLiteral("legacy_two_open.sqlite"));
    QFile::remove(path);
    createLegacyDbWithTwoOpenSessions(path);

    g_capturedWarnings.clear();
    g_previousHandler = qInstallMessageHandler(captureWarningHandler);

    // The whole reason the index is not part of the schema statement list: this
    // database cannot satisfy the index, and the app still has to start.
    bool threw = false;
    int openCount = -1;
    try {
        data::Database db(path);
        data::CashSessionRepository sessionRepo(db);
        openCount = countOpenCashSessions(db);
    } catch (const std::exception&) {
        threw = true;
    }
    qInstallMessageHandler(g_previousHandler);
    g_previousHandler = nullptr;

    QVERIFY(!threw);
    QCOMPARE(openCount, 2);

    // And the operator is told, rather than left with an unprotected database.
    bool warned = false;
    for (const QString& warning : g_capturedWarnings) {
        if (warning.contains(QLatin1StringView("idx_cash_sessions_one_open"))) {
            warned = true;
        }
    }
    QVERIFY(warned);

    // The index really is absent, which is the degraded state the warning names.
    // Reopening the file applies the schema again, so with the duplicate still in
    // place it must still fail, and must still not be fatal.
    {
        data::Database db(path);
        QVERIFY(!cashSessionIndexExists(db, QStringLiteral("idx_cash_sessions_one_open")));
    }

    // Recovery: close the extra session, and the next start restores the index,
    // which is what the warning tells the operator to do.
    {
        data::Database db(path);
        data::CashSessionRepository sessionRepo(db);
        QSqlQuery ids(db.handle());
        QVERIFY(ids.exec(QStringLiteral("SELECT id FROM cash_sessions WHERE status = 'open'")));
        QVERIFY(ids.next());
        const int staleId = ids.value(0).toInt();
        QVERIFY(sessionRepo.close(staleId, 3000, 3000, 0));
        QCOMPARE(countOpenCashSessions(db), 1);
    }
    {
        data::Database db(path);
        QVERIFY(cashSessionIndexExists(db, QStringLiteral("idx_cash_sessions_one_open")));
    }
}

void DataLayerTest::close_is_idempotent()
{
    data::CashSessionRepository sessionRepo(*m_db);

    const int sessionId = sessionRepo.open(5000);
    QVERIFY(sessionId > 0);

    QVERIFY(sessionRepo.close(sessionId, 5000, 5000, 0));
    const auto firstClose = sessionRepo.findById(sessionId);
    QVERIFY(firstClose.has_value());
    QCOMPARE(firstClose->status, QStringLiteral("closed"));
    const QDateTime firstClosedAt = firstClose->closedAt;
    QVERIFY(firstClosedAt.isValid());

    // A day that is already settled must not be settled twice. SQLite counts a
    // row as affected even when the new values equal the old ones, so this only
    // reports failure because the UPDATE asks for status = 'open'.
    QVERIFY(!sessionRepo.close(sessionId, 5000, 5000, 0));
    QVERIFY(!sessionRepo.close(sessionId, 999, 5000, -499));

    // And the rejected attempts changed nothing, including the timestamp.
    const auto after = sessionRepo.findById(sessionId);
    QVERIFY(after.has_value());
    QCOMPARE(after->status, QStringLiteral("closed"));
    QCOMPARE(after->closingCountedCents, firstClose->closingCountedCents);
    QCOMPARE(after->varianceCents, firstClose->varianceCents);
    QCOMPARE(after->closedAt, firstClosedAt);
}

void DataLayerTest::schema_has_single_open_index()
{
    bool isUnique = false;
    bool isPartial = false;
    QVERIFY(cashSessionIndexExists(*m_db, QStringLiteral("idx_cash_sessions_one_open"), &isUnique, &isPartial));

    // Partial and unique, not a plain unique index: a plain unique index on
    // status would cap the whole table at one row per status value, including
    // every closed session ever recorded.
    QVERIFY(isUnique);
    QVERIFY(isPartial);

    // Opening and closing repeatedly must keep working under the index, which
    // they would not if the index were global rather than partial.
    data::CashSessionRepository sessionRepo(*m_db);
    for (int i = 0; i < 3; ++i) {
        const int sessionId = sessionRepo.open(5000 + i);
        QVERIFY(sessionId > 0);
        QVERIFY(sessionRepo.close(sessionId, 5000, 5000, 0));
    }
    QCOMPARE(countOpenCashSessions(*m_db), 0);
}

void DataLayerTest::open_twice_via_repo_fails()
{
    data::CashSessionRepository sessionRepo(*m_db);
    QCOMPARE(countOpenCashSessions(*m_db), 0);
    const int rowsBefore = countCashSessions(*m_db);

    QVERIFY(sessionRepo.open(5000) > 0);
    QCOMPARE(sessionRepo.open(3000), 0);
    QCOMPARE(countOpenCashSessions(*m_db), 1);
    QCOMPARE(countCashSessions(*m_db), rowsBefore + 1);

    // The repository check is not the only line of defence. Bypassing it with raw
    // SQL has to fail too, otherwise any other code path that inserts a session
    // would quietly reintroduce the ambiguity findOpen() cannot resolve.
    QSqlQuery insert(m_db->handle());
    insert.prepare(QStringLiteral(
        "INSERT INTO cash_sessions (opened_at, opening_float_cents, status) VALUES (?, ?, 'open')"));
    insert.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    insert.addBindValue(3000);
    QVERIFY(!insert.exec());
    QCOMPARE(countOpenCashSessions(*m_db), 1);
    QCOMPARE(countCashSessions(*m_db), rowsBefore + 1);

    // Once the session is closed the slot is free again, for the repository and
    // for raw SQL alike.
    const auto open = sessionRepo.findOpen();
    QVERIFY(open.has_value());
    QVERIFY(sessionRepo.close(open->id, 5000, 5000, 0));
    QCOMPARE(countOpenCashSessions(*m_db), 0);
    QVERIFY(insert.exec());
    QCOMPARE(countOpenCashSessions(*m_db), 1);
    QCOMPARE(countCashSessions(*m_db), rowsBefore + 2);

    // Hand the suite back a closed till, the way it was found.
    const int rawSessionId = insert.lastInsertId().toInt();
    QVERIFY(rawSessionId > 0);
    QVERIFY(sessionRepo.close(rawSessionId, 5000, 5000, 0));
    QCOMPARE(countOpenCashSessions(*m_db), 0);
}

void DataLayerTest::device_ledger_rejects_empty_device_id()
{
    // A database of its own: this test opens a cash session, and the suite
    // shares one database whose open session every later test depends on.
    const QString path = m_dir.filePath(QStringLiteral("ledgeremptyid.sqlite"));
    QFile::remove(path);
    data::Database db(path);

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("6130000000099");
    product.name = QStringLiteral("منتج");
    product.costPriceCents = 9500;
    product.salePriceCents = 12000;
    product.unit = QStringLiteral("وحدة");
    product.packageSize = 1;
    const int productId = products.save(product);
    QVERIFY(productId > 0);

    core::StockMovement inbound;
    inbound.productId = productId;
    inbound.delta = 100;
    inbound.reason = QStringLiteral("initial stock");
    inbound.createdAt = QDateTime::currentDateTimeUtc();
    QVERIFY(data::StockMovementRepository(db).insert(inbound) > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1.0;

    data::CustomerRepository customers(db);
    core::Customer customer;
    customer.name = QStringLiteral("عميل");
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    // Two flavours of "no identity", and the difference matters. DeviceIdentity
    // returns QString() on failure, and Qt binds a null QString as SQL NULL, so
    // the sales table's NOT NULL constraint already rejects that one with a
    // driver error. A non-null but empty string binds as '' and would sail
    // straight into the row, so the service has to refuse it itself.
    const QString flavors[] = {QString(), QStringLiteral("")};
    for (const QString& flavor : flavors) {
        data::DeviceLedgerService ledger(db, flavor);
        QVERIFY2(!ledger.isValid(), qPrintable(flavor));

        // Every write goes through the same choke point, so all three must be
        // refused, and each with a message an operator can act on rather than
        // the empty string a swallowed driver error leaves behind.
        const data::DeviceOpResult sale = ledger.recordSale({item}, sessionId);
        QVERIFY2(!sale.ok, qPrintable(flavor));
        QVERIFY2(sale.error.contains(QLatin1StringView("device id is empty")), qPrintable(sale.error));

        const data::DeviceOpResult debt = ledger.recordCustomerDebt(customerId, {item});
        QVERIFY2(!debt.ok, qPrintable(flavor));
        QVERIFY2(debt.error.contains(QLatin1StringView("device id is empty")), qPrintable(debt.error));

        const data::DeviceOpResult payment = ledger.recordCustomerPayment(customerId, 1000, sessionId, QString());
        QVERIFY2(!payment.ok, qPrintable(flavor));
        QVERIFY2(payment.error.contains(QLatin1StringView("device id is empty")), qPrintable(payment.error));

        // Nothing was written: no sale row, no customer transaction, no payment,
        // and above all no outbox row the server could never attribute to a
        // device.
        QCOMPARE(data::SaleRepository(db).findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), 0);
        QCOMPARE(data::CustomerTransactionRepository(db)
                     .findBetween(g_reversalWindowFrom, g_reversalWindowTo)
                     .size(),
                 0);
        QCOMPARE(data::PaymentRepository(db).findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), 0);
        QCOMPARE(data::SyncOutboxRepository(db).countPending(), 0);

        // The op sequence must not have advanced either. A refused operation that
        // still consumed an op id would leave a permanent gap in the device's
        // sequence, which is documented as monotonic and never reused.
        QSqlQuery sequence(db.handle());
        QVERIFY(sequence.exec(QStringLiteral("SELECT value FROM sync_sequence WHERE id = 1")));
        QVERIFY(sequence.next());
        QCOMPARE(sequence.value(0).toLongLong(), 0LL);
    }

    // A service with a real id is unaffected, so the guard is not a blanket ban.
    data::DeviceLedgerService working(db, QStringLiteral("pos-device-1"));
    QVERIFY(working.isValid());
    const data::DeviceOpResult ok = working.recordSale({item}, sessionId);
    QVERIFY2(ok.ok, qPrintable(ok.error));
    QCOMPARE(data::SaleRepository(db).findBetween(g_reversalWindowFrom, g_reversalWindowTo).size(), 1);
    QVERIFY(data::SyncOutboxRepository(db).countPending() > 0);
}

void DataLayerTest::cashSessionLifecycle()
{
    data::CashSessionRepository sessionRepo(*m_db);
    data::CashMovementRepository movementRepo(*m_db);

    const int sessionId = sessionRepo.open(10000);
    QVERIFY(sessionId > 0);

    const auto open = sessionRepo.findOpen();
    QVERIFY(open.has_value());
    QCOMPARE(open->id, sessionId);
    QCOMPARE(open->status, QStringLiteral("open"));

    core::CashMovement m1;
    m1.sessionId = sessionId;
    m1.type = QStringLiteral("sale");
    m1.amountCents = 25000;
    movementRepo.insert(m1);

    core::CashMovement m2;
    m2.sessionId = sessionId;
    m2.type = QStringLiteral("customer_payment");
    m2.amountCents = 50000;
    movementRepo.insert(m2);

    QCOMPARE(movementRepo.sumBySessionId(sessionId), 75000LL);

    QVERIFY(sessionRepo.close(sessionId, 85000, 85000, 0));

    QVERIFY(!sessionRepo.findOpen().has_value());
    const auto closed = sessionRepo.findById(sessionId);
    QVERIFY(closed.has_value());
    QCOMPARE(closed->status, QStringLiteral("closed"));
    QCOMPARE(closed->closingCountedCents, 85000LL);
    QCOMPARE(closed->varianceCents, 0LL);
}

void DataLayerTest::zakat_year_calculation()
{
    using app::core::zakatYearFor;

    // A 01-04 zakat date: the trading year turns over on the first of April, not
    // on New Year's Day, so most of January still belongs to the year before.
    const QDate firstOfApril(2026, 4, 1);
    QCOMPARE(zakatYearFor(QDate(2026, 2, 15), firstOfApril), 2025);
    QCOMPARE(zakatYearFor(QDate(2026, 4, 1), firstOfApril), 2026);
    QCOMPARE(zakatYearFor(QDate(2026, 4, 2), firstOfApril), 2026);

    // And the same day, a year later, turns the year over again — the date is a
    // day within the trading year, not a fixed calendar date.
    QCOMPARE(zakatYearFor(QDate(2027, 3, 31), firstOfApril), 2026);
    QCOMPARE(zakatYearFor(QDate(2027, 4, 1), firstOfApril), 2027);

    // An invalid today has no year to report.
    QCOMPARE(zakatYearFor(QDate(), firstOfApril), 0);

    // A 29 February zakat date has no 29 February in a common year, so the
    // turn-over lands on the 28th: asked on the 27th the year has not turned,
    // asked on the 28th it has.
    const QDate leapDay(2024, 2, 29);
    QCOMPARE(zakatYearFor(QDate(2025, 2, 27), leapDay), 2024);
    QCOMPARE(zakatYearFor(QDate(2025, 2, 28), leapDay), 2025);
    // In a leap year the real 29th is used.
    QCOMPARE(zakatYearFor(QDate(2028, 2, 28), leapDay), 2027);
    QCOMPARE(zakatYearFor(QDate(2028, 2, 29), leapDay), 2028);

    // An unset date cannot place the turn-over, so the shop is left in the year
    // it is actually in.
    QCOMPARE(zakatYearFor(QDate(2026, 2, 15), QDate()), 2026);
}

// A shop that sells on account was missing half its revenue from the reports:
// the credit path wrote to customer_transactions, which build() never read, so a
// day of pure credit sales came out as nothing sold. These two tests pin the
// figure and the cancellation of it.
namespace {

// One product with a known price and cost, stock on hand, and a customer to sell
// to. Its own database so the report under test sees nothing else.
struct CreditReportFixture {
    data::Database db;
    int customerId = 0;
    int productId = 0;

    explicit CreditReportFixture(const QString& path)
        : db(path)
    {
        core::Product product;
        product.name = QStringLiteral("شاي");
        product.salePriceCents = 7000;
        product.costPriceCents = 5000;
        data::ProductRepository products(db);
        productId = products.save(product);
        products.adjustStock(productId, 10, QStringLiteral("opening"));

        core::Customer customer;
        customer.name = QStringLiteral("زبون");
        customerId = data::CustomerRepository(db).save(customer);
    }

    core::SaleItem twoAtPrice() const
    {
        core::SaleItem item;
        item.productId = productId;
        item.quantity = 2;
        // Left at zero on purpose: resolveSaleItems fills it from the product,
        // which is the path the service actually takes.
        return item;
    }

    // Today only, so the report cannot pick up rows from an earlier run.
    data::StoreReport today()
    {
        const QDate day = QDate::currentDate();
        return data::ReportService(db).build(QDateTime(day, QTime(0, 0, 0)),
                                            QDateTime(day, QTime(23, 59, 59)));
    }
};

} // namespace

// A cancelled sale has to leave nothing behind in the profit and loss statement.
// Revenue netted out of it already, but the cost of the goods did not: a reversal
// carries its own items with negative quantities, and the report was skipping
// exactly those rows, so the profit and loss statement kept charging for stock
// that was back on the shelf. Both paths — cash and on account — are pinned here,
// since they are two loops that were written apart and had drifted.
namespace {

struct ReverseReportFixture {
    data::Database db;
    int productId = 0;
    int customerId = 0;
    int sessionId = 0;

    explicit ReverseReportFixture(const QString& path)
        : db(path)
    {
        data::CashSessionRepository sessions(db);
        sessionId = sessions.open(100000);
        Q_UNUSED(sessionId)

        core::Product product;
        product.name = QStringLiteral("بضاعة");
        product.salePriceCents = 8000;
        product.costPriceCents = 6000;
        data::ProductRepository products(db);
        productId = products.save(product);
        products.adjustStock(productId, 100, QStringLiteral("purchase"));

        core::Customer customer;
        customer.name = QStringLiteral("زبون");
        customerId = data::CustomerRepository(db).save(customer);
    }

    core::SaleItem one() const
    {
        core::SaleItem item;
        item.productId = productId;
        item.quantity = 1;
        return item;
    }

    data::StoreReport today()
    {
        const QDate day = QDate::currentDate();
        return data::ReportService(db).build(QDateTime(day, QTime(0, 0, 0)),
                                            QDateTime(day, QTime(23, 59, 59)));
    }
};

} // namespace

void DataLayerTest::report_net_zero_after_reverse_sale()
{
    ReverseReportFixture f(m_dir.filePath(QStringLiteral("report_reverse_sale.sqlite")));

    data::SaleService sales(f.db);
    const data::SaleRecordResult sold = sales.recordSale({f.one()}, f.sessionId,
                                                          QStringLiteral("dev"), false);
    QVERIFY2(sold.ok, qPrintable(sold.error));
    const data::StoreReport before = f.today();
    QCOMPARE(before.revenueCents, 8000LL);
    QCOMPARE(before.cogsCents, 6000LL);
    QCOMPARE(before.salesCount, 1LL);

    QVERIFY2(sales.reverseSale(sold.saleId, f.sessionId).ok, "the sale was reversed");

    const data::StoreReport after = f.today();
    QCOMPARE(after.revenueCents, 0LL);
    // The figure this fixes: 6000 before, because the reversal's own items were
    // skipped while the original's were counted.
    QCOMPARE(after.cogsCents, 0LL);
    QCOMPARE(after.salesCount, 0LL);
    QCOMPARE(after.grossProfitCents, 0LL);
    // And the goods are really back, so the base follows them up again.
    QCOMPARE(after.stockValueCents, 800000LL);
}

void DataLayerTest::report_net_zero_after_reverse_debt()
{
    ReverseReportFixture f(m_dir.filePath(QStringLiteral("report_reverse_debt.sqlite")));

    data::SaleService sales(f.db);
    const data::SaleRecordResult sold = sales.recordCustomerDebt(
        f.customerId, {f.one()}, QStringLiteral("dev"), /*allowOversold=*/false);
    QVERIFY2(sold.ok, qPrintable(sold.error));
    const data::StoreReport before = f.today();
    QCOMPARE(before.revenueCents, 8000LL);
    QCOMPARE(before.cogsCents, 6000LL);
    QCOMPARE(before.salesCount, 1LL);

    QVERIFY2(sales.reverseCustomerDebt(sold.saleId).ok, "the credit sale was reversed");

    const data::StoreReport after = f.today();
    QCOMPARE(after.revenueCents, 0LL);
    QCOMPARE(after.cogsCents, 0LL);
    QCOMPARE(after.salesCount, 0LL);
    QCOMPARE(after.grossProfitCents, 0LL);
    // Nothing is owed and nothing is on account any more, so the receivable the
    // sale created is gone rather than left at the amount it was taken at.
    QCOMPARE(after.receivablesCents, 0LL);
}

void DataLayerTest::report_includes_credit_sales()
{
    CreditReportFixture f(m_dir.filePath(QStringLiteral("report_credit_sales.sqlite")));

    data::SaleService sales(f.db);
    const data::SaleRecordResult recorded = sales.recordCustomerDebt(
        f.customerId, {f.twoAtPrice()}, QStringLiteral("device-1"), /*allowOversold=*/false);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));

    // 2 x 7000 on account, at a cost of 2 x 5000.
    const data::StoreReport report = f.today();
    QCOMPARE(report.revenueCents, 14000LL);
    QCOMPARE(report.cogsCents, 10000LL);
    // The credit sale is an operation, so it is counted: revenue without the
    // count would leave the number of sales describing only the cash half.
    QCOMPARE(report.salesCount, 1LL);

    // And the profit is built from the same two figures, not from a stale total.
    QCOMPARE(report.grossProfitCents, 4000LL);
}

void DataLayerTest::report_excludes_reversed_credit_cogs()
{
    CreditReportFixture f(m_dir.filePath(QStringLiteral("report_reversed_credit.sqlite")));

    data::SaleService sales(f.db);
    const data::SaleRecordResult recorded = sales.recordCustomerDebt(
        f.customerId, {f.twoAtPrice()}, QStringLiteral("device-1"), /*allowOversold=*/false);
    QVERIFY2(recorded.ok, qPrintable(recorded.error));
    QCOMPARE(f.today().cogsCents, 10000LL);

    const data::SaleReverseResult reversed = sales.reverseCustomerDebt(recorded.saleId);
    QVERIFY2(reversed.ok, qPrintable(reversed.error));

    const data::StoreReport report = f.today();
    // The goods came back, so their cost must go with them. The cancellation
    // carries negative quantities of its own; adding them is what brings this to
    // zero, and skipping the cancellation would leave the cost of stock that is
    // back on the shelf sitting in the profit and loss statement.
    QCOMPARE(report.cogsCents, 0LL);
    // Revenue nets out the same way: the sale minus the cancellation.
    QCOMPARE(report.revenueCents, 0LL);
    // And a cancelled sale is not a sale to count.
    QCOMPARE(report.salesCount, 0LL);
}

void DataLayerTest::report_sets_cogs_overflow_flag_on_a_bad_item()
{
    const QString path = m_dir.filePath(QStringLiteral("report_cogs_overflow_flag.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("بضاعة");
    product.salePriceCents = 100;
    product.costPriceCents = 1;
    const int productId = products.save(product);
    QVERIFY(productId > 0);

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);
    Q_UNUSED(sessionId)

    QSqlQuery insert(db.handle());
    insert.prepare(QStringLiteral(
        "INSERT INTO sales (created_at, total_cents, adjustment_cents, device_id, oversold, "
        "reversed_sale_id) VALUES (?, 0, 0, 'dev', 0, 0)"));
    insert.addBindValue(data::toIso(QDateTime::currentDateTime()));
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
    const int saleId = insert.lastInsertId().toInt();
    QVERIFY(saleId > 0);

    // unit_cost_cents x pieces_consumed overflows, which is the guard the report
    // applies before it will trust a cost term. The item is left out of the sum,
    // and the flag is what tells the page the figure is partial.
    insert.prepare(QStringLiteral(
        "INSERT INTO sale_items (sale_id, product_id, quantity, unit_price_cents, "
        "unit_cost_cents, reversed_id, unit_kind, pieces_consumed) "
        "VALUES (?, ?, 1, 0, ?, 0, 'piece', 2)"));
    insert.addBindValue(saleId);
    insert.addBindValue(productId);
    insert.addBindValue(std::numeric_limits<long long>::max());
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));

    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(QDate::currentDate(), QTime(0, 0, 0)),
        QDateTime(QDate::currentDate(), QTime(23, 59, 59)));

    QCOMPARE(report.cogsOverflowOccurred, true);
}

// Name deliberately does not end in "_data": QtTest drops any slot with that
// suffix as a data-provider function, and the test would never run.
void DataLayerTest::report_leaves_cogs_overflow_flag_false_on_clean_input()
{
    const QString path = m_dir.filePath(QStringLiteral("report_cogs_overflow_clean.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("بضاعة");
    product.salePriceCents = 100;
    product.costPriceCents = 1;
    const int productId = products.save(product);
    QVERIFY(productId > 0);

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);
    Q_UNUSED(sessionId)

    QSqlQuery insert(db.handle());
    insert.prepare(QStringLiteral(
        "INSERT INTO sales (created_at, total_cents, adjustment_cents, device_id, oversold, "
        "reversed_sale_id) VALUES (?, 0, 0, 'dev', 0, 0)"));
    insert.addBindValue(data::toIso(QDateTime::currentDateTime()));
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
    const int saleId = insert.lastInsertId().toInt();
    QVERIFY(saleId > 0);

    // 100 x 5 fits, so nothing is skipped and the flag stays clear.
    insert.prepare(QStringLiteral(
        "INSERT INTO sale_items (sale_id, product_id, quantity, unit_price_cents, "
        "unit_cost_cents, reversed_id, unit_kind, pieces_consumed) "
        "VALUES (?, ?, 1, 0, 100, 0, 'piece', 5)"));
    insert.addBindValue(saleId);
    insert.addBindValue(productId);
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));

    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(QDate::currentDate(), QTime(0, 0, 0)),
        QDateTime(QDate::currentDate(), QTime(23, 59, 59)));

    QCOMPARE(report.cogsOverflowOccurred, false);
    QCOMPARE(report.cogsCents, 500LL);
}

void DataLayerTest::should_notify_does_not_claim_year()
{
    // The suite shares one database, so the two keys this test owns are cleared
    // rather than assumed absent.
    data::SettingRepository settings(*m_db);
    settings.remove(QStringLiteral("zakat_date"));
    settings.remove(QStringLiteral("zakat_notified_year"));

    const QDate today = QDate::currentDate();
    settings.set(QStringLiteral("zakat_date"), today.toString(Qt::ISODate));
    const int year = core::zakatYearFor(today, today);
    QVERIFY(year > 0);

    // Asked inside the window with the year unclaimed: yes, and nothing written.
    QVERIFY(core::shouldNotifyZakat(*m_db));
    QVERIFY(!settings.value(QStringLiteral("zakat_notified_year")).has_value());

    // Asked again having only been asked. This is the bug: claiming on the way
    // out meant a dialog that was opened and dismissed without paying never got
    // asked again for that whole year.
    QVERIFY(core::shouldNotifyZakat(*m_db));
    QVERIFY(!settings.value(QStringLiteral("zakat_notified_year")).has_value());

    // Claimed on purpose, the year stops being owed.
    core::markZakatYearAsSeen(*m_db, year);
    QCOMPARE(settings.value(QStringLiteral("zakat_notified_year")).value_or(QString()),
             QString::number(year));
    QVERIFY(!core::shouldNotifyZakat(*m_db));

    // A different year is a different debt, so last year's claim does not silence
    // this year's reminder.
    core::markZakatYearAsSeen(*m_db, year - 1);
    QVERIFY(core::shouldNotifyZakat(*m_db));

    // Nothing at all configured means nothing owed.
    settings.remove(QStringLiteral("zakat_date"));
    settings.remove(QStringLiteral("zakat_notified_year"));
    QVERIFY(!core::shouldNotifyZakat(*m_db));
}

void DataLayerTest::service_invoice_roundtrip()
{
    const QString path = m_dir.filePath(QStringLiteral("service_invoices.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ServiceInvoiceRepository repo(db);

    core::ServiceInvoice invoice;
    invoice.type = QStringLiteral("electricity");
    invoice.invoiceDate = QStringLiteral("2026-11-01");
    invoice.amountCents = 123456;
    invoice.dueDate = QStringLiteral("2026-11-15");
    invoice.status = QStringLiteral("unpaid");
    invoice.notes = QStringLiteral("فاتورة الكهرباء");
    const int invoiceId = repo.save(invoice);
    QVERIFY2(invoiceId > 0, qPrintable(db.lastError()));

    const auto stored = repo.findById(invoiceId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->type, QStringLiteral("electricity"));
    QCOMPARE(stored->invoiceDate, QStringLiteral("2026-11-01"));
    QCOMPARE(stored->amountCents, 123456LL);
    QCOMPARE(stored->dueDate, QStringLiteral("2026-11-15"));
    QCOMPARE(stored->status, QStringLiteral("unpaid"));
    QCOMPARE(stored->notes, QStringLiteral("فاتورة الكهرباء"));

    core::ServiceInvoice edited = *stored;
    edited.status = QStringLiteral("paid");
    edited.notes.clear();
    QCOMPARE(repo.save(edited), invoiceId);

    const auto afterUpdate = repo.findById(invoiceId);
    QVERIFY(afterUpdate.has_value());
    QCOMPARE(afterUpdate->status, QStringLiteral("paid"));
    QVERIFY(afterUpdate->notes.isEmpty());

    const auto all = repo.findAll();
    QCOMPARE(all.size(), std::size_t(1));
    QCOMPARE(all.front().id, invoiceId);

    QVERIFY(repo.remove(invoiceId));
    QVERIFY(!repo.findById(invoiceId).has_value());
    QVERIFY(repo.findAll().empty());
}

void DataLayerTest::zakat_history_roundtrip()
{
    data::ZakatHistoryRepository history(*m_db);

    QVERIFY(history.insertOrIgnore(2026, 100000, 500000, 12500, 2000));

    const auto recorded = history.findByYear(2026);
    QVERIFY(recorded.has_value());
    QCOMPARE(recorded->year, 2026);
    QCOMPARE(recorded->nisabCents, 100000LL);
    QCOMPARE(recorded->baseCents, 500000LL);
    QCOMPARE(recorded->dueCents, 12500LL);
    QCOMPARE(recorded->goldPriceCents, 2000LL);
    QVERIFY(!recorded->paid);
    QVERIFY(recorded->paidAt.isEmpty());

    // Marking a year that was never assessed settles nothing, and says so.
    QVERIFY(!history.markPaid(2030, 999, QStringLiteral("2030-01-01")));
    QVERIFY(!history.findByYear(2030).has_value());

    QVERIFY(history.markPaid(2026, 12500, QStringLiteral("2026-04-05")));
    const auto settled = history.findByYear(2026);
    QVERIFY(settled.has_value());
    QVERIFY(settled->paid);
    QCOMPARE(settled->paidCents, 12500LL);
    QCOMPARE(settled->paidAt, QStringLiteral("2026-04-05"));

    // Assessing the same year again must not touch the row: this is a ledger, and
    // re-running the calculation with today's stock would otherwise rewrite what
    // that year was recorded as — including dropping the payment.
    QVERIFY(history.insertOrIgnore(2026, 111, 222, 333, 444));
    const auto untouched = history.findByYear(2026);
    QVERIFY(untouched.has_value());
    QCOMPARE(untouched->nisabCents, 100000LL);
    QCOMPARE(untouched->baseCents, 500000LL);
    QCOMPARE(untouched->dueCents, 12500LL);
    QCOMPARE(untouched->goldPriceCents, 2000LL);
    QVERIFY(untouched->paid);
    QCOMPARE(untouched->paidCents, 12500LL);
    QCOMPARE(untouched->paidAt, QStringLiteral("2026-04-05"));

    QVERIFY(history.insertOrIgnore(2025, 90000, 400000, 10000, 1800));
    const auto all = history.findAll();
    QCOMPARE(static_cast<int>(all.size()), 2);
    // Newest year first.
    QCOMPARE(all.front().year, 2026);
    QCOMPARE(all.back().year, 2025);
    QVERIFY(!all.back().paid);

    QVERIFY(!history.findByYear(2024).has_value());
}

void DataLayerTest::settingsRoundTrip()
{
    data::SettingRepository settingRepo(*m_db);

    settingRepo.set(QStringLiteral("batch_size"), QStringLiteral("50"));
    QCOMPARE(settingRepo.value(QStringLiteral("batch_size")), std::optional<QString>(QStringLiteral("50")));
    QVERIFY(!settingRepo.value(QStringLiteral("missing")).has_value());

    settingRepo.set(QStringLiteral("nisab_cents"), QStringLiteral("1000000"));
    QCOMPARE(settingRepo.value(QStringLiteral("nisab_cents")),
             std::optional<QString>(QStringLiteral("1000000")));
}

void DataLayerTest::appendOnlyGuard()
{
    // Append-only discipline: insert a duplicate payment reversal referencing the original.
    data::CustomerRepository customerRepo(*m_db);
    data::PaymentRepository paymentRepo(*m_db);

    core::Customer customer;
    customer.name = QStringLiteral("عبد الرحمن");
    const int customerId = customerRepo.save(customer);

    core::Payment payment;
    payment.customerId = customerId;
    payment.amountCents = 10000;
    const int paymentId = paymentRepo.insert(payment);

    paymentRepo.reverse(paymentId, 10000, QStringLiteral("reversal"));

    const auto payments = paymentRepo.findByCustomerId(customerId);
    QCOMPARE(payments.size(), 2);
    QCOMPARE(payments[1].amountCents, -10000LL);
    QCOMPARE(payments[1].reversedId, paymentId);
}

void DataLayerTest::journalModeMatchesDatabaseRole()
{
    // WAL belongs to the central server so concurrent phone syncs never block;
    // the device (the default) keeps the plain journal.
    const QString serverPath = m_dir.filePath(QStringLiteral("server-role.sqlite"));
    const QString devicePath = m_dir.filePath(QStringLiteral("device-role.sqlite"));

    {
        data::Database serverDb(serverPath, data::DatabaseMode::Server);
        QSqlQuery query(serverDb.handle());
        QVERIFY(query.exec(QStringLiteral("PRAGMA journal_mode")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString().toLower(), QStringLiteral("wal"));
    }
    {
        data::Database deviceDb(devicePath);
        QSqlQuery query(deviceDb.handle());
        QVERIFY(query.exec(QStringLiteral("PRAGMA journal_mode")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString().toLower(), QStringLiteral("delete"));
    }
}

void DataLayerTest::pruneOnlyExpiredAcknowledgedOutboxRows()
{
    const QString path = m_dir.filePath(QStringLiteral("outbox-prune.sqlite"));
    data::Database db(path);
    data::SyncOutboxRepository outbox(db);

    const auto makeOp = [](int opId) {
        core::SyncOperation op;
        op.opId = opId;
        op.type = core::SyncOpType::Sale;
        op.amountCents = 0;
        op.occurredAt = QDateTime::currentDateTime();
        op.deviceId = QStringLiteral("dev-prune");
        return op;
    };

    const int ackedOld = outbox.enqueue(makeOp(1));
    const int ackedFresh = outbox.enqueue(makeOp(2));
    const int refused = outbox.enqueue(makeOp(3));
    const int stillPending = outbox.enqueue(makeOp(4));
    QVERIFY(ackedOld > 0 && ackedFresh > 0 && refused > 0 && stillPending > 0);
    QVERIFY(outbox.markApplied(ackedOld));
    QVERIFY(outbox.markApplied(ackedFresh));
    QVERIFY(outbox.markPermanentFailed(refused, QStringLiteral("server refused")));

    const QDateTime now = QDateTime::currentDateTime();
    const auto backdate = [&](int id, const QDateTime& when) {
        QSqlQuery update(db.handle());
        update.prepare(QStringLiteral("UPDATE sync_outbox SET created_at = ? WHERE id = ?"));
        update.addBindValue(data::toIso(when));
        update.addBindValue(id);
        QVERIFY(update.exec());
    };
    backdate(ackedOld, now.addDays(-40));
    backdate(refused, now.addDays(-40));
    backdate(stillPending, now.addDays(-40));

    QCOMPARE(outbox.pruneAppliedOlderThan(now.addDays(-30)), 1);

    QVERIFY(!outbox.findById(ackedOld).has_value());
    QVERIFY(outbox.findById(ackedFresh).has_value());    // fresh, kept
    QVERIFY(outbox.findById(refused).has_value());       // anomaly, kept for the owner
    const auto pending = outbox.findById(stillPending);
    QVERIFY(pending.has_value());
    QCOMPARE(pending->status, core::SyncOutboxStatus::Pending);
}

void DataLayerTest::appliedOpsJournalPrunesBoundedly()
{
    const QString path = m_dir.filePath(QStringLiteral("applied-prune.sqlite"));
    data::Database db(path, data::DatabaseMode::Server);
    data::AppliedOpRepository journal(db);

    const QDateTime old = QDateTime::currentDateTime().addDays(-500);
    const auto insertOld = [&](int opId) {
        core::AppliedOpRecord r;
        r.deviceId = QStringLiteral("dev-A");
        r.opId = opId;
        r.opType = static_cast<int>(core::SyncOpType::Sale);
        r.appliedAt = old;
        r.totalCents = 1000;
        QVERIFY(journal.insert(r) > 0);
    };
    for (int i = 0; i < 5; ++i) {
        insertOld(i + 1);
    }

    // Cleanup runs in bounded batches so a live sync never waits on it.
    QCOMPARE(journal.pruneOlderThan(QDateTime::currentDateTime(), 2), 2);
    QCOMPARE(journal.count(), 3);
    QCOMPARE(journal.pruneOlderThan(QDateTime::currentDateTime(), 2), 2);
    QCOMPARE(journal.count(), 1);

    core::AppliedOpRecord fresh;
    fresh.deviceId = QStringLiteral("dev-B");
    fresh.opId = 9;
    fresh.opType = static_cast<int>(core::SyncOpType::CustomerDebt);
    // Timestamped slightly in the future (clock skew happens in the field), so
    // it is guaranteed newer than any "now" cutoff in this test.
    fresh.appliedAt = QDateTime::currentDateTime().addSecs(3600);
    fresh.totalCents = 5000;
    QVERIFY(journal.insert(fresh) > 0);
    QCOMPARE(journal.count(), 2);
    QCOMPARE(journal.pruneOlderThan(QDateTime::currentDateTime(), 10), 1);
    QCOMPARE(journal.count(), 1);
}

void DataLayerTest::user_pin_roundtrip()
{
    const QString path = m_dir.filePath(QStringLiteral("user-pin.sqlite"));
    data::Database db(path);
    data::UserRepository repo(db);

    QVERIFY(!repo.hasAny());

    core::User user;
    user.name = QStringLiteral("أمين");
    user.role = QStringLiteral("manager");
    const int id = repo.save(user);
    QVERIFY(id > 0);
    QVERIFY(repo.hasAny());

    QVERIFY(repo.savePin(id, QStringLiteral("12")));

    const auto found = repo.findByPin(QStringLiteral("12"));
    QVERIFY(found.has_value());
    QCOMPARE(found->id, id);
    QCOMPARE(found->name, QStringLiteral("أمين"));
    QCOMPARE(found->active, true);

    QVERIFY(repo.setActive(id, false));
    QVERIFY(!repo.findByPin(QStringLiteral("12")).has_value());
    QVERIFY(repo.listActive().isEmpty());

    QVERIFY(repo.setActive(id, true));
    QVERIFY(repo.findByPin(QStringLiteral("12")).has_value());
    QCOMPARE(repo.listActive().size(), 1);

    QVERIFY(repo.savePin(id, QStringLiteral("34")));
    QVERIFY(!repo.findByPin(QStringLiteral("12")).has_value());
    const auto rotated = repo.findByPin(QStringLiteral("34"));
    QVERIFY(rotated.has_value());
    QCOMPARE(rotated->id, id);

    const auto byName = repo.findByName(QStringLiteral("أمين"));
    QVERIFY(byName.has_value());
    QCOMPARE(byName->id, id);
    QVERIFY(!repo.findByName(QStringLiteral("مجهول")).has_value());
}

void DataLayerTest::admin_master_roundtrip()
{
    const QString path = m_dir.filePath(QStringLiteral("admin-master.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::UserRepository userRepo(db);
    data::AdminSecretRepository secretRepo(db);

    core::User admin;
    admin.name = QStringLiteral("المدير");
    admin.role = QStringLiteral("admin");
    const int id = userRepo.save(admin);
    QVERIFY(id > 0);
    QVERIFY(userRepo.savePin(id, QStringLiteral("12")));

    QVERIFY(secretRepo.setMaster(id, QStringLiteral("secret")));
    QVERIFY(secretRepo.verifyMaster(id, QStringLiteral("secret")));
    QVERIFY(!secretRepo.verifyMaster(id, QStringLiteral("wrong")));

    const auto found = secretRepo.findAdminByMaster(QStringLiteral("secret"));
    QVERIFY(found.has_value());
    QCOMPARE(*found, id);

    QVERIFY(!secretRepo.findAdminByMaster(QStringLiteral("wrong")).has_value());
}

void DataLayerTest::verify_master_rejects_wrong_password()
{
    const QString path = m_dir.filePath(QStringLiteral("verify-master.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::UserRepository userRepo(db);
    data::AdminSecretRepository secretRepo(db);

    core::User admin;
    admin.name = QStringLiteral("المدير");
    admin.role = QStringLiteral("admin");
    const int id = userRepo.save(admin);
    QVERIFY(id > 0);

    QVERIFY(secretRepo.setMaster(id, QStringLiteral("correct")));
    QVERIFY(secretRepo.verifyMaster(id, QStringLiteral("correct")));
    QVERIFY(!secretRepo.verifyMaster(id, QStringLiteral("wrong")));
    QVERIFY(!secretRepo.verifyMaster(id, QString()));
    QVERIFY(!secretRepo.verifyMaster(id, QStringLiteral("correct ")));
    QVERIFY(!secretRepo.verifyMaster(id, QStringLiteral("Correct")));
}

void DataLayerTest::language_setting_persists()
{
    data::SettingRepository settings(*m_db);

    // First launch has no value yet, so i18n reports its default. Asserted
    // against defaultLanguage() rather than a literal on purpose: pinning the
    // code here would make the test fail every time the default is retargeted,
    // which is a change of policy rather than a regression in this code.
    QCOMPARE(core::currentLanguage(*m_db), core::defaultLanguage());

    settings.set(QStringLiteral("language"), QStringLiteral("fr"));
    QCOMPARE(settings.value(QStringLiteral("language")),
             std::optional<QString>(QStringLiteral("fr")));
    QCOMPARE(core::currentLanguage(*m_db), QStringLiteral("fr"));

    // Overwriting the same key must replace, not duplicate.
    settings.set(QStringLiteral("language"), QStringLiteral("en"));
    QCOMPARE(settings.value(QStringLiteral("language")),
             std::optional<QString>(QStringLiteral("en")));
    QCOMPARE(core::currentLanguage(*m_db), QStringLiteral("en"));

    // An unsupported value must not win over the default.
    settings.set(QStringLiteral("language"), QStringLiteral("de"));
    QCOMPARE(core::currentLanguage(*m_db), core::defaultLanguage());
}

void DataLayerTest::repository_error_is_recorded()
{
    data::ProductRepository products(*m_db);

    // A write that has to succeed, so the failure below cannot pass for the
    // wrong reason by being caused by a broken database.
    core::Product good;
    good.barcode = QStringLiteral("REC-0001");
    good.name = QStringLiteral("Recorder Widget");
    good.costPriceCents = 100;
    good.salePriceCents = 200;
    const int savedId = products.save(good);
    QVERIFY2(savedId > 0,
             qPrintable(QStringLiteral("valid insert failed: %1").arg(m_db->lastError())));

    // Second row with the same barcode: the UNIQUE index rejects it and save()
    // still returns 0. The return value is not the thing under test here, it is
    // the guarantee that it does not move. The reason is: before repositories
    // reported to Database, the driver error was dropped on the floor and the
    // service showed the operator a blank message for a write that was refused.
    core::Product duplicate;
    duplicate.barcode = good.barcode;
    duplicate.name = QStringLiteral("Recorder Widget Duplicate");
    duplicate.costPriceCents = 1;
    duplicate.salePriceCents = 2;
    QCOMPARE(products.save(duplicate), 0);

    const QString reason = m_db->lastError();
    QVERIFY2(!reason.isEmpty(), "a refused write must leave a reason behind");
    QCOMPARE(m_db->lastErrorContext(), QStringLiteral("ProductRepository::save"));
    QVERIFY2(reason.contains(m_db->lastErrorContext()),
             qPrintable(QStringLiteral("context missing from message: %1").arg(reason)));
    QVERIFY2(reason.contains(QStringLiteral("UNIQUE"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("driver text missing from message: %1").arg(reason)));

    // The rejected row must not have been written, and the one that did succeed
    // must still be there: recording the error is not allowed to half-apply.
    const auto found = products.findByBarcode(good.barcode);
    QVERIFY(found.has_value());
    QCOMPARE(found->id, savedId);
    QCOMPARE(found->name, QStringLiteral("Recorder Widget"));

    // Leave the shared suite database as we found it.
    QSqlQuery cleanup(m_db->handle());
    QVERIFY(cleanup.exec(QStringLiteral("DELETE FROM products WHERE barcode = 'REC-0001'")));
}

void DataLayerTest::last_error_clears_on_success()
{
    // A database of its own: the point is to observe one failure followed by one
    // success, and the suite-wide m_db carries state from every other test.
    const QString path = m_dir.filePath(QStringLiteral("clear_error.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    // Seed one row so the failing write has something to collide with.
    core::Product seed;
    seed.barcode = QStringLiteral("CLR-0001");
    seed.name = QStringLiteral("Clear Seed");
    QVERIFY(products.save(seed) > 0);

    // Refused write: the reason has to be there, otherwise the test proves
    // nothing about clearing it.
    core::Product duplicate;
    duplicate.barcode = seed.barcode;
    duplicate.name = QStringLiteral("Clear Duplicate");
    QCOMPARE(products.save(duplicate), 0);
    QVERIFY2(!db.lastError().isEmpty(), "the refused write must leave a reason behind");
    QCOMPARE(db.lastErrorContext(), QStringLiteral("ProductRepository::save"));

    // Accepted write. Nothing failed this time, so a leftover reason would be a
    // lie: a caller that reads lastError() after this point would report the
    // earlier rejection against a row that is now in the table.
    core::Product fresh;
    fresh.barcode = QStringLiteral("CLR-0002");
    fresh.name = QStringLiteral("Clear Fresh");
    const int freshId = products.save(fresh);
    QVERIFY2(freshId > 0, qPrintable(QStringLiteral("fresh insert failed: %1").arg(db.lastError())));
    QVERIFY2(db.lastError().isEmpty(),
             qPrintable(QStringLiteral("stale reason survived a good write: %1").arg(db.lastError())));
    QVERIFY(db.lastErrorContext().isEmpty());

    // The claim is that the row really is there, not merely that the error slot
    // was emptied to hide a failure.
    const auto found = products.findByBarcode(fresh.barcode);
    QVERIFY(found.has_value());
    QCOMPARE(found->id, freshId);
    QCOMPARE(found->name, QStringLiteral("Clear Fresh"));
    QVERIFY2(db.lastError().isEmpty(), "reading it back must not resurrect a reason");
}

void DataLayerTest::reverseSale_returns_error_on_missing_sale()
{
    // A sale id that cannot exist. The old signature could only answer 0 here,
    // so the caller had nothing but a canned "تعذر استرداد المبيع" to show; the
    // point of the struct is that the refusal now carries a reason.
    data::SaleService service(*m_db);
    const data::SaleReverseResult result = service.reverseSale(99999, 0);
    QVERIFY(!result.ok);
    QVERIFY2(!result.error.isEmpty(), "a refused reversal must say why");

    // Nothing may be written on the way out, and the shared database must not
    // have been left holding a transaction open by the early return.
    QSqlQuery check(m_db->handle());
    QVERIFY(check.exec(QStringLiteral("SELECT COUNT(*) FROM sales WHERE reversed_sale_id = 99999")));
    QVERIFY(check.next());
    QCOMPARE(check.value(0).toInt(), 0);
}

void DataLayerTest::payment_reverse_returns_false_on_missing()
{
    // reverse() was void, so this refusal was invisible: the service went on to
    // write the refund cash movement and commit, leaving money in the till for a
    // reversal that never happened.
    data::PaymentRepository payments(*m_db);
    QVERIFY(!payments.reverse(99999, 5000, QStringLiteral("refund of a sale that never was")));

    QSqlQuery check(m_db->handle());
    QVERIFY(check.exec(QStringLiteral("SELECT COUNT(*) FROM payments WHERE reversed_id = 99999")));
    QVERIFY(check.next());
    QCOMPARE(check.value(0).toInt(), 0);
}

void DataLayerTest::payment_reverse_refuses_a_second_reversal()
{
    // Reversing the same payment twice returned money to the till twice. The
    // guard is a lookup inside the caller's transaction, not a unique index:
    // payments.reversed_id only got a partial unique index in the 1e migration,
    // and a repository that relied on it would fail on an older database.
    data::PaymentRepository payments(*m_db);

    data::CustomerRepository customers(*m_db);
    core::Customer customer;
    customer.name = QStringLiteral("زبون استرجاع مزدوج");
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    core::Payment payment;
    payment.customerId = customerId;
    payment.amountCents = 4500;
    const int paymentId = payments.insert(payment);
    QVERIFY(paymentId > 0);

    QVERIFY(payments.hasReversalOf(paymentId) == false);
    QVERIFY(payments.reverse(paymentId, 4500, QStringLiteral("first refund")));
    QVERIFY(payments.hasReversalOf(paymentId));

    // The second refund: refused, and nothing written.
    QVERIFY(!payments.reverse(paymentId, 4500, QStringLiteral("second refund")));

    QSqlQuery count(m_db->handle());
    QVERIFY(count.prepare(QStringLiteral("SELECT COUNT(*) FROM payments WHERE reversed_id = ?")));
    count.addBindValue(paymentId);
    QVERIFY(count.exec());
    QVERIFY(count.next());
    QCOMPARE(count.value(0).toInt(), 1);

    // The original keeps its own amount: a reversal adds a row, it never
    // rewrites history.
    const auto original = payments.findById(paymentId);
    QVERIFY(original.has_value());
    QCOMPARE(original->amountCents, 4500LL);
}

void DataLayerTest::refund_customer_payment_refuses_a_second_refund()
{
    // The whole refund, seen from the service the cashier actually calls: the
    // second attempt has to come back as a failure with a reason, and the till
    // has to be left exactly where the first refund left it.
    data::Database db(m_dir.filePath(QStringLiteral("double_refund.sqlite")));
    data::CustomerRepository customers(db);
    data::CashSessionRepository sessions(db);
    data::PaymentService service(db);

    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);

    core::Customer customer;
    customer.name = QStringLiteral("زبون");
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    const data::PaymentResult paid = service.recordCustomerPayment(customerId, 3000, sessionId, QString());
    QVERIFY2(paid.ok, qPrintable(paid.error));
    QVERIFY(paid.paymentId > 0);

    const data::PaymentResult first = service.refundCustomerPayment(paid.paymentId, sessionId, QString());
    QVERIFY2(first.ok, qPrintable(first.error));
    QCOMPARE(first.amountCents, -3000LL);

    // The cashier's second click on the same row. The list already hides a
    // refunded payment, so this is the race: a second click that lands while the
    // first is still running, or the same refund arriving twice over sync.
    const data::PaymentResult second = service.refundCustomerPayment(paid.paymentId, sessionId, QString());
    QVERIFY(!second.ok);
    // Named outright, because "the payment could not be reversed" would read to
    // an operator as a fault on the till rather than a refund that is done.
    QCOMPARE(second.error, QStringLiteral("this payment has already been refunded"));

    // One negative payment row, and one negative cash movement: the till gained
    // 3000 and gave back 3000 exactly once. A fresh query per count: a reused one
    // keeps its earlier bindings, which would silently answer about the wrong id.
    QSqlQuery mirrored(db.handle());
    QVERIFY(mirrored.prepare(QStringLiteral("SELECT COUNT(*) FROM payments WHERE reversed_id = ?")));
    mirrored.addBindValue(paid.paymentId);
    QVERIFY(mirrored.exec());
    QVERIFY(mirrored.next());
    QCOMPARE(mirrored.value(0).toInt(), 1);

    QSqlQuery refunds(db.handle());
    QVERIFY(refunds.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM cash_movements WHERE session_id = ? AND type = 'refund'")));
    refunds.addBindValue(sessionId);
    QVERIFY(refunds.exec());
    QVERIFY(refunds.next());
    QCOMPARE(refunds.value(0).toInt(), 1);
}

void DataLayerTest::reverseSale_refuses_double_reversal()
{
    // Its own database: this writes a sale, a session and cash movements, and
    // the suite-wide m_db is shared with tests that count rows in a window.
    data::Database db(m_dir.filePath(QStringLiteral("double_reversal.sqlite")));
    data::SaleRepository sales(db);
    data::CashSessionRepository sessions(db);
    data::SaleService service(db);

    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);

    core::Sale sale;
    sale.createdAt = QDateTime::currentDateTime();
    sale.totalCents = 5000;
    sale.deviceId = QStringLiteral("dev-double-reversal");
    const int saleId = sales.insert(sale);
    QVERIFY(saleId > 0);

    const data::SaleReverseResult first = service.reverseSale(saleId, sessionId);
    QVERIFY2(first.ok, qPrintable(QStringLiteral("first reversal failed: %1").arg(first.error)));

    // The second click. reversed_sale_id carries no unique index, so without the
    // lookup the till gets the money back twice and two mirrored sales sit on
    // the ledger.
    const data::SaleReverseResult second = service.reverseSale(saleId, sessionId);
    QVERIFY(!second.ok);
    QCOMPARE(second.error, QStringLiteral("reverseSale: already reversed"));

    QSqlQuery check(db.handle());
    QVERIFY(check.exec(QStringLiteral("SELECT COUNT(*) FROM sales WHERE reversed_sale_id = %1").arg(saleId)));
    QVERIFY(check.next());
    QCOMPARE(check.value(0).toInt(), 1);

    // The refusal has to hand the connection back with no transaction still
    // open. A read would not notice, because a leftover transaction still
    // answers queries; the next reversal is what breaks, since it cannot begin
    // a second one and would report "could not start the transaction" for the
    // rest of the session. Reversing a different sale is what pins it.
    core::Sale other;
    other.createdAt = QDateTime::currentDateTime();
    other.totalCents = 2500;
    other.deviceId = QStringLiteral("dev-double-reversal");
    const int otherId = sales.insert(other);
    QVERIFY(otherId > 0);

    const data::SaleReverseResult third = service.reverseSale(otherId, sessionId);
    QVERIFY2(third.ok,
             qPrintable(QStringLiteral("a refused reversal left a transaction open: %1")
                            .arg(third.error)));
}

void DataLayerTest::overflow_guard()
{
    QVector<core::SaleItem> ordinary;
    core::SaleItem line;
    line.productId = 1;
    line.unitPriceCents = 100;
    line.quantity = 5;
    ordinary.append(line);
    QCOMPARE(data::totalCentsFor(ordinary), std::optional<long long>(500));

    // A sold-by-weight line is entered in kilograms, so the operator can type a
    // quantity large enough to run the multiplication off the end of the range.
    // Signed overflow is undefined behaviour, so the multiplication below is the
    // thing being tested: it must refuse rather than wrap into a total that
    // looks like money.
    QVector<core::SaleItem> overflowing;
    line.unitPriceCents = std::numeric_limits<long long>::max();
    line.quantity = 2;
    overflowing.append(line);
    QVERIFY2(!data::totalCentsFor(overflowing).has_value(),
             "a total past the range must be refused, not wrapped");

    // Two lines that each fit but do not fit together: the running sum is a
    // second way out, and guarding only the multiplication would miss it.
    QVector<core::SaleItem> summing;
    line.unitPriceCents = std::numeric_limits<long long>::max() / 2 + 1;
    line.quantity = 1;
    summing.append(line);
    summing.append(line);
    QVERIFY2(!data::totalCentsFor(summing).has_value(),
             "lines that overflow only once added must be refused too");

    // And the guard must not fire on ordinary arithmetic, including the largest
    // total that is genuinely representable.
    QVector<core::SaleItem> boundary;
    line.unitPriceCents = std::numeric_limits<long long>::max();
    line.quantity = 1;
    boundary.append(line);
    QCOMPARE(data::totalCentsFor(boundary), std::optional<long long>(std::numeric_limits<long long>::max()));
    QVERIFY(data::totalCentsFor({}).has_value());
    QCOMPARE(data::totalCentsFor({}), std::optional<long long>(0));
}

void DataLayerTest::overflow_guard_cogs()
{
    QVector<core::SaleItem> ordinary;
    core::SaleItem line;
    line.productId = 1;
    line.unitCostCents = 100;
    line.quantity = 5;
    // Cost is counted in pieces since Phase 2B, so the guard is exercised on
    // pieces_consumed rather than quantity. Every line below is a piece sale, and
    // the two are the same figure there -- set both so the test keeps testing the
    // arithmetic rather than the field it happens to read.
    line.piecesConsumed = line.quantity;
    ordinary.append(line);
    QCOMPARE(data::cogsCentsFor(ordinary), std::optional<long long>(500));

    // Cost is multiplied by the piece count the same way price is, and it reaches
    // the profit and loss statement, so it gets the same guard.
    QVector<core::SaleItem> overflowing;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = 2;
    line.piecesConsumed = line.quantity;
    overflowing.append(line);
    QVERIFY2(!data::cogsCentsFor(overflowing).has_value(),
             "a cost past the range must be refused, not wrapped");

    QVector<core::SaleItem> summing;
    line.unitCostCents = std::numeric_limits<long long>::max() / 2 + 1;
    line.quantity = 1;
    line.piecesConsumed = line.quantity;
    summing.append(line);
    summing.append(line);
    QVERIFY2(!data::cogsCentsFor(summing).has_value(),
             "lines that overflow only once added must be refused too");

    QVector<core::SaleItem> boundary;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = 1;
    line.piecesConsumed = line.quantity;
    boundary.append(line);
    QCOMPARE(data::cogsCentsFor(boundary),
             std::optional<long long>(std::numeric_limits<long long>::max()));
    QCOMPARE(data::cogsCentsFor({}), std::optional<long long>(0));
}

void DataLayerTest::cogs_guard_allows_negative_quantity()
{
    // The guard this covers was written as `quantity < 0 && cost < min / quantity`,
    // which looks like a check on the negative range and is the wrong way round:
    // min / -2 comes out as a large positive number, so the comparison rejects
    // every ordinary small figure and lets the unstorable one through. The
    // everyday case it broke is a cancellation, whose lines are negative and
    // perfectly ordinary, so -2 x 5000 was refused as an overflow.
    QVector<core::SaleItem> cancellation;
    core::SaleItem line;
    line.productId = 1;
    line.unitCostCents = 5000;
    line.unitPriceCents = 5000;
    line.quantity = -2;
    // Cost reads pieces_consumed; revenue still reads quantity. On a piece sale the
    // two are the same number, which is what makes this one line the right test of
    // both: the cost comes to the same figure either way, and it is negative.
    line.piecesConsumed = line.quantity;
    cancellation.append(line);
    QCOMPARE(data::cogsCentsFor(cancellation), std::optional<long long>(-10000));
    QCOMPARE(data::totalCentsFor(cancellation), std::optional<long long>(-10000));

    // The largest negative figure that is genuinely representable still passes.
    QVector<core::SaleItem> floorCase;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = -1;
    line.piecesConsumed = line.quantity;
    floorCase.append(line);
    QCOMPARE(data::cogsCentsFor(floorCase),
             std::optional<long long>(-std::numeric_limits<long long>::max()));

    // min itself is representable as a product, and must not be mistaken for the
    // overflow it sits next to.
    QVector<core::SaleItem> exactFloor;
    line.unitCostCents = 1;
    line.quantity = std::numeric_limits<long long>::min();
    line.piecesConsumed = line.quantity;
    exactFloor.append(line);
    QCOMPARE(data::cogsCentsFor(exactFloor),
             std::optional<long long>(std::numeric_limits<long long>::min()));

    // Fixing the direction must not disarm it: -3 past min is genuinely past the
    // range and has to be refused, and so does a negative line that overflows only
    // once it is added to a running total.
    QVector<core::SaleItem> negativeOverflow;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = -2;
    line.piecesConsumed = line.quantity;
    negativeOverflow.append(line);
    QVERIFY2(!data::cogsCentsFor(negativeOverflow).has_value(),
             "a negative product past the range must still be refused");

    QVector<core::SaleItem> negativeSumming;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = -1;
    line.piecesConsumed = line.quantity;
    negativeSumming.append(line);
    negativeSumming.append(line);
    QVERIFY2(!data::cogsCentsFor(negativeSumming).has_value(),
             "negative lines that overflow only once added must be refused too");

    // A positive and a negative line are the cancellation pair the report path
    // sums: the two cancel rather than either one being rejected.
    QVector<core::SaleItem> pair;
    line.unitCostCents = std::numeric_limits<long long>::max();
    line.quantity = 1;
    line.piecesConsumed = line.quantity;
    pair.append(line);
    line.quantity = -1;
    line.piecesConsumed = line.quantity;
    pair.append(line);
    QCOMPARE(data::cogsCentsFor(pair), std::optional<long long>(0));
}

// A carton line is the case where quantity and the piece count are different
// numbers, so it is the only place the two can be told apart. What resolveSaleItems
// has to arrive at, from a product that says nothing about units, is: the line is a
// package line, it left 48 pieces on the shelf rather than 2, and it is priced as
// ONE carton.
//
// The price is the figure worth stating twice, because there are two ways to get it
// wrong and they differ by the quantity. Sixty a piece is 1440 for the carton, and
// 2880 if the carton price is multiplied by the two cartons as well -- which would
// then be multiplied by the quantity a third time downstream in totalCentsFor and
// charge the customer for four cartons.
void DataLayerTest::resolve_sale_items_marks_package_line_and_prices_it()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_package_line.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("بسكويت");
    product.salePriceCents = 60;
    product.costPriceCents = 58;
    product.piecesPerPackage = 24;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 100, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitKind = QStringLiteral("package");
    // Left at zero on purpose: this is the caller that does not know the carton
    // price, and resolveSaleItems is what has to work it out.
    item.unitPriceCents = 0;
    item.unitCostCents = 0;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    QVERIFY2(!resolved.isEmpty(), qPrintable(error));
    QCOMPARE(resolved.size(), 1);

    const core::SaleItem& line = resolved.first();
    // The caller's word is kept rather than folded into 'piece'.
    QCOMPARE(line.unitKind, QStringLiteral("package"));
    // 2 cartons of 24, and this is the figure the cost and the stock movement are
    // counted from. Reading quantity here would take 2 pieces off a shelf of 100
    // and leave 22 of the goods that actually left.
    QCOMPARE(line.piecesConsumed, 48LL);
    // One carton, not two: 60 a piece times 24.
    QCOMPARE(line.unitPriceCents, 1440LL);
    // Cost stays per piece. It is the piece the shop bought, so nothing multiplies
    // it here; cogsCentsFor does that against piecesConsumed.
    QCOMPARE(line.unitCostCents, 58LL);
}

// The row on disk has to say what the resolved vector said. If the insert path
// re-derives either field from quantity instead of carrying it over, the money is
// still right -- COGS and the stock movement both run off the resolved vector
// before the row is ever built -- so nothing short of reading the ledger back sees
// the difference. The reversal is what feels it: it mirrors the STORED row, so a
// row claiming 'piece' and 2 pieces would put 2 back on the shelf and leave 46
// pieces of stock that was sold still on it.
void DataLayerTest::record_sale_of_a_package_line_stores_resolved_fields()
{
    const QString path = m_dir.filePath(QStringLiteral("package_line_stored.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("بسكويت");
    product.salePriceCents = 60;
    product.costPriceCents = 58;
    product.piecesPerPackage = 24;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 100, QStringLiteral("purchase"));

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitKind = QStringLiteral("package");
    item.unitPriceCents = 1440;

    data::SaleService sales(db);
    const data::SaleRecordResult sold =
        sales.recordSale({item}, sessionId, QStringLiteral("dev"), /*allowOversold=*/false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    // Read the ledger back by hand: the repositories are what a report reads, and
    // a round trip through them would hide a column that was written wrongly.
    QSqlQuery sale(db.handle());
    sale.prepare(QStringLiteral("SELECT total_cents FROM sales WHERE id = ?"));
    sale.addBindValue(sold.saleId);
    QVERIFY2(sale.exec(), qPrintable(sale.lastError().text()));
    QVERIFY(sale.next());
    // Revenue counts cartons: 2 x 1440.
    QCOMPARE(sale.value(0).toLongLong(), 2880LL);

    // Cost is not a column on the sale. COGS is derived from the item rows every
    // time a report is built, which is why the multiplier those rows are read with
    // is the whole of this change. Read through ReportService so the assertion is
    // on the path that was fixed rather than on a stored copy of it.
    const QDate day = QDate::currentDate();
    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(day, QTime(0, 0, 0)), QDateTime(day, QTime(23, 59, 59)));
    QCOMPARE(report.revenueCents, 2880LL);
    // Cost counts pieces: 48 x 58. The 2 x 58 that the old report path produced is
    // the under-count this whole change exists to stop, and it would have shown the
    // shop a profit on a sale that made none.
    QCOMPARE(report.cogsCents, 2784LL);

    QSqlQuery line(db.handle());
    line.prepare(QStringLiteral(
        "SELECT unit_kind, pieces_consumed FROM sale_items WHERE sale_id = ?"));
    line.addBindValue(sold.saleId);
    QVERIFY2(line.exec(), qPrintable(line.lastError().text()));
    QVERIFY(line.next());
    // The row's own account of what was sold and how much of it left the shelf.
    QCOMPARE(line.value(0).toString(), QStringLiteral("package"));
    QCOMPARE(line.value(1).toLongLong(), 48LL);

    // Down by the pieces, not by the cartons.
    QCOMPARE(products.findById(productId)->quantity, 52LL);

    QVERIFY2(sales.reverseSale(sold.saleId, sessionId).ok, "the package sale was not reversed");

    // Back to exactly where it started, which is only true if the stored row said
    // 48. A row that said 2 -- the bug this test exists to catch -- leaves the shelf
    // at 54, with 46 pieces of sold stock still counted as though it were there.
    QCOMPARE(products.findById(productId)->quantity, 100LL);
}

// Negating the cost of a reversal is an arithmetic operation that can fail, and the
// figure it fails to produce is not obviously wrong: LLONG_MIN negated is itself, so
// a line landing exactly on it and being negated would add a most-negative-long-long
// to the day's cost and report a loss of nine quintillion cents. That is a plausible
// looking figure rather than an obviously broken one, so it has to be refused.
//
// Getting there needs the term to BE LLONG_MIN before the negation, which is not the
// same as being LLONG_MAX: negating LLONG_MAX is perfectly representable and gives
// LLONG_MIN + 1. Only the most negative value has no positive counterpart to turn
// into, so the cost is set to LLONG_MIN itself and the piece count to 1. Written by
// raw SQL because no service produces it -- it is the shape a corrupted or hand-edited
// ledger takes, and asking the service to refuse to create it tests the wrong thing.
void DataLayerTest::cogs_negation_refuses_llong_min_instead_of_wrapping()
{
    const QString path = m_dir.filePath(QStringLiteral("cogs_negation_overflow.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("بضاعة");
    product.salePriceCents = 100;
    product.costPriceCents = 1;
    const int productId = products.save(product);
    QVERIFY(productId > 0);

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(100000);
    QVERIFY(sessionId > 0);

    // created_at goes in as toIso(currentDateTime()), which is how every service
    // writes it and how findBetween compares it. SQLite's own datetime('now') would
    // store UTC with a space where the ISO format has a 'T', so the row would sort
    // outside the range the report asks for -- and this test would then measure
    // nothing at all, passing with the guard deleted.
    QSqlQuery insert(db.handle());
    insert.prepare(QStringLiteral(
        "INSERT INTO sales (created_at, total_cents, adjustment_cents, device_id, oversold, "
        "reversed_sale_id) VALUES (?, 0, 0, 'dev', 0, 0)"));
    insert.addBindValue(data::toIso(QDateTime::currentDateTime()));
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
    const int saleId = insert.lastInsertId().toInt();
    QVERIFY(saleId > 0);

    // The line is a reversal (quantity negative) whose cost term is exactly
    // LLONG_MIN, which has no positive counterpart to be negated into.
    insert.prepare(QStringLiteral(
        "INSERT INTO sale_items (sale_id, product_id, quantity, unit_price_cents, "
        "unit_cost_cents, reversed_id, unit_kind, pieces_consumed) "
        "VALUES (?, ?, -1, 0, ?, 0, 'piece', 1)"));
    insert.addBindValue(saleId);
    insert.addBindValue(productId);
    insert.addBindValue(std::numeric_limits<long long>::min());
    QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));

    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(QDate::currentDate(), QTime(0, 0, 0)),
        QDateTime(QDate::currentDate(), QTime(23, 59, 59)));

    // The line is left out and named in the log, so the day's cost is untouched. The
    // figure to rule out is LLONG_MIN itself: a negation that came back as itself
    // would have added a loss of nine quintillion cents to the margin.
    QVERIFY2(report.cogsCents != std::numeric_limits<long long>::min(),
             "the negation wrapped instead of being refused");
    QCOMPARE(report.cogsCents, 0LL);
}

void DataLayerTest::supplier_new_fields_roundtrip()
{
    data::SupplierRepository suppliers(*m_db);

    core::Supplier s;
    s.name = QStringLiteral("Test Supplier");
    s.phone = QStringLiteral("0123");
    s.address = QStringLiteral("Rue X");
    s.notes = QStringLiteral("test");
    s.openingBalanceCents = 50000;
    s.active = true;

    const int id = suppliers.save(s);
    QVERIFY(id > 0);

    const auto found = suppliers.findById(id);
    QVERIFY(found.has_value());
    QCOMPARE(found->name, QStringLiteral("Test Supplier"));
    QCOMPARE(found->phone, QStringLiteral("0123"));
    QCOMPARE(found->address, QStringLiteral("Rue X"));
    QCOMPARE(found->notes, QStringLiteral("test"));
    QCOMPARE(found->openingBalanceCents, 50000LL);
    QVERIFY(found->active);
}

void DataLayerTest::supplier_list_active_excludes_inactive()
{
    // Dedicated DB: the suite-wide m_db already has active suppliers from
    // other tests, so listActive() would return more than just our two.
    data::Database db(m_dir.filePath(QStringLiteral("supplier_active.sqlite")));
    data::SupplierRepository suppliers(db);

    core::Supplier activeSupplier;
    activeSupplier.name = QStringLiteral("Active One");
    activeSupplier.active = true;
    QVERIFY(suppliers.save(activeSupplier) > 0);

    core::Supplier inactiveSupplier;
    inactiveSupplier.name = QStringLiteral("Inactive One");
    inactiveSupplier.active = false;
    QVERIFY(suppliers.save(inactiveSupplier) > 0);

    const QVector<core::Supplier> active = suppliers.listActive();
    QCOMPARE(active.size(), 1);
    QCOMPARE(active[0].name, QStringLiteral("Active One"));
}

namespace {

// A purchase header, so a payment has a real invoice to point at. The supplier
// and the invoice are part of the fixture because every check below is about
// what a payment remembers, not about creating either of them.
int addPurchase(data::PurchaseRepository& purchases, int supplierId, long long totalCents,
                bool addToStock = true)
{
    core::Purchase purchase;
    purchase.supplierId = supplierId;
    // purchases.invoice_number and purchases.note are NOT NULL, and the struct
    // leaves both as a null QString, which the driver binds as NULL.
    purchase.invoiceNumber = QStringLiteral("");
    purchase.note = QStringLiteral("");
    purchase.purchasedAt = data::nowIso();
    purchase.totalCents = totalCents;
    purchase.subtotalCents = totalCents;
    purchase.addToStock = addToStock;
    purchase.createdAt = data::nowIso();
    return purchases.insert(purchase);
}

int addSupplierForPayments(data::SupplierRepository& suppliers, const QString& name)
{
    core::Supplier supplier;
    supplier.name = name;
    return suppliers.save(supplier);
}

// Membership by id, for the lists that may already hold rows from another test.
bool containsOccasion(const QVector<core::Occasion>& occasions, int id)
{
    for (const core::Occasion& occasion : occasions) {
        if (occasion.id == id) {
            return true;
        }
    }
    return false;
}

// An occasion with a window around today, so a service test can ask whether now
// falls inside it without the answer depending on the day the suite is run.
core::Occasion occasionFixture(const QString& name)
{
    const QDateTime start = QDateTime::currentDateTime().addDays(-1);
    const QDateTime end = QDateTime::currentDateTime().addDays(1);
    core::Occasion o;
    o.name = name;
    o.startsAt = data::toIso(start);
    o.endsAt = data::toIso(end);
    o.createdAt = data::nowIso();
    return o;
}

} // namespace

void DataLayerTest::supplier_balance_from_purchases_and_payments()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierPaymentRepository payments(*m_db);

    core::Supplier s;
    s.name = QStringLiteral("Balance Test");
    s.openingBalanceCents = 10000;
    s.active = true;
    const int id = suppliers.save(s);
    QVERIFY(id > 0);

    // 10000 opening, 50000 invoiced, 20000 paid: the supplier is still owed
    // 40000. Both the invoice and the payment are checked on their own so a
    // balance that happens to come out right cannot hide a row that was missed.
    const int purchaseId = addPurchase(purchases, id, 50000);
    QVERIFY(purchaseId > 0);
    QCOMPARE(suppliers.balanceCentsFor(id), 60000LL);

    core::SupplierPayment payment;
    payment.supplierId = id;
    payment.purchaseId = purchaseId;
    payment.amountCents = 20000;
    payment.paidAt = data::nowIso();
    payment.createdAt = data::nowIso();
    QVERIFY(payments.insert(payment) > 0);

    QCOMPARE(suppliers.balanceCentsFor(id), 40000LL);

    // add_to_stock decides what lands on the shelf, not what is owed: a service
    // invoice that is never stocked is still a debt, so the balance moves by the
    // invoice total either way.
    const int serviceId = addPurchase(purchases, id, 30000, false);
    QVERIFY(serviceId > 0);
    QCOMPARE(suppliers.balanceCentsFor(id), 70000LL);

    // A second supplier shares the tables but not the ledger.
    core::Supplier other;
    other.name = QStringLiteral("Other Balance Test");
    const int otherId = suppliers.save(other);
    QVERIFY(otherId > 0);
    QCOMPARE(suppliers.balanceCentsFor(otherId), 0LL);
}

void DataLayerTest::supplier_payment_roundtrip()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierPaymentRepository payments(*m_db);

    const int supplierId = addSupplierForPayments(suppliers, QStringLiteral("Payment Supplier"));
    QVERIFY(supplierId > 0);
    const int purchaseId = addPurchase(purchases, supplierId, 100000);
    QVERIFY(purchaseId > 0);

    core::SupplierPayment payment;
    payment.supplierId = supplierId;
    payment.purchaseId = purchaseId;
    payment.amountCents = 30000;
    payment.paidAt = data::nowIso();
    payment.note = QStringLiteral("test");
    payment.createdAt = data::nowIso();
    const int paymentId = payments.insert(payment);
    QVERIFY(paymentId > 0);

    const auto stored = payments.findById(paymentId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->id, paymentId);
    QCOMPARE(stored->supplierId, supplierId);
    QVERIFY(stored->purchaseId.has_value());
    QCOMPARE(*stored->purchaseId, purchaseId);
    QCOMPARE(stored->amountCents, 30000LL);
    QCOMPARE(stored->paidAt, payment.paidAt);
    QCOMPARE(stored->note, QStringLiteral("test"));
    QCOMPARE(stored->createdAt, payment.createdAt);

    // A payment with no invoice behind it stays a general payment, so the
    // caller can tell "not tied to a purchase" from "the id is zero".
    core::SupplierPayment general;
    general.supplierId = supplierId;
    general.amountCents = 1000;
    general.paidAt = data::nowIso();
    general.createdAt = data::nowIso();
    const int generalId = payments.insert(general);
    QVERIFY(generalId > 0);
    const auto generalStored = payments.findById(generalId);
    QVERIFY(generalStored.has_value());
    QVERIFY(!generalStored->purchaseId.has_value());
}

void DataLayerTest::supplier_payment_find_by_supplier()
{
    data::SupplierRepository suppliers(*m_db);
    data::SupplierPaymentRepository payments(*m_db);

    const int first = addSupplierForPayments(suppliers, QStringLiteral("Payment Supplier A"));
    QVERIFY(first > 0);
    const int second = addSupplierForPayments(suppliers, QStringLiteral("Payment Supplier B"));
    QVERIFY(second > 0);

    // Two payments for the first supplier, one older than the other, so the
    // ordering is checked against known values rather than insertion order.
    const QString older = data::toIso(QDateTime::currentDateTime().addSecs(-600));
    const QString newer = data::toIso(QDateTime::currentDateTime().addSecs(-60));
    core::SupplierPayment oldPayment;
    oldPayment.supplierId = first;
    oldPayment.amountCents = 1000;
    oldPayment.paidAt = older;
    oldPayment.createdAt = data::nowIso();
    QVERIFY(payments.insert(oldPayment) > 0);
    core::SupplierPayment newPayment;
    newPayment.supplierId = first;
    newPayment.amountCents = 2000;
    newPayment.paidAt = newer;
    newPayment.createdAt = data::nowIso();
    QVERIFY(payments.insert(newPayment) > 0);
    core::SupplierPayment otherPayment;
    otherPayment.supplierId = second;
    otherPayment.amountCents = 3000;
    otherPayment.paidAt = newer;
    otherPayment.createdAt = data::nowIso();
    QVERIFY(payments.insert(otherPayment) > 0);

    const auto found = payments.findBySupplierId(first);
    QCOMPARE(found.size(), std::size_t(2));
    // Newest first: the payment recorded last is the one being asked about.
    QCOMPARE(found[0].amountCents, 2000LL);
    QCOMPARE(found[1].amountCents, 1000LL);
    for (const core::SupplierPayment& payment : found) {
        QCOMPARE(payment.supplierId, first);
    }

    QCOMPARE(payments.findBySupplierId(second).size(), std::size_t(1));
}

void DataLayerTest::supplier_payment_find_by_purchase()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierPaymentRepository payments(*m_db);

    const int supplierId = addSupplierForPayments(suppliers, QStringLiteral("Invoice Supplier"));
    QVERIFY(supplierId > 0);
    const int firstPurchase = addPurchase(purchases, supplierId, 100000);
    QVERIFY(firstPurchase > 0);
    const int secondPurchase = addPurchase(purchases, supplierId, 50000);
    QVERIFY(secondPurchase > 0);

    // One invoice paid in two instalments, another paid once.
    for (const long long amount : {40000LL, 60000LL}) {
        core::SupplierPayment part;
        part.supplierId = supplierId;
        part.purchaseId = firstPurchase;
        part.amountCents = amount;
        part.paidAt = data::nowIso();
        part.createdAt = data::nowIso();
        QVERIFY(payments.insert(part) > 0);
    }
    core::SupplierPayment full;
    full.supplierId = supplierId;
    full.purchaseId = secondPurchase;
    full.amountCents = 50000;
    full.paidAt = data::nowIso();
    full.createdAt = data::nowIso();
    QVERIFY(payments.insert(full) > 0);

    const auto found = payments.findByPurchaseId(firstPurchase);
    QCOMPARE(found.size(), std::size_t(2));
    long long total = 0;
    for (const core::SupplierPayment& payment : found) {
        QVERIFY(payment.purchaseId.has_value());
        QCOMPARE(*payment.purchaseId, firstPurchase);
        total += payment.amountCents;
    }
    QCOMPARE(total, 100000LL);
    QCOMPARE(payments.findByPurchaseId(secondPurchase).size(), std::size_t(1));
}

void DataLayerTest::supplier_payment_schema_exists()
{
    QSqlQuery query(m_db->handle());
    QVERIFY(query.exec(QStringLiteral(
        "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'supplier_payments'")));
    QVERIFY(query.next());

    // Three indexes: one to list a supplier's payments newest first, one to sum
    // what a single invoice has already been paid, and one added by the 4
    // migration so the supplier report's paid_at range is a search and not a
    // scan of the whole table.
    QVERIFY(query.exec(QStringLiteral("PRAGMA index_list(supplier_payments)")));
    QStringList indexes;
    while (query.next()) {
        indexes << query.value(1).toString();
    }
    QVERIFY(indexes.contains(QStringLiteral("idx_supplier_payments_supplier")));
    QVERIFY(indexes.contains(QStringLiteral("idx_supplier_payments_purchase")));
    QVERIFY(indexes.contains(QStringLiteral("idx_supplier_payments_paid_at")));
    QCOMPARE(indexes.size(), 3);
}

void DataLayerTest::supplier_return_roundtrip()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierReturnRepository returns(*m_db);

    const int supplierId = addSupplierForPayments(suppliers, QStringLiteral("Return Supplier"));
    QVERIFY(supplierId > 0);
    const int purchaseId = addPurchase(purchases, supplierId, 100000);
    QVERIFY(purchaseId > 0);

    core::SupplierReturn r;
    r.supplierId = supplierId;
    r.purchaseId = purchaseId;
    r.amountCents = 5000;
    r.returnedAt = data::nowIso();
    r.removeFromStock = true;
    r.note = QStringLiteral("test");
    r.createdAt = data::nowIso();
    const int returnId = returns.insert(r);
    QVERIFY2(returnId > 0, qPrintable(m_db->lastError()));

    const auto stored = returns.findById(returnId);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->id, returnId);
    QCOMPARE(stored->supplierId, supplierId);
    QVERIFY(stored->purchaseId.has_value());
    QCOMPARE(*stored->purchaseId, purchaseId);
    QCOMPARE(stored->amountCents, 5000LL);
    QCOMPARE(stored->returnedAt, r.returnedAt);
    QCOMPARE(stored->removeFromStock, true);
    QCOMPARE(stored->note, QStringLiteral("test"));
    QCOMPARE(stored->createdAt, r.createdAt);

    // remove_from_stock is stored as an integer and has to come back as the
    // false it was written as, not as "non-zero means true".
    core::SupplierReturn creditOnly;
    creditOnly.supplierId = supplierId;
    creditOnly.amountCents = 1000;
    creditOnly.returnedAt = data::nowIso();
    creditOnly.removeFromStock = false;
    creditOnly.createdAt = data::nowIso();
    const int creditId = returns.insert(creditOnly);
    QVERIFY2(creditId > 0, qPrintable(m_db->lastError()));
    const auto creditStored = returns.findById(creditId);
    QVERIFY(creditStored.has_value());
    QCOMPARE(creditStored->removeFromStock, false);

    // A return with no invoice behind it stays general, so the caller can tell
    // "not tied to a purchase" from "the id is zero".
    QVERIFY(!creditStored->purchaseId.has_value());

    QVERIFY(returns.remove(creditId));
    QVERIFY(!returns.findById(creditId).has_value());
    QVERIFY(!returns.remove(creditId));
}

void DataLayerTest::supplier_return_item_roundtrip()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierReturnRepository returns(*m_db);
    data::SupplierReturnItemRepository items(*m_db);

    const int supplierId = addSupplierForPayments(suppliers, QStringLiteral("Return Item Supplier"));
    QVERIFY(supplierId > 0);
    const int purchaseId = addPurchase(purchases, supplierId, 100000);
    QVERIFY(purchaseId > 0);

    core::SupplierReturn r;
    r.supplierId = supplierId;
    r.purchaseId = purchaseId;
    r.amountCents = 5000;
    r.returnedAt = data::nowIso();
    r.createdAt = data::nowIso();
    const int returnId = returns.insert(r);
    QVERIFY2(returnId > 0, qPrintable(m_db->lastError()));

    core::SupplierReturnItem item;
    item.returnId = returnId;
    item.productId = 1;
    item.quantity = 10;
    item.unitPriceCents = 500;
    item.totalCents = 5000;
    const int itemId = items.insert(item);
    QVERIFY2(itemId > 0, qPrintable(m_db->lastError()));

    const auto found = items.findByReturn(returnId);
    QCOMPARE(found.size(), std::size_t(1));
    QCOMPARE(found[0].id, itemId);
    QCOMPARE(found[0].returnId, returnId);
    QVERIFY(found[0].productId.has_value());
    QCOMPARE(*found[0].productId, 1);
    QCOMPARE(found[0].quantity, 10LL);
    QCOMPARE(found[0].unitPriceCents, 500LL);
    QCOMPARE(found[0].totalCents, 5000LL);

    // A line with no product is allowed: a return can be recorded for its
    // amount before anyone has worked out which shelf it came off.
    core::SupplierReturnItem unlinked;
    unlinked.returnId = returnId;
    unlinked.quantity = 2;
    unlinked.unitPriceCents = 250;
    unlinked.totalCents = 500;
    QVERIFY(items.insert(unlinked) > 0);
    const auto both = items.findByReturn(returnId);
    QCOMPARE(both.size(), std::size_t(2));
    bool sawUnlinked = false;
    for (const core::SupplierReturnItem& line : both) {
        if (!line.productId.has_value()) {
            sawUnlinked = true;
        }
    }
    QVERIFY(sawUnlinked);

    QVERIFY(items.removeByReturn(returnId));
    QCOMPARE(items.findByReturn(returnId).size(), std::size_t(0));
}

void DataLayerTest::supplier_return_find_by_supplier()
{
    data::SupplierRepository suppliers(*m_db);
    data::PurchaseRepository purchases(*m_db);
    data::SupplierReturnRepository returns(*m_db);

    const int first = addSupplierForPayments(suppliers, QStringLiteral("Return Supplier A"));
    QVERIFY(first > 0);
    const int second = addSupplierForPayments(suppliers, QStringLiteral("Return Supplier B"));
    QVERIFY(second > 0);
    const int purchaseId = addPurchase(purchases, first, 100000);
    QVERIFY(purchaseId > 0);

    // Two returns for the first supplier, one for the second: the first lookup
    // has to see only its own two, or one supplier's returns would settle
    // another's balance.
    for (const long long amount : {5000LL, 7000LL}) {
        core::SupplierReturn r;
        r.supplierId = first;
        r.purchaseId = purchaseId;
        r.amountCents = amount;
        r.returnedAt = data::nowIso();
        r.createdAt = data::nowIso();
        QVERIFY(returns.insert(r) > 0);
    }
    core::SupplierReturn other;
    other.supplierId = second;
    other.amountCents = 3000;
    other.returnedAt = data::nowIso();
    other.createdAt = data::nowIso();
    QVERIFY(returns.insert(other) > 0);

    const auto found = returns.findBySupplierId(first);
    QCOMPARE(found.size(), std::size_t(2));
    long long total = 0;
    for (const core::SupplierReturn& r : found) {
        QCOMPARE(r.supplierId, first);
        total += r.amountCents;
    }
    QCOMPARE(total, 12000LL);
    QCOMPARE(returns.findBySupplierId(second).size(), std::size_t(1));

    // The invoice lookup has to be as narrow as the supplier one, since it is
    // how a service finds what was given back against one invoice.
    const auto byPurchase = returns.findByPurchaseId(purchaseId);
    QCOMPARE(byPurchase.size(), std::size_t(2));
    QCOMPARE(returns.findByPurchaseId(999999).size(), std::size_t(0));
}

void DataLayerTest::supplier_returns_schema_exists()
{
    QSqlQuery query(m_db->handle());
    for (const QString& table :
         {QStringLiteral("supplier_returns"), QStringLiteral("supplier_return_items")}) {
        QVERIFY2(query.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'table' AND name = '%1'")
                                .arg(table)),
                 qPrintable(table));
        QVERIFY2(query.next(), qPrintable(table));
    }

    // Both indexes exist: one to list a supplier's returns newest first, one to
    // pull the lines of a return together.
    QVERIFY(query.exec(QStringLiteral("PRAGMA index_list(supplier_returns)")));
    QStringList returnIndexes;
    while (query.next()) {
        returnIndexes << query.value(1).toString();
    }
    QVERIFY(returnIndexes.contains(QStringLiteral("idx_supplier_returns_supplier")));

    QVERIFY(query.exec(QStringLiteral("PRAGMA index_list(supplier_return_items)")));
    QStringList itemIndexes;
    while (query.next()) {
        itemIndexes << query.value(1).toString();
    }
    QVERIFY(itemIndexes.contains(QStringLiteral("idx_supplier_return_items_return")));
}

void DataLayerTest::occasion_roundtrip()
{
    data::OccasionRepository occasions(*m_db);

    core::Occasion o;
    o.name = QStringLiteral("تخفيضات الصيف");
    o.startsAt = QStringLiteral("2026-06-01T00:00:00.000");
    o.endsAt = QStringLiteral("2026-08-31T23:59:59.999");
    o.icon = QStringLiteral("☀️");
    o.active = true;
    o.createdAt = data::nowIso();
    o.themeKey = QStringLiteral("summer");
    const int id = occasions.insert(o);
    QVERIFY2(id > 0, qPrintable(m_db->lastError()));

    const auto stored = occasions.findById(id);
    QVERIFY(stored.has_value());
    QCOMPARE(stored->id, id);
    QCOMPARE(stored->name, o.name);
    QCOMPARE(stored->startsAt, o.startsAt);
    QCOMPARE(stored->endsAt, o.endsAt);
    QCOMPARE(stored->icon, o.icon);
    QCOMPARE(stored->active, true);
    QCOMPARE(stored->createdAt, o.createdAt);
    QCOMPARE(stored->themeKey, o.themeKey);

    core::Occasion edited = *stored;
    edited.name = QStringLiteral("تخفيضات الخريف");
    edited.icon = QStringLiteral("🍂");
    edited.themeKey = QStringLiteral("autumn");
    QVERIFY(occasions.update(edited));
    const auto afterUpdate = occasions.findById(id);
    QVERIFY(afterUpdate.has_value());
    QCOMPARE(afterUpdate->name, QStringLiteral("تخفيضات الخريف"));
    QCOMPARE(afterUpdate->icon, QStringLiteral("🍂"));
    QCOMPARE(afterUpdate->themeKey, QStringLiteral("autumn"));

    // setActive is how an occasion is retired without losing its history, so the
    // two lists have to agree with each other about the row that was switched
    // off. Membership is checked rather than a list size, because this test file
    // shares one database and another test's occasion may already be in it.
    QVERIFY(occasions.setActive(id, false));
    QCOMPARE(occasions.findById(id)->active, false);
    QVERIFY(!containsOccasion(occasions.findActive(), id));

    QVERIFY(occasions.setActive(id, true));
    QVERIFY(containsOccasion(occasions.findActive(), id));
    QVERIFY(containsOccasion(occasions.findAll(), id));

    QVERIFY(occasions.remove(id));
    QVERIFY(!occasions.findById(id).has_value());

    // Removing a row that is already gone is not an error the caller can do
    // anything about, so the boolean reports that nothing was affected.
    QVERIFY(!occasions.remove(id));
}

void DataLayerTest::occasion_service_activate_deactivate()
{
    data::OccasionRepository occasions(*m_db);
    data::SettingRepository settings(*m_db);
    data::OccasionService service(*m_db, occasions, settings);

    const int id = occasions.insert(occasionFixture(QStringLiteral("رمضان")));
    QVERIFY(id > 0);

    const std::optional<core::Occasion> automatic = service.current();
    QVERIFY(automatic.has_value());
    QCOMPARE(automatic->id, id);

    QVERIFY(service.activate(id));
    QCOMPARE(service.mode(), QStringLiteral("manual"));
    const std::optional<core::Occasion> manual = service.current();
    QVERIFY(manual.has_value());
    QCOMPARE(manual->id, id);
    QCOMPARE(settings.value(QStringLiteral("active_occasion_id")).value_or(QString()),
             QString::number(id));

    QVERIFY(service.disable());
    QCOMPARE(service.mode(), QStringLiteral("disabled"));
    QVERIFY(!settings.value(QStringLiteral("active_occasion_id")).has_value());
    QVERIFY(!service.current().has_value());

    QVERIFY(service.setAutoMode());
    QCOMPARE(service.mode(), QStringLiteral("auto"));
    const std::optional<core::Occasion> backToAuto = service.current();
    QVERIFY(backToAuto.has_value());
    QCOMPARE(backToAuto->id, id);
}

void DataLayerTest::occasion_service_activate_reactivates_inactive()
{
    data::OccasionRepository occasions(*m_db);
    data::SettingRepository settings(*m_db);
    data::OccasionService service(*m_db, occasions, settings);

    const int id = occasions.insert(occasionFixture(QStringLiteral("مناسبة معطلة")));
    QVERIFY(id > 0);
    QVERIFY(occasions.setActive(id, false));
    QVERIFY(!occasions.findById(id)->active);

    QVERIFY2(service.activate(id),
             "activating an occasion that exists but is inactive must succeed");
    QCOMPARE(service.mode(), QStringLiteral("manual"));
    QVERIFY2(occasions.findById(id)->active, "activation must mark the occasion active");
    QCOMPARE(settings.value(QStringLiteral("active_occasion_id")).value_or(QString()),
             QString::number(id));
}

void DataLayerTest::occasion_mode_state_machine()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    data::Database db(work.filePath(QStringLiteral("occasion-mode.sqlite")));

    data::OccasionRepository occasions(db);
    data::SettingRepository settings(db);
    data::OccasionService service(db, occasions, settings);

    const QDate today = QDate::currentDate();
    const auto insertOccasion = [&occasions](const QString& name,
                                             const QDate& start,
                                             const QDate& end) {
        core::Occasion o;
        o.name = name;
        o.startsAt = start.toString(Qt::ISODate) + QStringLiteral("T00:00:00.000");
        o.endsAt = end.toString(Qt::ISODate) + QStringLiteral("T23:59:59.999");
        o.createdAt = data::nowIso();
        o.active = true;
        return occasions.insert(o);
    };

    const int autoId = insertOccasion(QStringLiteral("تلقائي"), today.addDays(-1), today.addDays(1));
    QVERIFY(autoId > 0);
    settings.set(QStringLiteral("occasion_mode"), QStringLiteral("auto"));
    const auto automatic = service.current();
    QVERIFY2(automatic.has_value(), "auto mode must follow the date window");
    QCOMPARE(automatic->id, autoId);

    const int manualId = insertOccasion(QStringLiteral("يدوي"), today.addDays(-30), today.addDays(-20));
    QVERIFY(manualId > 0);
    settings.set(QStringLiteral("active_occasion_id"), QString::number(manualId));
    settings.set(QStringLiteral("occasion_mode"), QStringLiteral("manual"));
    const auto manual = service.current();
    QVERIFY2(manual.has_value(), "manual mode must return the forced occasion");
    QCOMPARE(manual->id, manualId);

    settings.set(QStringLiteral("occasion_mode"), QStringLiteral("disabled"));
    QVERIFY2(!service.current().has_value(), "disabled mode must return no occasion");

    QVERIFY(service.setAutoMode());
    QCOMPARE(service.mode(), QStringLiteral("auto"));
    QVERIFY(service.current().has_value());
    QCOMPARE(service.current()->id, autoId);

    QVERIFY(service.activate(manualId));
    QCOMPARE(service.mode(), QStringLiteral("manual"));
    QVERIFY(service.current().has_value());
    QCOMPARE(service.current()->id, manualId);

    QVERIFY(service.disable());
    QCOMPARE(service.mode(), QStringLiteral("disabled"));
    QVERIFY(!service.current().has_value());
}

void DataLayerTest::occasion_current_uses_system_date_and_latest_start()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    data::Database db(work.filePath(QStringLiteral("occasion-current.sqlite")));
    {
        data::OccasionRepository occasions(db);
        data::SettingRepository settings(db);
        data::OccasionService service(db, occasions, settings);

        const QDate todayDate = QDate::currentDate();
        const QString today = todayDate.toString(Qt::ISODate);
        const QString yesterday = todayDate.addDays(-1).toString(Qt::ISODate);
        const QString tomorrow = todayDate.addDays(1).toString(Qt::ISODate);

        const auto insertOccasion = [&occasions](const QString& name,
                                                 const QString& startsAt,
                                                 const QString& endsAt) {
            core::Occasion o;
            o.name = name;
            o.startsAt = startsAt;
            o.endsAt = endsAt;
            o.active = true;
            o.createdAt = data::nowIso();
            return occasions.insert(o);
        };

        const int pastId = insertOccasion(QStringLiteral("past"),
                                          yesterday + QStringLiteral("T00:00:00.000"),
                                          yesterday + QStringLiteral("T23:59:59.999"));
        const int earlierId = insertOccasion(QStringLiteral("earlier"),
                                             today + QStringLiteral("T00:00:00.000"),
                                             today + QStringLiteral("T11:59:59.999"));
        const int laterId = insertOccasion(QStringLiteral("later"),
                                           today + QStringLiteral("T12:00:00.000"),
                                           today + QStringLiteral("T23:59:59.999"));
        const int futureId = insertOccasion(QStringLiteral("future"),
                                            tomorrow + QStringLiteral("T00:00:00.000"),
                                            tomorrow + QStringLiteral("T23:59:59.999"));
        QVERIFY(pastId > 0);
        QVERIFY(earlierId > 0);
        QVERIFY(laterId > 0);
        QVERIFY(futureId > 0);

        const std::optional<core::Occasion> current = service.current();
        QVERIFY(current.has_value());
        QCOMPARE(current->id, laterId);

        QVERIFY(service.activate(earlierId));
        const std::optional<core::Occasion> manual = service.current();
        QVERIFY(manual.has_value());
        QCOMPARE(manual->id, earlierId);

        QVERIFY(service.disable());
        QVERIFY(!service.current().has_value());

        QVERIFY(service.activate(pastId));
        const std::optional<core::Occasion> forcedPast = service.current();
        QVERIFY(forcedPast.has_value());
        QCOMPARE(forcedPast->id, pastId);

        QVERIFY(service.setAutoMode());
        const std::optional<core::Occasion> backToAuto = service.current();
        QVERIFY(backToAuto.has_value());
        QCOMPARE(backToAuto->id, laterId);
    }
}

void DataLayerTest::hijri_calendar_known_dates_and_ranges()
{
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 3, 10)), QString());
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 3, 11)), QStringLiteral("ramadan"));
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 4, 9)), QStringLiteral("ramadan"));
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 4, 10)), QStringLiteral("fitr"));
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 4, 11)), QString());
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 6, 16)), QString());
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 6, 17)), QStringLiteral("adha"));
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 6, 20)), QStringLiteral("adha"));
    QCOMPARE(core::getCurrentHijriOccasion(QDate(2024, 6, 21)), QString());

    QCOMPARE(core::hijriOccasionStart(1445, QStringLiteral("ramadan")).value_or(QDate()),
             QDate(2024, 3, 11));
    QCOMPARE(core::hijriOccasionEnd(1445, QStringLiteral("ramadan")).value_or(QDate()),
             QDate(2024, 4, 9));
    QCOMPARE(core::hijriOccasionStart(1445, QStringLiteral("fitr")).value_or(QDate()),
             QDate(2024, 4, 10));
    QCOMPARE(core::hijriOccasionEnd(1445, QStringLiteral("fitr")).value_or(QDate()),
             QDate(2024, 4, 10));
    QCOMPARE(core::hijriOccasionStart(1445, QStringLiteral("adha")).value_or(QDate()),
             QDate(2024, 6, 17));
    QCOMPARE(core::hijriOccasionEnd(1445, QStringLiteral("adha")).value_or(QDate()),
             QDate(2024, 6, 20));
    QVERIFY(!core::hijriOccasionStart(1445, QStringLiteral("unknown")).has_value());
    QVERIFY(!core::hijriOccasionEnd(1445, QStringLiteral("unknown")).has_value());
}

void DataLayerTest::occasion_service_auto_uses_hijri_calendar()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    {
        data::Database db(work.filePath(QStringLiteral("occasion-hijri.sqlite")));
        data::OccasionRepository occasions(db);
        data::SettingRepository settings(db);
        data::OccasionService service(db, occasions, settings);
        settings.set(QStringLiteral("occasion_mode"), QStringLiteral("auto"));

        const auto insertThemed = [&occasions](const QString& key) {
            core::Occasion o;
            o.name = key;
            o.startsAt = QStringLiteral("2020-01-01T00:00:00.000");
            o.endsAt = QStringLiteral("2020-01-31T23:59:59.999");
            o.active = true;
            o.createdAt = data::nowIso();
            o.themeKey = key;
            return occasions.insert(o);
        };

        const int ramadanId = insertThemed(QStringLiteral("ramadan"));
        const int fitrId = insertThemed(QStringLiteral("fitr"));
        const int adhaId = insertThemed(QStringLiteral("adha"));
        QVERIFY(ramadanId > 0);
        QVERIFY(fitrId > 0);
        QVERIFY(adhaId > 0);

        QCOMPARE(service.mode(), QStringLiteral("auto"));
        const std::optional<core::Occasion> onRamadan = service.current(QDate(2024, 3, 11));
        QVERIFY2(onRamadan.has_value(), "auto mode must follow the Hijri calendar");
        QCOMPARE(onRamadan->id, ramadanId);

        const std::optional<core::Occasion> onFitr = service.current(QDate(2024, 4, 10));
        QVERIFY2(onFitr.has_value(), "auto mode must find Eid al-Fitr");
        QCOMPARE(onFitr->id, fitrId);

        const std::optional<core::Occasion> onAdha = service.current(QDate(2024, 6, 17));
        QVERIFY2(onAdha.has_value(), "auto mode must find Eid al-Adha");
        QCOMPARE(onAdha->id, adhaId);

        QVERIFY(!service.current(QDate(2024, 4, 11)).has_value());
    }
}

void DataLayerTest::occasion_offer_schema_v17_exists()
{
    QSqlQuery columns(m_db->handle());
    QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(occasions)")));
    bool hasThemeKey = false;
    while (columns.next()) {
        if (columns.value(1).toString() != QLatin1StringView("theme_key")) {
            continue;
        }
        hasThemeKey = true;
        QCOMPARE(columns.value(2).toString(), QLatin1StringView("TEXT"));
        QCOMPARE(columns.value(3).toInt(), 0);
    }
    QVERIFY2(hasThemeKey, "missing occasions.theme_key");

    QSqlQuery tables(m_db->handle());
    QVERIFY(tables.exec(QStringLiteral(
        "SELECT name FROM sqlite_master WHERE type='table' AND name='occasion_offers'")));
    QVERIFY2(tables.next(), "missing occasion_offers table");

    QSqlQuery offerColumns(m_db->handle());
    QVERIFY(offerColumns.exec(QStringLiteral("PRAGMA table_info(occasion_offers)")));
    QMap<QString, QString> types;
    QMap<QString, int> notNull;
    while (offerColumns.next()) {
        const QString name = offerColumns.value(1).toString();
        types.insert(name, offerColumns.value(2).toString());
        notNull.insert(name, offerColumns.value(3).toInt());
    }
    QCOMPARE(types.value(QStringLiteral("id")), QLatin1StringView("INTEGER"));
    QCOMPARE(types.value(QStringLiteral("occasion_id")), QLatin1StringView("INTEGER"));
    QCOMPARE(notNull.value(QStringLiteral("occasion_id")), 1);
    QCOMPARE(types.value(QStringLiteral("product_id")), QLatin1StringView("INTEGER"));
    QCOMPARE(notNull.value(QStringLiteral("product_id")), 1);
    QCOMPARE(types.value(QStringLiteral("offer_price_cents")), QLatin1StringView("INTEGER"));
    QCOMPARE(notNull.value(QStringLiteral("offer_price_cents")), 0);
    QCOMPARE(types.value(QStringLiteral("discount_percent")), QLatin1StringView("INTEGER"));
    QCOMPARE(notNull.value(QStringLiteral("discount_percent")), 0);
    QCOMPARE(types.value(QStringLiteral("bonus_pieces")), QLatin1StringView("INTEGER"));
    QCOMPARE(notNull.value(QStringLiteral("bonus_pieces")), 0);
    QCOMPARE(data::readSchemaVersion(m_db->handle()), data::kSchemaVersion);
}

void DataLayerTest::occasion_offer_repository_roundtrip()
{
    data::OccasionRepository occasions(*m_db);
    data::ProductRepository products(*m_db);
    data::OccasionOfferRepository offers(*m_db);

    const int occasionId = occasions.insert(occasionFixture(QStringLiteral("عرض المتجر")));
    QVERIFY(occasionId > 0);

    core::Product product;
    product.barcode = QStringLiteral("6130000000999");
    product.name = QStringLiteral("منتج العرض");
    product.costPriceCents = 500;
    product.salePriceCents = 1200;
    const int productId = products.save(product);
    QVERIFY2(productId > 0, qPrintable(m_db->lastError()));

    core::OccasionOffer offer;
    offer.occasionId = occasionId;
    offer.productId = productId;
    offer.offerPriceCents = 900;
    offer.discountPercent = 25;
    offer.bonusPieces = 2;
    const int offerId = offers.insert(offer);
    QVERIFY2(offerId > 0, qPrintable(m_db->lastError()));

    const QVector<core::OccasionOffer> stored = offers.findByOccasionId(occasionId);
    QCOMPARE(stored.size(), 1);
    const core::OccasionOffer& read = stored.first();
    QCOMPARE(read.id, offerId);
    QCOMPARE(read.occasionId, occasionId);
    QCOMPARE(read.productId, productId);
    QCOMPARE(read.offerPriceCents.value_or(0), 900LL);
    QCOMPARE(read.discountPercent.value_or(0), 25LL);
    QCOMPARE(read.bonusPieces, 2LL);

    QVERIFY(offers.remove(offerId));
    QVERIFY(offers.findByOccasionId(occasionId).isEmpty());
}

void DataLayerTest::occasion_offer_price_overrides_sale_price()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    data::Database db(work.filePath(QStringLiteral("occasion-offer-price.sqlite")));

    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("611000000001");
    product.name = QStringLiteral("حليب");
    product.salePriceCents = 10000;
    product.costPriceCents = 6000;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 20, QStringLiteral("purchase"));

    data::OccasionRepository occasions(db);
    const int occasionId = occasions.insert(occasionFixture(QStringLiteral("عرض السعر")));
    QVERIFY(occasionId > 0);

    QSqlQuery offer(db.handle());
    QVERIFY(offer.prepare(QStringLiteral(
        "INSERT INTO occasion_offers (occasion_id, product_id, offer_price_cents, discount_percent, "
        "bonus_pieces) VALUES (?, ?, ?, ?, ?)")));
    offer.addBindValue(occasionId);
    offer.addBindValue(productId);
    offer.addBindValue(7000);
    offer.addBindValue(QVariant());
    offer.addBindValue(QVariant());
    QVERIFY2(offer.exec(), qPrintable(db.lastError()));
    offer.finish();

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitPriceCents = 10000;
    item.unitKind = QStringLiteral("piece");

    data::SaleService service(db);
    const data::SaleRecordResult result = service.recordSale({item}, sessionId, QStringLiteral("TEST"),
                                                             /*allowOversold=*/false);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.totalCents, 7000LL);

    QSqlQuery row(db.handle());
    QVERIFY(row.exec(QStringLiteral("SELECT unit_price_cents FROM sale_items")));
    QVERIFY(row.next());
    QCOMPARE(row.value(0).toLongLong(), 7000LL);
    row.finish();
}

void DataLayerTest::occasion_offer_discount_percent_applies_to_sale_price()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    data::Database db(work.filePath(QStringLiteral("occasion-offer-discount.sqlite")));

    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("611000000002");
    product.name = QStringLiteral("زيت");
    product.salePriceCents = 10000;
    product.costPriceCents = 6000;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 20, QStringLiteral("purchase"));

    data::OccasionRepository occasions(db);
    const int occasionId = occasions.insert(occasionFixture(QStringLiteral("خصم 25")));
    QVERIFY(occasionId > 0);

    QSqlQuery offer(db.handle());
    QVERIFY(offer.prepare(QStringLiteral(
        "INSERT INTO occasion_offers (occasion_id, product_id, offer_price_cents, discount_percent, "
        "bonus_pieces) VALUES (?, ?, ?, ?, ?)")));
    offer.addBindValue(occasionId);
    offer.addBindValue(productId);
    offer.addBindValue(QVariant());
    offer.addBindValue(25);
    offer.addBindValue(QVariant());
    QVERIFY2(offer.exec(), qPrintable(db.lastError()));
    offer.finish();

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitPriceCents = 10000;
    item.unitKind = QStringLiteral("piece");

    data::SaleService service(db);
    const data::SaleRecordResult result = service.recordSale({item}, sessionId, QStringLiteral("TEST"),
                                                             /*allowOversold=*/false);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.totalCents, 7500LL);

    QSqlQuery row(db.handle());
    QVERIFY(row.exec(QStringLiteral("SELECT unit_price_cents FROM sale_items")));
    QVERIFY(row.next());
    QCOMPARE(row.value(0).toLongLong(), 7500LL);
    row.finish();
}

void DataLayerTest::occasion_offer_bonus_pieces_increase_pieces_consumed()
{
    QTemporaryDir work;
    QVERIFY(work.isValid());
    data::Database db(work.filePath(QStringLiteral("occasion-offer-bonus.sqlite")));

    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("611000000003");
    product.name = QStringLiteral("شاي");
    product.salePriceCents = 10000;
    product.costPriceCents = 6000;
    product.piecesPerPackage = 12;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 40, QStringLiteral("purchase"));

    data::OccasionRepository occasions(db);
    const int occasionId = occasions.insert(occasionFixture(QStringLiteral("عرض الهدية")));
    QVERIFY(occasionId > 0);

    QSqlQuery offer(db.handle());
    QVERIFY(offer.prepare(QStringLiteral(
        "INSERT INTO occasion_offers (occasion_id, product_id, offer_price_cents, discount_percent, "
        "bonus_pieces) VALUES (?, ?, ?, ?, ?)")));
    offer.addBindValue(occasionId);
    offer.addBindValue(productId);
    offer.addBindValue(QVariant());
    offer.addBindValue(QVariant());
    offer.addBindValue(2);
    QVERIFY2(offer.exec(), qPrintable(db.lastError()));
    offer.finish();

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitPriceCents = 120000;
    item.unitKind = QStringLiteral("package");

    data::SaleService service(db);
    const data::SaleRecordResult result = service.recordSale({item}, sessionId, QStringLiteral("TEST"),
                                                             /*allowOversold=*/false);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.totalCents, 120000LL);

    QSqlQuery row(db.handle());
    QVERIFY(row.exec(QStringLiteral("SELECT quantity, pieces_consumed FROM sale_items")));
    QVERIFY(row.next());
    QCOMPARE(row.value(0).toLongLong(), 1LL);
    QCOMPARE(row.value(1).toLongLong(), 14LL);
    row.finish();
}

void DataLayerTest::findBetween_includes_boundary_days()
{
    data::PurchaseRepository purchases(*m_db);
    data::SupplierRepository suppliers(*m_db);
    const int supplierId = addSupplierForPayments(suppliers, QStringLiteral("مورد نطاق"));
    QVERIFY(supplierId > 0);

    // The invoice sits in the middle of the day being asked about, which is the
    // case that goes missing: the stored value is a full timestamp, and a bound
    // left as the bare date "2026-03-31" sorts before "2026-03-31T14:00:00.000",
    // so an inclusive "<=" against it would drop this row.
    core::Purchase purchase;
    purchase.supplierId = supplierId;
    purchase.invoiceNumber = QStringLiteral("");
    purchase.note = QStringLiteral("");
    purchase.purchasedAt = QStringLiteral("2026-03-31T14:00:00.000");
    purchase.createdAt = purchase.purchasedAt;
    purchase.subtotalCents = 1000;
    purchase.totalCents = 1000;
    const int boundaryId = purchases.insert(purchase);
    QVERIFY2(boundaryId > 0, qPrintable(m_db->lastError()));

    // The first moment of the next day, which a bare upper bound must not reach.
    core::Purchase nextDay = purchase;
    nextDay.invoiceNumber = QStringLiteral("BW-2");
    nextDay.purchasedAt = QStringLiteral("2026-04-01T00:00:00.000");
    nextDay.createdAt = nextDay.purchasedAt;
    const int nextDayId = purchases.insert(nextDay);
    QVERIFY2(nextDayId > 0, qPrintable(m_db->lastError()));

    // A single day named without any time, which is how an operator types it.
    const QVector<core::Purchase> sameDay =
        purchases.findBetween(QStringLiteral("2026-03-31"), QStringLiteral("2026-03-31"));
    QCOMPARE(sameDay.size(), 1);
    QCOMPARE(sameDay.first().id, boundaryId);
    QCOMPARE(sameDay.first().purchasedAt, QStringLiteral("2026-03-31T14:00:00.000"));

    // The first moment of the following day is outside it, so widening the upper
    // bound has not turned the range into "from here on".
    const QVector<core::Purchase> firstOfApril =
        purchases.findBetween(QStringLiteral("2026-04-01"), QStringLiteral("2026-04-01"));
    QCOMPARE(firstOfApril.size(), 1);
    QCOMPARE(firstOfApril.first().id, nextDayId);

    // A range whose ends already carry a time is left exactly as it was given,
    // so an explicit instant still means that instant.
    const QVector<core::Purchase> narrow = purchases.findBetween(QStringLiteral("2026-03-31T13:00:00.000"),
                                                                 QStringLiteral("2026-03-31T15:00:00.000"));
    QCOMPARE(narrow.size(), 1);
    QCOMPARE(narrow.first().id, boundaryId);

    // And the very first moment of the day is not excluded by its own day bound.
    core::Purchase firstMoment = purchase;
    firstMoment.invoiceNumber = QStringLiteral("BW-3");
    firstMoment.purchasedAt = QStringLiteral("2026-03-31T00:00:00.000");
    firstMoment.createdAt = firstMoment.purchasedAt;
    const int firstMomentId = purchases.insert(firstMoment);
    QVERIFY2(firstMomentId > 0, qPrintable(m_db->lastError()));

    const QVector<core::Purchase> wholeDay =
        purchases.findBetween(QStringLiteral("2026-03-31"), QStringLiteral("2026-03-31"));
    QCOMPARE(wholeDay.size(), 2);
    QCOMPARE(wholeDay.first().id, firstMomentId);
    QCOMPARE(wholeDay.last().id, boundaryId);
}

// Every movement written through the cash drawer must carry a reference to its
// originating document. This test exercises every code path that writes to the
// drawer and asserts the correct ref_type/ref_id are present.
void DataLayerTest::cash_movements_carry_correct_reference()
{
    data::Database db(m_dir.filePath(QStringLiteral("cash_refs.sqlite")));
    const int sessionId = data::CashSessionRepository(db).open(100000);
    QVERIFY(sessionId > 0);

    // --- Sale (money in) ---
    core::Product product;
    product.name = QStringLiteral("شاي");
    product.salePriceCents = 12000;
    product.costPriceCents = 9500;
    data::ProductRepository products(db);
    const int productId = products.save(product);
    products.adjustStock(productId, 10, QStringLiteral("opening"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitPriceCents = 12000;
    data::SaleService saleSvc(db);
    const auto saleResult = saleSvc.recordSale({item}, sessionId, QStringLiteral("dev"), false);
    QVERIFY2(saleResult.ok, qPrintable(saleResult.error));
    const int saleId = saleResult.saleId;
    const auto saleReversal = saleSvc.reverseSale(saleId, sessionId);
    QVERIFY2(saleReversal.ok, qPrintable(saleReversal.error));

    // --- Customer payment (money in) ---
    core::Customer customer;
    customer.name = QStringLiteral("عميل");
    data::CustomerRepository customers(db);
    const int customerId = customers.save(customer);
    data::PaymentService paySvc(db);
    const auto customerPayment = paySvc.recordCustomerPayment(customerId, 5000, sessionId, QString());
    QVERIFY2(customerPayment.ok, qPrintable(customerPayment.error));

    // --- Expense (money out) ---
    data::CashEntryService cash(db);
    const auto expense = cash.recordExpense(QStringLiteral("كهرباء"), 1500, sessionId);
    QVERIFY2(expense.ok, qPrintable(expense.error));

    // --- Owner drawing (money out) ---
    const auto drawing = cash.recordDrawing(QStringLiteral("سحب"), 2000, sessionId);
    QVERIFY2(drawing.ok, qPrintable(drawing.error));

    // --- Supplier payment (money out) ---
    data::SupplierRepository suppliers(db);
    core::Supplier supplier;
    supplier.name = QStringLiteral("مورد");
    const int supplierId = suppliers.save(supplier);
    data::PurchaseRepository purchases(db);
    core::Purchase purchase;
    purchase.supplierId = supplierId;
    purchase.invoiceNumber = QStringLiteral("");
    purchase.note = QStringLiteral("");
    purchase.purchasedAt = QStringLiteral("2026-01-01T10:00:00.000");
    purchase.subtotalCents = 10000;
    purchase.vatCents = 0;
    purchase.totalCents = 10000;
    purchase.paidCents = 5000;
    purchase.method = core::SupplierPaymentMethod::Cash;
    purchase.addToStock = false;
    data::SupplierPaymentRepository spRepo(db);
    data::SupplierPaymentService spSvc(db, spRepo, suppliers, purchases);
    const auto spResult = spSvc.recordPayment(supplierId, std::nullopt, 5000, data::nowIso(), QString(),
                                              core::SupplierPaymentMethod::Cash, sessionId);
    QVERIFY2(spResult.ok, qPrintable(spResult.error));
    const int spPaymentId = spResult.paymentId;

    // --- Supplier payment reversal (money in) ---
    QVERIFY(spSvc.reversePayment(spPaymentId, sessionId).ok);

    // --- Refund (money out) ---
    const int paymentId2 = paySvc.recordCustomerPayment(customerId, 5000, sessionId, QString()).paymentId;
    QVERIFY(paySvc.refundCustomerPayment(paymentId2, sessionId, QString()).ok);

    // Now check every movement has the right ref_type/ref_id
    data::CashMovementRepository movements(db);
    const auto rows = movements.findBySessionId(sessionId);

    struct ExpectedCashMovement {
        QString type;
        QString refType;
        int refId;
    };
    QList<ExpectedCashMovement> expected = {
        // Sale and its refund both point to the original sale.
        {core::cashMovementType::kSale, QStringLiteral("sale"), saleId},
        {core::cashMovementType::kRefund, QStringLiteral("sale"), saleId},
        // Each customer payment points to its own payment row; the refund points to paymentId2.
        {core::cashMovementType::kCustomerPayment, QStringLiteral("payment"), customerPayment.paymentId},
        {core::cashMovementType::kCustomerPayment, QStringLiteral("payment"), paymentId2},
        {core::cashMovementType::kRefund, QStringLiteral("payment"), paymentId2},
        // Expense, drawing, supplier payment, and its reversal retain their document references.
        {core::cashMovementType::kExpense, QStringLiteral("expense"), expense.entryId},
        {core::cashMovementType::kDrawing, QStringLiteral("owner_drawing"), drawing.entryId},
        {core::cashMovementType::kSupplierPayment, QStringLiteral("supplier_payment"), spPaymentId},
        {core::cashMovementType::kSupplierPaymentReversal, QStringLiteral("supplier_payment"), spPaymentId},
    };
    const std::size_t expectedMovementCount = static_cast<std::size_t>(expected.size());

    for (const auto& movement : rows) {
        qsizetype matchedIndex = -1;
        for (qsizetype expectedIndex = 0; expectedIndex < expected.size(); ++expectedIndex) {
            const ExpectedCashMovement& candidate = expected.at(expectedIndex);
            if (candidate.type == movement.type && candidate.refType == movement.refType
                && candidate.refId == movement.refId) {
                matchedIndex = expectedIndex;
                break;
            }
        }
        QVERIFY2(matchedIndex >= 0,
                 qPrintable(QStringLiteral("Unexpected movement type=%1 refType=%2 refId=%3")
                                .arg(movement.type, movement.refType)
                                .arg(movement.refId)));
        expected.removeAt(matchedIndex);
        QVERIFY2(movement.refId > 0,
                 qPrintable(QStringLiteral("Movement %1 type %2 has ref_id <= 0")
                                .arg(movement.id)
                                .arg(movement.type)));
    }
    QCOMPARE(static_cast<std::size_t>(rows.size()), expectedMovementCount);
    QVERIFY2(expected.isEmpty(), qPrintable(QStringLiteral("%1 expected cash movement(s) missing")
                                                .arg(expected.size())));

    const QList<QPair<QString, int>> reversalReferences = {
        {QStringLiteral("sale"), saleId},
        {QStringLiteral("supplier_payment"), spPaymentId},
        {QStringLiteral("payment"), paymentId2},
    };
    for (const auto& reference : reversalReferences) {
        QSqlQuery netQuery(db.handle());
        netQuery.prepare(QStringLiteral(
            "SELECT COALESCE(SUM(amount_cents), 0) FROM cash_movements "
            "WHERE ref_type = ? AND ref_id = ?"));
        netQuery.addBindValue(reference.first);
        netQuery.addBindValue(reference.second);
        QVERIFY2(netQuery.exec(), qPrintable(netQuery.lastError().text()));
        QVERIFY(netQuery.next());
        QCOMPARE(netQuery.value(0).toLongLong(), 0LL);
    }

    QString helperError;
    QVERIFY(!data::cashDrawer::recordMoneyIn(db, sessionId, QStringLiteral("invalid"), 100,
                                       QString(), QStringLiteral("test"), QString(), 0,
                                       &helperError).has_value());
    QVERIFY(!helperError.isEmpty());
}

// The close-time validation detects violations and reports them without blocking.
void DataLayerTest::close_validation_detects_violations()
{
    data::Database db(m_dir.filePath(QStringLiteral("close_violations.sqlite")));
    const int sessionId = data::CashSessionRepository(db).open(100000);
    QVERIFY(sessionId > 0);

    // Insert a movement without a reference (simulating old data or a bug)
    QSqlQuery q(db.handle());
    QVERIFY(q.exec(QStringLiteral(
        "INSERT INTO cash_movements (session_id, type, amount_cents, created_at, note) "
        "VALUES (%1, 'expense', -1000, datetime('now'), 'unreferenced')").arg(sessionId)));

    data::CashSessionRepository sessions(db);
    const auto violations = sessions.validateForClose(sessionId);

    // Should detect the unreferenced movement
    bool foundUnreferenced = false;
    for (const auto& v : violations) {
        if (v.entityType == QStringLiteral("movement") && v.description.contains(QStringLiteral("بدون مرجع"))) {
            foundUnreferenced = true;
            break;
        }
    }
    QVERIFY2(foundUnreferenced, "Validation should detect unreferenced movement");

    // The list should not be empty
    QVERIFY(!violations.isEmpty());

    QCOMPARE(sessions.unreferencedMovementCount(sessionId), 1);

    data::SaleRepository sales(db);
    core::Sale sale;
    sale.createdAt = QDateTime::currentDateTime();
    sale.totalCents = 5000;
    const int saleId = sales.insert(sale);
    QVERIFY(saleId > 0);
    const auto withMissingSaleMovement = sessions.validateForClose(sessionId);
    bool foundMissingSale = false;
    for (const auto& v : withMissingSaleMovement) {
        if (v.entityType == QStringLiteral("sale") && v.entityId == saleId) {
            foundMissingSale = true;
        }
    }
    QVERIFY(foundMissingSale);
}

void DataLayerTest::cash_reference_migration_keeps_legacy_null_and_adds_index()
{
    const QString path = m_dir.filePath(QStringLiteral("cash_ref_migration.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("cash_ref_legacy_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE cash_sessions (id INTEGER PRIMARY KEY, opened_at TEXT NOT NULL, "
            "opening_float_cents INTEGER NOT NULL, closed_at TEXT, closing_counted_cents INTEGER, "
            "expected_cents INTEGER, variance_cents INTEGER, status TEXT NOT NULL DEFAULT 'open')")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE cash_movements (id INTEGER PRIMARY KEY, session_id INTEGER NOT NULL, "
            "type TEXT NOT NULL, amount_cents INTEGER NOT NULL, created_at TEXT NOT NULL, "
            "note TEXT NOT NULL DEFAULT '')")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO cash_sessions VALUES (1, '2026-10-01T00:00:00.000', 1000, NULL, NULL, NULL, NULL, 'open')")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO cash_movements VALUES (1, 1, 'expense', -100, '2026-10-01T00:00:00.000', 'legacy note')")));
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 8")));
        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    {
        QSqlDatabase migratedDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        migratedDb.setDatabaseName(path);
        QVERIFY(migratedDb.open());
        data::runSchemaMigrations(migratedDb);

        QSqlQuery legacy(migratedDb);
        QVERIFY(legacy.exec(QStringLiteral("SELECT ref_type, ref_id FROM cash_movements WHERE id = 1")));
        QVERIFY(legacy.next());
        QVERIFY(legacy.value(0).isNull());
        QVERIFY(legacy.value(1).isNull());

        QSqlQuery index(migratedDb);
        QVERIFY(index.exec(QStringLiteral("PRAGMA index_info(idx_cash_movements_reference)")));
        QStringList indexedColumns;
        while (index.next()) {
            indexedColumns.push_back(index.value(2).toString());
        }
        QCOMPARE(indexedColumns, (QStringList{QStringLiteral("ref_type"), QStringLiteral("ref_id")}));
        migratedDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

void DataLayerTest::invalid_outbox_payload_is_permanently_failed_with_error()
{
    data::Database db(m_dir.filePath(QStringLiteral("invalid_outbox.sqlite")));
    core::SyncOperation op;
    op.opId = 1;
    op.type = core::SyncOpType::CustomerPayment;
    op.entityId = 1;
    op.amountCents = 100;
    data::SyncOutboxRepository outbox(db);
    const int id = outbox.enqueue(op);
    QVERIFY(id > 0);

    QSqlQuery corrupt(db.handle());
    corrupt.prepare(QStringLiteral("UPDATE sync_outbox SET op_json = ? WHERE id = ?"));
    corrupt.addBindValue(QStringLiteral(
        "{\"opId\":1,\"type\":2,\"entityId\":1,\"amountCents\":100.7}"));
    corrupt.addBindValue(id);
    QVERIFY(corrupt.exec());

    QVERIFY(outbox.findPending(10).empty());
    QCOMPARE(outbox.countPending(), 0);
    const auto failed = outbox.findById(id);
    QVERIFY(failed.has_value());
    QCOMPARE(failed->status, core::SyncOutboxStatus::PermanentFailed);
    QVERIFY2(failed->lastError.contains(QStringLiteral("fractional")), qPrintable(failed->lastError));
}

// A shop that upgrades arrives at this build with rows already in its ledgers and
// no receipt number on any of them. The migration gives every one of them a number
// in the order it was written, from one counter shared by both ledgers, and seeds
// that counter so the next sale continues the sequence rather than restarting it.
void DataLayerTest::receipt_number_migration_adds_columns_and_backfills()
{
    const QString path = m_dir.filePath(QStringLiteral("receipt_number_migration.sqlite"));
    QFile::remove(path);
    const QString connectionName = QStringLiteral("receipt_number_migration_test");
    {
        QSqlDatabase legacyDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        legacyDb.setDatabaseName(path);
        QVERIFY(legacyDb.open());
        QSqlQuery legacy(legacyDb);
        // Both ledgers as they were before numbering: no receipt_number on either,
        // and no customer_id on sales.
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE sales (id INTEGER PRIMARY KEY AUTOINCREMENT, created_at TEXT NOT NULL, "
            "total_cents INTEGER NOT NULL, adjustment_cents INTEGER NOT NULL DEFAULT 0, "
            "device_id TEXT NOT NULL, oversold INTEGER NOT NULL DEFAULT 0, "
            "reversed_sale_id INTEGER NOT NULL DEFAULT 0, occasion_id INTEGER)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE customer_transactions (id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "customer_id INTEGER NOT NULL, amount_cents INTEGER NOT NULL, "
            "adjustment_cents INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL, "
            "reversed_transaction_id INTEGER NOT NULL DEFAULT 0)")));
        // The migration seeds a defaulted setting, so the table has to be there.
        QVERIFY(legacy.exec(QStringLiteral(
            "CREATE TABLE settings (id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "key TEXT UNIQUE NOT NULL, value TEXT NOT NULL)")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO sales (created_at, total_cents, device_id) VALUES "
            "('2026-01-02T10:00:00.000', 900, 'dev'), "
            "('2026-01-02T11:00:00.000', 900, 'dev'), "
            "('2026-01-02T12:00:00.000', 900, 'dev')")));
        QVERIFY(legacy.exec(QStringLiteral(
            "INSERT INTO customer_transactions (customer_id, amount_cents, created_at) VALUES "
            "(1, 900, '2026-01-02T13:00:00.000'), "
            "(1, 900, '2026-01-02T14:00:00.000')")));
        // One below this build, so exactly the numbering migration is pending.
        QVERIFY(legacy.exec(QStringLiteral("PRAGMA user_version = 14")));
        legacyDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    QStringList firstSales;
    QStringList firstCredit;
    int seededLastNumber = -1;
    {
        QSqlDatabase migratedDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        migratedDb.setDatabaseName(path);
        QVERIFY(migratedDb.open());

        const auto columnsOf = [&migratedDb](const QString& table) {
            QStringList columns;
            QSqlQuery info(migratedDb);
            if (!info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
                return columns;
            }
            while (info.next()) {
                columns << info.value(1).toString();
            }
            return columns;
        };

        data::runSchemaMigrations(migratedDb);

        const QStringList saleColumns = columnsOf(QStringLiteral("sales"));
        QVERIFY2(saleColumns.contains(QStringLiteral("receipt_number")),
                 "sales.receipt_number was not added");
        QVERIFY2(saleColumns.contains(QStringLiteral("customer_id")),
                 "sales.customer_id was not added");
        QVERIFY2(columnsOf(QStringLiteral("customer_transactions"))
                     .contains(QStringLiteral("receipt_number")),
                 "customer_transactions.receipt_number was not added");

        // The three cash sales in the order they were written.
        QSqlQuery sales(migratedDb);
        QVERIFY(sales.exec(QStringLiteral(
            "SELECT receipt_number FROM sales ORDER BY created_at ASC, id ASC")));
        while (sales.next()) {
            firstSales << sales.value(0).toString();
        }
        // Then the two credit sales, continuing the same counter.
        QSqlQuery credit(migratedDb);
        QVERIFY(credit.exec(QStringLiteral(
            "SELECT receipt_number FROM customer_transactions ORDER BY created_at ASC, id ASC")));
        while (credit.next()) {
            firstCredit << credit.value(0).toString();
        }

        QSqlQuery sequence(migratedDb);
        QVERIFY(sequence.exec(QStringLiteral("SELECT last_number FROM receipt_sequences WHERE year = 2026")));
        QVERIFY(sequence.next());
        seededLastNumber = sequence.value(0).toInt();

        // The migration is idempotent: run again and the numbers are untouched.
        data::runSchemaMigrations(migratedDb);
        QStringList secondSales;
        QSqlQuery again(migratedDb);
        QVERIFY(again.exec(QStringLiteral(
            "SELECT receipt_number FROM sales ORDER BY created_at ASC, id ASC")));
        while (again.next()) {
            secondSales << again.value(0).toString();
        }
        QCOMPARE(secondSales, firstSales);

        migratedDb.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    QCOMPARE(firstSales,
             (QStringList{QStringLiteral("A-2026-0001"), QStringLiteral("A-2026-0002"),
                          QStringLiteral("A-2026-0003")}));
    // One shared counter across both ledgers: the credit rows follow the cash ones.
    QCOMPARE(firstCredit,
             (QStringList{QStringLiteral("A-2026-0004"), QStringLiteral("A-2026-0005")}));
    QCOMPARE(seededLastNumber, 5);
}

// Minting is sequential within a year, and the counter records the highest number
// issued so the sequence survives a restart.
void DataLayerTest::receipt_number_mints_sequentially_within_a_year()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("receipt_mint_within_year.sqlite")));
    QVERIFY(f.sessionId > 0);

    data::SaleService sales(f.db);
    for (int i = 0; i < 3; ++i) {
        const data::SaleRecordResult recorded =
            sales.recordSale({f.one()}, f.sessionId, QStringLiteral("dev"), /*allowOversold=*/false);
        QVERIFY2(recorded.ok, qPrintable(recorded.error));
    }

    const int year = QDate::currentDate().year();
    QStringList numbers;
    QSqlQuery query(f.db.handle());
    QVERIFY(query.exec(QStringLiteral("SELECT receipt_number FROM sales ORDER BY id ASC")));
    while (query.next()) {
        numbers << query.value(0).toString();
    }
    QCOMPARE(numbers,
             (QStringList{QStringLiteral("A-%1-0001").arg(year),
                          QStringLiteral("A-%1-0002").arg(year),
                          QStringLiteral("A-%1-0003").arg(year)}));

    QSqlQuery sequence(f.db.handle());
    QVERIFY(sequence.exec(
        QStringLiteral("SELECT last_number FROM receipt_sequences WHERE year = %1").arg(year)));
    QVERIFY(sequence.next());
    QCOMPARE(sequence.value(0).toInt(), 3);
}

// Cash and credit draw on the same counter: the paper a customer holds does not
// say which ledger the sale went to.
void DataLayerTest::receipt_number_shared_between_cash_and_credit()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("receipt_shared_sequence.sqlite")));
    QVERIFY(f.sessionId > 0);

    core::Customer customer;
    customer.name = QStringLiteral("زبون-تسلسل");
    data::CustomerRepository customers(f.db);
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    data::SaleService sales(f.db);
    QVERIFY2(sales.recordSale({f.one()}, f.sessionId, QStringLiteral("dev"), false).ok,
             "the first cash sale did not record");
    QVERIFY2(sales.recordCustomerDebt(customerId, {f.one()}, QStringLiteral("dev"), false).ok,
             "the credit sale did not record");
    QVERIFY2(sales.recordSale({f.one()}, f.sessionId, QStringLiteral("dev"), false).ok,
             "the second cash sale did not record");

    const int year = QDate::currentDate().year();
    const QString prefix = QStringLiteral("A-%1-").arg(year);

    QStringList cashNumbers;
    QSqlQuery cash(f.db.handle());
    QVERIFY(cash.exec(QStringLiteral("SELECT receipt_number FROM sales ORDER BY id ASC")));
    while (cash.next()) {
        cashNumbers << cash.value(0).toString();
    }
    QCOMPARE(cashNumbers,
             (QStringList{prefix + QStringLiteral("0001"), prefix + QStringLiteral("0003")}));

    QSqlQuery credit(f.db.handle());
    QVERIFY(credit.exec(QStringLiteral(
        "SELECT receipt_number FROM customer_transactions ORDER BY id ASC")));
    QVERIFY(credit.next());
    QCOMPARE(credit.value(0).toString(), prefix + QStringLiteral("0002"));
}

// A reversal is a reference to the sale it undoes, not a new sale, so it is never
// given a number of its own; the paper the customer holds still owns the original.
void DataLayerTest::receipt_number_not_minted_on_reversal()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("receipt_reversal.sqlite")));
    QVERIFY(f.sessionId > 0);

    data::SaleService sales(f.db);
    const data::SaleRecordResult sold =
        sales.recordSale({f.one()}, f.sessionId, QStringLiteral("dev"), /*allowOversold=*/false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    const int year = QDate::currentDate().year();
    QSqlQuery original(f.db.handle());
    original.prepare(QStringLiteral("SELECT receipt_number FROM sales WHERE id = ?"));
    original.addBindValue(sold.saleId);
    QVERIFY(original.exec() && original.next());
    QCOMPARE(original.value(0).toString(), QStringLiteral("A-%1-0001").arg(year));

    QVERIFY2(sales.reverseSale(sold.saleId, f.sessionId).ok, "the sale was not reversed");

    QSqlQuery reversal(f.db.handle());
    reversal.prepare(QStringLiteral("SELECT receipt_number FROM sales WHERE reversed_sale_id = ?"));
    reversal.addBindValue(sold.saleId);
    QVERIFY(reversal.exec() && reversal.next());
    QVERIFY2(reversal.value(0).isNull(), "the reversal row carries a receipt number");

    // And the original keeps the paper it was issued.
    QSqlQuery kept(f.db.handle());
    kept.prepare(QStringLiteral("SELECT receipt_number FROM sales WHERE id = ?"));
    kept.addBindValue(sold.saleId);
    QVERIFY(kept.exec() && kept.next());
    QCOMPARE(kept.value(0).toString(), QStringLiteral("A-%1-0001").arg(year));
}

QTEST_GUILESS_MAIN(DataLayerTest)


#include <QApplication>
#include <QMessageLogContext>

namespace {

struct WarningCapture {
    QtMessageHandler previous = nullptr;
    QVector<QString> messages;
};

void captureWarnings(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
    Q_UNUSED(context);
    if (type == QtWarningMsg) {
        auto* capture = static_cast<WarningCapture*>(qApp->property("mahali_warning_capture")
                                                            .value<void*>());
        if (capture) {
            capture->messages.append(msg);
        }
    }
}

} // namespace

void DataLayerTest::resolve_sale_items_warns_on_pieces_consumed_drift()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_drift.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("قهوة");
    product.salePriceCents = 100;
    product.costPriceCents = 80;
    product.piecesPerPackage = 10;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 1000, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitKind = QStringLiteral("package");
    item.unitPriceCents = 0;
    item.piecesConsumed = 999;

    WarningCapture capture;
    qApp->setProperty("mahali_warning_capture",
                      QVariant::fromValue(static_cast<void*>(&capture)));
    const QtMessageHandler previous = qInstallMessageHandler(captureWarnings);
    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    qInstallMessageHandler(previous);
    qApp->setProperty("mahali_warning_capture", QVariant());

    QVERIFY2(!resolved.isEmpty(), qPrintable(error));
    QCOMPARE(resolved.first().piecesConsumed, 20LL);
    QVERIFY(!capture.messages.isEmpty());
    bool matched = false;
    for (const QString& message : capture.messages) {
        if (message.contains(QStringLiteral("sync drift")) &&
            message.contains(QStringLiteral("product %1").arg(productId))) {
            matched = true;
            break;
        }
    }
    QVERIFY2(matched, qPrintable(capture.messages.join(QStringLiteral("\n"))));
}

void DataLayerTest::resolve_sale_items_silent_when_claim_matches()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_no_drift.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 50;
    product.costPriceCents = 40;
    product.piecesPerPackage = 6;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 100, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 3;
    item.unitKind = QStringLiteral("package");
    item.unitPriceCents = 0;
    item.piecesConsumed = 18;

    WarningCapture capture;
    qApp->setProperty("mahali_warning_capture",
                      QVariant::fromValue(static_cast<void*>(&capture)));
    const QtMessageHandler previous = qInstallMessageHandler(captureWarnings);
    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    qInstallMessageHandler(previous);
    qApp->setProperty("mahali_warning_capture", QVariant());

    QVERIFY2(!resolved.isEmpty(), qPrintable(error));
    QCOMPARE(resolved.first().piecesConsumed, 18LL);
    for (const QString& message : capture.messages) {
        QVERIFY2(!message.contains(QStringLiteral("sync drift")),
                 qPrintable(QStringLiteral("unexpected drift warning: %1").arg(message)));
    }
}

void DataLayerTest::resolve_sale_items_rejects_unknown_unit()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_unknown_unit.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 100;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 100, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitKind = QStringLiteral("kg");
    item.unitPriceCents = 100;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("unknown unit")), qPrintable(error));
}

void DataLayerTest::resolve_sale_items_rejects_piece_for_a_weight_product()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_weight_piece.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("لوز");
    product.salePriceCents = 120000;
    product.soldByWeight = true;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10000, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 250;
    item.unitKind = QStringLiteral("piece");
    item.unitPriceCents = 120000;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("sold by weight")), qPrintable(error));
}

void DataLayerTest::resolve_sale_items_rejects_weight_for_a_normal_product()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_weight_normal.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 100;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 100, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 250;
    item.unitKind = QStringLiteral("weight");
    item.unitPriceCents = 100000;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("not sold by weight")), qPrintable(error));
}

void DataLayerTest::resolve_sale_items_rejects_package_for_a_weight_product()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_weight_package.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("لوز");
    product.salePriceCents = 120000;
    product.soldByWeight = true;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10000, QStringLiteral("purchase"));

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1;
    item.unitKind = QStringLiteral("package");
    item.unitPriceCents = 120000;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {item}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("sold by weight")), qPrintable(error));
}

void DataLayerTest::resolve_sale_items_rejects_stock_shared_by_duplicate_lines()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_duplicate_reject.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000666");
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 100;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("purchase"));

    core::SaleItem first;
    first.productId = productId;
    first.quantity = 6;
    first.unitKind = QStringLiteral("piece");
    first.unitPriceCents = 100;
    core::SaleItem second = first;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {first, second}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("insufficient stock")), qPrintable(error));
}

void DataLayerTest::resolve_sale_items_accepts_duplicate_lines_that_fit_together()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_duplicate_fit.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 100;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("purchase"));

    core::SaleItem first;
    first.productId = productId;
    first.quantity = 5;
    first.unitKind = QStringLiteral("piece");
    first.unitPriceCents = 100;
    core::SaleItem second = first;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {first, second}, /*allowOversold=*/false, &error);
    QVERIFY2(!resolved.isEmpty(), qPrintable(error));
    QCOMPARE(resolved.size(), 2);
    QCOMPARE(resolved[0].piecesConsumed, 5LL);
    QCOMPARE(resolved[1].piecesConsumed, 5LL);
}

void DataLayerTest::resolve_sale_items_allow_oversold_ignores_aggregate_stock()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_duplicate_oversold.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("سكر");
    product.salePriceCents = 100;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("purchase"));

    core::SaleItem first;
    first.productId = productId;
    first.quantity = 6;
    first.unitKind = QStringLiteral("piece");
    first.unitPriceCents = 100;
    core::SaleItem second = first;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {first, second}, /*allowOversold=*/true, &error);
    QVERIFY2(!resolved.isEmpty(), qPrintable(error));
    QCOMPARE(resolved.size(), 2);
}

void DataLayerTest::resolve_sale_items_skips_stock_check_for_no_barcode()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_no_barcode_stock.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product quick;
    quick.barcode = QString();
    quick.name = QStringLiteral("خبز");
    quick.salePriceCents = 100;
    const int quickId = products.save(quick);
    QVERIFY(quickId > 0);

    core::Product scanned;
    scanned.barcode = QStringLiteral("6130000000777");
    scanned.name = QStringLiteral("حليب");
    scanned.salePriceCents = 100;
    const int scannedId = products.save(scanned);
    QVERIFY(scannedId > 0);

    core::SaleItem quickItem;
    quickItem.productId = quickId;
    quickItem.quantity = 2;
    quickItem.unitKind = QStringLiteral("piece");
    quickItem.unitPriceCents = 100;

    QString quickError;
    const QVector<core::SaleItem> quickResolved =
        data::resolveSaleItems(products, {quickItem}, /*allowOversold=*/false, &quickError);
    QVERIFY2(!quickResolved.isEmpty(), qPrintable(quickError));
    QCOMPARE(quickResolved.size(), 1);
    QCOMPARE(quickResolved.first().piecesConsumed, 2LL);

    core::SaleItem barcodeItem;
    barcodeItem.productId = scannedId;
    barcodeItem.quantity = 1;
    barcodeItem.unitKind = QStringLiteral("piece");
    barcodeItem.unitPriceCents = 100;

    QString barcodeError;
    const QVector<core::SaleItem> barcodeResolved =
        data::resolveSaleItems(products, {barcodeItem}, /*allowOversold=*/false, &barcodeError);
    QVERIFY(barcodeResolved.isEmpty());
    QVERIFY2(barcodeError.contains(QStringLiteral("insufficient stock")),
             qPrintable(barcodeError));
}

void DataLayerTest::resolve_sale_items_sums_pieces_across_mixed_units()
{
    const QString path = m_dir.filePath(QStringLiteral("resolve_duplicate_mixed.sqlite"));
    QFile::remove(path);
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.barcode = QStringLiteral("6130000000665");
    product.name = QStringLiteral("بسكويت");
    product.salePriceCents = 60;
    product.piecesPerPackage = 6;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, 10, QStringLiteral("purchase"));

    core::SaleItem pieces;
    pieces.productId = productId;
    pieces.quantity = 5;
    pieces.unitKind = QStringLiteral("piece");
    pieces.unitPriceCents = 60;
    core::SaleItem package;
    package.productId = productId;
    package.quantity = 1;
    package.unitKind = QStringLiteral("package");
    package.unitPriceCents = 0;

    QString error;
    const QVector<core::SaleItem> resolved =
        data::resolveSaleItems(products, {pieces, package}, /*allowOversold=*/false, &error);
    QVERIFY(resolved.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("insufficient stock")), qPrintable(error));
}

#include "tst_data.moc"
void DataLayerTest::totalCentsFor_divides_weight_quantity_by_a_thousand()
{
    core::SaleItem item;
    item.unitKind = QStringLiteral("weight");
    item.quantity = 250;
    item.piecesConsumed = 250;
    item.unitPriceCents = 120000; // 1200 DA per kg
    item.unitCostCents = 100000;
    auto total = data::totalCentsFor({item});
    QVERIFY(total.has_value());
    QCOMPARE(*total, 30000LL); // 300 DA
    auto cogs = data::cogsCentsFor({item});
    QVERIFY(cogs.has_value());
    QCOMPARE(*cogs, 25000LL); // 250 DA
}

void DataLayerTest::record_sale_of_a_weight_line_uses_grams_for_stock()
{
    const QString path = m_dir.filePath(QStringLiteral("weight_sale.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("W001");
    product.name = QStringLiteral("لوز");
    product.salePriceCents = 120000;
    product.costPriceCents = 100000;
    product.soldByWeight = true;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, +10000, QStringLiteral("opening")); // 10 kg in grams

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 250; // grams
    item.unitKind = QStringLiteral("weight");
    item.unitPriceCents = 120000;

    data::SaleService service(db);
    const data::SaleRecordResult sold = service.recordSale({item}, sessionId, QStringLiteral("dev"), false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    data::SaleRepository salesRepo(db);
    const auto sale = salesRepo.findById(sold.saleId);
    QVERIFY(sale.has_value());
    QCOMPARE(sale->totalCents, 30000LL);

    data::SaleItemRepository itemsRepo(db);
    const auto items = itemsRepo.findBySaleId(sold.saleId);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items[0].piecesConsumed, 250LL);

    const auto found = products.findById(productId);
    QVERIFY(found.has_value());
    QCOMPARE(found->quantity, 9750LL);
}

void DataLayerTest::reverse_sale_of_a_weight_line_returns_the_same_grams()
{
    const QString path = m_dir.filePath(QStringLiteral("weight_rev.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);
    core::Product product;
    product.barcode = QStringLiteral("W002");
    product.name = QStringLiteral("لوز");
    product.salePriceCents = 120000;
    product.costPriceCents = 100000;
    product.soldByWeight = true;
    const int productId = products.save(product);
    QVERIFY(productId > 0);
    products.adjustStock(productId, +10000, QStringLiteral("opening"));

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 250;
    item.unitKind = QStringLiteral("weight");
    item.unitPriceCents = 120000;

    data::SaleService service(db);
    const data::SaleRecordResult sold = service.recordSale({item}, sessionId, QStringLiteral("dev"), false);
    QVERIFY2(sold.ok, qPrintable(sold.error));
    const data::SaleReverseResult rev = service.reverseSale(sold.saleId, sessionId);
    QVERIFY2(rev.ok, qPrintable(rev.error));

    const auto found = products.findById(productId);
    QVERIFY(found.has_value());
    QCOMPARE(found->quantity, 10000LL);

    data::SaleItemRepository itemsRepo(db);
    // reversal creates a reversal sale; check pieces_consumed on items of the reversed sale
    // stock restored is the main check
}

void DataLayerTest::stockValueCents_divides_weight_products_by_a_thousand()
{
    const QString path = m_dir.filePath(QStringLiteral("stock_value_weight.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product piece;
    piece.barcode = QStringLiteral("P001");
    piece.name = QStringLiteral("piece");
    piece.salePriceCents = 6000;
    const int pieceId = products.save(piece);
    QVERIFY(pieceId > 0);
    products.adjustStock(pieceId, +10, QStringLiteral("opening"));

    core::Product weight;
    weight.barcode = QStringLiteral("W001");
    weight.name = QStringLiteral("weight");
    weight.salePriceCents = 120000;
    weight.soldByWeight = true;
    const int weightId = products.save(weight);
    QVERIFY(weightId > 0);
    products.adjustStock(weightId, +10000, QStringLiteral("opening"));

    const QDate day = QDate::currentDate();
    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(day, QTime(0, 0, 0)), QDateTime(day, QTime(23, 59, 59)));

    // 10 * 6000 + 10000 * 120000 / 1000 == 60000 + 1200000 == 1260000
    QCOMPARE(report.stockValueCents, 1260000LL);
}

void DataLayerTest::stockValueCents_zero_when_only_an_empty_weight_product()
{
    const QString path = m_dir.filePath(QStringLiteral("stock_value_empty_weight.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product weight;
    weight.barcode = QStringLiteral("W002");
    weight.name = QStringLiteral("weight");
    weight.salePriceCents = 120000;
    weight.soldByWeight = true;
    const int weightId = products.save(weight);
    QVERIFY(weightId > 0);

    const QDate day = QDate::currentDate();
    const data::StoreReport report = data::ReportService(db).build(
        QDateTime(day, QTime(0, 0, 0)), QDateTime(day, QTime(23, 59, 59)));

    QCOMPARE(report.stockValueCents, 0LL);
}

void DataLayerTest::daily_report_uses_grams_for_a_weight_line()
{
    const QString path = m_dir.filePath(QStringLiteral("daily_weight.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product weight;
    weight.barcode = QStringLiteral("W003");
    weight.name = QStringLiteral("لوز");
    weight.salePriceCents = 120000;
    weight.costPriceCents = 100000;
    weight.soldByWeight = true;
    const int productId = products.save(weight);
    QVERIFY(productId > 0);
    products.adjustStock(productId, +10000, QStringLiteral("opening"));

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 250;
    item.unitKind = QStringLiteral("weight");
    item.unitPriceCents = 120000;

    data::SaleService saleService(db);
    const data::SaleRecordResult sold = saleService.recordSale({item}, sessionId, QStringLiteral("dev"), false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    data::SaleRepository sales(db);
    data::ExpenseRepository expenses(db);
    data::OwnerDrawingRepository drawings(db);
    data::CustomerTransactionRepository customerTx(db);
    const data::DailyReport report = data::DailyReportService(
        db, sales, expenses, drawings, customerTx, sessions)
        .forDay(QDate::currentDate().toString(Qt::ISODate));

    // 250 g at 1200 DA/kg is 300 DA, not 300000 DA; cost is 250 DA, not 250000 DA.
    QCOMPARE(report.salesTotalCents, 30000LL);
    QCOMPARE(report.cogsTotalCents, 25000LL);
    QCOMPARE(report.grossProfitCents, 5000LL);
    QVERIFY(!report.topProducts.isEmpty());
    QCOMPARE(report.topProducts.front().revenueCents, 30000LL);
}

void DataLayerTest::daily_report_uses_pieces_for_a_package_line()
{
    const QString path = m_dir.filePath(QStringLiteral("daily_package.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product carton;
    carton.barcode = QStringLiteral("P003");
    carton.name = QStringLiteral("حليب علبة");
    carton.salePriceCents = 3000;
    carton.costPriceCents = 100;
    carton.piecesPerPackage = 12;
    const int productId = products.save(carton);
    QVERIFY(productId > 0);
    products.adjustStock(productId, +120, QStringLiteral("opening"));

    data::CashSessionRepository sessions(db);
    const int sessionId = sessions.open(5000);
    QVERIFY(sessionId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 2;
    item.unitKind = QStringLiteral("package");
    item.unitPriceCents = 3000;

    data::SaleService saleService(db);
    const data::SaleRecordResult sold = saleService.recordSale({item}, sessionId, QStringLiteral("dev"), false);
    QVERIFY2(sold.ok, qPrintable(sold.error));

    data::SaleRepository sales(db);
    data::ExpenseRepository expenses(db);
    data::OwnerDrawingRepository drawings(db);
    data::CustomerTransactionRepository customerTx(db);
    const data::DailyReport report = data::DailyReportService(
        db, sales, expenses, drawings, customerTx, sessions)
        .forDay(QDate::currentDate().toString(Qt::ISODate));

    QVERIFY2(report.ok, qPrintable(report.error));
    // Two cartons at 30.00 is 60.00. Costing them as two pieces would report
    // 2.00 of goods; the shelf lost 24 pieces, so the cost is 24.00.
    QCOMPARE(report.salesTotalCents, 6000LL);
    QCOMPARE(report.cogsTotalCents, 2400LL);
    QCOMPARE(report.grossProfitCents, 3600LL);
}

void DataLayerTest::update_average_cost_refuses_overflow()
{
    const QString path = m_dir.filePath(QStringLiteral("average_cost_overflow.sqlite"));
    data::Database db(path);
    data::ProductRepository products(db);

    core::Product product;
    product.name = QStringLiteral("زيت");
    const int productId = products.save(product);
    QVERIFY(productId > 0);

    // oldQty * oldCost is the first product the average is built from. A wrapped
    // product here is not a wrong average, it is a plausible wrong cost for every
    // piece still on the shelf.
    QVERIFY(products.updateAverageCost(productId, std::numeric_limits<long long>::max(), 2,
                                       1, 0)
            == false);
    QVERIFY(!db.lastError().isEmpty());
    const auto afterFirst = products.findById(productId);
    QVERIFY(afterFirst.has_value());
    QCOMPARE(afterFirst->costPriceCents, 0LL);

    // The new purchase's own product can overflow even when the old one fits.
    QVERIFY(products.updateAverageCost(productId, 1, 1,
                                       std::numeric_limits<long long>::max(), 2)
            == false);
    const auto afterSecond = products.findById(productId);
    QVERIFY(afterSecond.has_value());
    QCOMPARE(afterSecond->costPriceCents, 0LL);
}

void DataLayerTest::sync_key_mints_random_on_absent()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-key-absent.sqlite")));
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    const QByteArray key = data::SyncKey::ensure(db);
    QVERIFY(!key.isEmpty());
    // The whole point of the fix: the shipped default must never come back.
    QVERIFY(key != QByteArrayLiteral("mahali-local-key"));
    // 32 random bytes hex-encoded: 64 lowercase hex characters, hand-copyable
    // into the settings field of a second machine without base64 punctuation.
    const QRegularExpression hex64(QStringLiteral("^[0-9a-f]{64}$"));
    QVERIFY2(hex64.match(QString::fromLatin1(key)).hasMatch(),
             qPrintable(QStringLiteral("not a 64-char lowercase hex string: %1")
                            .arg(QString::fromLatin1(key))));

    // Persisted, not re-rolled per call: the server reads this key once at
    // startup, and a key that changed between two reads would sign with one
    // value and verify with another.
    QCOMPARE(data::SyncKey::ensure(db), key);

    data::SettingRepository settings(db);
    QCOMPARE(settings.value(QStringLiteral("sync_hmac_key")),
             QString::fromLatin1(key));
}

void DataLayerTest::sync_key_keeps_existing_value()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-key-present.sqlite")));
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    data::SettingRepository settings(db);
    settings.set(QStringLiteral("sync_hmac_key"), QStringLiteral("peer-shared-secret"));

    // An operator-paired key must survive every subsequent launch untouched:
    // rotating it silently would sign with the new value while the peer still
    // verifies with the old one, and every batch would fail forever.
    QCOMPARE(data::SyncKey::ensure(db),
             QByteArrayLiteral("peer-shared-secret"));
    QCOMPARE(data::SyncKey::ensure(db),
             QByteArrayLiteral("peer-shared-secret"));
}

void DataLayerTest::sync_key_remints_on_empty_value()
{
    data::Database db(m_dir.filePath(QStringLiteral("sync-key-empty.sqlite")));
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    data::SettingRepository settings(db);
    settings.set(QStringLiteral("sync_hmac_key"), QString());

    // An empty stored key would sign with zero bytes of secret. Treated as
    // absent so the first ensure() repairs it.
    const QByteArray key = data::SyncKey::ensure(db);
    QVERIFY(!key.isEmpty());
    QVERIFY(key != QByteArrayLiteral("mahali-local-key"));
    QCOMPARE(data::SyncKey::ensure(db), key);
    QCOMPARE(settings.value(QStringLiteral("sync_hmac_key")),
             QString::fromLatin1(key));
}

void DataLayerTest::old_customers_schema_without_opening_balance_cents()
{
    const QString dbPath = m_dir.filePath(QStringLiteral("old-customers-no-opening.sqlite"));
    {
        QSqlDatabase setup = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("old_cust_setup"));
        setup.setDatabaseName(dbPath);
        QVERIFY(setup.open());
        QSqlQuery q(setup);
        QVERIFY(q.exec(QStringLiteral("CREATE TABLE customers (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, phone TEXT NOT NULL DEFAULT '')")));
        QVERIFY(q.exec(QStringLiteral("CREATE TABLE customer_transactions (id INTEGER PRIMARY KEY AUTOINCREMENT, customer_id INTEGER NOT NULL, amount_cents INTEGER NOT NULL, adjustment_cents INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL, reversed_transaction_id INTEGER NOT NULL DEFAULT 0, receipt_number TEXT)")));
        QVERIFY(q.exec(QStringLiteral("INSERT INTO customers (name, phone) VALUES ('Ali', '123')")));
        setup.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("old_cust_setup"));

    data::Database db(dbPath);
    QVERIFY2(db.lastError().isEmpty(), qPrintable(db.lastError()));

    data::CustomerRepository customers(db);
    const auto customer = customers.findById(1);
    QVERIFY(customer.has_value());
    QCOMPARE(customer->openingBalanceCents, 0LL);

    const auto balanceOpt = customers.balanceCentsFor(1);
    QVERIFY(balanceOpt.has_value());
    QCOMPARE(*balanceOpt, 0LL);
}

void DataLayerTest::record_customer_debt_rejects_piece_for_weight_product()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("debt_piece_for_weight.sqlite")));
    core::Customer customer;
    customer.name = QStringLiteral("زبون-ذ");
    data::CustomerRepository customers(f.db);
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    core::Product product;
    product.name = QStringLiteral("طماطم");
    product.salePriceCents = 3000;
    product.costPriceCents = 1000;
    product.quantity = 10000;
    product.unit = QStringLiteral("kg");
    product.active = true;
    product.soldByWeight = true;
    const int productId = data::ProductRepository(f.db).save(product);
    QVERIFY(productId > 0);

    core::SaleItem item;
    item.productId = productId;
    item.quantity = 1000;
    item.unitPriceCents = 3000;
    item.unitKind = QStringLiteral("piece");
    QVector<core::SaleItem> items{item};
    const auto result = data::SaleService(f.db).recordCustomerDebt(customerId, items, QStringLiteral("dev"), false);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
}

void DataLayerTest::record_customer_debt_rejects_duplicate_lines_over_stock()
{
    AdjustmentFixture f(m_dir.filePath(QStringLiteral("debt_dup_over_stock.sqlite")));
    data::ProductRepository products(f.db);
    auto product = products.findById(f.productId);
    QVERIFY(product.has_value());
    product->barcode = QStringLiteral("6130000000664");
    QCOMPARE(products.save(*product), f.productId);

    core::Customer customer;
    customer.name = QStringLiteral("زبون-ر");
    data::CustomerRepository customers(f.db);
    const int customerId = customers.save(customer);
    QVERIFY(customerId > 0);

    core::SaleItem a;
    a.productId = f.productId;
    a.quantity = 6;
    a.unitPriceCents = 100;
    a.unitKind = QStringLiteral("piece");
    core::SaleItem b;
    b.productId = f.productId;
    b.quantity = 6;
    b.unitPriceCents = 100;
    b.unitKind = QStringLiteral("piece");
    QVector<core::SaleItem> items2{a, b};
    const auto result = data::SaleService(f.db).recordCustomerDebt(customerId, items2, QStringLiteral("dev"), false);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
}
