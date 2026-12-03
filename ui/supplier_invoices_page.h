#pragma once

#include <QWidget>

#include "data/database.h"

class QProgressBar;
class QPushButton;
class QTableWidget;

namespace app::data {
class OcrService;
struct OcrInvoiceFields;
}

namespace app::ui {

// The desktop staging queue for supplier-invoice photos received from the
// phone. OCR is advisory: tesseract pre-fills Total and Date, the operator
// confirms or corrects them, and only then is the capture marked imported.
class SupplierInvoicesPage : public QWidget {
    Q_OBJECT

public:
    explicit SupplierInvoicesPage(app::data::Database& db, QWidget* parent = nullptr);

    void refresh();

    QTableWidget* table() const { return m_table; }
    QPushButton* importButton() const { return m_import; }
    QPushButton* ocrButton() const { return m_ocr; }
    QPushButton* createPurchaseButton() const { return m_createPurchase; }
    QProgressBar* ocrBusyIndicator() const { return m_ocrBusy; }

private slots:
    void onRowActivated(int row, int column);
    void onImportSelected();
    void onCreatePurchase();
    void onRunOcr();
    void onOcrFinished(const QString& rawText);
    void onOcrFailed(const QString& error);
    void updateActions();

private:
    void showImage(const QString& uuid);
    void showOcrReview(const QString& uuid, const QString& rawText,
                       const app::data::OcrInvoiceFields& fields);

    app::data::Database& m_db;
    QTableWidget* m_table = nullptr;
    QPushButton* m_import = nullptr;
    QPushButton* m_ocr = nullptr;
    QPushButton* m_createPurchase = nullptr;
    QProgressBar* m_ocrBusy = nullptr;
    app::data::OcrService* m_ocrService = nullptr;
    QString m_ocrUuid;
    bool m_ocrRunning = false;
};

} // namespace app::ui
