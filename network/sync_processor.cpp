#include "sync_processor.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

#include <climits>

#include "cash_session_repository.h"
#include "product_repository.h"
#include "purchase_item_repository.h"
#include "purchase_repository.h"
#include "stock_movement_repository.h"
#include "supplier_repository.h"
#include "sync_protocol.h"
#include "core/purchase.h"
#include "core/purchase_item.h"
#include "core/supplier.h"
#include "core/sync_operation_codec.h"

namespace app::network {

namespace {

QString opTypeString(app::core::SyncOpType type)
{
    switch (type) {
    case app::core::SyncOpType::Sale:
        return QStringLiteral("sale");
    case app::core::SyncOpType::CustomerDebt:
        return QStringLiteral("customer_debt");
    case app::core::SyncOpType::CustomerPayment:
        return QStringLiteral("customer_payment");
    case app::core::SyncOpType::Purchase:
        return QStringLiteral("purchase");
    }
    return QString();
}

// Reads the business time of the operation. Missing is allowed for a batch from
// a build that predates the field, and leaves the service to stamp "now"; a
// present but unparseable value is refused rather than silently replaced, because
// putting a late sale on the wrong day changes that day's takings and profit.
bool readOccurredAt(const QJsonObject& op, QDateTime* out, QString* error)
{
    const QJsonValue value = op.value(QStringLiteral("occurredAt"));
    if (value.isUndefined() || value.isNull()
        || (value.isString() && value.toString().isEmpty())) {
        return true;
    }
    const QDateTime parsed =
        QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!parsed.isValid()) {
        *error = QStringLiteral("occurredAt is not a valid ISO-8601 timestamp");
        return false;
    }
    // The database stores local ISO text and reports compare it as text, so the
    // UTC moment on the wire is converted once, here, rather than compared across
    // two offsets.
    *out = parsed.toLocalTime();
    return true;
}

// Returns a human-readable permanent error, or an empty string when valid.
QString validateOpIdentity(const QJsonObject& op)
{
    const QString deviceId = op.value(QStringLiteral("deviceId")).toString();
    const int opId = op.value(QStringLiteral("opId")).toInt();
    if (deviceId.isEmpty()) {
        return QStringLiteral("deviceId is required");
    }
    if (opId <= 0) {
        return QStringLiteral("opId must be a positive number");
    }
    return QString();
}

// The auto-opened session is inserted before SaleService starts its own sale
// transaction, so a later refusal can leave it behind unless it is removed. The
// guard on cash_movements makes this safe if another sale already used it; an
// empty auto session is exactly the row to remove.
void discardEmptyAutoSession(app::data::Database& db, int sessionId)
{
    QSqlQuery query(db.handle());
    query.prepare(QStringLiteral(
        "DELETE FROM cash_sessions "
        "WHERE id = ? AND opening_float_cents = 0 "
        "AND NOT EXISTS (SELECT 1 FROM cash_movements WHERE session_id = ?)"));
    query.addBindValue(sessionId);
    query.addBindValue(sessionId);
    if (!query.exec()) {
        db.recordError(query.lastError(), QStringLiteral("SyncProcessor::discardEmptyAutoSession"));
    }
}

} // namespace

SyncProcessor::SyncProcessor(app::data::Database& db)
    : m_db(db)
    , m_sales(db)
    , m_payments(db)
    , m_appliedOps(db)
{
}

SyncBatchResult SyncProcessor::process(const QByteArray& body, const QByteArray& signature, const QByteArray& key)
{
    SyncBatchResult result;

    result.hmacValid =
        SyncProtocol::constantTimeEquals(signature, SyncProtocol::hmacSha256(body, key));
    if (!result.hmacValid) {
        result.error = QStringLiteral("invalid HMAC signature");
        return result;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isArray()) {
        result.error = QStringLiteral("batch must be a JSON array of operations");
        return result;
    }

    const QJsonArray ops = doc.array();
    result.batchValid = SyncProtocol::batchSizeValid(ops.size());
    if (!result.batchValid) {
        result.error = ops.isEmpty() ? QStringLiteral("empty batch")
                                     : QStringLiteral("batch exceeds 50 operations");
        return result;
    }

    applyBatch(ops, result);
    return result;
}

void SyncProcessor::applyBatch(const QJsonArray& ops,
                               SyncBatchResult& result)
{
    for (const QJsonValue& value : ops) {
        if (!value.isObject()) {
            result.error = QStringLiteral("operation is not a JSON object");
            return;
        }
        const QJsonObject op = value.toObject();

        // Permanent identity errors: without a non-empty deviceId and positive
        // opId the exactly-once journal key (device_id, op_id) is meaningless.
        const QString identityError = validateOpIdentity(op);
        if (!identityError.isEmpty()) {
            result.errors.append({ op.value(QStringLiteral("opId")).toInt(),
                                   SyncErrorClass::Permanent, identityError });
            continue;
        }

        // Exactly-once: if this (deviceId, opId) was already applied in a
        // previous batch whose ACK never reached the device, reply with the same
        // ACK instead of applying it again. Runs before the open-session gate so
        // a retry still succeeds even if the session has since closed.
        const QString opDeviceId = op.value(QStringLiteral("deviceId")).toString();
        const int opId = op.value(QStringLiteral("opId")).toInt();
        if (const auto existing = m_appliedOps.findByDeviceOp(opDeviceId, opId)) {
            SyncAppliedOp replayed;
            replayed.opId = opId;
            replayed.type = opTypeString(static_cast<app::core::SyncOpType>(existing->opType));
            replayed.entityId = existing->entityId;
            replayed.totalCents = existing->totalCents;
            replayed.cogsCents = existing->cogsCents;
            replayed.alreadyApplied = true;
            result.applied.append(replayed);
            continue;
        }

        QString error;
        SyncAppliedOp applied;
        const int type = op.value(QStringLiteral("type")).toInt();

        app::data::CashSessionRepository sessions(m_db);
        const auto open = sessions.findOpen();

        switch (type) {
        case static_cast<int>(app::core::SyncOpType::Sale): {
            int sessionId = 0;
            bool autoOpened = false;
            if (open.has_value()) {
                sessionId = open->id;
            } else {
                sessionId = sessions.openAuto(
                    QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
                if (sessionId <= 0) {
                    result.errors.append({ op.value(QStringLiteral("opId")).toInt(),
                                           SyncErrorClass::Retry,
                                           QStringLiteral("failed to auto-open cash session: %1")
                                               .arg(m_db.lastError()) });
                    continue;
                }
                autoOpened = true;
            }
            applied = applySale(op, sessionId, &error);
            if (autoOpened && !error.isEmpty()) {
                discardEmptyAutoSession(m_db, sessionId);
            }
            break;
        }
        case static_cast<int>(app::core::SyncOpType::CustomerDebt): {
            applied = applyDebt(op, &error);
            break;
        }
        case static_cast<int>(app::core::SyncOpType::CustomerPayment): {
            if (!open.has_value()) {
                result.errors.append({ op.value(QStringLiteral("opId")).toInt(),
                                       SyncErrorClass::Retry,
                                       QStringLiteral("no open cash session on the PC; open one in the desktop app and retry") });
                continue;
            }
            applied = applyPayment(op, open->id, &error);
            break;
        }
        case static_cast<int>(app::core::SyncOpType::Purchase):
            applied = applyPurchase(op, &error);
            break;
        default:
            error = QStringLiteral("unknown operation type %1").arg(type);
            break;
        }

        if (!error.isEmpty()) {
            result.errors.append({ applied.opId == 0 ? op.value(QStringLiteral("opId")).toInt()
                                                     : applied.opId,
                                   SyncErrorClass::Permanent, error });
        } else {
            result.applied.append(applied);
        }
    }
}

SyncAppliedOp SyncProcessor::applySale(const QJsonObject& json, int cashSessionId, QString* error)
{
    SyncAppliedOp applied;
    applied.opId = json.value(QStringLiteral("opId")).toInt();
    applied.type = QStringLiteral("sale");

    const QJsonArray itemsJson = json.value(QStringLiteral("items")).toArray();
    if (itemsJson.isEmpty()) {
        *error = QStringLiteral("sale rejected: no items on the sale");
        return applied;
    }

    // Optional on the wire: a batch from a build that predates the field omits
    // it, and a missing adjustment is simply zero. A present but malformed value
    // is refused, like every other integer here.
    long long adjustmentCents = 0;
    QString adjustmentReason;
    if (json.contains(QStringLiteral("adjustmentCents"))
        && !app::core::SyncOpCodec::readExactInteger(json.value(QStringLiteral("adjustmentCents")),
                                                     QStringLiteral("adjustmentCents of sale"),
                                                     &adjustmentCents, &adjustmentReason)) {
        *error = adjustmentReason;
        return applied;
    }

    // The phone's own total and occasion are required now, not optional. A sale
    // without them cannot be applied safely: guessing the total would re-price
    // it, and guessing the occasion would attribute it to this PC's calendar.
    long long trustedTotalCents = 0;
    QString totalReason;
    if (!json.contains(QStringLiteral("amountCents"))
        || !app::core::SyncOpCodec::readExactInteger(
            json.value(QStringLiteral("amountCents")),
            QStringLiteral("amountCents (total) of sale"), &trustedTotalCents, &totalReason)) {
        *error = totalReason.isEmpty()
                     ? QStringLiteral("sale rejected: amountCents (total) is required")
                     : QStringLiteral("sale rejected: %1").arg(totalReason);
        return applied;
    }

    long long occasionIdValue = 0;
    QString occasionReason;
    if (!json.contains(QStringLiteral("occasionId"))) {
        *error = QStringLiteral("sale rejected: occasionId is required");
        return applied;
    }
    if (!app::core::SyncOpCodec::readExactInteger(json.value(QStringLiteral("occasionId")),
                                                  QStringLiteral("occasionId of sale"),
                                                  &occasionIdValue, &occasionReason)) {
        *error = QStringLiteral("sale rejected: %1").arg(occasionReason);
        return applied;
    }
    if (occasionIdValue < INT_MIN || occasionIdValue > INT_MAX) {
        *error = QStringLiteral("sale rejected: occasionId is out of range");
        return applied;
    }
    const int trustedOccasionId = static_cast<int>(occasionIdValue);

    QVector<app::core::SaleItem> items;
    for (int index = 0; index < itemsJson.size(); ++index) {
        const QJsonValue value = itemsJson.at(index);
        if (!value.isObject()) {
            *error = QStringLiteral("sale rejected: line %1 is not an object").arg(index + 1);
            return applied;
        }
        const QJsonObject itemJson = value.toObject();
        app::core::SaleItem item;
        item.productId = itemJson.value(QStringLiteral("productId")).toInt();

        // The same reader the codec uses, so a batch is read by one rule
        // wherever it arrives from: a whole number, as a string or as an old
        // build's JSON number within +/- 2^53.
        QString reason;
        if (!app::core::SyncOpCodec::readExactInteger(itemJson.value(QStringLiteral("quantity")),
                                                      QStringLiteral("quantity of sale item %1").arg(index),
                                                      &item.quantity, &reason)) {
            *error = reason;
            return applied;
        }
        if (!app::core::SyncOpCodec::readExactInteger(itemJson.value(QStringLiteral("unitPriceCents")),
                                                      QStringLiteral("unitPriceCents of sale item %1").arg(index),
                                                      &item.unitPriceCents, &reason)) {
            *error = reason;
            return applied;
        }
        // Optional, as above. resolveSaleItems decides the effective kind and
        // count from the central product, so these reach it as the device's
        // claim and are confirmed (or corrected) against the shared definition.
        item.unitKind = itemJson.value(QStringLiteral("unitKind")).toString();
        if (itemJson.contains(QStringLiteral("piecesConsumed"))
            && !app::core::SyncOpCodec::readExactInteger(
                itemJson.value(QStringLiteral("piecesConsumed")),
                QStringLiteral("piecesConsumed of sale item %1").arg(index), &item.piecesConsumed, &reason)) {
            *error = reason;
            return applied;
        }
        items.append(item);
    }

    const QString deviceId = json.value(QStringLiteral("deviceId")).toString();
    QDateTime occurredAt;
    if (!readOccurredAt(json, &occurredAt, error)) {
        return applied;
    }
    app::core::SyncApplyToken token;
    token.opId = applied.opId;
    token.deviceId = deviceId;
    const app::data::SaleRecordResult result = m_sales.recordSale(
        items, cashSessionId, deviceId, /*allowOversold=*/false, &token, adjustmentCents, {},
        occurredAt.toString(Qt::ISODateWithMs), /*source=*/{},
        /*trustRemotePrices=*/true, trustedTotalCents, trustedOccasionId);
    if (!result.ok) {
        *error = QStringLiteral("sale rejected: %1").arg(result.error);
        return applied;
    }
    applied.entityId = result.saleId;
    applied.totalCents = result.totalCents;
    applied.cogsCents = result.cogsCents;
    applied.alreadyApplied = result.alreadyApplied;
    return applied;
}

SyncAppliedOp SyncProcessor::applyDebt(const QJsonObject& json, QString* error)
{
    SyncAppliedOp applied;
    applied.opId = json.value(QStringLiteral("opId")).toInt();
    applied.type = QStringLiteral("customer_debt");

    const int customerId = json.value(QStringLiteral("entityId")).toInt();
    if (customerId <= 0) {
        *error = QStringLiteral("customer_debt requires a valid customer id");
        return applied;
    }

    const QJsonArray itemsJson = json.value(QStringLiteral("items")).toArray();
    if (itemsJson.isEmpty()) {
        *error = QStringLiteral("customer_debt has no items");
        return applied;
    }

    // Optional on the wire, exactly as in applySale.
    long long adjustmentCents = 0;
    QString adjustmentReason;
    if (json.contains(QStringLiteral("adjustmentCents"))
        && !app::core::SyncOpCodec::readExactInteger(json.value(QStringLiteral("adjustmentCents")),
                                                     QStringLiteral("adjustmentCents of customer_debt"),
                                                     &adjustmentCents, &adjustmentReason)) {
        *error = adjustmentReason;
        return applied;
    }

    QVector<app::core::SaleItem> items;
    for (int index = 0; index < itemsJson.size(); ++index) {
        const QJsonValue value = itemsJson.at(index);
        if (!value.isObject()) {
            *error = QStringLiteral("customer_debt item is not an object");
            return applied;
        }
        const QJsonObject itemJson = value.toObject();
        app::core::SaleItem item;
        item.productId = itemJson.value(QStringLiteral("productId")).toInt();

        QString reason;
        if (!app::core::SyncOpCodec::readExactInteger(itemJson.value(QStringLiteral("quantity")),
                                                      QStringLiteral("quantity of customer_debt item %1").arg(index),
                                                      &item.quantity, &reason)) {
            *error = reason;
            return applied;
        }
        if (!app::core::SyncOpCodec::readExactInteger(itemJson.value(QStringLiteral("unitPriceCents")),
                                                      QStringLiteral("unitPriceCents of customer_debt item %1")
                                                          .arg(index),
                                                      &item.unitPriceCents, &reason)) {
            *error = reason;
            return applied;
        }
        // Optional, as above; resolveSaleItems confirms the kind and count
        // against the central product.
        item.unitKind = itemJson.value(QStringLiteral("unitKind")).toString();
        if (itemJson.contains(QStringLiteral("piecesConsumed"))
            && !app::core::SyncOpCodec::readExactInteger(
                itemJson.value(QStringLiteral("piecesConsumed")),
                QStringLiteral("piecesConsumed of customer_debt item %1").arg(index), &item.piecesConsumed,
                &reason)) {
            *error = reason;
            return applied;
        }
        items.append(item);
    }

    const QString deviceId = json.value(QStringLiteral("deviceId")).toString();
    QDateTime occurredAt;
    if (!readOccurredAt(json, &occurredAt, error)) {
        return applied;
    }
    app::core::SyncApplyToken token;
    token.opId = applied.opId;
    token.deviceId = deviceId;
    const app::data::SaleRecordResult result = m_sales.recordCustomerDebt(
        customerId, items, deviceId, /*allowOversold=*/false, &token, adjustmentCents, {},
        occurredAt.toString(Qt::ISODateWithMs));
    if (!result.ok) {
        *error = QStringLiteral("customer debt rejected: %1").arg(result.error);
        return applied;
    }
    applied.entityId = result.saleId;
    applied.totalCents = result.totalCents;
    applied.cogsCents = result.cogsCents;
    applied.alreadyApplied = result.alreadyApplied;
    return applied;
}

SyncAppliedOp SyncProcessor::applyPurchase(const QJsonObject& json, QString* error)
{
    SyncAppliedOp applied;
    applied.opId = json.value(QStringLiteral("opId")).toInt();
    applied.type = QStringLiteral("purchase");

    QString reason;
    long long totalCostCents = 0;
    if (!app::core::SyncOpCodec::readExactInteger(
            json.value(QStringLiteral("amountCents")),
            QStringLiteral("amountCents of purchase"), &totalCostCents, &reason)) {
        *error = reason;
        return applied;
    }
    if (totalCostCents < 0) {
        *error = QStringLiteral("purchase total cannot be negative");
        return applied;
    }

    const QJsonArray itemsJson = json.value(QStringLiteral("items")).toArray();
    if (itemsJson.isEmpty()) {
        *error = QStringLiteral("purchase has no items");
        return applied;
    }

    struct ParsedLine {
        int productId = 0;
        long long quantity = 0;
        long long pieces = 0;
        QString unitKind;
    };
    QVector<ParsedLine> lines;
    lines.reserve(itemsJson.size());
    long long totalPieces = 0;
    for (int index = 0; index < itemsJson.size(); ++index) {
        const QJsonValue value = itemsJson.at(index);
        if (!value.isObject()) {
            *error = QStringLiteral("purchase item is not an object");
            return applied;
        }
        const QJsonObject itemJson = value.toObject();
        ParsedLine line;
        line.productId = itemJson.value(QStringLiteral("productId")).toInt();
        if (line.productId == 0) {
            *error = QStringLiteral("purchase item has no product id");
            return applied;
        }
        if (!app::core::SyncOpCodec::readExactInteger(
                itemJson.value(QStringLiteral("quantity")),
                QStringLiteral("quantity of purchase item %1").arg(index),
                &line.quantity, &reason)) {
            *error = reason;
            return applied;
        }
        if (itemJson.contains(QStringLiteral("piecesConsumed"))) {
            if (!app::core::SyncOpCodec::readExactInteger(
                    itemJson.value(QStringLiteral("piecesConsumed")),
                    QStringLiteral("piecesConsumed of purchase item %1").arg(index),
                    &line.pieces, &reason)) {
                *error = reason;
                return applied;
            }
        }
        if (line.pieces <= 0) {
            line.pieces = line.quantity;
        }
        if (line.pieces <= 0) {
            *error = QStringLiteral("purchase item %1 has no positive quantity").arg(index);
            return applied;
        }
        line.unitKind = itemJson.value(QStringLiteral("unitKind")).toString();
        if (line.pieces > LLONG_MAX - totalPieces) {
            *error = QStringLiteral("purchase piece count overflows");
            return applied;
        }
        totalPieces += line.pieces;
        lines.append(line);
    }

    const QString deviceId = json.value(QStringLiteral("deviceId")).toString();
    QDateTime occurredAt;
    if (!readOccurredAt(json, &occurredAt, error)) {
        return applied;
    }
    if (!occurredAt.isValid()) {
        occurredAt = QDateTime::currentDateTime();
    }

    if (!m_db.beginWriteTransaction()) {
        *error = m_db.lastError();
        return applied;
    }

    auto rollbackWith = [this](const QString& message) {
        m_db.rollback();
        return message;
    };

    app::data::SupplierRepository suppliers(m_db);
    QString supplierName = json.value(QStringLiteral("supplierName")).toString().trimmed();
    if (supplierName.isEmpty()) {
        supplierName = QStringLiteral("Achats téléphone");
    }
    std::optional<app::core::Supplier> supplier = suppliers.findByName(supplierName);
    int supplierId = supplier.has_value() ? supplier->id : 0;
    if (supplierId == 0) {
        app::core::Supplier created;
        created.name = supplierName;
        supplierId = suppliers.save(created);
        if (supplierId == 0) {
            *error = rollbackWith(m_db.lastError().isEmpty()
                                      ? QStringLiteral("the purchase supplier could not be created")
                                      : m_db.lastError());
            return applied;
        }
    }

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    app::core::Purchase header;
    header.supplierId = supplierId;
    header.invoiceNumber = QStringLiteral("");
    header.purchasedAt = occurredAt.toString(Qt::ISODateWithMs);
    header.subtotalCents = totalCostCents;
    header.vatCents = 0;
    header.totalCents = totalCostCents;
    header.paidCents = 0;
    header.method = app::core::SupplierPaymentMethod::Credit;
    header.addToStock = true;
    header.note = json.value(QStringLiteral("note")).toString();
    if (header.note.isEmpty()) {
        header.note = QStringLiteral("Achat téléphone");
    }
    header.createdAt = now;
    const int purchaseId = app::data::PurchaseRepository(m_db).insert(header);
    if (purchaseId == 0) {
        *error = rollbackWith(m_db.lastError().isEmpty()
                                  ? QStringLiteral("the purchase could not be inserted")
                                  : m_db.lastError());
        return applied;
    }

    app::data::PurchaseItemRepository purchaseItems(m_db);
    app::data::StockMovementRepository movements(m_db);
    app::data::ProductRepository products(m_db);

    long long allocated = 0;
    for (int index = 0; index < lines.size(); ++index) {
        const ParsedLine& line = lines.at(index);
        const std::optional<app::core::Product> product = products.findById(line.productId);
        if (!product.has_value()) {
            *error = rollbackWith(QStringLiteral("purchase item references unknown product %1")
                                      .arg(line.productId));
            return applied;
        }

        long long lineTotal = index == lines.size() - 1
            ? totalCostCents - allocated
            : static_cast<long long>(
                  (static_cast<long double>(totalCostCents) * line.pieces) / totalPieces);
        allocated += lineTotal;
        const long long unitPrice = line.pieces > 0 ? lineTotal / line.pieces : 0;

        app::core::PurchaseItem item;
        item.purchaseId = purchaseId;
        item.productId = line.productId;
        item.description = product->name;
        item.quantity = line.quantity > 0 ? line.quantity : line.pieces;
        item.unit = product->unit.isEmpty() ? QStringLiteral("piece") : product->unit;
        item.unitPriceCents = unitPrice;
        item.totalCents = lineTotal;
        item.unitKind = line.unitKind.isEmpty() ? QStringLiteral("piece") : line.unitKind;
        item.piecesReceived = line.pieces;
        if (purchaseItems.insert(item) == 0) {
            *error = rollbackWith(m_db.lastError());
            return applied;
        }

        app::core::StockMovement movement;
        movement.productId = line.productId;
        movement.delta = line.pieces;
        movement.reason = QStringLiteral("purchase");
        movement.reference = QStringLiteral("Purchase #%1").arg(purchaseId);
        movement.createdAt = QDateTime::currentDateTime();
        if (movements.insert(movement) == 0) {
            *error = rollbackWith(m_db.lastError());
            return applied;
        }

        if (!products.updateAverageCost(line.productId, product->quantity,
                                        product->costPriceCents, line.pieces,
                                        unitPrice)) {
            *error = rollbackWith(m_db.lastError());
            return applied;
        }
    }

    app::core::AppliedOpRecord record;
    record.deviceId = deviceId;
    record.opId = applied.opId;
    record.opType = static_cast<int>(app::core::SyncOpType::Purchase);
    record.entityId = purchaseId;
    record.totalCents = totalCostCents;
    record.appliedAt = QDateTime::currentDateTime();
    if (m_appliedOps.insert(record) == 0) {
        *error = rollbackWith(m_db.lastError().isEmpty()
                                  ? QStringLiteral("the purchase could not be journalled")
                                  : m_db.lastError());
        return applied;
    }

    if (!m_db.commit()) {
        *error = m_db.lastError();
        return applied;
    }

    applied.entityId = purchaseId;
    applied.totalCents = totalCostCents;
    return applied;
}

SyncAppliedOp SyncProcessor::applyPayment(const QJsonObject& json, int cashSessionId, QString* error)
{
    SyncAppliedOp applied;
    applied.opId = json.value(QStringLiteral("opId")).toInt();
    applied.type = QStringLiteral("customer_payment");

    const int customerId = json.value(QStringLiteral("entityId")).toInt();

    // amountCents may be a string or an old build's JSON number, but it has to be a
    // whole number either way. A payment is money handed over, so a fractional
    // or out-of-range value is refused rather than rounded into a different
    // amount of money than the till that sent it.
    QString reason;
    long long amountCents = 0;
    if (!app::core::SyncOpCodec::readExactInteger(json.value(QStringLiteral("amountCents")),
                                                  QStringLiteral("amountCents of customer_payment"),
                                                  &amountCents, &reason)) {
        *error = reason;
        return applied;
    }

    const QString note = json.value(QStringLiteral("note")).toString();
    const QString deviceId = json.value(QStringLiteral("deviceId")).toString();
    QDateTime occurredAt;
    if (!readOccurredAt(json, &occurredAt, error)) {
        return applied;
    }
    app::core::SyncApplyToken token;
    token.opId = applied.opId;
    token.deviceId = deviceId;
    const app::data::PaymentResult result =
        m_payments.recordCustomerPayment(customerId, amountCents, cashSessionId, note, &token,
                                         occurredAt);
    if (!result.ok) {
        *error = result.error;
        return applied;
    }
    applied.entityId = result.paymentId;
    applied.totalCents = result.amountCents;
    applied.alreadyApplied = result.alreadyApplied;
    return applied;
}

} // namespace app::network