#pragma once
#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>
#include <QTimer>

class MotorcycleDataModel;

/**
 * Adapter between the Python UART backend (transport-neutral; the class keeps its historical name) (Raspberry_Pi/backend_service.py, started as a QProcess)
 * and MotorcycleDataModel.  IPC = newline-delimited JSON on the child's stdout/stdin.
 *
 * Everything runs on the thread that owns the object (the Qt GUI thread) through QProcess signals;
 * nothing blocks, except stop() which waits briefly during application shutdown.
 * The only writer of the model while this class is active is applyTelemetry()/handleStatus()...
 */
class SpiBackend final : public QObject {
    Q_OBJECT
public:
    enum class State { Stopped, Starting, Running, Backoff, Failed, Stopping };
    Q_ENUM(State)

    struct Config {
        QString python = QStringLiteral("python3");   // MVISTA_PYTHON env / --python / CMake default
        QString script;                               // <appdir>/backend/backend_service.py
        QString workingDir;                           // <appdir>/backend
        QStringList extraArgs;                        // forwarded to backend_service.py
        bool bleEnabled = true;                       // false = --no-ble: UART only, no phone / pairing screen
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        int maxRestarts = 3;                          // consecutive unstable runs before giving up
        int baseRestartDelayMs = 1000;                // 1 s, 2 s, 4 s ...
        int watchdogMs = 4000;                        // no JSON message at all => backend hung
        int stableRunMs = 10000;                      // run this long => restart counter is reset
        int stopTimeoutMs = 2500;
    };

    explicit SpiBackend(MotorcycleDataModel *model, const Config &config, QObject *parent = nullptr);
    ~SpiBackend() override;

    /// Config from the environment: MVISTA_PYTHON, MVISTA_BACKEND_DIR, defaults relative to applicationDirPath().
    static Config defaultConfig();

    State state() const { return m_state; }
    static QString stateName(State s);
    int restartCount() const { return m_restarts; }
    int invalidMessageCount() const { return m_invalidMessages; }
    int telemetryCount() const { return m_telemetryCount; }
    bool processRunning() const { return m_process.state() != QProcess::NotRunning; }
    qint64 processId() const { return m_process.processId(); }

    /// Launch the backend (HARDWARE source mode). Switches the model to the "hardware" source.
    void start();
    /// Clean shutdown: JSON shutdown message -> close stdin -> wait -> terminate -> kill.
    void stop();
    /// Send a text command understood by the Python CommandInterface ("scenario warnings", "speed 120" ...).
    /// Returns the command id (>0) or 0 if the backend is not running.
    int sendCommand(const QString &command);

    /// Parse and apply one line of backend output. Public so the parser/mapper can be unit tested.
    void handleLine(const QByteArray &line);

signals:
    void stateChanged(SpiBackend::State state);
    void connectionChanged(bool stm32Connected);
    void bleStatusChanged(const QString &state, bool ready);
    void commandStatus(const QJsonObject &message);
    void diagnostics(const QJsonObject &message);
    void backendError(const QString &code, const QString &message);

private slots:
    void onReadyStdout();
    void onReadyStderr();
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void onErrorOccurred(QProcess::ProcessError error);
    void onWatchdog();
    void launch();

private:
    void setState(State s);
    void setConnected(bool connected, const QString &text);
    void applyBleStatus(const QJsonObject &o);
    void applyNavigation(const QJsonObject &o);
    void resetPhoneLink(const QString &detail);      // backend gone: BLE state unknown -> not ready, navigation standby
    void applyTelemetry(const QJsonObject &o);
    void handleStatus(const QJsonObject &o);
    bool validTelemetry(const QJsonObject &o, QString *why) const;
    void scheduleRestart(const QString &reason);
    void noteInvalid(const QString &what);

    MotorcycleDataModel *m_model;
    Config m_config;
    QProcess m_process;
    QByteArray m_stdoutBuffer;
    QByteArray m_stderrBuffer;
    State m_state = State::Stopped;
    bool m_stm32Connected = false;
    int m_restarts = 0;
    int m_invalidMessages = 0;
    int m_telemetryCount = 0;
    int m_nextCommandId = 1;
    QTimer m_watchdog;
    QTimer m_restartTimer;
    QTimer m_stableTimer;
    QElapsedTimer m_lastMessage;
    QElapsedTimer m_lastInvalidLog;
    int m_lastInvalidLogged = 0;
};
