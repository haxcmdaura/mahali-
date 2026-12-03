#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

namespace app::core {

enum class SyncOpType { Sale, CustomerDebt, CustomerPayment, Purchase };

struct SyncItem {
    int productId = 0;
    long long quantity = 0;
    long long unitPriceCents = 0;
    // "piece", "package" or "weight"; empty means a bare piece line, which is
    // what every line on the wire before this field existed meant.
    QString unitKind = QStringLiteral("");
    // The positive count the stock arithmetic consumes for this line. Zero means
    // "not sent", and the receiving device falls back to its own product data.
    long long piecesConsumed = 0;
};

struct SyncOperation {
    int opId = 0;
    SyncOpType type = SyncOpType::Sale;
    int entityId = 0;
    long long amountCents = 0;
    // Applied on top of the sum of the item lines, the same way a locally
    // recorded sale carries it; zero for every operation before this field.
    long long adjustmentCents = 0;
    // The occasion this sale belongs to, as the sending device chose it. Zero
    // means "no occasion". A negative value is a phone-staged occasion the PC
    // has not seen yet; it is carried faithfully rather than re-derived from
    // this PC's own calendar.
    int occasionId = 0;
    QDateTime occurredAt;
    QString note = QStringLiteral("");
    // Optional supplier name for a Purchase. Empty means "use the generic
    // phone-purchases account" rather than failing the operation.
    QString supplierName = QStringLiteral("");
    QString deviceId = QStringLiteral("");
    QVector<SyncItem> items;
};

} // namespace app::core
