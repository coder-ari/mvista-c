#include "TelemetrySource.h"
#include "SpiBackend.h"
#include "../models/MotorcycleDataModel.h"
#include "../simulation/MotorcycleSimulator.h"

std::optional<TelemetryMode> parseTelemetryMode(const QString &text)
{
    const QString t = text.trimmed().toLower();
    if (t == QLatin1String("hardware")) return TelemetryMode::Hardware;
    if (t == QLatin1String("demo")) return TelemetryMode::Demo;
    return std::nullopt;
}

QString telemetryModeName(TelemetryMode mode)
{
    return mode == TelemetryMode::Hardware ? QStringLiteral("hardware") : QStringLiteral("demo");
}

void activateTelemetrySource(TelemetryMode mode, MotorcycleDataModel &model, MotorcycleSimulator &simulator,
                             SpiBackend *backend)
{
    if (mode == TelemetryMode::Hardware) {
        simulator.setLocked(true);          // before anything can run: no competing local generator
        if (backend) backend->start();
    } else {
        simulator.setLocked(false);
        model.setDataSource(QStringLiteral("demo"));
        simulator.start();                  // original behaviour, untouched
    }
}
