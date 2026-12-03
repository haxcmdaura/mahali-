#include "supplier_invoice_repository.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

namespace app::data {

namespace {

const char* kColumns =
    "id, uuid, local_path, status, created_at, parsed_data, purchase_id";

SupplierInvoice invoiceFromQuery(const QSqlQuery& query)
{
    SupplierInvoice invoice;
    invoice.id = query.value(0).toInt();
    invoice.uuid = query.value(1).toString();
    invoice.localPath = query.value(2).toString();
    invoice.status = query.value(3).toString();
    invoice.createdAt = query.value(4).toString();
    invoice.parsedData = query.value(5).toString();
    invoice.purchaseId = query.value(6).toInt();
    return invoice;
}

QString textOrEmpty(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

} // namespace

SupplierInvoiceRepository::SupplierInvoiceRepository(Database& db)
    : m_db(db)
{
}

QVector<SupplierInvoice> SupplierInvoiceRepository::findAll() const
{
    QVector<SupplierInvoice> invoices;
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral("SELECT %1 FROM supplier_invoices "
                                 "ORDER BY created_at DESC, id DESC")
                      .arg(QLatin1StringView(kColumns)));
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::findAll"));
        return invoices;
    }
    while (query.next()) {
        invoices.push_back(invoiceFromQuery(query));
    }
    return invoices;
}

std::optional<SupplierInvoice> SupplierInvoiceRepository::findByUuid(const QString& uuid) const
{
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral("SELECT %1 FROM supplier_invoices WHERE uuid = ?")
                      .arg(QLatin1StringView(kColumns)));
    query.addBindValue(uuid);
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::findByUuid"));
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return invoiceFromQuery(query);
}

int SupplierInvoiceRepository::insert(const SupplierInvoice& invoice)
{
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral(
        "INSERT INTO supplier_invoices "
        "(uuid, local_path, status, created_at, parsed_data, purchase_id) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    query.addBindValue(textOrEmpty(invoice.uuid));
    query.addBindValue(textOrEmpty(invoice.localPath));
    query.addBindValue(invoice.status.trimmed().isEmpty() ? QStringLiteral("pending")
                                                           : invoice.status);
    query.addBindValue(invoice.createdAt.trimmed().isEmpty()
                           ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
                           : invoice.createdAt);
    query.addBindValue(textOrEmpty(invoice.parsedData));
    query.addBindValue(invoice.purchaseId > 0 ? invoice.purchaseId : QVariant());
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::insert"));
        return 0;
    }
    return query.lastInsertId().toInt();
}

bool SupplierInvoiceRepository::updateStatus(const QString& uuid, const QString& status)
{
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral(
        "UPDATE supplier_invoices SET status = ? WHERE uuid = ?"));
    query.addBindValue(status.trimmed().isEmpty() ? QStringLiteral("pending") : status);
    query.addBindValue(uuid);
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::updateStatus"));
        return false;
    }
    return query.numRowsAffected() > 0;
}

bool SupplierInvoiceRepository::updateParsedData(const QString& uuid,
                                                 const QString& parsedData,
                                                 const QString& status)
{
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral(
        "UPDATE supplier_invoices SET parsed_data = ?, status = ? WHERE uuid = ?"));
    query.addBindValue(textOrEmpty(parsedData));
    query.addBindValue(status.trimmed().isEmpty() ? QStringLiteral("imported") : status);
    query.addBindValue(uuid);
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::updateParsedData"));
        return false;
    }
    return query.numRowsAffected() > 0;
}

bool SupplierInvoiceRepository::markConvertedToPurchase(const QString& uuid, int purchaseId)
{
    QSqlQuery query(m_db.handle());
    query.prepare(QStringLiteral(
        "UPDATE supplier_invoices "
        "SET status = 'converted_to_purchase', purchase_id = ? WHERE uuid = ?"));
    query.addBindValue(purchaseId);
    query.addBindValue(uuid);
    if (!query.exec()) {
        m_db.recordError(query.lastError(),
                         QStringLiteral("SupplierInvoiceRepository::markConvertedToPurchase"));
        return false;
    }
    return query.numRowsAffected() > 0;
}

QString SupplierInvoiceRepository::pcImageDirectory()
{
    const QString root =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(root).filePath(QStringLiteral("pc_supplier_invoices"));
}

QString SupplierInvoiceRepository::pcImagePath(const QString& storedPath)
{
    if (storedPath.isEmpty()) {
        return storedPath;
    }
    if (QFileInfo(storedPath).isAbsolute()) {
        return storedPath;
    }
    // Rows written by the endpoint carry the whole relative path. A bare file
    // name is accepted too so a manually repaired row still opens.
    if (storedPath.startsWith(QStringLiteral("pc_supplier_invoices/"))) {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(storedPath);
    }
    return QDir(pcImageDirectory()).filePath(storedPath);
}

} // namespace app::data
