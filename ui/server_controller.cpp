#include "server_controller.h"

#include <QAbstractSocket>
#include <QDateTime>
#include <QDebug>
#include <QHostAddress>
#include <QMetaObject>
#include <QNetworkInterface>
#include <QSqlQuery>
#include <QThread>

#include <exception>
#include <utility>

#include "data/cash_movement_repository.h"
#include "data/cash_session_repository.h"
#include "data/sale_repository.h"
#include "data/setting_repository.h"

namespace app::ui {

ServerControllerWorker::ServerControllerWorker(QString databasePath, QByteArray hmacKey)
    : m_databasePath(std::move(databasePath))
    , m_hmacKey(std::move(hmacKey))
{
}

ServerControllerWorker::~ServerControllerWorker()
{
    stop();
}

quint16 ServerControllerWorker::startAt(quint16 port)
{
    if (m_port != 0) {
        return m_port;
    }
    try {
        if (!m_db) {
            m_db = std::make_unique<app::data::Database>(
                m_databasePath, app::data::DatabaseMode::Server);
        }
        if (!m_server) {
            m_server = std::make_unique<network::SyncServer>(*m_db, m_hmacKey);
            connect(m_server.get(), &network::SyncServer::syncApplied, this,
                    &ServerControllerWorker::syncApplied);
        }
    } catch (const std::exception& error) {
        emit message(QString::fromUtf8(error.what()));
        return 0;
    }

    const quint16 bound = m_server->server().listen(QHostAddress::Any, port);
    if (bound != 0) {
        m_port = bound;
    }
    return bound;
}

void ServerControllerWorker::stop()
{
    if (m_server) {
        m_server->server().disconnect();
    }
    m_port = 0;
    // Release the thread-local SQLite connection while we are still on the
    // server thread; the Database destructor must not run on the GUI thread.
    m_server.reset();
    m_db.reset();
}

ServerController::ServerController(app::data::Database& db, const QByteArray& hmacKey, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_hmacKey(hmacKey)
{
    m_statsTimer.setInterval(2000);
    connect(&m_statsTimer, &QTimer::timeout, this, &ServerController::refreshStats);

    m_serverThread = new QThread(this);
    m_serverThread->setObjectName(QStringLiteral("MahaliSyncServer"));
    m_worker = new ServerControllerWorker(db.filePath(), hmacKey);
    m_worker->moveToThread(m_serverThread);
    // Standard Qt lifetime: the worker is destroyed on its own thread when the
    // thread's event loop finishes, never from the GUI thread.
    connect(m_serverThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &ServerControllerWorker::syncApplied, this,
            &ServerController::syncApplied, Qt::QueuedConnection);
    connect(m_worker, &ServerControllerWorker::message, this,
            &ServerController::message, Qt::QueuedConnection);
    m_serverThread->start();
}

ServerController::~ServerController()
{
    if (m_worker != nullptr && m_serverThread != nullptr
        && m_serverThread->isRunning()) {
        QMetaObject::invokeMethod(m_worker, "stop", Qt::BlockingQueuedConnection);
    }
    if (m_serverThread != nullptr) {
        m_serverThread->quit();
        m_serverThread->wait();
    }
    // deleted by the finished -> deleteLater connection above.
    m_worker = nullptr;
}

quint16 ServerController::configuredPort(app::data::Database& db)
{
    data::SettingRepository settings(db);
    const QString stored = settings.value(QStringLiteral("sync_port"))
                               .value_or(QString::number(kDefaultPort))
                               .trimmed();
    bool ok = false;
    const uint value = stored.toUInt(&ok);
    if (!ok || value == 0 || value > 65535) {
        return kDefaultPort;
    }
    return static_cast<quint16>(value);
}

QString ServerController::localIpAddress()
{
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            const QHostAddress address = entry.ip();
            if (address.protocol() == QAbstractSocket::IPv4Protocol
                && !address.isLoopback()) {
                return address.toString();
            }
        }
    }
    return QStringLiteral("127.0.0.1");
}

bool ServerController::start()
{
    const quint16 desired = configuredPort(m_db);
    if (startAt(desired)) {
        return true;
    }
    qWarning("mahali: sync port %u is unavailable; falling back to an OS-assigned port",
             desired);
    return startAt(0);
}

bool ServerController::startAt(quint16 port)
{
    if (m_port != 0) {
        return true; // already listening
    }
    if (m_worker == nullptr || m_serverThread == nullptr
        || !m_serverThread->isRunning()) {
        emit message(tr("تعذر تشغيل خادم المزامنة"));
        return false;
    }

    quint16 bound = 0;
    const bool invoked = QMetaObject::invokeMethod(
        m_worker, "startAt", Qt::BlockingQueuedConnection,
        Q_RETURN_ARG(quint16, bound), Q_ARG(quint16, port));
    if (!invoked || bound == 0) {
        emit message(tr("تعذر تشغيل خادم المزامنة"));
        return false;
    }

    // Any == the shop LAN (plus loopback for tests). The store clock sits on one
    // network; phones reach the PC by its LAN address.
    m_port = bound;
    refreshStats();
    m_statsTimer.start();
    emit message(tr("خادم المزامنة يعمل على المنفذ %1").arg(m_port));
    return true;
}

void ServerController::stop()
{
    m_statsTimer.stop();
    if (m_worker != nullptr && m_serverThread != nullptr
        && m_serverThread->isRunning()) {
        QMetaObject::invokeMethod(m_worker, "stop", Qt::BlockingQueuedConnection);
    }
    m_port = 0;
    refreshStats();
    emit message(tr("تم إيقاف خادم المزامنة"));
}

bool ServerController::isListening() const
{
    return m_port != 0;
}

quint16 ServerController::port() const
{
    return m_port;
}

ServerController::Stats ServerController::stats() const
{
    return m_stats;
}

int ServerController::runRetention(int days)
{
    const QDateTime cutoff = QDateTime::currentDateTime().addDays(-days);
    app::data::AppliedOpRepository journal(m_db);
    const int pruned = journal.pruneOlderThan(cutoff);
    emit message(tr("تم تنظيف سجل العمليات: %1 صفاً أقدم من %2 يوم").arg(pruned).arg(days));
    return pruned;
}

void ServerController::setStatsIntervalMs(int msec)
{
    m_statsTimer.setInterval(msec);
}

void ServerController::refreshStats()
{
    app::data::AppliedOpRepository journal(m_db);
    m_stats.appliedOps = journal.count();

    QSqlQuery devices(m_db.handle());
    m_stats.devices = 0;
    if (devices.exec(QStringLiteral("SELECT COUNT(DISTINCT device_id) FROM applied_ops"))
        && devices.next()) {
        m_stats.devices = devices.value(0).toInt();
    }

    const QDateTime today = QDateTime::currentDateTime();
    QDateTime startOfToday = today;
    startOfToday.setTime(QTime(0, 0, 0));

    app::data::SaleRepository sales(m_db);
    const auto todays = sales.findBetween(startOfToday, today);
    m_stats.salesToday = static_cast<int>(todays.size());
    long long revenue = 0;
    for (const core::Sale& sale : todays) {
        revenue += sale.totalCents;
    }
    m_stats.revenueTodayCents = revenue;

    m_stats.listening = m_port != 0;
    m_stats.port = m_port;

    emit statsChanged();
}

} // namespace app::ui