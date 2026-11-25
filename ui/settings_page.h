#pragma once

#include <QWidget>

#include "data/database.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace app::core {
class UpdateChecker;
}

namespace app::ui {

// Shop settings (الإعدادات): name, currency symbol used by formatMoney, zakat
// on/off, the annual zakat date, and the sync HMAC key. All of it is persisted
// through SettingRepository; currency is applied live to rendered money.
class SettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPage(app::data::Database& db, QWidget* parent = nullptr);

signals:
    // Emitted when the theme selector applies a new theme, whether or not it has
    // been saved. The shell's icons are pixmaps that a stylesheet cannot
    // recolour, so whoever owns them has to redraw them when this fires.
    void themeChanged();

public:
    void refresh();

    QString shopName() const;
    QString currencySymbol() const;
    bool zakatEnabled() const;
    QString zakatDate() const;
    QString syncKey() const;
    QString noticeText() const;

    // The dialogs live in the button handlers below; these two entry points are
    // also what the UI test drives, so a modal file picker is not needed to
    // prove the service result reached the page.
    bool backupNowTo(const QString& destinationPath, QString* error = nullptr);
    bool requestRestoreFrom(const QString& sourcePath, QString* error = nullptr);

    void setShopName(const QString& name);
    void setCurrencySymbol(const QString& symbol);
    void setZakatEnabled(bool enabled);
    void setZakatDate(const QString& date);
    void setSyncKey(const QString& key);

public slots:
    void save();

private slots:
    // Manual update check, reported to the user rather than logged.
    void checkForUpdates();
    void cleanupInactiveProducts();

private:
    void finishUpdateCheck(app::core::UpdateChecker* checker);
    void showNotice(const QString& text, bool ok);

    app::data::Database& m_db;
    QLineEdit* m_shopName;
    QLineEdit* m_currency;
    QCheckBox* m_zakat;
    QLineEdit* m_zakatDate;
    QLineEdit* m_syncKey;
    QPushButton* m_syncReveal = nullptr;
    QPushButton* m_syncCopy = nullptr;
    QLabel* m_syncCopyNotice = nullptr;
    QLabel* m_syncAddress = nullptr;
    QLabel* m_syncPort = nullptr;
    QComboBox* m_theme;
    QComboBox* m_language;
    QComboBox* m_receiptPaperSize;
    QCheckBox* m_receiptAutoPrint = nullptr;
    QLineEdit* m_receiptFooter;
    QLineEdit* m_receiptFolder = nullptr;
    QPushButton* m_save;
    QPushButton* m_checkUpdates = nullptr;
    QPushButton* m_cleanupInactive = nullptr;
    QLabel* m_preview;
    QLabel* m_notice;
};

} // namespace app::ui