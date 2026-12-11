#include "SpiBackend.h"
#include "../models/MotorcycleDataModel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QLoggingCategory>
#include <algorithm>

Q_LOGGING_CATEGORY(lcBackend, "mvista.backend")

#ifndef MVISTA_DEFAULT_PYTHON
#define MVISTA_DEFAULT_PYTHON "python3"
#endif

namespace {
constexpr int kExitConfigError = 2;       // backend_service.py: unrecoverable start-up error (do not restart)
constexpr int kMaxLineBytes = 1 << 20;    // protect against a runaway child writing without newlines

const QStringList kNumericFields = {
    QStringLiteral("speed_kph"), QStringLiteral("rpm"), QStringLiteral("fuel_percent"),
    QStringLiteral("coolant_temp_c"), QStringLiteral("battery_voltage"), QStringLiteral("gear_protocol_code")};
const QStringList kBoolFields = {
    QStringLiteral("connected"), QStringLiteral("left_indicator"), QStringLiteral("right_indicator"),
    QStringLiteral("high_beam"), QStringLiteral("abs_warning"), QStringLiteral("oil_warning"),
    QStringLiteral("engine_warning"), QStringLiteral("low_fuel_warning")};
// optional booleans: missing => false, present but not a boolean => message rejected
const QStringList kOptionalBoolFields = {
    QStringLiteral("hazard"), QStringLiteral("overheat_warning"), QStringLiteral("battery_warning"),
    QStringLiteral("seatbelt_warning"), QStringLiteral("coolant_level_warning"), QStringLiteral("simulation_running")};
const QStringList kOptionalIntFields = {
    QStringLiteral("ignition"), QStringLiteral("scenario"), QStringLiteral("coolant_level_percent"),
    QStringLiteral("communication_rate_hz"), QStringLiteral("crc_errors"), QStringLiteral("invalid_frames"),
    QStringLiteral("sequence_errors"), QStringLiteral("sequence")};

int intOf(const QJsonObject &o, const QString &key, int fallback = 0)
{
    const QJsonValue v = o.value(key);
    return v.isDouble() ? static_cast<int>(v.toDouble()) : fallback;
}
}  // namespace

SpiBackend::Config SpiBackend::defaultConfig()
{
    Config c;
    const QString appDir = QCoreApplication::applicationDirPath();
    c.python = qEnvironmentVariableIsSet("MVISTA_PYTHON") ? qEnvironmentVariable("MVISTA_PYTHON")
                                                           : QStringLiteral(MVISTA_DEFAULT_PYTHON);
    const QString dir = qEnvironmentVariableIsSet("MVISTA_BACKEND_DIR") ? qEnvironmentVariable("MVISTA_BACKEND_DIR")
                                                                        : QDir(appDir).filePath(QStringLiteral("backend"));
    c.workingDir = QDir::cleanPath(dir);
    c.script = QDir(c.workingDir).filePath(QStringLiteral("backend_service.py"));
    return c;
}

QString SpiBackend::stateName(State s)
{
    switch (s) {
    case State::Stopped: return QStringLiteral("stopped");
    case State::Starting: return QStringLiteral("starting");
    case State::Running: return QStringLiteral("running");
    case State::Backoff: return QStringLiteral("restart-pending");
    case State::Failed: return QStringLiteral("failed");
    case State::Stopping: return QStringLiteral("stopping");
    }
    return QStringLiteral("?");
}

SpiBackend::SpiBackend(MotorcycleDataModel *model, const Config &config, QObject *parent)
    : QObject(parent), m_model(model), m_config(config)
{
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &SpiBackend::onReadyStdout);
    connect(&m_process, &QProcess::readyReadStandardError, this, &SpiBackend::onReadyStderr);
    connect(&m_process, &QProcess::finished, this, &SpiBackend::onFinished);
    connect(&m_process, &QProcess::errorOccurred, this, &SpiBackend::onErrorOccurred);
    m_watchdog.setInterval(1000);
    connect(&m_watchdog, &QTimer::timeout, this, &SpiBackend::onWatchdog);
    m_restartTimer.setSingleShot(true);
    connect(&m_restartTimer, &QTimer::timeout, this, &SpiBackend::launch);
    m_stableTimer.setSingleShot(true);
    m_stableTimer.setInterval(m_config.stableRunMs);
    connect(&m_stableTimer, &QTimer::timeout, this, [this] {
        if (m_state == State::Running && m_restarts != 0) {
            qCInfo(lcBackend) << "backend stable - restart counter reset";
            m_restarts = 0;
        }
    });
}

SpiBackend::~SpiBackend()
{
    if (m_process.state() != QProcess::NotRunning) {
        m_process.disconnect(this);
        m_process.kill();
        m_process.waitForFinished(1000);
    }
}

void SpiBackend::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    qCInfo(lcBackend) << "backend state:" << stateName(s);
    emit stateChanged(s);
}

void SpiBackend::setConnected(bool connected, const QString &text)
{
    const bool changed = (m_stm32Connected != connected);
    m_stm32Connected = connected;
    if (!connected) m_model->clearLiveData();            // never show stale values as live
    m_model->setBackendState(connected, text);
    if (changed) {
        if (connected) qCInfo(lcBackend) << "STM32 telemetry CONNECTED";
        else qCWarning(lcBackend) << "STM32 telemetry LOST:" << text;
        emit connectionChanged(connected);
    }
}

// --------------------------------------------------------------------------------------------------------
// lifecycle
// --------------------------------------------------------------------------------------------------------
void SpiBackend::start()
{
    m_model->setDataSource(QStringLiteral("hardware"));
    m_model->setBleRequired(m_config.bleEnabled);
    m_model->clearLiveData();
    m_model->clearNavigation();                    // hardware mode never shows demo navigation
    m_model->setBlink(true);   // hardware mode: the STM32 sends the LIT state, the HMI must not blink a 2nd time
    m_model->setBackendState(false, QStringLiteral("starting backend"));
    m_restarts = 0;
    launch();
}

void SpiBackend::launch()
{
    if (m_state == State::Stopping) return;
    if (m_process.state() != QProcess::NotRunning) return;
    if (!QFileInfo::exists(m_config.script)) {
        const QString msg = QStringLiteral("backend script not found: %1").arg(m_config.script);
        qCCritical(lcBackend).noquote() << msg;
        setConnected(false, msg);
        setState(State::Failed);
        emit backendError(QStringLiteral("script_not_found"), msg);
        return;
    }
    setState(State::Starting);
    m_stdoutBuffer.clear();
    m_stderrBuffer.clear();
    m_process.setProcessEnvironment(m_config.env);
    m_process.setWorkingDirectory(m_config.workingDir);
    QStringList args{QStringLiteral("-u"), m_config.script};
    args += m_config.extraArgs;
    if (!m_config.bleEnabled && !args.contains(QStringLiteral("--no-ble"))) args << QStringLiteral("--no-ble");
    qCInfo(lcBackend).noquote() << "starting:" << m_config.python << args.join(' ');
    m_lastMessage.start();
    m_process.start(m_config.python, args);       // errors reported through errorOccurred()
    m_watchdog.start();
}

void SpiBackend::stop()
{
    m_restartTimer.stop();
    m_watchdog.stop();
    m_stableTimer.stop();
    if (m_state == State::Stopped) return;
    setState(State::Stopping);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.write("{\"type\":\"shutdown\"}\n");
        m_process.closeWriteChannel();
        if (!m_process.waitForFinished(m_config.stopTimeoutMs)) {
            qCWarning(lcBackend) << "backend did not exit - terminating";
            m_process.terminate();
            if (!m_process.waitForFinished(1000)) {
                m_process.kill();
                m_process.waitForFinished(1000);
            }
        }
    }
    m_model->clearLiveData();
    resetPhoneLink(QStringLiteral("backend stopped"));
    m_model->setBackendState(false, QStringLiteral("backend stopped"));
    setState(State::Stopped);
}

void SpiBackend::scheduleRestart(const QString &reason)
{
    setConnected(false, reason);
    resetPhoneLink(QStringLiteral("backend restarting"));     // BLE lives in the backend: the phone link is gone too
    if (m_restarts >= m_config.maxRestarts) {
        const QString msg = QStringLiteral("backend failed %1 times - giving up (%2)").arg(m_restarts).arg(reason);
        qCCritical(lcBackend).noquote() << msg;
        m_model->setBackendState(false, msg);
        setState(State::Failed);
        emit backendError(QStringLiteral("restart_limit"), msg);
        return;
    }
    const int delay = m_config.baseRestartDelayMs << std::min(m_restarts, 4);
    ++m_restarts;
    qCWarning(lcBackend).noquote() << QStringLiteral("backend down (%1) - restart %2/%3 in %4 ms")
                                          .arg(reason).arg(m_restarts).arg(m_config.maxRestarts).arg(delay);
    setState(State::Backoff);
    m_restartTimer.start(delay);
}

void SpiBackend::onFinished(int exitCode, QProcess::ExitStatus status)
{
    m_watchdog.stop();
    m_stableTimer.stop();
    if (m_state == State::Stopping || m_state == State::Stopped) return;
    const QString reason = (status == QProcess::CrashExit)
        ? QStringLiteral("backend process crashed")
        : QStringLiteral("backend process exited with code %1").arg(exitCode);
    if (status == QProcess::NormalExit && exitCode == kExitConfigError) {
        qCCritical(lcBackend).noquote() << reason << "(configuration error - not restarting)";
        setConnected(false, reason);
        resetPhoneLink(reason);
        setState(State::Failed);
        emit backendError(QStringLiteral("config_error"), reason);
        return;
    }
    scheduleRestart(reason);
}

void SpiBackend::onErrorOccurred(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        const QString msg = QStringLiteral("cannot start '%1': %2").arg(m_config.python, m_process.errorString());
        qCCritical(lcBackend).noquote() << msg;
        emit backendError(QStringLiteral("python_unavailable"), msg);
        m_watchdog.stop();
        if (m_state == State::Stopping || m_state == State::Stopped) return;
        // A missing interpreter is not fixed by retrying quickly; count it like a crash (bounded).
        scheduleRestart(msg);
    }
    // Crashed / ReadError etc. are followed by finished(); handled there.
}

void SpiBackend::onWatchdog()
{
    if (m_state != State::Running && m_state != State::Starting) return;
    if (m_lastMessage.isValid() && m_lastMessage.elapsed() > m_config.watchdogMs
        && m_process.state() == QProcess::Running) {
        qCCritical(lcBackend) << "backend produced no output for" << m_config.watchdogMs << "ms - killing it";
        m_process.kill();                           // onFinished() -> restart with back-off
    }
}

int SpiBackend::sendCommand(const QString &command)
{
    if (m_process.state() != QProcess::Running || (m_state != State::Running && m_state != State::Starting)) {
        qCWarning(lcBackend) << "command ignored, backend not running:" << command;
        return 0;
    }
    const int id = m_nextCommandId++;
    QJsonObject o{{QStringLiteral("type"), QStringLiteral("command")}, {QStringLiteral("id"), id},
                  {QStringLiteral("command"), command}};
    m_process.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
    return id;
}

// --------------------------------------------------------------------------------------------------------
// stdout / stderr
// --------------------------------------------------------------------------------------------------------
void SpiBackend::onReadyStdout()
{
    m_stdoutBuffer += m_process.readAllStandardOutput();
    int nl;
    while ((nl = m_stdoutBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_stdoutBuffer.left(nl);
        m_stdoutBuffer.remove(0, nl + 1);
        if (!line.trimmed().isEmpty()) handleLine(line);
    }
    if (m_stdoutBuffer.size() > kMaxLineBytes) {
        noteInvalid(QStringLiteral("backend line exceeds %1 bytes - dropped").arg(kMaxLineBytes));
        m_stdoutBuffer.clear();
    }
}

void SpiBackend::onReadyStderr()
{
    m_stderrBuffer += m_process.readAllStandardError();
    int nl;
    while ((nl = m_stderrBuffer.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(m_stderrBuffer.left(nl)).trimmed();
        m_stderrBuffer.remove(0, nl + 1);
        if (line.isEmpty()) continue;
        if (line.contains(QLatin1String(" ERROR ")) || line.contains(QLatin1String("Traceback")))
            qCWarning(lcBackend).noquote() << "[py]" << line;
        else
            qCInfo(lcBackend).noquote() << "[py]" << line;
    }
}

void SpiBackend::noteInvalid(const QString &what)
{
    ++m_invalidMessages;
    // rate limit the log: first message, then at most one line per second
    if (!m_lastInvalidLog.isValid() || m_lastInvalidLog.elapsed() > 1000) {
        qCWarning(lcBackend).noquote() << "invalid backend message:" << what
                                       << "(total" << m_invalidMessages << ")";
        m_lastInvalidLog.start();
    }
}

// --------------------------------------------------------------------------------------------------------
// message handling
// --------------------------------------------------------------------------------------------------------
bool SpiBackend::validTelemetry(const QJsonObject &o, QString *why) const
{
    for (const QString &k : kNumericFields) {
        if (!o.value(k).isDouble()) { *why = QStringLiteral("field '%1' missing or not a number").arg(k); return false; }
    }
    for (const QString &k : kBoolFields) {
        if (!o.value(k).isBool()) { *why = QStringLiteral("field '%1' missing or not a boolean").arg(k); return false; }
    }
    for (const QString &k : kOptionalBoolFields) {
        if (o.contains(k) && !o.value(k).isBool()) { *why = QStringLiteral("field '%1' not a boolean").arg(k); return false; }
    }
    for (const QString &k : kOptionalIntFields) {
        const QJsonValue v = o.value(k);
        if (o.contains(k) && !v.isDouble() && !v.isNull()) { *why = QStringLiteral("field '%1' not a number").arg(k); return false; }
    }
    return true;
}

void SpiBackend::resetPhoneLink(const QString &detail)
{
    MotorcycleDataModel::BleStatus st;
    st.state = QStringLiteral("unavailable");
    st.detail = detail;
    m_model->setBleStatus(st);
    m_model->clearNavigation();
}

void SpiBackend::applyBleStatus(const QJsonObject &o)
{
    MotorcycleDataModel::BleStatus st;
    st.state = o.value(QStringLiteral("state")).toString(QStringLiteral("unavailable"));
    st.advertising = o.value(QStringLiteral("advertising")).toBool();
    st.connected = o.value(QStringLiteral("connected")).toBool();
    st.subscribed = o.value(QStringLiteral("subscribed")).toBool();
    // `ready` is trusted only if it is consistent: a phone is usable when it is connected AND subscribed.
    st.ready = o.value(QStringLiteral("ready")).toBool() && st.connected && st.subscribed;
    st.deviceName = o.value(QStringLiteral("device_name")).toString(QStringLiteral("MVistaPi"));
    st.phoneName = o.value(QStringLiteral("phone_name")).toString();
    st.phoneAddress = o.value(QStringLiteral("phone_address")).toString();
    st.detail = o.value(QStringLiteral("detail")).toString();
    st.mtu = o.value(QStringLiteral("mtu")).toInt();
    qCInfo(lcBackend).noquote() << "BLE" << st.state << "connected" << st.connected << "subscribed" << st.subscribed
                                << (st.phoneName.isEmpty() ? st.phoneAddress : st.phoneName) << st.detail;
    m_model->setBleStatus(st);
    emit bleStatusChanged(st.state, st.ready);
}

void SpiBackend::applyNavigation(const QJsonObject &o)
{
    static const QStringList icons = {QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("straight"),
                                      QStringLiteral("slight-left"), QStringLiteral("slight-right"),
                                      QStringLiteral("uturn"), QStringLiteral("none")};
    const QString status = o.value(QStringLiteral("status")).toString(QStringLiteral("active"));
    if (!o.value(QStringLiteral("active")).toBool(true) || status == QLatin1String("idle")) {
        m_model->clearNavigation();
        return;
    }
    // The Python side already validated the phone's payload; this only guards the IPC contract itself.
    if (!o.value(QStringLiteral("instruction")).isString() || !o.value(QStringLiteral("distance_to_maneuver_m")).isDouble()) {
        noteInvalid(QStringLiteral("navigation: missing instruction/distance"));
        return;
    }
    MotorcycleDataModel::NavigationInfo n;
    n.active = true;
    n.status = (status == QLatin1String("arrived")) ? status : QStringLiteral("active");
    n.instruction = o.value(QStringLiteral("instruction")).toString();
    n.icon = o.value(QStringLiteral("icon")).toString(QStringLiteral("straight"));
    if (!icons.contains(n.icon)) n.icon = QStringLiteral("straight");
    n.roadName = o.value(QStringLiteral("road_name")).toString();
    n.destination = o.value(QStringLiteral("destination")).toString();
    n.distanceM = std::max(0, o.value(QStringLiteral("distance_to_maneuver_m")).toInt());
    n.remainingKm = std::max(0.0, o.value(QStringLiteral("remaining_distance_m")).toDouble()) / 1000.0;
    n.etaMinutes = o.contains(QStringLiteral("eta_minutes")) ? std::max(0, o.value(QStringLiteral("eta_minutes")).toInt()) : -1;
    n.stepIndex = o.value(QStringLiteral("step_index")).toInt();
    n.totalSteps = o.value(QStringLiteral("total_steps")).toInt();
    m_model->setNavigationInfo(n);
}

void SpiBackend::handleLine(const QByteArray &line)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        noteInvalid(QStringLiteral("not a JSON object (%1): %2")
                        .arg(err.error != QJsonParseError::NoError ? err.errorString() : QStringLiteral("not an object"),
                             QString::fromUtf8(line.left(80))));
        return;
    }
    const QJsonObject o = doc.object();
    const QJsonValue typeValue = o.value(QStringLiteral("type"));
    if (!typeValue.isString()) { noteInvalid(QStringLiteral("missing 'type'")); return; }
    m_lastMessage.start();
    const QString type = typeValue.toString();

    if (type == QLatin1String("telemetry")) {
        QString why;
        if (!validTelemetry(o, &why)) { noteInvalid(QStringLiteral("telemetry: ") + why); return; }
        applyTelemetry(o);
    } else if (type == QLatin1String("status")) {
        handleStatus(o);
    } else if (type == QLatin1String("hello")) {
        qCInfo(lcBackend) << "backend ready, pid" << o.value(QStringLiteral("pid")).toInt();
        if (m_state == State::Starting) {
            setState(State::Running);
            m_stableTimer.start();
        }
        if (!m_stm32Connected) m_model->setBackendState(false, QStringLiteral("waiting for STM32"));
    } else if (type == QLatin1String("ble_status")) {
        applyBleStatus(o);
    } else if (type == QLatin1String("navigation")) {
        applyNavigation(o);
    } else if (type == QLatin1String("diagnostics")) {
        emit diagnostics(o);
    } else if (type == QLatin1String("command_status")) {
        qCInfo(lcBackend).noquote() << "command" << o.value(QStringLiteral("id")).toInt()
                                    << o.value(QStringLiteral("command")).toString()
                                    << "->" << o.value(QStringLiteral("state")).toString()
                                    << o.value(QStringLiteral("result")).toString()
                                    << o.value(QStringLiteral("message")).toString();
        emit commandStatus(o);
    } else if (type == QLatin1String("error")) {
        const QString code = o.value(QStringLiteral("code")).toString();
        const QString message = o.value(QStringLiteral("message")).toString();
        qCWarning(lcBackend).noquote() << "backend error" << code << message;
        if (code == QLatin1String("link_open_failed") || code == QLatin1String("spi_open_failed"))
            m_model->setBackendState(false, QStringLiteral("Serial link unavailable: ") + message);
        emit backendError(code, message);
    } else if (type == QLatin1String("pong") || type == QLatin1String("shutdown")) {
        // nothing to do
    } else {
        noteInvalid(QStringLiteral("unknown message type '%1'").arg(type));
    }
}

void SpiBackend::handleStatus(const QJsonObject &o)
{
    const bool connected = o.value(QStringLiteral("connected")).toBool(false);
    const QString backendState = o.value(QStringLiteral("backend_state")).toString();
    const QString stm32 = o.value(QStringLiteral("stm32_status")).toString();
    QString text;
    if (backendState == QLatin1String("link_unavailable") || backendState == QLatin1String("spi_unavailable"))
        text = QStringLiteral("Serial link unavailable: ") + o.value(QStringLiteral("detail")).toString();
    else if (!connected)
        text = stm32.isEmpty() ? QStringLiteral("STM32 not responding") : stm32;
    else
        text = QStringLiteral("connected");

    // Link counters are published even while no telemetry flows.
    MotorcycleDataModel::LiveInfo info = m_model->liveInfo();
    info.rateHz = intOf(o, QStringLiteral("communication_rate_hz"), info.rateHz);
    info.crcErrors = intOf(o, QStringLiteral("crc_errors"), info.crcErrors);
    info.invalidFrames = intOf(o, QStringLiteral("invalid_frames"), info.invalidFrames);
    info.sequenceErrors = intOf(o, QStringLiteral("sequence_errors"), info.sequenceErrors);
    if (o.value(QStringLiteral("sequence")).isDouble()) info.lastSequence = intOf(o, QStringLiteral("sequence"));
    if (connected) {
        m_model->setLiveInfo(info);
        setConnected(true, text);
    } else {
        setConnected(false, text);
        info.rateHz = 0;
        MotorcycleDataModel::LiveInfo cleared;      // keep error counters visible, drop data-derived fields
        cleared.crcErrors = info.crcErrors; cleared.invalidFrames = info.invalidFrames;
        cleared.sequenceErrors = info.sequenceErrors; cleared.lastSequence = info.lastSequence;
        m_model->setLiveInfo(cleared);
    }
}

void SpiBackend::applyTelemetry(const QJsonObject &o)
{
    if (!o.value(QStringLiteral("connected")).toBool()) {   // telemetry flagged stale by the backend
        setConnected(false, QStringLiteral("STM32 not responding"));
        return;
    }
    ++m_telemetryCount;
    auto b = [&o](const char *k) { return o.value(QLatin1String(k)).toBool(false); };
    auto d = [&o](const char *k) { return o.value(QLatin1String(k)).toDouble(); };

    m_model->setSpeed(d("speed_kph"));
    m_model->setRpm(d("rpm"));
    m_model->setFuel(d("fuel_percent"));
    m_model->setTemp(d("coolant_temp_c"));
    m_model->setBattery(d("battery_voltage"));
    m_model->setProtocolGear(static_cast<int>(d("gear_protocol_code")));

    // The protocol's LEFT/RIGHT bits are the LIT state (blink phase included, hazard = both bits).
    // demoBlinkPhase is held true in hardware mode, so lit == active and no second blink cycle exists.
    m_model->setBlink(true);
    m_model->setIndicators(b("left_indicator"), b("right_indicator"));
    m_model->setHighBeam(b("high_beam"));
    m_model->setAbs(b("abs_warning"));
    m_model->setOil(b("oil_warning"));
    m_model->setEngineFault(b("engine_warning"));          // overheat | oil pressure | coolant level
    m_model->setLowFuelWarning(b("low_fuel_warning"));     // STM32 warning bitmap, not a local threshold
    m_model->setExtraWarnings(b("overheat_warning"), b("battery_warning"), b("seatbelt_warning"),
                              b("coolant_level_warning"), b("hazard"));
    m_model->setRunning(b("simulation_running"));

    MotorcycleDataModel::LiveInfo info;
    info.ignition = intOf(o, QStringLiteral("ignition"));
    info.scenario = intOf(o, QStringLiteral("scenario"));
    info.coolantLevel = intOf(o, QStringLiteral("coolant_level_percent"));
    info.rateHz = intOf(o, QStringLiteral("communication_rate_hz"));
    info.crcErrors = intOf(o, QStringLiteral("crc_errors"));
    info.invalidFrames = intOf(o, QStringLiteral("invalid_frames"));
    info.sequenceErrors = intOf(o, QStringLiteral("sequence_errors"));
    info.lastSequence = o.value(QStringLiteral("sequence")).isDouble() ? intOf(o, QStringLiteral("sequence")) : -1;
    m_model->setLiveInfo(info);
    setConnected(true, QStringLiteral("connected"));
}
