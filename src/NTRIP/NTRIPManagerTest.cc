/****************************************************************************
 *
 * (c) 2009-2020 QGROUNDCONTROL PROJECT <http://www.qgroundcontrol.org>
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#include "NTRIPManagerTest.h"

#include "Configuration/ConfigurationStoreInterface.h"
#include "NTRIPConfigurationCodec.h"
#include "NTRIPConfigurationQmlAdapter.h"
#include "NTRIPManager.h"
#include "QGCApplication.h"

#include <QFile>
#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStringList>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <memory>
#include <utility>

namespace {

NTRIPConfiguration profile(quint16 port = 2101)
{
    NTRIPConfiguration configuration;
    configuration.id = QStringLiteral("11111111-1111-4111-8111-111111111111");
    configuration.name = QStringLiteral("Original");
    configuration.hostAddress = QStringLiteral("127.0.0.1");
    configuration.port = port;
    configuration.username = QStringLiteral("test-user");
    configuration.password = QStringLiteral("original-secret");
    configuration.transport = NTRIPConfiguration::Transport::PlainTcp;
    configuration.enableVRS = false;
    return configuration;
}

QVariantMap profileDocument(const NTRIPConfiguration& configuration)
{
    NTRIPProfileDocument document;
    document.profiles.insert(configuration.id, configuration);
    return NTRIPConfigurationCodec::encode(document);
}

class TlsCaster final : public QTcpServer
{
public:
    explicit TlsCaster(const QSslConfiguration& configuration)
        : _configuration(configuration)
    {
    }

    QSslSocket* peer() const { return _peer; }

protected:
    void incomingConnection(qintptr descriptor) override
    {
        _peer = new QSslSocket(this);
        _peer->setSslConfiguration(_configuration);
        if (_peer->setSocketDescriptor(descriptor)) {
            _peer->startServerEncryption();
        }
    }

private:
    const QSslConfiguration _configuration;
    QSslSocket* _peer = nullptr;
};

class ControlledStore final : public ConfigurationStoreInterface
{
public:
    explicit ControlledStore(QVariantMap document)
        : _document(std::move(document))
    {
    }

    ReadResult read(
        const QString& key,
        QVariantMap& document,
        QString& error) const override
    {
        QMutexLocker locker(&_mutex);

        if (key != QStringLiteral("ntrip")) {
            error = QStringLiteral("Unexpected test document key.");
            return ReadResult::Error;
        }

        error.clear();
        document = _document;
        return ReadResult::Loaded;
    }

    bool write(
        const QString& key,
        const QVariantMap& document,
        QString& error) override
    {
        bool pause = false;
        bool fail = false;

        {
            QMutexLocker locker(&_mutex);

            if (key != QStringLiteral("ntrip")) {
                error = QStringLiteral("Unexpected test document key.");
                return false;
            }

            ++_writeCount;
            pause = _pauseNextWrite;
            fail = _failNextWrite;
            _pauseNextWrite = false;
            _failNextWrite = false;
            _writeBlocked = pause;
        }

        if (pause) {
            _release.acquire();
            QMutexLocker locker(&_mutex);
            _writeBlocked = false;
        }

        if (fail) {
            error = QStringLiteral("Simulated configuration write failure.");
            return false;
        }

        QMutexLocker locker(&_mutex);
        _document = document;
        error.clear();
        return true;
    }

    bool remove(const QString&, QString& error) override
    {
        QMutexLocker locker(&_mutex);
        ++_removeCount;
        _document.clear();
        error.clear();
        return true;
    }

    void pauseNextWrite(bool fail = false)
    {
        QMutexLocker locker(&_mutex);
        _pauseNextWrite = true;
        _failNextWrite = fail;
    }

    bool writeBlocked() const
    {
        QMutexLocker locker(&_mutex);
        return _writeBlocked;
    }

    void releaseWrite()
    {
        _release.release();
    }

    QVariantMap document() const
    {
        QMutexLocker locker(&_mutex);
        return _document;
    }

    int writeCount() const
    {
        QMutexLocker locker(&_mutex);
        return _writeCount;
    }

    int removeCount() const
    {
        QMutexLocker locker(&_mutex);
        return _removeCount;
    }

private:
    mutable QMutex _mutex;
    QSemaphore _release;
    QVariantMap _document;
    bool _pauseNextWrite = false;
    bool _failNextWrite = false;
    bool _writeBlocked = false;
    int _writeCount = 0;
    int _removeCount = 0;
};

// Release even when a QVERIFY/QCOMPARE returns early from the test.
class WriteGate
{
public:
    explicit WriteGate(std::shared_ptr<ControlledStore> store)
        : _store(std::move(store))
    {
    }

    ~WriteGate()
    {
        release();
    }

    void release()
    {
        if (!_released) {
            _released = true;
            _store->releaseWrite();
        }
    }

private:
    Q_DISABLE_COPY(WriteGate)

    std::shared_ptr<ControlledStore> _store;
    bool _released = false;
};

} // namespace

void NTRIPManagerTest::init()
{
    UnitTest::init();
    qRegisterMetaType<NTRIPManager::MutationResult>("NTRIPManager::MutationResult");
}

void NTRIPManagerTest::_rejectsBeforeInitialization()
{
    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    QSignalSpy rejected(&manager, &NTRIPManager::operationRejected);

    QCOMPARE(
        manager.addConfiguration(NTRIPConfigurationQmlAdapter::toValues(configuration)),
        NTRIPManager::NotReady);
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(store->writeCount(), 0);
    QVERIFY(!manager.storageBusy());
}

void NTRIPManagerTest::_commitsOnlyAfterSuccessfulWrite()
{
    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QCOMPARE(manager.connectionState(), NTRIPConnection::Disconnected);
    QVERIFY(manager.connectionId().isEmpty());
    QCOMPARE(store->writeCount(), 0);

    QSignalSpy changed(&manager, &NTRIPManager::configurationsChanged);
    QSignalSpy finished(&manager, &NTRIPManager::configurationOperationFinished);
    QSignalSpy rejected(&manager, &NTRIPManager::operationRejected);

    QVariantMap values = manager.configuration(configuration.id);
    values.insert(QStringLiteral("name"), QStringLiteral("Updated"));
    store->pauseNextWrite();
    WriteGate gate(store);

    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());

    QVERIFY(manager.storageBusy());
    QCOMPARE(manager.configuration(configuration.id).value(QStringLiteral("name")).toString(),
             configuration.name);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(finished.count(), 0);

    QCOMPARE(manager.addConfiguration(values), NTRIPManager::Busy);
    QCOMPARE(manager.removeConfiguration(configuration.id), NTRIPManager::Busy);
    QCOMPARE(rejected.count(), 2);

    gate.release();
    QTRY_COMPARE(finished.count(), 1);

    QVERIFY(!manager.storageBusy());
    QVERIFY(finished.at(0).at(2).toBool());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(manager.configuration(configuration.id).value(QStringLiteral("name")).toString(),
             QStringLiteral("Updated"));

    NTRIPProfileDocument persisted;
    QString error;
    QVERIFY2(NTRIPConfigurationCodec::decode(store->document(), persisted, error),
             qPrintable(error));
    QCOMPARE(persisted.profiles.value(configuration.id).password, configuration.password);
    QCOMPARE(persisted.profiles.value(configuration.id).id, configuration.id);
    QVERIFY(!manager.configuration(configuration.id).contains(QStringLiteral("password")));
}

void NTRIPManagerTest::_failedWritePreservesCommittedState()
{
    const auto configuration = profile();
    const QVariantMap original = profileDocument(configuration);
    auto store = std::make_shared<ControlledStore>(original);
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QSignalSpy changed(&manager, &NTRIPManager::configurationsChanged);
    QSignalSpy finished(&manager, &NTRIPManager::configurationOperationFinished);
    QVariantMap values = manager.configuration(configuration.id);
    values.insert(QStringLiteral("name"), QStringLiteral("Uncommitted"));

    store->pauseNextWrite(true);
    WriteGate gate(store);
    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());
    gate.release();

    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!finished.at(0).at(2).toBool());
    QVERIFY(!finished.at(0).at(3).toString().isEmpty());
    QVERIFY(manager.storageReady());
    QVERIFY(!manager.storageBusy());
    QCOMPARE(changed.count(), 0);
    QCOMPARE(manager.configuration(configuration.id).value(QStringLiteral("name")).toString(),
             configuration.name);
    QVERIFY(store->document() == original);
}

void NTRIPManagerTest::_rejectsInvalidAndMissingProfiles()
{
    const auto configuration = profile();
    const QVariantMap original = profileDocument(configuration);
    auto store = std::make_shared<ControlledStore>(original);
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QVariantMap values = manager.configuration(configuration.id);
    values.insert(QStringLiteral("name"), QStringLiteral("Invalid"));
    values.insert(QStringLiteral("port"), QStringLiteral("0"));

    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Invalid);
    QCOMPARE(manager.addConfiguration(values), NTRIPManager::Invalid);
    QCOMPARE(manager.configurations().size(), 1);
    QCOMPARE(manager.configuration(configuration.id).value(QStringLiteral("name")).toString(),
             configuration.name);
    QCOMPARE(store->writeCount(), 0);
    QVERIFY(store->document() == original);
    QVERIFY(!manager.storageBusy());

    QCOMPARE(manager.updateConfiguration(QStringLiteral("missing"), values),
             NTRIPManager::NotFound);
    QCOMPARE(manager.removeConfiguration(QStringLiteral("missing")), NTRIPManager::NotFound);
    QVERIFY(manager.configuration(QStringLiteral("missing")).isEmpty());
}

void NTRIPManagerTest::_addsAndRemovesProfiles()
{
    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QSignalSpy finished(&manager, &NTRIPManager::configurationOperationFinished);
    QVariantMap values = NTRIPConfigurationQmlAdapter::toValues(configuration);
    values.insert(QStringLiteral("name"), QStringLiteral("Added"));
    values.insert(QStringLiteral("passwordAction"), QStringLiteral("replace"));
    values.insert(QStringLiteral("password"), QStringLiteral("added-secret"));

    QCOMPARE(manager.addConfiguration(values), NTRIPManager::Accepted);
    QCOMPARE(manager.configurations().size(), 1);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(2).toBool());

    const QString addedId = finished.at(0).at(1).toString();
    QVERIFY(!addedId.isEmpty());
    QVERIFY(addedId != configuration.id);
    QCOMPARE(manager.configurations().size(), 2);

    NTRIPProfileDocument persisted;
    QString error;
    QVERIFY2(NTRIPConfigurationCodec::decode(store->document(), persisted, error),
             qPrintable(error));
    QCOMPARE(persisted.profiles.value(addedId).password, QStringLiteral("added-secret"));

    QCOMPARE(manager.removeConfiguration(addedId), NTRIPManager::Accepted);
    QTRY_COMPARE(finished.count(), 2);
    QCOMPARE(manager.configurations().size(), 1);

    QCOMPARE(manager.removeConfiguration(configuration.id), NTRIPManager::Accepted);
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(manager.configurations().isEmpty());
    QVERIFY(store->document().value(QStringLiteral("profiles")).toList().isEmpty());
    QCOMPARE(store->removeCount(), 0);

    const int writes = store->writeCount();
    NTRIPManager restored(qgcApp(), qgcApp()->toolbox(), store);
    restored.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(restored.storageReady() && !restored.storageBusy());
    QVERIFY(restored.configurations().isEmpty());
    QCOMPARE(store->writeCount(), writes);
}

void NTRIPManagerTest::_passwordActions_data()
{
    QTest::addColumn<QString>("action");
    QTest::addColumn<QString>("replacement");
    QTest::addColumn<QString>("expected");
    QTest::addColumn<bool>("omitAction");

    QTest::newRow("keep")
        << QStringLiteral("keep") << QString{}
        << QStringLiteral("original-secret") << false;
    QTest::newRow("omitted")
        << QStringLiteral("keep") << QString{}
        << QStringLiteral("original-secret") << true;
    QTest::newRow("replace")
        << QStringLiteral("replace") << QStringLiteral(" new password ")
        << QStringLiteral(" new password ") << false;
    QTest::newRow("clear")
        << QStringLiteral("clear") << QString{} << QString{} << false;
}

void NTRIPManagerTest::_passwordActions()
{
    QFETCH(QString, action);
    QFETCH(QString, replacement);
    QFETCH(QString, expected);
    QFETCH(bool, omitAction);

    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QVariantMap values = manager.configuration(configuration.id);

    if (omitAction) {
        values.remove(QStringLiteral("passwordAction"));
    } else {
        values.insert(QStringLiteral("passwordAction"), action);
    }

    if (action == QStringLiteral("replace")) {
        values.insert(QStringLiteral("password"), replacement);
    }

    QSignalSpy finished(&manager, &NTRIPManager::configurationOperationFinished);
    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(2).toBool());

    NTRIPProfileDocument persisted;
    QString error;
    QVERIFY2(NTRIPConfigurationCodec::decode(store->document(), persisted, error),
             qPrintable(error));
    QCOMPARE(persisted.profiles.value(configuration.id).password, expected);
    const QVariantMap output = manager.configuration(configuration.id);
    QVERIFY(!output.contains(QStringLiteral("password")));
    QCOMPARE(output.value(QStringLiteral("hasPassword")).toBool(), !expected.isEmpty());
}

void NTRIPManagerTest::_shutdownWaitsForCommit()
{
    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QSignalSpy ready(&manager, &NTRIPManager::shutdownReady);
    QStringList order;
    connect(&manager, &NTRIPManager::configurationOperationFinished,
            &manager, [&order]() { order.append(QStringLiteral("finished")); });
    connect(&manager, &NTRIPManager::shutdownReady,
            &manager, [&order]() { order.append(QStringLiteral("ready")); });

    store->pauseNextWrite();
    WriteGate gate(store);
    QVariantMap values = manager.configuration(configuration.id);
    values.insert(QStringLiteral("name"), QStringLiteral("Saved before exit"));

    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());
    manager.requestShutdown();
    manager.requestShutdown();

    QVERIFY(manager.shutdownRequested());
    QCOMPARE(ready.count(), 0);
    QCOMPARE(manager.removeConfiguration(configuration.id), NTRIPManager::ShuttingDown);

    gate.release();
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(!manager.storageBusy());
    QCOMPARE(order, QStringList({QStringLiteral("finished"), QStringLiteral("ready")}));
    QCOMPARE(manager.configuration(configuration.id).value(QStringLiteral("name")).toString(),
             QStringLiteral("Saved before exit"));

    manager.requestShutdown();
    QCOMPARE(ready.count(), 1);
}

void NTRIPManagerTest::_shutdownFailureCanRetry()
{
    const auto configuration = profile();
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QSignalSpy ready(&manager, &NTRIPManager::shutdownReady);
    QSignalSpy failed(&manager, &NTRIPManager::shutdownFailed);

    store->pauseNextWrite(true);
    WriteGate gate(store);
    QCOMPARE(manager.removeConfiguration(configuration.id), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());

    manager.requestShutdown();
    QVERIFY(manager.shutdownRequested());
    gate.release();

    QTRY_COMPARE(failed.count(), 1);
    QVERIFY(!manager.shutdownRequested());
    QVERIFY(!manager.storageBusy());
    QCOMPARE(ready.count(), 0);
    QCOMPARE(manager.configurations().size(), 1);

    manager.requestShutdown();
    QCOMPARE(ready.count(), 1);
    manager.requestShutdown();
    QCOMPARE(ready.count(), 1);
}

void NTRIPManagerTest::_connectionDuringPendingDeletion()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    const auto configuration = profile(server.serverPort());
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QSignalSpy finished(&manager, &NTRIPManager::configurationOperationFinished);
    store->pauseNextWrite();
    WriteGate gate(store);

    QCOMPARE(manager.removeConfiguration(configuration.id), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());

    QVERIFY(manager.connectConfiguration(configuration.id));
    QTRY_VERIFY(server.hasPendingConnections());
    std::unique_ptr<QTcpSocket> peer(server.nextPendingConnection());
    QVERIFY(peer);
    QTRY_COMPARE(manager.connectionState(), NTRIPConnection::Connected);
    QCOMPARE(manager.connectionName(), configuration.name);

    gate.release();
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(manager.configurations().isEmpty());
    QCOMPARE(manager.connectionId(), configuration.id);
    QCOMPARE(manager.connectionName(), configuration.name);
    QCOMPARE(manager.connectionState(), NTRIPConnection::Connected);

    manager.disconnectConnection();
    QVERIFY(manager.connectionId().isEmpty());
    QVERIFY(manager.connectionName().isEmpty());
    QCOMPARE(manager.connectionState(), NTRIPConnection::Disconnected);
}

void NTRIPManagerTest::_persistsStartupProfile()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    const auto configuration = profile(server.serverPort());
    auto store = std::make_shared<ControlledStore>(profileDocument(configuration));
    const QString startupOption = QStringLiteral("connectAtStartup");
    const QString storageKey = QStringLiteral("startupProfileId");

    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());
    QVERIFY(!manager.configuration(configuration.id).value(startupOption).toBool());

    QVariantMap values = manager.configuration(configuration.id);
    values.insert(startupOption, true);
    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(!manager.storageBusy());
    QCOMPARE(store->document().value(storageKey).toString(), configuration.id);
    QCOMPARE(manager.connectionState(), NTRIPConnection::Disconnected);

    QVariantMap otherProfile = values;
    otherProfile.insert(QStringLiteral("name"), QStringLiteral("Other profile"));
    otherProfile.insert(startupOption, false);
    QCOMPARE(manager.addConfiguration(otherProfile), NTRIPManager::Accepted);
    QTRY_VERIFY(!manager.storageBusy());
    QCOMPARE(store->document().value(storageKey).toString(), configuration.id);

    NTRIPManager restored(qgcApp(), qgcApp()->toolbox(), store);
    restored.setToolbox(qgcApp()->toolbox());
    QTRY_COMPARE(restored.connectionState(), NTRIPConnection::Connected);
    QCOMPARE(restored.connectionId(), configuration.id);
    QVERIFY(restored.configuration(configuration.id).value(startupOption).toBool());

    values = restored.configuration(configuration.id);
    values.insert(startupOption, false);
    store->pauseNextWrite(true);
    WriteGate gate(store);
    QCOMPARE(restored.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(store->writeBlocked());
    gate.release();
    QTRY_VERIFY(!restored.storageBusy());
    QVERIFY(restored.configuration(configuration.id).value(startupOption).toBool());
    QCOMPARE(store->document().value(storageKey).toString(), configuration.id);

    QCOMPARE(restored.removeConfiguration(configuration.id), NTRIPManager::Accepted);
    QTRY_VERIFY(!restored.storageBusy());
    QVERIFY(!store->document().contains(storageKey));
    QCOMPARE(restored.connectionState(), NTRIPConnection::Connected);
    restored.disconnectConnection();
}

void NTRIPManagerTest::_legacyStartupRequiresTransportConfirmation()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    const auto configuration = profile(server.serverPort());
    QVariantMap document = profileDocument(configuration);
    QVariantMap storedProfile = document.value(QStringLiteral("profiles")).toList().first().toMap();
    storedProfile.remove(QStringLiteral("useTls"));
    document.insert(QStringLiteral("profiles"), QVariantList{storedProfile});
    document.insert(QStringLiteral("version"), 1);
    document.insert(QStringLiteral("startupProfileId"), configuration.id);

    auto store = std::make_shared<ControlledStore>(document);
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(manager.storageReady() && !manager.storageBusy());

    QVERIFY(manager.connectionId().isEmpty());
    QVERIFY(!server.hasPendingConnections());
    QVERIFY(!manager.connectConfiguration(configuration.id));
    QCOMPARE(store->document(), document);

    QVariantMap values = manager.configuration(configuration.id);
    QVERIFY(!values.contains(QStringLiteral("useTls")));
    QVERIFY(values.value(QStringLiteral("connectAtStartup")).toBool());
    values.insert(QStringLiteral("useTls"), false);

    QCOMPARE(manager.updateConfiguration(configuration.id, values), NTRIPManager::Accepted);
    QTRY_VERIFY(!manager.storageBusy());
    QCOMPARE(store->document().value(QStringLiteral("version")).toInt(), 2);
    QCOMPARE(store->document().value(QStringLiteral("startupProfileId")).toString(), configuration.id);

    QVERIFY(manager.connectConfiguration(configuration.id));
    QTRY_VERIFY(server.hasPendingConnections());
    manager.disconnectConnection();
}

void NTRIPManagerTest::_tlsDoesNotSendPlaintextToCaster()
{
    if (!QSslSocket::supportsSsl()) {
        QSKIP("A Qt TLS backend is required for the TLS transport test.");
    }

    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    auto configuration = profile(server.serverPort());
    configuration.transport = NTRIPConfiguration::Transport::Tls;
    configuration.mountpoint = QStringLiteral("TEST");
    NTRIPConnection connection(configuration);
    QSignalSpy ended(&connection, &NTRIPConnection::connectionEnded);

    connection.start();
    QTRY_VERIFY(server.hasPendingConnections());
    std::unique_ptr<QTcpSocket> peer(server.nextPendingConnection());
    QVERIFY(peer);
    QTRY_VERIFY(peer->bytesAvailable() > 0);
    QByteArray received = peer->readAll();
    QCOMPARE(static_cast<unsigned char>(received.at(0)), static_cast<unsigned char>(0x16));
    QCOMPARE(connection.state(), NTRIPConnection::Connecting);

    QVERIFY(peer->write("HTTP/1.1 400 Bad Request\r\n\r\n") > 0);
    QTRY_COMPARE(ended.count(), 1);
    QCOMPARE(connection.state(), NTRIPConnection::Disconnected);
    received += peer->readAll();
    QVERIFY(!received.contains("GET "));
    QVERIFY(!received.contains("Authorization:"));
    QVERIFY(!received.contains("original-secret"));
    QVERIFY(!received.contains("$GPGGA"));
    QVERIFY(!server.hasPendingConnections());
}

void NTRIPManagerTest::_tlsCertificateVerification_data()
{
    QTest::addColumn<bool>("trusted");
    QTest::newRow("trusted") << true;
    QTest::newRow("untrusted") << false;
}

void NTRIPManagerTest::_tlsCertificateVerification()
{
    QFETCH(bool, trusted);
    if (!QSslSocket::supportsSsl()) {
        QSKIP("A Qt TLS backend is required for the TLS transport test.");
    }

    const QString openssl = QStandardPaths::findExecutable(QStringLiteral("openssl"));
    if (openssl.isEmpty()) {
        QSKIP("The OpenSSL command-line tool is required to generate the loopback test certificate.");
    }

    QTemporaryDir credentials;
    QVERIFY(credentials.isValid());
    const QString certificatePath = credentials.filePath(QStringLiteral("localhost.crt"));
    const QString keyPath = credentials.filePath(QStringLiteral("localhost.key"));

    QProcess generator;
    generator.start(openssl, {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-subj"), QStringLiteral("/CN=QGroundControl localhost test"),
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=IP:127.0.0.1"),
        QStringLiteral("-out"), certificatePath,
        QStringLiteral("-keyout"), keyPath
    });
    QVERIFY2(generator.waitForFinished(15000), qPrintable(generator.errorString()));
    QCOMPARE(generator.exitStatus(), QProcess::NormalExit);
    QVERIFY2(generator.exitCode() == 0, generator.readAllStandardError().constData());

    QFile certificateFile(certificatePath);
    QFile keyFile(keyPath);
    QVERIFY(certificateFile.open(QIODevice::ReadOnly));
    QVERIFY(keyFile.open(QIODevice::ReadOnly));
    const QSslCertificate certificate(&certificateFile);
    const QSslKey key(&keyFile, QSsl::Rsa);
    QVERIFY(!certificate.isNull());
    QVERIFY(!key.isNull());

    struct RestoreSslConfiguration {
        const QSslConfiguration original = QSslConfiguration::defaultConfiguration();
        ~RestoreSslConfiguration() { QSslConfiguration::setDefaultConfiguration(original); }
    } restore;

    auto clientConfiguration = restore.original;
    clientConfiguration.setCaCertificates(trusted ? QList<QSslCertificate>{certificate}
                                                  : QList<QSslCertificate>{});
    QSslConfiguration::setDefaultConfiguration(clientConfiguration);

    auto serverConfiguration = restore.original;
    serverConfiguration.setLocalCertificate(certificate);
    serverConfiguration.setPrivateKey(key);
    serverConfiguration.setProtocol(QSsl::TlsV1_2OrLater);
    TlsCaster server(serverConfiguration);
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));

    auto configuration = profile(server.serverPort());
    configuration.transport = NTRIPConfiguration::Transport::Tls;
    configuration.mountpoint = QStringLiteral("TEST");
    NTRIPConnection connection(configuration);
    bool ended = false;
    auto reason = NTRIPConnection::EndReason::Requested;
    connect(&connection, &NTRIPConnection::connectionEnded, this,
            [&](NTRIPConnection::EndReason endReason, const QString&) {
        ended = true;
        reason = endReason;
    });

    connection.start();
    QTRY_VERIFY(server.peer());
    if (!trusted) {
        QTRY_VERIFY(ended);
        QCOMPARE(reason, NTRIPConnection::EndReason::Fatal);
        QCOMPARE(connection.state(), NTRIPConnection::Disconnected);
        QVERIFY(server.peer()->readAll().isEmpty());
        return;
    }

    QTRY_VERIFY(server.peer()->isEncrypted());
    QTRY_VERIFY(server.peer()->peek(server.peer()->bytesAvailable()).contains("\r\n\r\n"));
    const QByteArray request = server.peer()->readAll();
    QVERIFY(request.startsWith("GET /TEST HTTP/1.1\r\n"));
    QVERIFY(request.contains("Authorization: Basic "));

    QVERIFY(server.peer()->write("HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n") > 0);
    QTRY_COMPARE(connection.state(), NTRIPConnection::Connected);
    QVERIFY(!ended);
}

void NTRIPManagerTest::_unsupportedDocumentIsNotOverwritten()
{
    const QVariantMap unsupported {
        {QStringLiteral("fileType"), QStringLiteral("NTRIPProfiles")},
        {QStringLiteral("version"), 99},
        {QStringLiteral("profiles"), QVariantList{}}
    };

    auto store = std::make_shared<ControlledStore>(unsupported);
    NTRIPManager manager(qgcApp(), qgcApp()->toolbox(), store);
    QSignalSpy errors(&manager, &NTRIPManager::errorOccurred);
    manager.setToolbox(qgcApp()->toolbox());
    QTRY_VERIFY(!manager.storageBusy());

    QVERIFY(!manager.storageReady());
    QVERIFY(manager.configurations().isEmpty());
    QCOMPARE(errors.count(), 1);
    QVERIFY(!manager.storageLoadError().isEmpty());
    QCOMPARE(manager.storageLoadError(), errors.constFirst().constFirst().toString());
    QCOMPARE(store->writeCount(), 0);
    QVERIFY(store->document() == unsupported);
}
