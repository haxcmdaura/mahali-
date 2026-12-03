#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariant>

#include <functional>
#include <memory>

class QImage;
class QBluetoothSocket;
class QBluetoothDeviceDiscoveryAgent;
class QThread;
class BarcodeScanner;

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
    // Negative staged rows plus positive rows with unsent local edits.
    Q_PROPERTY(int unsyncedProductCount READ unsyncedProductCount NOTIFY productsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingCountChanged)
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
    // False until the welcome screen has made the user choose PC sync or
    // standalone. The flag is persisted so the screen never reappears.
    Q_PROPERTY(bool isSetupCompleted READ isSetupCompleted NOTIFY setupCompletedChanged)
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
    // Bluetooth thermal printer. The MAC/name are persisted so a restart still
    // knows which printer to use; the socket is opened lazily on the first print.
    Q_PROPERTY(QVariantList foundPrinters READ foundPrinters NOTIFY foundPrintersChanged)
    Q_PROPERTY(QString currentPrinterName READ currentPrinterName NOTIFY printerChanged)
    Q_PROPERTY(bool printerConnected READ printerConnected NOTIFY printerChanged)
    Q_PROPERTY(QString printerStatus READ printerStatus NOTIFY printerStatusChanged)
    Q_PROPERTY(int lastSaleId READ lastSaleId NOTIFY lastSaleIdChanged)
    Q_PROPERTY(QVariantList customers READ customers NOTIFY customersChanged)
    Q_PROPERTY(QVariantList recentPurchases READ recentPurchases NOTIFY purchasesChanged)

public:
    explicit AndroidBackend(app::data::Database& db, QObject* parent = nullptr);
    // The outbox drain runs on a worker thread; joining it here keeps a QThread
    // from being destroyed mid-request when the QML engine tears the backend
    // down at shutdown.
    ~AndroidBackend() override;

    QVariantList products() const;
    int unsyncedProductCount() const;
    QString lastError() const;
    int pendingCount() const { return m_pendingCount; }
    bool syncing() const { return m_syncing; }

    bool isSetupCompleted() const { return m_setupCompleted; }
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

    QVariantList foundPrinters() const { return m_foundPrinters; }
    QString currentPrinterName() const { return m_printerName; }
    bool printerConnected() const;
    QString printerStatus() const { return m_printerStatus; }
    int lastSaleId() const { return m_lastSaleId; }
    QVariantList customers() const { return m_customers; }
    QVariantList recentPurchases() const { return m_recentPurchases; }

    // Each setter writes the value through to the settings table immediately,
    // so it survives a restart without a separate "save" step.
    void setServerUrl(const QString& serverUrl);
    void setSyncKey(const QString& syncKey);
    void setDeviceName(const QString& deviceName);

    // First-run choice. Standalone clears server_url so every sync/pull/push
    // control hides; connected keeps the URL the Settings page will fill in.
    Q_INVOKABLE void completeSetup(bool standaloneMode);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void syncProducts();

    // Phone-side product editing. A new product is staged under a negative id;
    // saveProduct/adjustStock mark it dirty so the next syncProductsToPc()
    // pushes it and adopts the PC's positive id.
    Q_INVOKABLE bool saveProduct(const QVariantMap& productData);
    Q_INVOKABLE bool adjustStock(int productId, long long delta, const QString& reason);
    Q_INVOKABLE void syncProductsToPc();

    // GET /api/health against the stored server. Health takes no HMAC; a 200
    // means the PC is reachable, which is all the settings page needs to say.
    Q_INVOKABLE void testConnection();

    // Flush queued sales, then pull the product catalog, both using the stored
    // connection.
    Q_INVOKABLE void syncNow();

    // Customer accounts. Phone-created rows get negative ids exactly like
    // products; syncCustomers pushes them, adopts the PC ids, pulls the active
    // list, and rewrites any queued customer debt before the outbox drains.
    Q_INVOKABLE void syncCustomers();
    Q_INVOKABLE bool saveCustomer(const QVariantMap& customerData);
    // Records a credit sale: one customer transaction plus its item lines, a
    // stock movement, and a CustomerDebt outbox operation. customerId may be
    // negative (a phone-created customer) but not 0.
    Q_INVOKABLE bool sendDebtSale(const QVariantList& items, double totalAmount,
                                  int customerId);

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

    // Barcode/QR scanning. QML passes the VideoOutput.videoSink; frames are
    // decoded by ZXing on a worker, so the QML thread is never blocked.
    Q_INVOKABLE void startBarcodeScan(QObject* videoSink);
    Q_INVOKABLE void stopBarcodeScan();

    // Bluetooth thermal printer (SPP). Discovery and connection are entirely
    // asynchronous; printing reads the sale, formats ESC/POS, and writes to the
    // socket without blocking the UI thread. A failed print never fails a sale.
    Q_INVOKABLE void scanPrinters();
    Q_INVOKABLE void connectToPrinter(const QString& address);
    Q_INVOKABLE void disconnectPrinter();
    Q_INVOKABLE void printReceipt(int saleId);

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

    // Phone purchase: increases this phone's stock by `piecesConsumed`, records
    // the purchase locally, and queues a Purchase operation for the PC.
    Q_INVOKABLE bool recordPurchase(int productId, long long piecesConsumed,
                                    double totalCost);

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
    void setupCompletedChanged();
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
    void barcodeDetected(const QString& text);
    void printersFound(const QVariantList& printers);
    void foundPrintersChanged();
    void printerChanged();
    void printerStatusChanged(const QString& status);
    void lastSaleIdChanged();
    void customersChanged();
    void purchasesChanged();
    void customerSyncFinished(bool ok);
    // Emitted once per syncProductsToPc() call, including early exits.
    void productSyncFinished(bool ok);

private:
    void setLastError(const QString& error);
    QString saveSupplierInvoiceImage(const QImage& image);
    void setSyncing(bool syncing);
    void refreshPendingCount();
    void refreshCustomers();
    void refreshRecentPurchases();
    void pullCustomers();
    void loadStoredConnection();
    void scheduleFlush();

    void requestBluetoothPermission(std::function<void()> onGranted);
    void startPrinterScan();
    void addFoundPrinter(const QString& address, const QString& name);
    void connectToPrinterNow(const QString& address);
    void ensurePrinterSocket();
    void writePendingReceipt();
    void setPrinterStatus(const QString& status);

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
    QVariantList m_customers;
    QVariantList m_recentPurchases;
    // PC-side balances are a snapshot, not a local ledger. Kept here so a
    // pulled customer shows what the PC says they owe; local credit sales add
    // to it until the next pull replaces the snapshot.
    QHash<int, long long> m_customerBalanceBase;
    QVariantList m_foundPrinters;
    QString m_printerAddress;
    QString m_printerName;
    QString m_printerStatus;
    QByteArray m_pendingReceipt;
    int m_pendingPrintSaleId = 0;
    int m_lastSaleId = 0;
    bool m_printing = false;
    QBluetoothSocket* m_printerSocket = nullptr;
    std::unique_ptr<BarcodeScanner> m_barcodeScanner;
    QBluetoothDeviceDiscoveryAgent* m_discoveryAgent = nullptr;
    int m_pendingCount = 0;
    bool m_loadingStoreSales = false;
    bool m_syncing = false;
    bool m_setupCompleted = false;
    bool m_connectionTesting = false;
    bool m_flushScheduled = false;
    bool m_productSyncRunning = false;
    bool m_customerSyncRunning = false;
    QThread* m_flushThread = nullptr;
    // Set by syncNow(): after the product push finishes, continue with the
    // outbox and the catalog pull so a sale of a new product is remapped first.
    bool m_syncNowPending = false;
};
