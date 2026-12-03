#include "device_ledger_service.h"

#include <QDateTime>

#include "core/cash_movement.h"
#include "audit_log_repository.h"
#include "cash_drawer.h"
#include "device_identity.h"
#include "receipt_number_service.h"
#include "sale_rules.h"

namespace app::data {

namespace {

bool writeDeviceAudit(Database& db, const QString& deviceId, const QString& action, int entityId)
{
    AuditLogRepository audit(db);
    return audit.recordAs(deviceId, action, QStringLiteral("%1 #%2").arg(action).arg(entityId)) != 0;
}

} // namespace

DeviceLedgerService::DeviceLedgerService(Database& db, const QString& deviceId)
    : m_db(db)
    , m_deviceId(deviceId)
    , m_products(db)
    , m_sales(db)
    , m_saleItems(db)
    , m_purchases(db)
    , m_purchaseItems(db)
    , m_suppliers(db)
    , m_customerTransactions(db)
    , m_customerTransactionItems(db)
    , m_stockMovements(db)
    , m_cashSessions(db)
    , m_cashMovements(db)
    , m_payments(db)
    , m_syncSequence(db)
    , m_outbox(db)
    , m_occasions(db)
    , m_occasionOffers(db)
    , m_settings(db)
    , m_occasionService(db, m_occasions, m_settings)
{
}

DeviceLedgerService::DeviceLedgerService(Database& db)
    : DeviceLedgerService(db, DeviceIdentity::ensure(db))
{
}

bool DeviceLedgerService::rejectWithoutIdentity(DeviceOpResult* result) const
{
    if (isValid()) {
        return false;
    }
    if (result) {
        *result = DeviceOpResult();
        result->error = QStringLiteral("device id is empty: the device identity could not be minted");
    }
    return true;
}

int DeviceLedgerService::mintAndEnqueue(core::SyncOpType type, int entityId, long long totalCents,
                                        const QVector<core::SaleItem>& resolved, const QString& note,
                                        QString* error, long long adjustmentCents, int occasionId,
                                        const QString& supplierName)
{
    const int opId = m_syncSequence.nextOpId();
    if (opId == 0) {
        if (error) {
            *error = m_db.lastError();
        }
        return 0;
    }

    core::SyncOperation op;
    op.opId = opId;
    op.type = type;
    op.entityId = entityId;
    op.amountCents = totalCents;
    op.adjustmentCents = adjustmentCents;
    op.occasionId = occasionId;
    op.occurredAt = QDateTime::currentDateTime();
    op.note = note;
    op.supplierName = supplierName;
    op.deviceId = m_deviceId;

    op.items.reserve(resolved.size());
    for (const core::SaleItem& item : resolved) {
        core::SyncItem syncItem;
        syncItem.productId = item.productId;
        syncItem.quantity = item.quantity;
        syncItem.unitPriceCents = item.unitPriceCents;
        // Carried so the receiving device consumes the same stock as this one;
        // resolveSaleItems already filled both, and dropping them made a weight
        // line arrive as a piece line.
        syncItem.unitKind = item.unitKind;
        syncItem.piecesConsumed = item.piecesConsumed;
        op.items.append(syncItem);
    }

    const int outboxId = m_outbox.enqueue(op);
    if (outboxId == 0) {
        if (error) {
            *error = m_db.lastError();
        }
        return 0;
    }
    Q_UNUSED(outboxId);
    return opId;
}

DeviceOpResult DeviceLedgerService::recordSale(const QVector<core::SaleItem>& items, int cashSessionId,
                                               long long adjustmentCents)
{
    DeviceOpResult result;
    if (rejectWithoutIdentity(&result)) {
        return result;
    }
    if (items.isEmpty()) {
        result.error = QStringLiteral("sale items are empty");
        return result;
    }

    if (!m_db.beginWriteTransaction()) {
        result.error = m_db.lastError();
        return result;
    }

    // A local till must prove its session is open. A queued mobile sale passes
    // 0: it has no drawer here, and the PC will place the cash into its own
    // open session when the outbox drains.
    std::optional<core::CashSession> session;
    if (cashSessionId > 0) {
        session = m_cashSessions.findById(cashSessionId);
        if (!session.has_value() || session->status != QStringLiteral("open")) {
            m_db.rollback();
            result.error = QStringLiteral("cash session is not open");
            return result;
        }
    }

    QString resolveError;
    // A queued phone sale has no local cash session (id 0): it does not own the
    // authoritative shelf count, so it may oversell and the PC resolves it on
    // sync via the oversold flag. A local till with its own session keeps the
    // existing stock refusal.
    const bool queuedPhoneSale = cashSessionId == 0;
    // The phone is a standalone node: the occasion running on this device and
    // its offers decide the price the customer is charged here. The same
    // resolveSaleItems the PC uses applies them, so the two machines do not
    // invent two different prices for one sale.
    const std::optional<core::Occasion> occasion = m_occasionService.current();
    const QVector<core::SaleItem> resolved =
        resolveSaleItems(m_products, items, /*allowOversold=*/queuedPhoneSale,
                         &resolveError, &m_occasionOffers, occasion);
    if (resolved.isEmpty()) {
        m_db.rollback();
        result.error = resolveError;
        return result;
    }

    const std::optional<long long> totalOpt = totalCentsFor(resolved);
    if (!totalOpt.has_value()) {
        m_db.rollback();
        result.error = QStringLiteral("the sale total is too large to record");
        return result;
    }

    // The adjustment joins the total exactly as SaleService joins it: lines +
    // adjustment is the amount owed, while the cost stays at the line prices.
    if (!detail::sumFits(*totalOpt, adjustmentCents)) {
        m_db.rollback();
        result.error = QStringLiteral("the sale total is too large to record");
        return result;
    }

    const std::optional<long long> cogsOpt = cogsCentsFor(resolved);
    if (!cogsOpt.has_value()) {
        m_db.rollback();
        result.error = QStringLiteral("the sale cost is too large to record");
        return result;
    }

    const long long total = *totalOpt + adjustmentCents;
    const long long cogs = *cogsOpt;

    core::Sale sale;
    sale.createdAt = QDateTime::currentDateTime();
    sale.totalCents = total;
    sale.adjustmentCents = adjustmentCents;
    sale.deviceId = m_deviceId;
    // Every queued phone sale is flagged for the PC to reconcile against its
    // own authoritative stock when the operation syncs.
    sale.oversold = queuedPhoneSale;
    // Stamped with whatever occasion is running, exactly as the server-side sale
    // service stamps it. A device that skipped this wrote sales that belonged to
    // no event at all, and the occasion report then showed a shortfall that was
    // only an omission here — the takings were in the daily total and missing
    // from the event they belonged to.
    if (occasion) {
        sale.occasionId = occasion->id;
    }
    // Same mint as SaleService::recordSale, inside the same transaction as the
    // sale row: the counter bump and the number commit together, so a rollback
    // after this point gives the number back and a crash cannot leave a sale
    // with a NULL receipt for the unreceipted-row query to find forever.
    const QString receiptNumber = mintReceiptNumber(m_db);
    if (receiptNumber.isEmpty()) {
        m_db.rollback();
        result.error = QStringLiteral("recordSale: receipt number could not be minted");
        return result;
    }
    sale.receiptNumber = receiptNumber;
    const int saleId = m_sales.insert(sale);
    if (saleId == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    for (const core::SaleItem& item : resolved) {
        core::SaleItem persisted = item;
        persisted.saleId = saleId;
        if (m_saleItems.insert(persisted) == 0) {
            m_db.rollback();
            result.error = m_db.lastError();
            return result;
        }
    }

    if (!insertSaleStockMovements(m_stockMovements, resolved)) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    if (session.has_value()) {
        QString movementError;
        const std::optional<int> movementId = cashDrawer::recordMoneyIn(
            m_db, session->id, core::cashMovementType::kSale, total,
            QStringLiteral("Sale #%1").arg(saleId), QStringLiteral("the sale"),
            QStringLiteral("sale"), saleId, &movementError);
        if (!movementId.has_value()) {
            m_db.rollback();
            result.error = movementError;
            return result;
        }
    }

    QString error;
    const int opId = mintAndEnqueue(core::SyncOpType::Sale, saleId, total, resolved, QStringLiteral(""),
                                    &error, adjustmentCents, occasion ? occasion->id : 0);
    if (opId == 0) {
        m_db.rollback();
        result.error = error;
        return result;
    }

    if (!writeDeviceAudit(m_db, m_deviceId, QStringLiteral("sale"), saleId)) {
        m_db.rollback();
        result.error = m_db.lastError().isEmpty()
            ? QStringLiteral("the sale could not be recorded in the audit log")
            : m_db.lastError();
        return result;
    }

    if (!m_db.commit()) {
        result.error = m_db.lastError();
        return result;
    }

    result.ok = true;
    result.opId = opId;
    result.entityId = saleId;
    result.totalCents = total;
    result.cogsCents = cogs;
    return result;
}

DeviceOpResult DeviceLedgerService::recordCustomerDebt(int customerId, const QVector<core::SaleItem>& items,
                                                       long long adjustmentCents)
{
    DeviceOpResult result;
    if (rejectWithoutIdentity(&result)) {
        return result;
    }
    if (items.isEmpty()) {
        result.error = QStringLiteral("sale items are empty");
        return result;
    }
    // A negative id is a customer created on this phone and not yet seen by the
    // PC. The ledger records the debt locally; the customer push remaps the row
    // and the queued operation before the outbox is drained. Only 0 means "no
    // customer", which is genuinely invalid.
    if (customerId == 0) {
        result.error = QStringLiteral("customer id is invalid");
        return result;
    }

    if (!m_db.beginWriteTransaction()) {
        result.error = m_db.lastError();
        return result;
    }

    QString resolveError;
    const std::optional<core::Occasion> occasion = m_occasionService.current();
    const QVector<core::SaleItem> resolved =
        resolveSaleItems(m_products, items, /*allowOversold=*/false,
                         &resolveError, &m_occasionOffers, occasion);
    if (resolved.isEmpty()) {
        m_db.rollback();
        result.error = resolveError;
        return result;
    }

    const std::optional<long long> totalOpt = totalCentsFor(resolved);
    if (!totalOpt.has_value()) {
        m_db.rollback();
        result.error = QStringLiteral("the sale total is too large to record");
        return result;
    }

    // The adjustment joins the total exactly as SaleService joins it.
    if (!detail::sumFits(*totalOpt, adjustmentCents)) {
        m_db.rollback();
        result.error = QStringLiteral("the sale total is too large to record");
        return result;
    }

    const std::optional<long long> cogsOpt = cogsCentsFor(resolved);
    if (!cogsOpt.has_value()) {
        m_db.rollback();
        result.error = QStringLiteral("the sale cost is too large to record");
        return result;
    }

    const long long total = *totalOpt + adjustmentCents;
    const long long cogs = *cogsOpt;

    core::CustomerTransaction transaction;
    transaction.customerId = customerId;
    transaction.amountCents = total;
    transaction.adjustmentCents = adjustmentCents;
    transaction.createdAt = QDateTime::currentDateTime();
    // Same rule as the sale path above and as SaleService::recordCustomerDebt:
    // a credit sale is a receipt too, minted and consumed together.
    const QString receiptNumber = mintReceiptNumber(m_db);
    if (receiptNumber.isEmpty()) {
        m_db.rollback();
        result.error = QStringLiteral("recordCustomerDebt: receipt number could not be minted");
        return result;
    }
    transaction.receiptNumber = receiptNumber;
    const int transactionId = m_customerTransactions.insert(transaction);
    if (transactionId == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    for (const core::SaleItem& item : resolved) {
        core::CustomerTransactionItem persisted;
        persisted.customerTransactionId = transactionId;
        persisted.productId = item.productId;
        persisted.quantity = item.quantity;
        persisted.unitPriceCents = item.unitPriceCents;
        persisted.unitCostCents = item.unitCostCents;
        // Copied through from resolved, like every other field -- dropping these two
        // writes pieces_consumed = 0, and the server would then refuse to reverse a
        // device-booked credit sale (sale_service's reversal guard).
        persisted.unitKind = item.unitKind;
        persisted.piecesConsumed = item.piecesConsumed;
        if (m_customerTransactionItems.insert(persisted) == 0) {
            m_db.rollback();
            result.error = m_db.lastError();
            return result;
        }
    }

    if (!insertSaleStockMovements(m_stockMovements, resolved)) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    QString error;
    const int opId = mintAndEnqueue(core::SyncOpType::CustomerDebt, customerId, total, resolved,
                                    QStringLiteral(""), &error, adjustmentCents);
    if (opId == 0) {
        m_db.rollback();
        result.error = error;
        return result;
    }

    if (!writeDeviceAudit(m_db, m_deviceId, QStringLiteral("customer_debt"), transactionId)) {
        m_db.rollback();
        result.error = m_db.lastError().isEmpty()
            ? QStringLiteral("the debt could not be recorded in the audit log")
            : m_db.lastError();
        return result;
    }

    if (!m_db.commit()) {
        result.error = m_db.lastError();
        return result;
    }

    result.ok = true;
    result.opId = opId;
    result.entityId = transactionId;
    result.totalCents = total;
    result.cogsCents = cogs;
    return result;
}

DeviceOpResult DeviceLedgerService::recordCustomerPayment(int customerId, long long amountCents,
                                                          int cashSessionId, const QString& note)
{
    DeviceOpResult result;
    if (rejectWithoutIdentity(&result)) {
        return result;
    }
    if (amountCents <= 0) {
        result.error = QStringLiteral("payment amount must be positive");
        return result;
    }
    if (customerId <= 0) {
        result.error = QStringLiteral("customer id is invalid");
        return result;
    }

    if (!m_db.beginWriteTransaction()) {
        result.error = m_db.lastError();
        return result;
    }

    const auto session = m_cashSessions.findById(cashSessionId);
    if (!session.has_value() || session->status != QStringLiteral("open")) {
        m_db.rollback();
        result.error = QStringLiteral("cash session is not open");
        return result;
    }

    core::Payment payment;
    payment.customerId = customerId;
    payment.amountCents = amountCents;
    payment.createdAt = QDateTime::currentDateTime();
    payment.note = note;
    const int paymentId = m_payments.insert(payment);
    if (paymentId == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    QString movementError;
    const std::optional<int> movementId = cashDrawer::recordMoneyIn(
        m_db, session->id, core::cashMovementType::kCustomerPayment, amountCents,
        note, QStringLiteral("the customer payment"),
        QStringLiteral("payment"), paymentId, &movementError);
    if (!movementId.has_value()) {
        m_db.rollback();
        result.error = movementError;
        return result;
    }

    QString error;
    QVector<core::SaleItem> emptyItems;
    const int opId = mintAndEnqueue(core::SyncOpType::CustomerPayment, customerId, amountCents, emptyItems,
                                    note, &error);
    if (opId == 0) {
        m_db.rollback();
        result.error = error;
        return result;
    }

    if (!writeDeviceAudit(m_db, m_deviceId, QStringLiteral("customer_payment"), paymentId)) {
        m_db.rollback();
        result.error = m_db.lastError().isEmpty()
            ? QStringLiteral("the payment could not be recorded in the audit log")
            : m_db.lastError();
        return result;
    }

    if (!m_db.commit()) {
        result.error = m_db.lastError();
        return result;
    }

    result.ok = true;
    result.opId = opId;
    result.entityId = paymentId;
    result.totalCents = amountCents;
    return result;
}

DeviceOpResult DeviceLedgerService::recordPurchase(int productId, long long piecesConsumed,
                                                   long long totalCostCents,
                                                   const QString& supplierName)
{
    DeviceOpResult result;
    if (rejectWithoutIdentity(&result)) {
        return result;
    }
    if (productId == 0 || piecesConsumed <= 0) {
        result.error = QStringLiteral("purchase needs a product and a positive piece count");
        return result;
    }
    if (totalCostCents < 0) {
        result.error = QStringLiteral("purchase total cannot be negative");
        return result;
    }

    if (!m_db.beginWriteTransaction()) {
        result.error = m_db.lastError();
        return result;
    }

    const std::optional<core::Product> product = m_products.findById(productId);
    if (!product.has_value()) {
        m_db.rollback();
        result.error = QStringLiteral("unknown product id %1").arg(productId);
        return result;
    }

    // Purchases must belong to a supplier row. A phone purchase without a named
    // supplier goes to one stable account so it is visible and reconcilable on
    // the PC instead of being rejected for a missing foreign key.
    QString resolvedSupplier = supplierName.trimmed();
    if (resolvedSupplier.isEmpty()) {
        resolvedSupplier = QStringLiteral("Achats téléphone");
    }
    std::optional<core::Supplier> supplier = m_suppliers.findByName(resolvedSupplier);
    int supplierId = supplier.has_value() ? supplier->id : 0;
    if (supplierId == 0) {
        core::Supplier created;
        created.name = resolvedSupplier;
        supplierId = m_suppliers.save(created);
        if (supplierId == 0) {
            m_db.rollback();
            result.error = m_db.lastError().isEmpty()
                ? QStringLiteral("the purchase supplier could not be created")
                : m_db.lastError();
            return result;
        }
    }

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    core::Purchase header;
    header.supplierId = supplierId;
    header.invoiceNumber = QStringLiteral("");
    header.purchasedAt = now;
    header.subtotalCents = totalCostCents;
    header.vatCents = 0;
    header.totalCents = totalCostCents;
    header.paidCents = 0;
    header.method = core::SupplierPaymentMethod::Credit;
    header.addToStock = true;
    header.note = QStringLiteral("Achat téléphone");
    header.createdAt = now;
    const int purchaseId = m_purchases.insert(header);
    if (purchaseId == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    const bool weighted = product->soldByWeight;
    const long long unitPriceCents = totalCostCents / piecesConsumed;
    core::PurchaseItem line;
    line.purchaseId = purchaseId;
    line.productId = productId;
    line.description = product->name;
    line.quantity = piecesConsumed;
    line.unit = weighted ? QStringLiteral("kg")
                         : (product->unit.isEmpty() ? QStringLiteral("piece")
                                                    : product->unit);
    line.unitPriceCents = unitPriceCents;
    line.totalCents = totalCostCents;
    line.unitKind = weighted ? QStringLiteral("weight") : QStringLiteral("piece");
    line.piecesReceived = piecesConsumed;
    if (m_purchaseItems.insert(line) == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    core::StockMovement movement;
    movement.productId = productId;
    movement.delta = piecesConsumed;
    movement.reason = QStringLiteral("purchase");
    movement.reference = QStringLiteral("Purchase #%1").arg(purchaseId);
    movement.createdAt = QDateTime::currentDateTime();
    if (m_stockMovements.insert(movement) == 0) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    if (!m_products.updateAverageCost(productId, product->quantity,
                                      product->costPriceCents, piecesConsumed,
                                      unitPriceCents)) {
        m_db.rollback();
        result.error = m_db.lastError();
        return result;
    }

    core::SaleItem syncLine;
    syncLine.productId = productId;
    syncLine.quantity = piecesConsumed;
    syncLine.unitPriceCents = unitPriceCents;
    syncLine.unitKind = line.unitKind;
    syncLine.piecesConsumed = piecesConsumed;

    QString error;
    const int opId = mintAndEnqueue(core::SyncOpType::Purchase, purchaseId, totalCostCents,
                                    QVector<core::SaleItem>{syncLine},
                                    QStringLiteral("Achat téléphone"), &error, 0, 0,
                                    resolvedSupplier);
    if (opId == 0) {
        m_db.rollback();
        result.error = error;
        return result;
    }

    if (!writeDeviceAudit(m_db, m_deviceId, QStringLiteral("purchase"), purchaseId)) {
        m_db.rollback();
        result.error = m_db.lastError().isEmpty()
            ? QStringLiteral("the purchase could not be recorded in the audit log")
            : m_db.lastError();
        return result;
    }

    if (!m_db.commit()) {
        result.error = m_db.lastError();
        return result;
    }

    result.ok = true;
    result.opId = opId;
    result.entityId = purchaseId;
    result.totalCents = totalCostCents;
    return result;
}

} // namespace app::data