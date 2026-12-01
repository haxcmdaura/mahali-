#pragma once

#include <QObject>
#include <QString>
#include <QVariant>

class QImage;

namespace app::data {
class Database;
}

// The C++ surface the QML side sees: the product list, the sales path, and the
// connection settings the Réglages page edits. The connection is stored once in
// the settings table so no two pages disagree about where the PC lives.
class AndroidBackend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList products READ products NOTIFY productsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingCountChanged)
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY connectionChanged)
    Q_PROPERTY(QString syncKey READ syncKey WRITE setSyncKey NOTIFY connectionChanged)
    Q_PROPERTY(QString deviceId READ deviceId NOTIFY connectionChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY connectionChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    // Qt 6.5.3's Android still-capture callback crashes when the camera HAL
    // omits CONTROL_AF_STATE. The null check landed in 6.5.5 and 6.6.2; QML
    // uses this to choose the safe preview-frame capture path on older builds.
    Q_PROPERTY(bool stillCaptureSafe READ stillCaptureSafe CONSTANT)
    Q_PROPERTY(bool connectionTesting READ connectionTesting NOTIFY connectionTestingChanged)
    Q_PROPERTY(QString lastConnectionTest READ lastConnectionTest NOTIFY lastConnectionTestChanged)
    Q_PROPERTY(QVariantList localSales READ localSales NOTIFY localSalesChanged)
    Q_PROPERTY(QVariantList storeSales READ storeSales NOTIFY storeSalesChanged)
    Q_PROPERTY(bool loadingStoreSales READ loadingStoreSales NOTIFY loadingStoreSalesChanged)
    Q_PROPERTY(QVariantList occasions READ occasions NOTIFY occasionsChanged)
    Q_PROPERTY(QVariantList occasionOffers READ occasionOffers NOTIFY occasionsChanged)
    Q_PROPERTY(QVariantMap currentOccasion READ currentOccasion NOTIFY occasionsChanged)
    Q_PROPERTY(QString occasionMode READ occasionMode NOTIFY occasionsChanged)
    Q_PROPERTY(QVariantList supplierInvoices READ supplierInvoices NOTIFY supplierInvoicesChanged)

public:
    explicit AndroidBackend(app::data::Database& db, QObject* parent = nullptr);

    QVariantList products() const;
    QString lastError() const;
    int pendingCount() const { return m_pendingCount; }
    bool syncing() const { return m_syncing; }

    QString serverUrl() const { return m_serverUrl; }
    QString syncKey() const { return m_syncKey; }
    QString deviceId() const { return m_deviceId; }
    QString deviceName() const { return m_deviceName; }
    QString appVersion() const;
    bool stillCaptureSafe() const;
    bool connectionTesting() const { return m_connectionTesting; }
    QString lastConnectionTest() const { return m_lastConnectionTest; }

    QVariantList localSales() const { return m_localSales; }
    QVariantList storeSales() const { return m_storeSales; }
    bool loadingStoreSales() const { return m_loadingStoreSales; }

    QVariantList occasions() const { return m_occasions; }
    QVariantList occasionOffers() const { return m_occasionOffers; }
    QVariantMap currentOccasion() const;
    QString occasionMode() const;

    QVariantList supplierInvoices() const { return m_supplierInvoices; }

    // Each setter writes the value through to the settings table immediately,
    // so it survives a restart without a separate "save" step.
    void setServerUrl(const QString& serverUrl);
    void setSyncKey(const QString& syncKey);
    void setDeviceName(const QString& deviceName);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void syncProducts();

    // GET /api/health against the stored server. Health takes no HMAC; a 200
    // means the PC is reachable, which is all the settings page needs to say.
    Q_INVOKABLE void testConnection();

    // Flush queued sales, then pull the product catalog, both using the stored
    // connection.
    Q_INVOKABLE void syncNow();

    // Rebuilds the "my sales" list from this phone's own sales rows. No network:
    // the invoices tab has to work on a dead LAN, which is the whole point of
    // saving sales locally first.
    Q_INVOKABLE void refreshLocalSales();

    // Pulls the whole shop's sales for [fromDate, toDate] (inclusive ISO dates)
    // from the PC into storeSales. Needs the stored connection; leaves storeSales
    // as it was when offline and reports through lastError.
    Q_INVOKABLE void fetchStoreSales(const QString& fromDate, const QString& toDate);

    // The lines of a sale, read from the local sale_items table. For a sale made
    // on another device those lines only exist here if the phone already has
    // them; an empty list means "header only", not "nothing was sold".
    Q_INVOKABLE QVariantList saleItems(int saleId) const;

    Q_INVOKABLE void refreshSupplierInvoices();
    Q_INVOKABLE QString supplierInvoiceCapturePath();
    Q_INVOKABLE QString saveSupplierInvoicePhoto(const QString& sourcePath);
    // Qt < 6.5.5 fallback: grab the latest preview frame instead of calling
    // ImageCapture.captureToFile(), whose Android AF callback can abort the app.
    // videoSink is the VideoOutput.videoSink object.
    Q_INVOKABLE QString saveSupplierInvoiceFrame(QObject* videoSink);
    Q_INVOKABLE void uploadSupplierInvoice(const QString& uuid);
    Q_INVOKABLE void uploadPendingSupplierInvoices();
    Q_INVOKABLE void requestCameraPermission();

    // Rebuilds the occasion/offer lists from the phone's own tables.
    Q_INVOKABLE void refreshOccasions();

    // Pulls the PC's occasions and offers and upserts them into the phone's
    // tables. Upsert, not replace: a locally created row the PC does not know
    // yet must survive the next catalog sync. Uses the stored key like products.
    Q_INVOKABLE void syncOccasions();

    // Phone-side CRUD. New rows are staged under a negative id; the next
    // pushOccasions() asks the PC for a real id and rewrites the local row.
    Q_INVOKABLE int createOccasion(const QString& name, const QString& startsAt,
                                   const QString& endsAt, const QString& icon,
                                   const QString& themeKey);
    Q_INVOKABLE bool updateOccasion(int id, const QString& name, const QString& startsAt,
                                    const QString& endsAt, const QString& icon,
                                    const QString& themeKey, bool active);
    Q_INVOKABLE bool deleteOccasion(int id);
    // offerPriceCents < 0 means "no fixed price"; discountPercent < 0 means
    // "no percentage". At least one should be >= 0 for a meaningful offer.
    Q_INVOKABLE int addOffer(int occasionId, int productId, int offerPriceCents,
                             int discountPercent);
    Q_INVOKABLE bool updateOffer(int offerId, int occasionId, int productId,
                                 int offerPriceCents, int discountPercent);
    Q_INVOKABLE bool removeOffer(int offerId);

    // Sets the local mode/active occasion, marks a local override (so a later
    // pull does not silently undo it), and pushes to the PC when connected.
    Q_INVOKABLE void setOccasionMode(const QString& mode, int activeOccasionId);
    // Drops the local override and adopts the PC's mode on the next pull.
    Q_INVOKABLE void followPcOccasionMode();
    // Pushes the phone's occasions, offers, mode and pending deletions to the
    // PC and adopts the ids the PC assigns to new rows.
    Q_INVOKABLE void pushOccasions();

    // Records the sale locally and in the outbox in one transaction, then
    // returns immediately. The network flush is deferred, so this returns true
    // for "saved locally", not "the PC has accepted it". totalAmount is kept
    // for signature compatibility; the service recomputes the total from the
    // local product rows so a stale cart cannot invent money.
    Q_INVOKABLE bool sendSale(const QVariantList& items, double totalAmount);

public slots:
    // Drains the durable outbox (up to 50 per batch) through SyncCoordinator.
    // Exposed for QML and tests; the normal path schedules it automatically.
    void flushOutbox();

signals:
    void productsChanged();
    void syncStatusChanged(const QString& status);
    void lastErrorChanged();
    void pendingCountChanged();
    void syncingChanged();
    void connectionChanged();
    void connectionTestingChanged();
    void lastConnectionTestChanged();
    void connectionTested(bool ok, const QString& message);
    void localSalesChanged();
    void storeSalesChanged();
    void loadingStoreSalesChanged();
    void occasionsChanged();
    void supplierInvoicesChanged();
    void supplierInvoiceUploadFinished(const QString& uuid, const QString& status);
    void cameraPermissionGranted(bool granted);

private:
    void setLastError(const QString& error);
    QString saveSupplierInvoiceImage(const QImage& image);
    void setSyncing(bool syncing);
    void refreshPendingCount();
    void loadStoredConnection();
    void scheduleFlush();

    app::data::Database& m_db;
    QVariantList m_cache;
    QString m_lastError;
    QString m_serverUrl;
    QString m_syncKey;
    QString m_deviceId;
    QString m_deviceName;
    QString m_lastConnectionTest;
    QVariantList m_localSales;
    QVariantList m_storeSales;
    QVariantList m_occasions;
    QVariantList m_occasionOffers;
    QVariantList m_supplierInvoices;
    int m_pendingCount = 0;
    bool m_loadingStoreSales = false;
    bool m_syncing = false;
    bool m_connectionTesting = false;
    bool m_flushScheduled = false;
};
