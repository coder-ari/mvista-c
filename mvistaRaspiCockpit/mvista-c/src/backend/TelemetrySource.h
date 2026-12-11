#pragma once
#include <QString>
#include <optional>

class MotorcycleDataModel;
class MotorcycleSimulator;
class SpiBackend;

/// Exactly ONE telemetry source owns MotorcycleDataModel at a time.
enum class TelemetryMode { Hardware, Demo };

/// "hardware" / "demo" (case-insensitive). nullopt for anything else.
std::optional<TelemetryMode> parseTelemetryMode(const QString &text);
QString telemetryModeName(TelemetryMode mode);

/// Activates the selected source and guarantees the other one cannot write to the model:
///   Hardware: simulator is LOCKED (all Q_INVOKABLEs become no-ops, timer stopped) and the SPI backend is started.
///   Demo    : simulator is unlocked and started; the SPI backend is NOT started (may be nullptr).
void activateTelemetrySource(TelemetryMode mode, MotorcycleDataModel &model, MotorcycleSimulator &simulator,
                             SpiBackend *backend);
