// Test C: SPI JSON -> MotorcycleDataModel mapping (through the real SpiBackend parser/mapper).
#include <QtTest>
#include "backend/SpiBackend.h"
#include "models/MotorcycleDataModel.h"
#include "TestSupport.h"

class TstModelMapping : public QObject {
    Q_OBJECT
    MotorcycleDataModel *model = nullptr;
    SpiBackend *backend = nullptr;
private slots:
    void init() {
        model = new MotorcycleDataModel;
        backend = new SpiBackend(model, SpiBackend::Config{});     // never started: handleLine() only
    }
    void cleanup() { delete backend; delete model; }

    void conversions() {
        backend->handleLine(telemetryLine({{"speed_kph", 127.5}, {"rpm", 4200}, {"fuel_percent", 78.5},
                                           {"coolant_temp_c", 84.5}, {"battery_voltage", 13.812}}));
        QCOMPARE(model->speedKph(), 127.5);
        QCOMPARE(model->engineRpm(), 4200.0);
        QCOMPARE(model->fuelPercent(), 78.5);
        QCOMPARE(model->engineTempC(), 84.5);
        QCOMPARE(model->batteryVoltage(), 13.812);
        QVERIFY(model->backendConnected());
        QCOMPARE(model->communicationRateHz(), 50);
        QCOMPARE(model->lastSequence(), 120);
        QCOMPARE(model->coolantLevelPercent(), 95);
        QCOMPARE(model->ignitionState(), 2);
        QCOMPARE(model->scenarioId(), 1);
        QVERIFY(model->simulationRunning());
    }

    void gearMapping_data() {
        QTest::addColumn<int>("code");
        QTest::addColumn<QString>("label");
        QTest::addColumn<int>("gear");
        QTest::addColumn<bool>("neutral");
        QTest::newRow("P") << 0 << "P" << 0 << false;
        QTest::newRow("R") << 1 << "R" << 0 << false;
        QTest::newRow("N") << 2 << "N" << 0 << true;
        QTest::newRow("1") << 3 << "1" << 1 << false;
        QTest::newRow("2") << 4 << "2" << 2 << false;
        QTest::newRow("3") << 5 << "3" << 3 << false;
        QTest::newRow("4") << 6 << "4" << 4 << false;
        QTest::newRow("5") << 7 << "5" << 5 << false;
        QTest::newRow("6") << 8 << "6" << 6 << false;
        QTest::newRow("invalid 9") << 9 << "-" << 0 << false;
        QTest::newRow("invalid -1") << -1 << "-" << 0 << false;
    }
    void gearMapping() {
        QFETCH(int, code); QFETCH(QString, label); QFETCH(int, gear); QFETCH(bool, neutral);
        // protocol integer must NOT be copied into the HMI numbering (HMI: 0 = N)
        backend->handleLine(telemetryLine({{"gear_protocol_code", code}}));
        QCOMPARE(model->gearLabel(), label);
        QCOMPARE(model->gear(), gear);
        QCOMPARE(model->neutral(), neutral);
    }

    void legacySimulatorGearSetterStillWorks() {
        model->setGear(0); QCOMPARE(model->gearLabel(), QString("N")); QVERIFY(model->neutral());
        model->setGear(4); QCOMPARE(model->gearLabel(), QString("4")); QVERIFY(!model->neutral());
        model->setGear(9); QCOMPARE(model->gear(), 6);
        model->setProtocolGear(1); QCOMPARE(model->gearLabel(), QString("R"));
        model->setGear(0);          // leaving Reverse through the legacy setter must restore plain "N"
        QCOMPARE(model->gearLabel(), QString("N")); QVERIFY(model->neutral());
    }

    void gearSignalEmitted() {
        QSignalSpy spy(model, &MotorcycleDataModel::gearChanged);
        backend->handleLine(telemetryLine({{"gear_protocol_code", 0}}));
        QCOMPARE(spy.count(), 1);
        backend->handleLine(telemetryLine({{"gear_protocol_code", 0}}));
        QCOMPARE(spy.count(), 1);                         // unchanged => no signal
    }

    void telltaleBits() {
        backend->handleLine(telemetryLine({{"left_indicator", true}, {"high_beam", true}}));
        QVERIFY(model->leftIndicator()); QVERIFY(!model->rightIndicator()); QVERIFY(model->highBeam());
        backend->handleLine(telemetryLine({{"right_indicator", true}}));
        QVERIFY(!model->leftIndicator()); QVERIFY(model->rightIndicator()); QVERIFY(!model->highBeam());
        // hazard lit phase: both bits set; off phase: both clear while hazardActive stays true
        backend->handleLine(telemetryLine({{"left_indicator", true}, {"right_indicator", true}, {"hazard", true}}));
        QVERIFY(model->leftIndicator() && model->rightIndicator() && model->hazardActive());
        backend->handleLine(telemetryLine({{"hazard", true}}));
        QVERIFY(!model->leftIndicator() && !model->rightIndicator() && model->hazardActive());
    }

    void warningBits() {
        backend->handleLine(telemetryLine({{"abs_warning", true}}));
        QVERIFY(model->absWarning()); QVERIFY(!model->oilPressureWarning()); QVERIFY(!model->engineFault());
        backend->handleLine(telemetryLine({{"oil_warning", true}, {"engine_warning", true}}));
        QVERIFY(!model->absWarning()); QVERIFY(model->oilPressureWarning()); QVERIFY(model->engineFault());
        backend->handleLine(telemetryLine({{"overheat_warning", true}, {"engine_warning", true}}));
        QVERIFY(model->overheatWarning()); QVERIFY(model->engineFault()); QVERIFY(!model->oilPressureWarning());
        backend->handleLine(telemetryLine({{"coolant_level_warning", true}, {"engine_warning", true}}));
        QVERIFY(model->coolantLevelWarning()); QVERIFY(model->engineFault());
        backend->handleLine(telemetryLine({{"battery_warning", true}, {"seatbelt_warning", true}}));
        QVERIFY(model->batteryWarning()); QVERIFY(model->seatbeltWarning()); QVERIFY(!model->engineFault());
        backend->handleLine(telemetryLine());
        QVERIFY(!model->batteryWarning() && !model->seatbeltWarning() && !model->overheatWarning());
    }

    void lowFuelUsesStm32BitNotLocalThreshold() {
        backend->handleLine(telemetryLine({{"fuel_percent", 50.0}, {"low_fuel_warning", true}}));
        QVERIFY(model->lowFuelWarning());                  // warning bit wins although fuel is 50 %
        backend->handleLine(telemetryLine({{"fuel_percent", 10.0}, {"low_fuel_warning", false}}));
        QVERIFY(!model->lowFuelWarning());                 // STM32 hysteresis/state, not "<= 15 %"
        model->clearLowFuelOverride();                     // demo behaviour restored
        QVERIFY(model->lowFuelWarning());                  // 10 % <= 15 %
    }

    void blinkPhaseHeldSoReceivedLitStateDecides() {
        QVERIFY(!model->demoBlinkPhase());
        backend->handleLine(telemetryLine({{"left_indicator", true}}));
        QVERIFY(model->demoBlinkPhase());                  // QML: leftIndicator && demoBlinkPhase == lit state
        backend->handleLine(telemetryLine({{"left_indicator", false}}));
        QVERIFY(model->demoBlinkPhase());                  // never toggles locally => no 2nd blink cycle
        QVERIFY(!model->leftIndicator());
    }

    void unsupportedSignalsAreNotInvented() {
        const double range = model->rangeKm();
        const auto navText = model->navigationInstruction();
        const int navDist = model->navigationDistanceM();
        backend->handleLine(telemetryLine({{"speed_kph", 100.0}}));
        QVERIFY(!model->sideStandDown());
        QVERIFY(!model->brakeActive());
        QCOMPARE(model->rangeKm(), range);
        QCOMPARE(model->navigationInstruction(), navText);
        QCOMPARE(model->navigationDistanceM(), navDist);
        QCOMPARE(model->rideMode(), QString("ROAD"));       // scenario != riding mode
        backend->handleLine(telemetryLine({{"scenario", 3}, {"speed_kph", 100.0}}));
        QCOMPARE(model->rideMode(), QString("ROAD"));
        QCOMPARE(model->scenarioId(), 3);
    }

    void disconnectClearsLiveData() {
        backend->handleLine(telemetryLine({{"speed_kph", 120.0}, {"left_indicator", true}, {"abs_warning", true}}));
        QVERIFY(model->backendConnected());
        backend->handleLine(R"J({"type":"status","connected":false,"backend_state":"running","stm32_status":"NO RESPONSE (TIMEOUT)","crc_errors":3})J");
        QVERIFY(!model->backendConnected());
        QCOMPARE(model->backendStatus(), QString("NO RESPONSE (TIMEOUT)"));
        QCOMPARE(model->speedKph(), 0.0);
        QCOMPARE(model->engineRpm(), 0.0);
        QCOMPARE(model->gearLabel(), QString("-"));
        QVERIFY(!model->leftIndicator() && !model->absWarning() && !model->engineFault() && !model->lowFuelWarning());
        QCOMPARE(model->crcErrors(), 3);                    // error counters stay visible
        // telemetry flagged stale by the backend is also treated as disconnected
        backend->handleLine(telemetryLine({{"speed_kph", 80.0}}));
        QVERIFY(model->backendConnected());
        backend->handleLine(telemetryLine({{"connected", false}, {"speed_kph", 80.0}}));
        QVERIFY(!model->backendConnected());
        QCOMPARE(model->speedKph(), 0.0);
    }

    void spiUnavailableStatus() {
        backend->handleLine(R"({"type":"status","connected":false,"backend_state":"link_unavailable","detail":"OSError: no device"})");
        QVERIFY(!model->backendConnected());
        QVERIFY(model->backendStatus().startsWith("Serial link unavailable"));
        QVERIFY(model->backendStatus().contains("no device"));
    }

    void nonNominalRangesAreClamped() {
        backend->handleLine(telemetryLine({{"speed_kph", 999.0}, {"fuel_percent", 150.0}, {"rpm", 99999}}));
        QCOMPARE(model->speedKph(), 300.0);
        QCOMPARE(model->fuelPercent(), 100.0);
        QCOMPARE(model->engineRpm(), 15000.0);
    }
};
QTEST_MAIN(TstModelMapping)
#include "tst_model_mapping.moc"
