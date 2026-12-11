// Test A/E (mock link): the real QProcess <-> backend_service.py <-> SpiBackend <-> model chain.
// The STM32 side is tests/python/mock_stm32_link.py (TEST ONLY, not hardware).
#include <QtTest>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <csignal>
#include "backend/SpiBackend.h"
#include "models/MotorcycleDataModel.h"

class TstBackendProcess : public QObject {
    Q_OBJECT
    QTemporaryDir tmp;
    QString mutePath;

    SpiBackend::Config baseConfig() {
        SpiBackend::Config c;
        c.python = MVISTA_TEST_PYTHON;
        c.workingDir = MVISTA_BACKEND_SRC_DIR;
        c.script = QString(MVISTA_BACKEND_SRC_DIR) + "/backend_service.py";
        c.env = QProcessEnvironment::systemEnvironment();
        c.env.insert("PYTHONPATH", QString(MVISTA_TEST_PYTHON_DIR) + ":" + c.env.value("PYTHONPATH"));
        c.env.insert("MOCK_STM32_MUTE_FILE", mutePath);
        c.extraArgs = {"--link-factory", "mock_stm32_link:create"};
        c.baseRestartDelayMs = 100;
        return c;
    }
    SpiBackend::Config scriptConfig(const QString &name, const QStringList &args = {}) {
        SpiBackend::Config c = baseConfig();
        c.script = QString(MVISTA_TEST_PYTHON_DIR) + "/" + name;
        c.workingDir = MVISTA_TEST_PYTHON_DIR;
        c.extraArgs = args;
        return c;
    }
private slots:
    void initTestCase() { QVERIFY(tmp.isValid()); mutePath = tmp.filePath("mute"); }
    void init() { QFile::remove(mutePath); }

    void startsPublishesAndMapsToModel() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        backend.start();
        QCOMPARE(model.dataSource(), QString("hardware"));
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        QCOMPARE(backend.state(), SpiBackend::State::Running);
        QCOMPARE(model.speedKph(), 51.0);
        QCOMPARE(model.engineRpm(), 3800.0);
        QCOMPARE(model.fuelPercent(), 80.0);
        QCOMPARE(model.engineTempC(), 89.0);
        QCOMPARE(model.batteryVoltage(), 13.8);
        QCOMPARE(model.gearLabel(), QString("2"));
        QVERIFY(model.demoBlinkPhase());
        QTest::qWait(2000);
        QVERIFY2(model.communicationRateHz() >= 40 && model.communicationRateHz() <= 60,
                 qPrintable(QString("rate %1").arg(model.communicationRateHz())));
        QVERIFY(backend.telemetryCount() > 60);
        QCOMPARE(backend.invalidMessageCount(), 0);
        QCOMPARE(model.crcErrors(), 0);
        backend.stop();
    }

    void commandsReachTheStmAndChangeTheHmi() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        QSignalSpy cmd(&backend, &SpiBackend::commandStatus);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        const int id = backend.sendCommand("scenario warnings");
        QVERIFY(id > 0);
        QTRY_VERIFY_WITH_TIMEOUT(model.engineFault() && model.absWarning() && model.oilPressureWarning(), 5000);
        QVERIFY(model.lowFuelWarning() && model.overheatWarning() && model.batteryWarning());
        QVERIFY(model.seatbeltWarning() && model.coolantLevelWarning() && model.highBeam());
        QCOMPARE(model.scenarioId(), 3);
        bool acked = false;
        for (const auto &args : cmd) {
            const auto o = args.first().toJsonObject();
            if (o.value("id").toInt() == id && o.value("state").toString() == "ack") acked = true;
        }
        QVERIFY(acked);
        QVERIFY(backend.sendCommand("speed 120") > 0);
        QTRY_COMPARE_WITH_TIMEOUT(model.speedKph(), 120.0, 5000);
        backend.stop();
    }

    void hazardFollowsReceivedLitStateOnly() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        backend.sendCommand("hazard on");
        QTRY_VERIFY_WITH_TIMEOUT(model.hazardActive(), 5000);
        bool sawOn = false, sawOff = false;
        QElapsedTimer t; t.start();
        while (t.elapsed() < 2500 && !(sawOn && sawOff)) {
            QTest::qWait(10);
            if (model.leftIndicator() && model.rightIndicator()) sawOn = true;
            if (!model.leftIndicator() && !model.rightIndicator()) sawOff = true;
            QVERIFY(model.demoBlinkPhase());                // QML-side blink gate stays open: lit state decides
        }
        QVERIFY(sawOn && sawOff);                           // blinking comes from the STM32 bits
        backend.sendCommand("hazard off");
        QTRY_VERIFY_WITH_TIMEOUT(!model.hazardActive() && !model.leftIndicator(), 5000);
        backend.stop();
    }

    void stm32DisconnectAndRecovery() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        QSignalSpy conn(&backend, &SpiBackend::connectionChanged);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        QFile f(mutePath); QVERIFY(f.open(QIODevice::WriteOnly)); f.close();     // "unplug" the STM32
        QTRY_VERIFY_WITH_TIMEOUT(!model.backendConnected(), 6000);
        QCOMPARE(model.speedKph(), 0.0);                    // no stale data shown as live
        QCOMPARE(model.gearLabel(), QString("-"));
        QVERIFY(backend.processRunning());                   // no process restart for a missing STM32
        QCOMPARE(backend.restartCount(), 0);
        QFile::remove(mutePath);                             // "re-plug"
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        QTRY_COMPARE_WITH_TIMEOUT(model.speedKph(), 51.0, 3000);
        QVERIFY(conn.count() >= 3);                          // connected, lost, connected
        backend.stop();
    }

    void backendCrashIsDetectedAndRestartedWithBackoff() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        const qint64 pid = backend.processId();
        QVERIFY(pid > 0);
        QVERIFY(::kill(static_cast<pid_t>(pid), SIGKILL) == 0);
        QTRY_VERIFY_WITH_TIMEOUT(!model.backendConnected(), 3000);
        QCOMPARE(model.speedKph(), 0.0);
        QTRY_VERIFY_WITH_TIMEOUT(backend.restartCount() >= 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 10000);
        QVERIFY(backend.processId() != pid);
        backend.stop();
    }

    void restartLimitStopsTheLoop() {
        MotorcycleDataModel model;
        SpiBackend::Config c = baseConfig();
        c.python = "/nonexistent/python-does-not-exist";
        c.baseRestartDelayMs = 20; c.maxRestarts = 2;
        SpiBackend backend(&model, c);
        QSignalSpy err(&backend, &SpiBackend::backendError);
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("cannot start"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("backend down"));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("cannot start"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("backend down"));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("cannot start"));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("giving up"));
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), SpiBackend::State::Failed, 5000);
        QCOMPARE(backend.restartCount(), 2);
        QVERIFY(!model.backendConnected());
        QVERIFY(model.backendStatus().contains("giving up"));
        bool sawLimit = false, sawPython = false;
        for (const auto &a : err) { const QString code = a.first().toString(); sawLimit |= code == "restart_limit"; sawPython |= code == "python_unavailable"; }
        QVERIFY(sawLimit && sawPython);
        QTest::qWait(300);
        QCOMPARE(backend.restartCount(), 2);                 // no further attempts
    }

    void configErrorExitCodeIsNotRetried() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, scriptConfig("crash_backend.py", {"2"}));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("configuration error"));
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), SpiBackend::State::Failed, 5000);
        QCOMPARE(backend.restartCount(), 0);
    }

    void spiUnavailableIsReportedAndBackendStaysAlive() {
        MotorcycleDataModel model;
        SpiBackend::Config c = baseConfig();
        c.env.insert("MOCK_STM32_OPEN_FAIL", "1");
        SpiBackend backend(&model, c);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendStatus().startsWith("Serial link unavailable"), 8000);
        QVERIFY(!model.backendConnected());
        QVERIFY(backend.processRunning());
        QCOMPARE(backend.restartCount(), 0);
        QCOMPARE(backend.sendCommand("start") > 0, true);    // accepted by the service, which rejects it (no link)
        backend.stop();
    }

    void garbageOnStdoutIsCountedAndValidMessagesStillApplied() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, scriptConfig("garbage_backend.py"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("invalid backend message"));
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(model.speedKph(), 42.0, 8000);
        QVERIFY(backend.invalidMessageCount() >= 2);
        QCOMPARE(model.gearLabel(), QString("3"));
        QVERIFY(model.rightIndicator());
        backend.stop();
    }

    void hungBackendIsKilledByWatchdogAndRestarted() {
        MotorcycleDataModel model;
        SpiBackend::Config c = scriptConfig("hung_backend.py");
        c.watchdogMs = 1200;
        SpiBackend backend(&model, c);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), SpiBackend::State::Running, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(backend.restartCount() >= 1, 9000);
        backend.stop();
    }

    void stopShutsDownCleanlyAndQuickly() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, baseConfig());
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(model.backendConnected(), 8000);
        QElapsedTimer t; t.start();
        backend.stop();
        QVERIFY2(t.elapsed() < 3000, qPrintable(QString("stop took %1 ms").arg(t.elapsed())));
        QCOMPARE(backend.state(), SpiBackend::State::Stopped);
        QVERIFY(!backend.processRunning());
        QVERIFY(!model.backendConnected());
        QCOMPARE(model.speedKph(), 0.0);
    }

    void missingScriptIsReported() {
        MotorcycleDataModel model;
        SpiBackend::Config c = baseConfig();
        c.script = "/nonexistent/backend_service.py";
        SpiBackend backend(&model, c);
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("script not found"));
        backend.start();
        QCOMPARE(backend.state(), SpiBackend::State::Failed);
        QVERIFY(model.backendStatus().contains("not found"));
    }
};
QTEST_MAIN(TstBackendProcess)
#include "tst_backend_process.moc"
