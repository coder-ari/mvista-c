// Test B: JSON parser / validator of SpiBackend.
#include <QtTest>
#include "backend/SpiBackend.h"
#include "models/MotorcycleDataModel.h"
#include "TestSupport.h"

class TstJsonParser : public QObject {
    Q_OBJECT
    MotorcycleDataModel *model = nullptr;
    SpiBackend *backend = nullptr;
private slots:
    void init() { model = new MotorcycleDataModel; backend = new SpiBackend(model, SpiBackend::Config{}); }
    void cleanup() { delete backend; delete model; }

    void validTelemetryAccepted() {
        backend->handleLine(telemetryLine());
        QCOMPARE(backend->invalidMessageCount(), 0);
        QCOMPARE(backend->telemetryCount(), 1);
        QCOMPARE(model->speedKph(), 51.0);
    }
    void invalidJsonRejected_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("garbage") << QByteArray("this is not json");
        QTest::newRow("truncated") << QByteArray(R"({"type":"telemetry","speed_kph":5)");
        QTest::newRow("array") << QByteArray("[1,2,3]");
        QTest::newRow("scalar") << QByteArray("42");
        QTest::newRow("empty object") << QByteArray("{}");
        QTest::newRow("type not string") << QByteArray(R"({"type":5})");
        QTest::newRow("unknown type") << QByteArray(R"({"type":"frobnicate"})");
        QTest::newRow("binary") << QByteArray("\x01\x02\xff\xfe");
    }
    void invalidJsonRejected() {
        QFETCH(QByteArray, line);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("invalid backend message"));
        backend->handleLine(line);
        QCOMPARE(backend->invalidMessageCount(), 1);
        QCOMPARE(model->speedKph(), 0.0);                 // model untouched
        QVERIFY(!model->backendConnected());
    }
    void missingOrWrongTypedFieldsRejected_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QVariant>("value");
        QTest::newRow("speed string") << "speed_kph" << QVariant("fast");
        QTest::newRow("rpm null") << "rpm" << QVariant();
        QTest::newRow("gear string") << "gear_protocol_code" << QVariant("4");
        QTest::newRow("left int") << "left_indicator" << QVariant(1);
        QTest::newRow("connected str") << "connected" << QVariant("yes");
        QTest::newRow("hazard int") << "hazard" << QVariant(1);
        QTest::newRow("battery bool") << "battery_voltage" << QVariant(true);
    }
    void missingOrWrongTypedFieldsRejected() {
        QFETCH(QString, field); QFETCH(QVariant, value);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("invalid backend message"));
        backend->handleLine(telemetryLine({{field, value}}));
        QCOMPARE(backend->invalidMessageCount(), 1);
        QCOMPARE(backend->telemetryCount(), 0);
        QCOMPARE(model->speedKph(), 0.0);
    }
    void missingRequiredFieldRejected() {
        QJsonObject o = QJsonDocument::fromJson(telemetryLine()).object();
        o.remove("rpm");
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("invalid backend message"));
        backend->handleLine(QJsonDocument(o).toJson(QJsonDocument::Compact));
        QCOMPARE(backend->invalidMessageCount(), 1);
    }
    void optionalFieldsMayBeMissing() {
        QJsonObject o = QJsonDocument::fromJson(telemetryLine()).object();
        for (const char *k : {"hazard", "overheat_warning", "ignition", "sequence", "scenario", "simulation_running"}) o.remove(k);
        backend->handleLine(QJsonDocument(o).toJson(QJsonDocument::Compact));
        QCOMPARE(backend->invalidMessageCount(), 0);
        QCOMPARE(backend->telemetryCount(), 1);
        QCOMPARE(model->lastSequence(), -1);
    }
    void parserKeepsWorkingAfterBadLines() {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("invalid backend message"));
        backend->handleLine("garbage");
        backend->handleLine(telemetryLine({{"speed_kph", 33.0}}));
        QCOMPARE(model->speedKph(), 33.0);
        QCOMPARE(backend->invalidMessageCount(), 1);
    }
    void statusAndCommandMessages() {
        QSignalSpy cmd(backend, &SpiBackend::commandStatus);
        QSignalSpy err(backend, &SpiBackend::backendError);
        QSignalSpy diag(backend, &SpiBackend::diagnostics);
        backend->handleLine(R"({"type":"status","connected":true,"backend_state":"running","stm32_status":"CONNECTED","communication_rate_hz":50,"crc_errors":1,"invalid_frames":2,"sequence_errors":3,"sequence":77})");
        QVERIFY(model->backendConnected());
        QCOMPARE(model->crcErrors(), 1); QCOMPARE(model->invalidFrames(), 2);
        QCOMPARE(model->sequenceErrors(), 3); QCOMPARE(model->lastSequence(), 77);
        backend->handleLine(R"({"type":"command_status","id":4,"command":"start","state":"ack","result":"ACK OK"})");
        QCOMPARE(cmd.count(), 1);
        QCOMPARE(cmd.first().first().toJsonObject().value("state").toString(), QString("ack"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("backend error"));
        backend->handleLine(R"({"type":"error","code":"invalid_json","message":"x","fatal":false})");
        QCOMPARE(err.count(), 1);
        backend->handleLine(R"({"type":"diagnostics","stm32_uptime_ms":5})");
        QCOMPARE(diag.count(), 1);
        backend->handleLine(R"({"type":"pong","id":1})");
        backend->handleLine(R"({"type":"shutdown"})");
        QCOMPARE(backend->invalidMessageCount(), 0);
    }
    void sendCommandWithoutBackendReturnsZero() {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("backend not running"));
        QCOMPARE(backend->sendCommand("start"), 0);
    }
};
QTEST_MAIN(TstJsonParser)
#include "tst_json_parser.moc"
