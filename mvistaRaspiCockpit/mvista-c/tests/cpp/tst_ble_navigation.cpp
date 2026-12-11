// BLE status + phone navigation over the IPC stream -> SpiBackend -> MotorcycleDataModel.
// The backend process is tests/python/ipc_echo_backend.py (TEST ONLY): it replays the IPC lines the test injects, so every
// message here goes through the real QProcess / line splitting / JSON parsing / validation / model code.
#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include "backend/SpiBackend.h"
#include "models/MotorcycleDataModel.h"

class TstBleNavigation : public QObject {
    Q_OBJECT
    static QString json(const QVariantMap &m) { return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m)).toJson(QJsonDocument::Compact)); }

    static QVariantMap ble(const QString &state, bool adv, bool conn, bool sub, bool ready,
                           const QString &phone = {}, const QString &addr = {}, const QString &detail = {}) {
        return {{"type", "ble_status"}, {"state", state}, {"advertising", adv}, {"connected", conn}, {"subscribed", sub},
                {"ready", ready}, {"device_name", "MVistaPi"}, {"phone_name", phone}, {"phone_address", addr},
                {"mtu", 247}, {"detail", detail}};
    }
    static QVariantMap nav(const QString &instr, const QString &icon, int dist, const QString &road = "Park Street") {
        return {{"type", "navigation"}, {"status", "active"}, {"active", true}, {"instruction", instr}, {"icon", icon},
                {"road_name", road}, {"distance_to_maneuver_m", dist}, {"remaining_distance_m", 4800}, {"eta_minutes", 12},
                {"step_index", 2}, {"total_steps", 8}, {"destination", "City Hall"}};
    }
    SpiBackend::Config config(bool bleEnabled = true) {
        SpiBackend::Config c;
        c.python = MVISTA_TEST_PYTHON;
        c.script = QString(MVISTA_TEST_PYTHON_DIR) + "/ipc_echo_backend.py";
        c.workingDir = MVISTA_TEST_PYTHON_DIR;
        c.env = QProcessEnvironment::systemEnvironment();
        c.bleEnabled = bleEnabled;
        c.extraArgs = {};
        return c;
    }
    struct Rig {
        MotorcycleDataModel model;
        SpiBackend backend;
        explicit Rig(const SpiBackend::Config &c) : backend(&model, c) {}
        void inject(const QVariantMap &m) { QVERIFY(backend.sendCommand(json(m)) > 0); }
    };

private slots:
    void hardwareModeStartsWithNoNavigationAndPairingRequired() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, config());
        QVERIFY(model.navigationActive());             // demo default (simulator era) ...
        backend.start();
        QVERIFY(!model.navigationActive());            // ... gone as soon as the hardware source owns the model
        QCOMPARE(model.navigationInstruction(), QString());
        QCOMPARE(model.navigationRoadName(), QString());
        QCOMPARE(model.navigationEtaMinutes(), -1);
        QVERIFY(model.pairingRequired());
        QVERIFY(!model.bleReady());
        backend.stop();
    }

    void noBleFlagMeansNoPairingScreen() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, config(false));
        backend.start();
        QVERIFY(!model.bleRequired());
        QVERIFY(!model.pairingRequired());
        backend.stop();
    }

    void bleStateMachineIsMirroredExactly() {
        Rig r(config());
        QSignalSpy spy(&r.model, &MotorcycleDataModel::bleChanged);
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);

        r.inject(ble("advertising", true, false, false, false));
        QTRY_COMPARE(r.model.bleState(), QString("advertising"));
        QVERIFY(r.model.bleAdvertising());
        QVERIFY(!r.model.bleConnected() && !r.model.bleSubscribed() && !r.model.bleReady());   // advertising != connected
        QCOMPARE(r.model.bleDeviceName(), QString("MVistaPi"));

        r.inject(ble("connected", true, true, false, false, "Pixel 8", "AA:BB:CC:DD:EE:01"));
        QTRY_COMPARE(r.model.bleState(), QString("connected"));
        QVERIFY(r.model.bleConnected());
        QVERIFY(!r.model.bleSubscribed());
        QVERIFY(!r.model.bleReady());                  // connected but not subscribed: still the pairing screen
        QCOMPARE(r.model.blePhoneName(), QString("Pixel 8"));
        QCOMPARE(r.model.blePhoneAddress(), QString("AA:BB:CC:DD:EE:01"));
        QVERIFY(!r.model.bleEverReady());

        r.inject(ble("ready", true, true, true, true, "Pixel 8", "AA:BB:CC:DD:EE:01"));
        QTRY_VERIFY(r.model.bleReady());
        QVERIFY(r.model.bleSubscribed());
        QVERIFY(r.model.bleEverReady());
        QVERIFY(spy.count() >= 3);

        r.inject(ble("disconnected", false, false, false, false));
        QTRY_VERIFY(!r.model.bleReady());
        QVERIFY(!r.model.bleConnected() && !r.model.bleSubscribed());
        QVERIFY(r.model.bleEverReady());               // remembered: the cockpit shows "reconnecting", not the pairing screen
        r.backend.stop();
    }

    void inconsistentReadyFlagIsNotTrusted() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        r.inject(ble("ready", true, true, false, true));       // claims ready but is not subscribed
        QTRY_COMPARE(r.model.bleState(), QString("ready"));
        QVERIFY(!r.model.bleReady());
        r.inject(ble("ready", true, false, true, true));       // claims ready but is not connected
        QTest::qWait(150);
        QVERIFY(!r.model.bleReady());
        r.backend.stop();
    }

    void unavailableCarriesTheReason() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        r.inject(ble("unavailable", false, false, false, false, {}, {}, "bluetoothd is not running"));
        QTRY_COMPARE(r.model.bleState(), QString("unavailable"));
        QCOMPARE(r.model.bleDetail(), QString("bluetoothd is not running"));
        QVERIFY(!r.model.bleReady());
        r.backend.stop();
    }

    void navigationUpdatesEveryPanelProperty() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        QSignalSpy spy(&r.model, &MotorcycleDataModel::navigationChanged);
        r.inject(nav("Turn right", "right", 250));
        QTRY_VERIFY(r.model.navigationActive());
        QCOMPARE(r.model.navigationInstruction(), QString("Turn right"));
        QCOMPARE(r.model.navigationIcon(), QString("right"));
        QCOMPARE(r.model.navigationDistanceM(), 250);
        QCOMPARE(r.model.navigationRoadName(), QString("Park Street"));
        QCOMPARE(r.model.navigationRemainingDistanceKm(), 4.8);
        QCOMPARE(r.model.navigationEtaMinutes(), 12);
        QCOMPARE(r.model.navigationStatus(), QString("active"));
        QCOMPARE(r.model.navigationDestination(), QString("City Hall"));
        QCOMPARE(r.model.navigationStepIndex(), 2);
        QCOMPARE(r.model.navigationTotalSteps(), 8);
        QCOMPARE(spy.count(), 1);                       // one atomic update, one signal

        r.inject(nav("Turn right", "right", 180));      // only the distance changed
        QTRY_COMPARE(r.model.navigationDistanceM(), 180);
        QCOMPARE(spy.count(), 2);
        r.inject(nav("Turn right", "right", 180));      // identical: no spurious signal
        QTest::qWait(150);
        QCOMPARE(spy.count(), 2);
        r.backend.stop();
    }

    void iconVocabularyIsClosed() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        for (const QString &icon : {"left", "right", "straight", "slight-left", "slight-right", "uturn", "none"}) {
            r.inject(nav("x", icon, 10));
            QTRY_COMPARE(r.model.navigationIcon(), icon);
        }
        r.inject(nav("x", "teleport", 11));
        QTRY_COMPARE(r.model.navigationDistanceM(), 11);
        QCOMPARE(r.model.navigationIcon(), QString("straight"));
        r.backend.stop();
    }

    void arrivedAndIdle() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        QVariantMap a = nav("You have arrived", "none", 0);
        a["status"] = "arrived";
        r.inject(a);
        QTRY_COMPARE(r.model.navigationStatus(), QString("arrived"));
        QVERIFY(r.model.navigationActive());
        r.inject({{"type", "navigation"}, {"status", "idle"}, {"active", false}});
        QTRY_VERIFY(!r.model.navigationActive());
        QCOMPARE(r.model.navigationInstruction(), QString());
        QCOMPARE(r.model.navigationRoadName(), QString());
        QCOMPARE(r.model.navigationEtaMinutes(), -1);
        r.backend.stop();
    }

    void malformedNavigationIsCountedAndIgnored() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        r.inject(nav("Turn left", "left", 100));
        QTRY_VERIFY(r.model.navigationActive());
        const int before = r.backend.invalidMessageCount();
        r.inject({{"type", "navigation"}, {"status", "active"}, {"active", true}});           // no instruction / distance
        QTRY_COMPARE(r.backend.invalidMessageCount(), before + 1);
        QCOMPARE(r.model.navigationInstruction(), QString("Turn left"));                      // previous state untouched
        r.backend.stop();
    }

    void phoneLossClearsNavigationButNotStm32Data() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        r.inject(ble("ready", true, true, true, true));
        QTRY_VERIFY(r.model.bleReady());
        r.inject(nav("Turn left", "left", 100));
        QTRY_VERIFY(r.model.navigationActive());
        r.inject(ble("disconnected", false, false, false, false));
        QTRY_VERIFY(!r.model.bleReady());
        QVERIFY(!r.model.navigationActive());           // a stale instruction must not stay on the dashboard
        QCOMPARE(r.model.navigationInstruction(), QString());
        r.backend.stop();
    }

    void stm32LossDoesNotClearNavigationOrBle() {
        Rig r(config());
        r.backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(r.backend.state() == SpiBackend::State::Running, 8000);
        r.inject(ble("ready", true, true, true, true));
        r.inject(nav("Turn left", "left", 100));
        QTRY_VERIFY(r.model.navigationActive());
        r.model.clearLiveData();                        // what SpiBackend does when the STM32 stops answering
        QVERIFY(r.model.navigationActive());
        QVERIFY(r.model.bleReady());
        r.backend.stop();
    }

    void backendStopResetsPhoneLink() {
        MotorcycleDataModel model;
        SpiBackend backend(&model, config());
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(backend.state() == SpiBackend::State::Running, 8000);
        backend.sendCommand(json(ble("ready", true, true, true, true)));
        QTRY_VERIFY(model.bleReady());
        backend.stop();
        QVERIFY(!model.bleReady());
        QCOMPARE(model.bleState(), QString("unavailable"));
        QVERIFY(!model.navigationActive());
    }
};

QTEST_MAIN(TstBleNavigation)
#include "tst_ble_navigation.moc"
