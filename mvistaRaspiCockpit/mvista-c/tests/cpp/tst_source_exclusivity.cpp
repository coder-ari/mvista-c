// Test D: only one telemetry source owns MotorcycleDataModel.
#include <QtTest>
#include "backend/SpiBackend.h"
#include "backend/TelemetrySource.h"
#include "models/MotorcycleDataModel.h"
#include "simulation/MotorcycleSimulator.h"
#include "TestSupport.h"

class TstSourceExclusivity : public QObject {
    Q_OBJECT
private slots:
    void modeParsing() {
        QCOMPARE(*parseTelemetryMode("hardware"), TelemetryMode::Hardware);
        QCOMPARE(*parseTelemetryMode("DEMO"), TelemetryMode::Demo);
        QCOMPARE(*parseTelemetryMode(" Hardware "), TelemetryMode::Hardware);
        QVERIFY(!parseTelemetryMode("sim").has_value());
        QVERIFY(!parseTelemetryMode("").has_value());
    }

    void demoModeRunsSimulatorAndNeverStartsBackend() {
        MotorcycleDataModel model;
        MotorcycleSimulator sim(&model);
        SpiBackend::Config cfg; cfg.script = "/nonexistent/backend_service.py";
        SpiBackend backend(&model, cfg);
        activateTelemetrySource(TelemetryMode::Demo, model, sim, nullptr);   // main.cpp never even creates the backend
        QVERIFY(sim.isActive());
        QVERIFY(!sim.locked());
        QCOMPARE(model.dataSource(), QString("demo"));
        QVERIFY(model.simulationRunning());
        QCOMPARE(backend.state(), SpiBackend::State::Stopped);
        QVERIFY(!backend.processRunning());
        QTest::qWait(150);
        QVERIFY(sim.isActive());
    }

    void hardwareModeDoesNotStartSimulatorAndBlocksItsWrites() {
        MotorcycleDataModel model;
        MotorcycleSimulator sim(&model);
        SpiBackend::Config cfg; cfg.script = "/nonexistent/backend_service.py";   // backend start fails: still no fallback
        SpiBackend backend(&model, cfg);
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("backend script not found"));
        activateTelemetrySource(TelemetryMode::Hardware, model, sim, &backend);
        QVERIFY(sim.locked());
        QVERIFY(!sim.isActive());
        QCOMPARE(model.dataSource(), QString("hardware"));
        QCOMPARE(backend.state(), SpiBackend::State::Failed);
        QVERIFY(!model.backendConnected());
        QVERIFY(model.backendStatus().contains("script not found"));

        // live values from the backend
        backend.handleLine(telemetryLine({{"speed_kph", 77.5}, {"rpm", 5000}, {"fuel_percent", 40.0},
                                          {"left_indicator", true}, {"gear_protocol_code", 6}}));
        const double spd = model.speedKph();
        QCOMPARE(spd, 77.5);

        // every way the UI could wake the simulator (SimulationPanel buttons, DriveScreen) is inert
        sim.start(); sim.resume(); sim.restart(); sim.pause();
        sim.setTargetSpeed(200); sim.setFuel(5); sim.setTemperature(120);
        sim.triggerDemoEvent("hazard"); sim.triggerDemoEvent("abs"); sim.triggerDemoEvent("lowfuel");
        sim.setNavigationEnabled(false);
        QVERIFY(!sim.isActive());
        QTest::qWait(300);                                  // a running 20 ms simulator would have changed everything by now
        QCOMPARE(model.speedKph(), 77.5);
        QCOMPARE(model.engineRpm(), 5000.0);
        QCOMPARE(model.fuelPercent(), 40.0);
        QCOMPARE(model.gearLabel(), QString("4"));
        QVERIFY(model.leftIndicator());
        QVERIFY(!model.absWarning());
        QVERIFY(!model.navigationActive());                 // hardware mode shows no placeholder navigation, and the simulator can't switch one on

        // riding-mode selection stays a local HMI theme choice and keeps working
        sim.setRideMode("SPORT");
        QCOMPARE(model.rideMode(), QString("SPORT"));
    }

    void noSilentFallbackToSimulatorWhenBackendDies() {
        MotorcycleDataModel model;
        MotorcycleSimulator sim(&model);
        SpiBackend::Config cfg; cfg.script = "/nonexistent/x.py";
        SpiBackend backend(&model, cfg);
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("backend script not found"));
        activateTelemetrySource(TelemetryMode::Hardware, model, sim, &backend);
        backend.handleLine(telemetryLine({{"speed_kph", 60.0}}));
        backend.handleLine(R"J({"type":"status","connected":false,"backend_state":"running","stm32_status":"NO RESPONSE (TIMEOUT)"})J");
        QTest::qWait(200);
        QVERIFY(!sim.isActive());
        QCOMPARE(model.speedKph(), 0.0);                    // cleared, not simulated
        QVERIFY(!model.backendConnected());
        QCOMPARE(model.dataSource(), QString("hardware"));
    }

    void switchingToDemoRequiresExplicitActivation() {
        MotorcycleDataModel model;
        MotorcycleSimulator sim(&model);
        sim.setLocked(true);
        sim.start();
        QVERIFY(!sim.isActive());
        activateTelemetrySource(TelemetryMode::Demo, model, sim, nullptr);
        QVERIFY(sim.isActive());
    }
};
QTEST_MAIN(TstSourceExclusivity)
#include "tst_source_exclusivity.moc"
