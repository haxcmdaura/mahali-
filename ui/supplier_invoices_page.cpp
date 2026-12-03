#include "supplier_invoices_page.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextEdit>
#include <QVBoxLayout>

#include "core/format_utils.h"
#include "core/purchase.h"
#include "data/date_utils.h"
#include "data/ocr_service.h"
#include "data/supplier_invoice_repository.h"
#include "data/supplier_repository.h"
#include "dialogs/purchase_dialog.h"
#include "widgets/page_header.h"
#include "widgets/ui_helpers.h"

namespace app::ui {

namespace {

constexpr int kColDate = 0;
constexpr int kColUuid = 1;
constexpr int kColStatus = 2;

QString tr(const char* text)
{
    return QCoreApplication::translate("SupplierInvoicesPage", text);
}

QString displayDate(const QString& value)
{
    if (value.isEmpty()) {
        return QStringLiteral("—");
    }
    const auto stamp = data::fromIso(value);
    if (stamp.has_value()) {
        return stamp->toLocalTime().toString(QStringLiteral("dd/MM/yyyy HH:mm"));
    }
    return value;
}

QString statusLabel(const QString& status)
{
    if (status == QStringLiteral("pending_review")) {
        return tr("En attente de vérification");
    }
    if (status == QStringLiteral("imported")) {
        return tr("Importée");
    }
    if (status == QStringLiteral("converted_to_purchase")) {
        return tr("Convertie en achat");
    }
    if (status == QStringLiteral("pending")) {
        return tr("En attente");
    }
    if (status == QStringLiteral("uploaded")) {
        return tr("Envoyée");
    }
    if (status == QStringLiteral("upload_failed")) {
        return tr("Échec");
    }
    return status;
}

} // namespace

SupplierInvoicesPage::SupplierInvoicesPage(app::data::Database& db, QWidget* parent)
    : QWidget(parent)
    , m_db(db)
{
    auto* header = new PageHeader(tr("Factures fournisseurs"),
                                  tr("Photos reçues du téléphone"));

    auto* refreshButton = new QPushButton(tr("Actualiser"));
    refreshButton->setObjectName(QStringLiteral("refreshSupplierInvoicesButton"));
    connect(refreshButton, &QPushButton::clicked, this, &SupplierInvoicesPage::refresh);
    header->addAction(refreshButton);

    m_ocr = new QPushButton(tr("Lire la facture (OCR)"));
    m_ocr->setObjectName(QStringLiteral("ocrSupplierInvoiceButton"));
    m_ocr->setEnabled(false);
    header->addAction(m_ocr);

    m_import = new QPushButton(tr("Importer dans les achats"));
    m_import->setObjectName(QStringLiteral("importSupplierInvoiceButton"));
    m_import->setEnabled(false);
    header->addAction(m_import);

    m_createPurchase = new QPushButton(tr("Créer l'achat réel"));
    m_createPurchase->setObjectName(QStringLiteral("createPurchaseButton"));
    m_createPurchase->setEnabled(false);
    header->addAction(m_createPurchase);

    m_table = new QTableWidget;
    m_table->setObjectName(QStringLiteral("supplierInvoicesTable"));
    m_table->setColumnCount(3);
    m_table->setHorizontalHeaderLabels({tr("Date"), tr("UUID"), tr("Statut")});
    m_table->setAlternatingRowColors(true);
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setDefaultSectionSize(42);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(kColDate,
                                                      QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(kColUuid, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(kColStatus,
                                                      QHeaderView::ResizeToContents);

    m_ocrBusy = new QProgressBar;
    m_ocrBusy->setObjectName(QStringLiteral("ocrBusyIndicator"));
    m_ocrBusy->setRange(0, 0);
    m_ocrBusy->setTextVisible(false);
    m_ocrBusy->setMaximumHeight(6);
    m_ocrBusy->hide();

    auto* root = new QVBoxLayout(this);
    padPageLayout(root);
    root->addWidget(header);
    root->addWidget(m_ocrBusy);
    root->addWidget(m_table, 1);

    m_ocrService = new data::OcrService(this);
    connect(m_ocrService, &data::OcrService::ocrFinished, this,
            &SupplierInvoicesPage::onOcrFinished);
    connect(m_ocrService, &data::OcrService::ocrFailed, this,
            &SupplierInvoicesPage::onOcrFailed);

    connect(m_table, &QTableWidget::cellDoubleClicked, this,
            &SupplierInvoicesPage::onRowActivated);
    connect(m_table, &QTableWidget::itemSelectionChanged, this,
            &SupplierInvoicesPage::updateActions);
    connect(m_import, &QPushButton::clicked, this,
            &SupplierInvoicesPage::onImportSelected);
    connect(m_createPurchase, &QPushButton::clicked, this,
            &SupplierInvoicesPage::onCreatePurchase);
    connect(m_ocr, &QPushButton::clicked, this, &SupplierInvoicesPage::onRunOcr);

    refresh();
}

void SupplierInvoicesPage::refresh()
{
    data::SupplierInvoiceRepository invoices(m_db);
    const QVector<data::SupplierInvoice> rows = invoices.findAll();

    {
        const QSignalBlocker blocker(m_table);
        m_table->setRowCount(0);
        for (const data::SupplierInvoice& invoice : rows) {
            const int row = m_table->rowCount();
            m_table->insertRow(row);

            auto* dateItem = new QTableWidgetItem(displayDate(invoice.createdAt));
            dateItem->setData(Qt::UserRole, invoice.uuid);
            m_table->setItem(row, kColDate, dateItem);

            auto* uuidItem = new QTableWidgetItem(invoice.uuid);
            uuidItem->setToolTip(invoice.localPath);
            m_table->setItem(row, kColUuid, uuidItem);

            auto* statusItem = new QTableWidgetItem(statusLabel(invoice.status));
            statusItem->setData(Qt::UserRole, invoice.status);
            m_table->setItem(row, kColStatus, statusItem);
        }
    }

    updateActions();
}

void SupplierInvoicesPage::onRowActivated(int row, int column)
{
    Q_UNUSED(column);
    const QTableWidgetItem* item = m_table->item(row, kColDate);
    if (!item) {
        return;
    }
    const QString uuid = item->data(Qt::UserRole).toString();
    if (uuid.isEmpty()) {
        return;
    }
    showImage(uuid);
}

void SupplierInvoicesPage::onImportSelected()
{
    const int row = m_table->currentRow();
    if (row < 0) {
        return;
    }
    const QTableWidgetItem* item = m_table->item(row, kColDate);
    if (!item) {
        return;
    }
    const QString uuid = item->data(Qt::UserRole).toString();
    if (uuid.isEmpty()) {
        return;
    }

    // A direct import is still available when the operator does not want OCR;
    // the OCR path saves the reviewed Total/Date JSON before setting the same
    // imported state.
    if (data::SupplierInvoiceRepository(m_db).updateStatus(uuid,
                                                           QStringLiteral("imported"))) {
        refresh();
    }
}

void SupplierInvoicesPage::onCreatePurchase()
{
    const int row = m_table->currentRow();
    if (row < 0) {
        return;
    }
    const QTableWidgetItem* dateItem = m_table->item(row, kColDate);
    const QTableWidgetItem* statusItem = m_table->item(row, kColStatus);
    if (!dateItem || !statusItem
        || statusItem->data(Qt::UserRole).toString() != QStringLiteral("imported")) {
        return;
    }

    const QString uuid = dateItem->data(Qt::UserRole).toString();
    data::SupplierInvoiceRepository invoices(m_db);
    const auto invoice = invoices.findByUuid(uuid);
    if (!invoice.has_value()) {
        return;
    }

    const QJsonObject parsed =
        QJsonDocument::fromJson(invoice->parsedData.toUtf8()).object();
    const QString supplierName = parsed.value(QStringLiteral("supplier")).toString().trimmed();
    const QString totalText = parsed.value(QStringLiteral("total")).toString().trimmed();
    const QString dateText = parsed.value(QStringLiteral("date")).toString().trimmed();

    const long long totalCents = parseMoney(totalText).value_or(0);
    QDate date = QDate::fromString(dateText, Qt::ISODate);
    if (!date.isValid()) {
        date = QDate::fromString(dateText, QStringLiteral("dd/MM/yyyy"));
    }
    if (!date.isValid()) {
        date = QDate::currentDate();
    }

    data::SupplierRepository suppliers(m_db);
    int supplierId = 0;
    if (!supplierName.isEmpty()) {
        const auto exact = suppliers.findByName(supplierName);
        if (exact.has_value()) {
            supplierId = exact->id;
        } else {
            for (const core::Supplier& supplier : suppliers.listActive()) {
                if (supplier.name.compare(supplierName, Qt::CaseInsensitive) == 0) {
                    supplierId = supplier.id;
                    break;
                }
            }
        }
    }

    core::Purchase initial;
    initial.supplierId = supplierId;
    initial.purchasedAt =
        data::toIso(QDateTime(date, QDateTime::currentDateTime().time()));
    initial.totalCents = totalCents;
    initial.addToStock = true;
    initial.note = tr("Depuis facture OCR %1").arg(uuid);

    const PurchaseDialogResult result =
        showPurchaseDialog(this, m_db, supplierId, initial, totalCents, supplierName);
    if (!result.saved || result.purchaseId <= 0) {
        return;
    }

    if (invoices.markConvertedToPurchase(uuid, result.purchaseId)) {
        refresh();
        return;
    }

    QMessageBox::warning(
        this, tr("Achat créé"),
        tr("L'achat #%1 est enregistré, mais la facture n'a pas pu être liée : %2")
            .arg(result.purchaseId)
            .arg(m_db.lastError()));
}

void SupplierInvoicesPage::onRunOcr()
{
    if (m_ocrRunning) {
        return;
    }
    const int row = m_table->currentRow();
    if (row < 0) {
        return;
    }
    const QTableWidgetItem* dateItem = m_table->item(row, kColDate);
    const QTableWidgetItem* statusItem = m_table->item(row, kColStatus);
    if (!dateItem || !statusItem
        || statusItem->data(Qt::UserRole).toString() != QStringLiteral("pending_review")) {
        return;
    }

    const QString uuid = dateItem->data(Qt::UserRole).toString();
    data::SupplierInvoiceRepository invoices(m_db);
    const auto invoice = invoices.findByUuid(uuid);
    if (!invoice.has_value()) {
        return;
    }

    m_ocrUuid = uuid;
    m_ocrRunning = true;
    updateActions();
    m_ocrService->runTesseract(
        data::SupplierInvoiceRepository::pcImagePath(invoice->localPath));
}

void SupplierInvoicesPage::onOcrFinished(const QString& rawText)
{
    const QString uuid = m_ocrUuid;
    m_ocrUuid.clear();
    m_ocrRunning = false;
    updateActions();

    if (uuid.isEmpty()) {
        return;
    }
    showOcrReview(uuid, rawText, data::OcrService::parseText(rawText));
}

void SupplierInvoicesPage::onOcrFailed(const QString& error)
{
    m_ocrUuid.clear();
    m_ocrRunning = false;
    updateActions();
    QMessageBox::warning(this, tr("Lecture OCR"), error);
}

void SupplierInvoicesPage::showOcrReview(const QString& uuid, const QString& rawText,
                                         const app::data::OcrInvoiceFields& fields)
{
    data::SupplierInvoiceRepository invoices(m_db);
    const auto invoice = invoices.findByUuid(uuid);
    if (!invoice.has_value()) {
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Vérifier la facture OCR"));
    dialog.setModal(true);

    auto* imageLabel = new QLabel;
    imageLabel->setAlignment(Qt::AlignCenter);
    imageLabel->setMinimumSize(420, 280);
    const QPixmap pixmap(
        data::SupplierInvoiceRepository::pcImagePath(invoice->localPath));
    if (pixmap.isNull()) {
        imageLabel->setText(tr("Image introuvable ou illisible"));
    } else {
        const QSize limit(440, 620);
        const bool tooLarge =
            pixmap.width() > limit.width() || pixmap.height() > limit.height();
        imageLabel->setPixmap(
            tooLarge ? pixmap.scaled(limit, Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation)
                     : pixmap);
    }

    auto* rawLabel = new QLabel(tr("Texte OCR brut"));
    auto* rawEdit = new QTextEdit;
    rawEdit->setObjectName(QStringLiteral("ocrRawText"));
    rawEdit->setReadOnly(true);
    rawEdit->setPlainText(rawText);
    rawEdit->setLineWrapMode(QTextEdit::NoWrap);

    auto* supplierEdit = new QLineEdit(fields.supplier);
    supplierEdit->setObjectName(QStringLiteral("ocrSupplierField"));
    auto* totalEdit = new QLineEdit(fields.total);
    totalEdit->setObjectName(QStringLiteral("ocrTotalField"));
    auto* dateEdit = new QLineEdit(fields.date);
    dateEdit->setObjectName(QStringLiteral("ocrDateField"));

    auto* form = new QFormLayout;
    form->addRow(tr("Fournisseur"), supplierEdit);
    form->addRow(tr("Total"), totalEdit);
    form->addRow(tr("Date"), dateEdit);

    auto* right = new QVBoxLayout;
    right->addWidget(rawLabel);
    right->addWidget(rawEdit, 1);
    right->addLayout(form);

    auto* body = new QHBoxLayout;
    body->addWidget(imageLabel, 0);
    body->addLayout(right, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok
                                         | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Confirmer"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Annuler"));
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        QJsonObject parsed;
        parsed.insert(QStringLiteral("supplier"), supplierEdit->text().trimmed());
        parsed.insert(QStringLiteral("total"), totalEdit->text().trimmed());
        parsed.insert(QStringLiteral("date"), dateEdit->text().trimmed());
        parsed.insert(QStringLiteral("rawText"), rawText);
        const QString json =
            QString::fromUtf8(QJsonDocument(parsed).toJson(QJsonDocument::Compact));

        data::SupplierInvoiceRepository repository(m_db);
        if (repository.updateParsedData(uuid, json, QStringLiteral("imported"))) {
            dialog.accept();
            return;
        }
        QMessageBox::warning(&dialog, tr("OCR"),
                             tr("Enregistrement impossible : %1").arg(m_db.lastError()));
    });

    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(body, 1);
    layout->addWidget(buttons);

    dialog.resize(1100, 720);
    constrainDialogToAvailableGeometry(&dialog);
    if (dialog.exec() == QDialog::Accepted) {
        refresh();
    }
}

void SupplierInvoicesPage::updateActions()
{
    const int row = m_table->currentRow();
    QString status;
    if (row >= 0) {
        const QTableWidgetItem* statusItem = m_table->item(row, kColStatus);
        if (statusItem) {
            status = statusItem->data(Qt::UserRole).toString();
        }
    }

    m_ocrBusy->setVisible(m_ocrRunning);
    m_ocr->setEnabled(!m_ocrRunning && status == QStringLiteral("pending_review"));
    m_import->setEnabled(!m_ocrRunning && !status.isEmpty()
                         && status != QStringLiteral("imported")
                         && status != QStringLiteral("converted_to_purchase"));
    m_createPurchase->setEnabled(!m_ocrRunning && status == QStringLiteral("imported"));
}

void SupplierInvoicesPage::showImage(const QString& uuid)
{
    data::SupplierInvoiceRepository invoices(m_db);
    const auto invoice = invoices.findByUuid(uuid);
    if (!invoice.has_value()) {
        return;
    }

    const QString path = data::SupplierInvoiceRepository::pcImagePath(invoice->localPath);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Facture fournisseur"));
    dialog.setModal(true);

    auto* details = new QLabel(
        tr("Date : %1\nUUID : %2").arg(displayDate(invoice->createdAt), uuid));
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->setWordWrap(true);

    auto* imageLabel = new QLabel;
    imageLabel->setAlignment(Qt::AlignCenter);
    imageLabel->setMinimumSize(320, 240);
    const QPixmap pixmap(path);
    if (pixmap.isNull()) {
        imageLabel->setText(tr("Image introuvable ou illisible"));
    } else {
        const QSize limit(880, 620);
        const bool tooLarge =
            pixmap.width() > limit.width() || pixmap.height() > limit.height();
        imageLabel->setPixmap(
            tooLarge ? pixmap.scaled(limit, Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation)
                     : pixmap);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setText(tr("Fermer"));
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(details);
    layout->addWidget(imageLabel, 1);
    layout->addWidget(buttons);

    dialog.resize(920, 760);
    constrainDialogToAvailableGeometry(&dialog);
    dialog.exec();
}

} // namespace app::ui
