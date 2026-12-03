#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QVector>

namespace app::android {

// One line of the receipt. Kept free of Bluetooth and database types so the
// formatter can be exercised by the desktop tests.
struct ReceiptLine {
    QString name;
    long long quantity = 0;
    long long unitPriceCents = 0;
    long long lineTotalCents = 0;
    QString unitKind = QStringLiteral("piece");
};

namespace printer_detail {

inline QString money(long long cents)
{
    const bool negative = cents < 0;
    const long long absolute = negative ? -cents : cents;
    return QStringLiteral("%1%2.%3")
        .arg(negative ? QStringLiteral("-") : QString())
        .arg(absolute / 100)
        .arg(absolute % 100, 2, 10, QLatin1Char('0'));
}

inline QString quantityText(const ReceiptLine& line)
{
    // Weight is stored in grams and priced per kilogram, exactly as the cart
    // stores it. Showing grams would make the printed unit price look absurd.
    if (line.unitKind == QLatin1String("weight")) {
        return QStringLiteral("%1 kg").arg(
            QString::number(static_cast<double>(line.quantity) / 1000.0, 'f', 3));
    }
    // A package line's quantity counts cartons; the price beside it is the
    // carton price, so the receipt must say cartons, not pieces.
    if (line.unitKind == QLatin1String("package")) {
        return QStringLiteral("%1 ctn").arg(line.quantity);
    }
    return QString::number(line.quantity);
}

// 58 mm paper is 32 characters at the normal font. The 80 mm printers accept
// the same lines, so this width keeps one formatter usable on both.
inline QString paddedLine(const QString& left, const QString& right, int width)
{
    int pad = width - left.size() - right.size();
    if (pad < 1) {
        pad = 1;
    }
    return left + QString(pad, QLatin1Char(' ')) + right;
}

} // namespace printer_detail

// Raw ESC/POS bytes for a customer receipt:
//   ESC @       initialise
//   ESC a 1/0   centre / left
//   ESC E 1/0   bold on / off
//   ESC d 3     feed three lines
//   GS V A 0x10 partial cut
inline QByteArray formatEscPosReceipt(const QString& receiptNumber,
                                      const QDateTime& createdAt,
                                      const QVector<ReceiptLine>& lines,
                                      long long totalCents,
                                      const QString& footer = QString())
{
    constexpr int kWidth = 32;
    QByteArray out;
    out += QByteArray::fromHex("1b40"); // ESC @
    out += QByteArray::fromHex("1b6101"); // centre
    out += QByteArray::fromHex("1b4501"); // bold on
    out += QByteArrayLiteral("MAHALI\n");
    out += QByteArray::fromHex("1b4500"); // bold off
    out += receiptNumber.toUtf8() + '\n';
    out += createdAt.toString(QStringLiteral("yyyy-MM-dd HH:mm")).toUtf8() + '\n';
    out += QByteArray::fromHex("1b6100"); // left
    out += QByteArray(kWidth, '-') + '\n';

    for (const ReceiptLine& line : lines) {
        QString name = line.name.simplified();
        if (name.isEmpty()) {
            name = QStringLiteral("Article");
        }
        if (name.size() > kWidth) {
            name = name.left(kWidth);
        }
        out += name.toUtf8() + '\n';

        const QString left =
            QStringLiteral("  %1 x %2")
                .arg(printer_detail::quantityText(line),
                     printer_detail::money(line.unitPriceCents));
        out += printer_detail::paddedLine(
                   left, printer_detail::money(line.lineTotalCents), kWidth)
                   .toUtf8()
               + '\n';
    }

    out += QByteArray(kWidth, '-') + '\n';
    out += QByteArray::fromHex("1b4501"); // bold on
    out += printer_detail::paddedLine(QStringLiteral("TOTAL"),
                                      printer_detail::money(totalCents), kWidth)
               .toUtf8()
           + '\n';
    out += QByteArray::fromHex("1b4500"); // bold off
    out += QByteArray::fromHex("1b6101"); // centre
    out += (footer.isEmpty() ? QStringLiteral("Merci de votre visite") : footer)
               .toUtf8()
           + '\n';
    out += QByteArray::fromHex("1b6403"); // ESC d 3
    out += QByteArray::fromHex("1d564110"); // GS V A 0x10
    return out;
}

} // namespace app::android
