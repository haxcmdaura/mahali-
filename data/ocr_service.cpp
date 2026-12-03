#include "ocr_service.h"

#include <QDate>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace app::data {

namespace {

QString normalizeDigits(QString text)
{
    for (int i = 0; i < text.size(); ++i) {
        const ushort value = text.at(i).unicode();
        if (value >= 0x0660 && value <= 0x0669) {
            // Arabic-Indic digits ٠..٩
            text[i] = QChar(ushort('0' + (value - 0x0660)));
        } else if (value >= 0x06F0 && value <= 0x06F9) {
            // Extended Arabic-Indic digits ۰..۹
            text[i] = QChar(ushort('0' + (value - 0x06F0)));
        }
    }
    return text;
}

QString normalizeWhitespace(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    text.replace(QLatin1Char('\f'), QLatin1Char('\n'));
    const QChar narrowNoBreakSpace(0x202F);
    const QChar noBreakSpace(0x00A0);
    const QChar thinSpace(0x2009);
    const QChar figureSpace(0x2007);
    for (const QChar& space : {narrowNoBreakSpace, noBreakSpace, thinSpace, figureSpace}) {
        text.replace(space, QLatin1Char(' '));
    }
    return text;
}

// Invoice amounts arrive with either European or English separators, and the
// parser's only promise is a canonical decimal string the operator can correct.
QString normalizeAmount(QString amount)
{
    amount.remove(QRegularExpression(QStringLiteral("[^0-9.,]")));
    if (amount.isEmpty()) {
        return QString();
    }

    while (amount.endsWith(QLatin1Char('.')) || amount.endsWith(QLatin1Char(','))) {
        amount.chop(1);
    }
    if (amount.isEmpty()) {
        return QString();
    }

    const int lastComma = amount.lastIndexOf(QLatin1Char(','));
    const int lastDot = amount.lastIndexOf(QLatin1Char('.'));
    if (lastComma >= 0 && lastDot >= 0) {
        if (lastComma > lastDot) {
            amount.remove(QLatin1Char('.'));
            amount.replace(QLatin1Char(','), QLatin1Char('.'));
        } else {
            amount.remove(QLatin1Char(','));
        }
    } else if (lastComma >= 0) {
        const int digitsAfter = amount.size() - lastComma - 1;
        if (digitsAfter == 2) {
            amount.replace(QLatin1Char(','), QLatin1Char('.'));
        } else {
            amount.remove(QLatin1Char(','));
        }
    } else if (lastDot >= 0) {
        const int digitsAfter = amount.size() - lastDot - 1;
        const int firstDot = amount.indexOf(QLatin1Char('.'));
        // 1.234 with a short integer part is a thousands separator in DZD
        // invoices; 12.50 is a decimal amount.
        if (amount.count(QLatin1Char('.')) > 1
            || (digitsAfter == 3 && firstDot <= 3)) {
            amount.remove(QLatin1Char('.'));
        }
    }

    return amount;
}

QString findTotal(const QString& text)
{
    // Strongest labels first: on an invoice that has both "Total HT" and
    // "Total TTC", the first number after the bare word "Total" is the wrong one.
    const QStringList labels = {
        QStringLiteral("total ttc"),
        QStringLiteral("montant ttc"),
        QStringLiteral("ttc"),
        QStringLiteral("المجموع الإجمالي"),
        QStringLiteral("الإجمالي"),
        QStringLiteral("المجموع الكلي"),
        QStringLiteral("total"),
        QStringLiteral("montant"),
        QStringLiteral("المجموع"),
    };

    for (const QString& label : labels) {
        const QRegularExpression expression(
            QStringLiteral("(?:%1)[^0-9\\n]{0,32}([0-9][0-9 \\t.,]*)")
                .arg(QRegularExpression::escape(label)),
            QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch match = expression.match(text);
        if (!match.hasMatch()) {
            continue;
        }
        const QString amount = normalizeAmount(match.captured(1));
        if (!amount.isEmpty()) {
            return amount;
        }
    }
    return QString();
}

QString dateFromParts(int year, int month, int day)
{
    const QDate date(year, month, day);
    return date.isValid() ? date.toString(Qt::ISODate) : QString();
}

QString findSupplier(const QString& text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    const QStringList labels = {
        QStringLiteral("fournisseur"),
        QStringLiteral("supplier"),
        QStringLiteral("vendor"),
        QStringLiteral("المورد"),
    };

    // Prefer an explicit "Fournisseur : ..." line; OCR often keeps it intact.
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const QString lower = line.toLower();
        for (const QString& label : labels) {
            if (!lower.contains(label)) {
                continue;
            }
            QString name = line;
            const int colon = name.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                name = name.mid(colon + 1).trimmed();
            } else {
                const int labelAt = lower.indexOf(label);
                name = line.mid(labelAt + label.length()).trimmed();
                if (name.startsWith(QLatin1Char(':'))) {
                    name = name.mid(1).trimmed();
                }
            }
            if (name.length() >= 2
                && name.contains(QRegularExpression(QStringLiteral("[\\p{L}]")))) {
                return name;
            }
        }
    }

    // Otherwise the supplier is usually the first meaningful heading. Skip the
    // vocabulary that belongs to the invoice body itself.
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.length() < 3) {
            continue;
        }
        const QString lower = line.toLower();
        if (lower.contains(QStringLiteral("facture"))
            || lower.contains(QStringLiteral("invoice"))
            || lower.contains(QStringLiteral("فاتورة"))
            || lower.contains(QStringLiteral("date"))
            || lower.contains(QStringLiteral("total"))
            || lower.contains(QStringLiteral("montant"))
            || lower.contains(QStringLiteral("tva"))
            || lower.contains(QStringLiteral("ttc"))
            || lower.contains(QStringLiteral("المجموع"))
            || lower.contains(QStringLiteral("التاريخ"))) {
            continue;
        }
        if (line.contains(QRegularExpression(QStringLiteral("\\d{2}[/.-]\\d{2}")))) {
            continue;
        }
        if (line.contains(QRegularExpression(QStringLiteral("[\\p{L}]")))) {
            return line;
        }
    }
    return QString();
}

QString findDate(const QString& text)
{
    const QRegularExpression iso(
        QStringLiteral("\\b(\\d{4})[-/.](\\d{1,2})[-/.](\\d{1,2})\\b"));
    auto matches = iso.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const QString date = dateFromParts(match.captured(1).toInt(),
                                           match.captured(2).toInt(),
                                           match.captured(3).toInt());
        if (!date.isEmpty()) {
            return date;
        }
    }

    const QRegularExpression dayFirst(
        QStringLiteral("\\b(\\d{1,2})[-/.](\\d{1,2})[-/.](\\d{4})\\b"));
    matches = dayFirst.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const QString date = dateFromParts(match.captured(3).toInt(),
                                           match.captured(2).toInt(),
                                           match.captured(1).toInt());
        if (!date.isEmpty()) {
            return date;
        }
    }
    return QString();
}

} // namespace

OcrService::OcrService(QObject* parent)
    : QObject(parent)
    , m_process(new QProcess(this))
{
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                if (!m_running) {
                    return;
                }
                m_running = false;

                const QString stdoutText =
                    QString::fromUtf8(m_process->readAllStandardOutput()).trimmed();
                const QString stderrText =
                    QString::fromUtf8(m_process->readAllStandardError()).trimmed();

                if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                    if (stdoutText.isEmpty()) {
                        emit ocrFailed(tr("Aucun texte détecté dans l'image."));
                        return;
                    }
                    emit ocrFinished(stdoutText);
                    return;
                }

                if (!stderrText.isEmpty()) {
                    emit ocrFailed(stderrText);
                } else {
                    emit ocrFailed(tr("Tesseract a échoué (code %1).").arg(exitCode));
                }
            });

    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (!m_running) {
            return;
        }
        if (error == QProcess::FailedToStart || error == QProcess::Crashed) {
            m_running = false;
            emit ocrFailed(tr("Tesseract n'a pas pu s'exécuter : %1")
                               .arg(m_process->errorString()));
        }
    });
}

OcrService::~OcrService()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(1000);
    }
}

void OcrService::runTesseract(const QString& imagePath)
{
    if (m_running) {
        emit ocrFailed(tr("Une lecture OCR est déjà en cours."));
        return;
    }
    if (!QFileInfo::exists(imagePath)) {
        emit ocrFailed(tr("Image de facture introuvable."));
        return;
    }

    const QString program = QStandardPaths::findExecutable(QStringLiteral("tesseract"));
    if (program.isEmpty()) {
        emit ocrFailed(tr("tesseract est introuvable sur ce PC."));
        return;
    }

    m_running = true;
    m_process->start(program,
                     {imagePath, QStringLiteral("stdout"), QStringLiteral("-l"),
                      QStringLiteral("fra+ara")});
}

OcrInvoiceFields OcrService::parseText(const QString& text)
{
    const QString normalized = normalizeDigits(normalizeWhitespace(text));
    OcrInvoiceFields fields;
    fields.supplier = findSupplier(normalized);
    fields.total = findTotal(normalized);
    fields.date = findDate(normalized);
    return fields;
}

} // namespace app::data
