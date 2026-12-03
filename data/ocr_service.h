#pragma once

#include <QObject>
#include <QString>

class QProcess;

namespace app::data {

// The two fields the stage-1 parser is expected to find. Both are plain text:
// the operator can correct them in the review dialog before they are stored.
struct OcrInvoiceFields {
    QString supplier;
    QString total;
    QString date;
};

// Runs the tesseract CLI without blocking the UI, and owns the small,
// deliberately non-AI parser for the fields the review dialog pre-fills.
class OcrService : public QObject {
    Q_OBJECT

public:
    explicit OcrService(QObject* parent = nullptr);
    ~OcrService() override;

    // Starts `tesseract <imagePath> stdout -l fra+ara`. Exactly one run may be
    // in flight; ocrFinished(rawText) or ocrFailed(reason) is emitted later.
    void runTesseract(const QString& imagePath);

    // Pure text parsing, exposed independently so the regex rules can be tested
    // without a camera, a database, or a tesseract install.
    static OcrInvoiceFields parseText(const QString& text);

signals:
    void ocrFinished(const QString& rawText);
    void ocrFailed(const QString& error);

private:
    QProcess* m_process = nullptr;
    bool m_running = false;
};

} // namespace app::data
