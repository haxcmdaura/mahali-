#pragma once

#include <optional>

#include <QVector>

#include "database.h"

namespace app::data {

struct SupplierInvoice {
    int id = 0;
    QString uuid;
    QString localPath;
    QString status;
    QString createdAt;
};

class SupplierInvoiceRepository {
public:
    explicit SupplierInvoiceRepository(Database& db);

    QVector<SupplierInvoice> findAll() const;
    std::optional<SupplierInvoice> findByUuid(const QString& uuid) const;
    int insert(const SupplierInvoice& invoice);
    bool updateStatus(const QString& uuid, const QString& status);

    // The PC keeps received images in its own app-data folder and stores only
    // the path relative to AppDataLocation, so the database stays portable.
    // These helpers are the one place the endpoint and the desktop page agree
    // on where the bytes live; the phone uses its own supplier_invoices folder.
    static QString pcImageDirectory();
    static QString pcImagePath(const QString& storedPath);

private:
    Database& m_db;
};

} // namespace app::data
