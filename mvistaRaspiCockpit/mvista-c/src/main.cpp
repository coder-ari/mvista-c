#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QCommandLineParser>
#include <QSurfaceFormat>
#include <QImage>
#include <QTimer>
#include <QUrl>
#include <QDir>
#include <cstdlib>
#include "models/MotorcycleDataModel.h"
#include "simulation/MotorcycleSimulator.h"
#include "backend/SpiBackend.h"
#include "backend/TelemetrySource.h"
#include "backend/ConsoleCommandReader.h"
#include <QLoggingCategory>
#include <QTextStream>
#include <memory>

namespace {
// Development aid only (--demo-reference): freezes the simulator and loads a fixed
// snapshot so the rendered cluster can be compared with the design reference image.
void applyReferenceSnapshot(MotorcycleSimulator &simulator, MotorcycleDataModel &vehicle, const QString &mode)
{
    simulator.pause();
    vehicle.setSpeed(128);
    vehicle.setRpm(10800);
    vehicle.setGear(4);
    vehicle.setFuel(72);
    vehicle.setTemp(92);
    vehicle.setBattery(14.2);
    vehicle.setRange(346);
    vehicle.setMode(mode);
    vehicle.setIndicators(true, true);
    vehicle.setBlink(true);
    vehicle.setHighBeam(true);
    vehicle.setAbs(true);
    vehicle.setEngineFault(true);
    vehicle.setNavigation(true, QStringLiteral("Turn right"), QStringLiteral("right"), 1200);
}
}

int main(int argc, char *argv[])
{
    // 4x MSAA keeps QtQuick.Shapes edges (icons, silhouette) smooth. Cheap on the
    // Pi 5's tile-based GPU.
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setSamples(4);
    QSurfaceFormat::setDefaultFormat(format);

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("Motorcycle Cockpit"));

    // Options. "windowed" and "size" are consumed by Main.qml via Qt.application.arguments;
    // they are declared here only so the parser does not reject them.
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("windowed"), QStringLiteral("Run in a window instead of full screen.")});
    parser.addOption({QStringLiteral("size"), QStringLiteral("Window size WxH (with --windowed)."), QStringLiteral("WxH")});
    parser.addOption({QStringLiteral("demo-markers"), QStringLiteral("Tag placeholder (non-backend) values with DEMO.")});
    parser.addOption({QStringLiteral("show-panel"), QStringLiteral("Open the development control panel at start.")});
    parser.addOption({QStringLiteral("ride-mode"), QStringLiteral("Ride mode for --demo-reference (SPORT, ROAD, RAIN)."), QStringLiteral("mode"), QStringLiteral("SPORT")});
    parser.addOption({QStringLiteral("demo-reference"), QStringLiteral("Freeze simulator on the design-reference snapshot.")});
    parser.addOption({QStringLiteral("source"), QStringLiteral("Telemetry source: hardware (STM32 over UART, default) or demo (built-in simulator)."), QStringLiteral("mode"), QStringLiteral("hardware")});
    parser.addOption({QStringLiteral("python"), QStringLiteral("Python interpreter for the UART backend (default: $MVISTA_PYTHON or python3)."), QStringLiteral("path")});
    parser.addOption({QStringLiteral("backend-dir"), QStringLiteral("Directory containing backend_service.py (default: <app dir>/backend or $MVISTA_BACKEND_DIR)."), QStringLiteral("dir")});
    parser.addOption({QStringLiteral("backend-arg"), QStringLiteral("Extra argument for backend_service.py (repeatable), e.g. --backend-arg=--verbose."), QStringLiteral("arg")});
    parser.addOption({QStringLiteral("no-ble"), QStringLiteral("Hardware mode without the phone link: no BLE server, no pairing screen (UART/STM32 only).")});
    parser.addOption({QStringLiteral("backend-command"), QStringLiteral("Command sent to the STM32 once connected (repeatable), e.g. --backend-command=\"scenario warnings\"."), QStringLiteral("cmd")});
    parser.addOption({QStringLiteral("screenshot"), QStringLiteral("Save a PNG of the window and quit."), QStringLiteral("file")});
    parser.addOption({QStringLiteral("delay"), QStringLiteral("Milliseconds to wait before --screenshot (default 1500)."), QStringLiteral("ms"), QStringLiteral("1500")});
    parser.parse(app.arguments());

    const auto mode = parseTelemetryMode(parser.value(QStringLiteral("source")));
    if (!mode) {
        QTextStream(stderr) << "Invalid --source '" << parser.value(QStringLiteral("source"))
                            << "'. Use --source hardware or --source demo.\n";
        return 2;
    }

    MotorcycleDataModel vehicle;
    MotorcycleSimulator simulator(&vehicle);
    // The UART backend exists ONLY in hardware mode; in demo mode it is never created, let alone started.
    std::unique_ptr<SpiBackend> backend;
    if (*mode == TelemetryMode::Hardware) {
        SpiBackend::Config config = SpiBackend::defaultConfig();
        if (parser.isSet(QStringLiteral("python"))) config.python = parser.value(QStringLiteral("python"));
        if (parser.isSet(QStringLiteral("backend-dir"))) {
            config.workingDir = QDir::cleanPath(parser.value(QStringLiteral("backend-dir")));
            config.script = QDir(config.workingDir).filePath(QStringLiteral("backend_service.py"));
        }
        config.extraArgs = parser.values(QStringLiteral("backend-arg"));
        config.bleEnabled = !parser.isSet(QStringLiteral("no-ble"));
        backend = std::make_unique<SpiBackend>(&vehicle, config);
        QObject::connect(&app, &QCoreApplication::aboutToQuit, backend.get(), &SpiBackend::stop);

        // Commands typed into the terminal that started the HMI go to the STM32 (the HMI itself is frozen: no UI for this).
        auto *console = new ConsoleCommandReader(&app);
        QObject::connect(console, &ConsoleCommandReader::commandLine, backend.get(),
                         [b = backend.get()](const QString &line) { b->sendCommand(line); });
        QObject::connect(console, &ConsoleCommandReader::quitRequested, &app, &QCoreApplication::quit);

        // Start-up commands are sent once, the first time the STM32 link comes up.
        const QStringList startup = parser.values(QStringLiteral("backend-command"));
        if (!startup.isEmpty()) {
            auto sent = std::make_shared<bool>(false);
            QObject::connect(backend.get(), &SpiBackend::connectionChanged, backend.get(),
                [b = backend.get(), startup, sent](bool connected) {
                    if (!connected || *sent) return;
                    *sent = true;
                    int delay = 0;
                    for (const QString &c : startup) { QTimer::singleShot(delay += 150, b, [b, c] { b->sendCommand(c); }); }
                });
        }
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("vehicle"), &vehicle);
    engine.rootContext()->setContextProperty(QStringLiteral("simulator"), &simulator);
    const QUrl url(QStringLiteral("qrc:/qt/qml/MotorcycleCockpit/qml/Main.qml"));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &app,
        [url](QObject *obj, const QUrl &objUrl) {
            if (!obj && url == objUrl) QCoreApplication::exit(EXIT_FAILURE);
        }, Qt::QueuedConnection);
    engine.load(url);
    if (engine.rootObjects().isEmpty()) return EXIT_FAILURE;
    activateTelemetrySource(*mode, vehicle, simulator, backend.get());
    if (parser.isSet(QStringLiteral("demo-reference"))) {
        if (*mode == TelemetryMode::Demo)
            applyReferenceSnapshot(simulator, vehicle, parser.value(QStringLiteral("ride-mode")).toUpper());
        else
            qWarning("--demo-reference is a demo-mode design aid and is ignored with --source hardware");
    }

    if (parser.isSet(QStringLiteral("screenshot"))) {
        const QString file = parser.value(QStringLiteral("screenshot"));
        QTimer::singleShot(parser.value(QStringLiteral("delay")).toInt(), &app, [&engine, file]() {
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
            const QImage image = window ? window->grabWindow() : QImage();
            const bool ok = !image.isNull() && image.save(file);
            QCoreApplication::exit(ok ? EXIT_SUCCESS : EXIT_FAILURE);
        });
    }
    return app.exec();
}
