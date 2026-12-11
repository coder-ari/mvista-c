#pragma once
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantMap>

/// A valid backend telemetry message (values are test fixtures, NOT vehicle data), with overrides.
inline QByteArray telemetryLine(const QVariantMap &overrides = {})
{
    QVariantMap m{
        {"type", "telemetry"}, {"connected", true}, {"speed_kph", 51.0}, {"rpm", 3800}, {"fuel_percent", 80.0},
        {"coolant_temp_c", 89.0}, {"coolant_level_percent", 95}, {"battery_voltage", 13.8},
        {"gear_protocol_code", 4}, {"gear_label", "2"}, {"ignition", 2}, {"simulation_running", true},
        {"scenario", 1}, {"left_indicator", false}, {"right_indicator", false}, {"hazard", false},
        {"high_beam", false}, {"low_fuel_warning", false}, {"overheat_warning", false}, {"abs_warning", false},
        {"battery_warning", false}, {"oil_warning", false}, {"seatbelt_warning", false},
        {"coolant_level_warning", false}, {"engine_warning", false}, {"sequence", 120},
        {"communication_rate_hz", 50}, {"crc_errors", 0}, {"invalid_frames", 0}, {"sequence_errors", 0}};
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) m.insert(it.key(), it.value());
    return QJsonDocument(QJsonObject::fromVariantMap(m)).toJson(QJsonDocument::Compact);
}
