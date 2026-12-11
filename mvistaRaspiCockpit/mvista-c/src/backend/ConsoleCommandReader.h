#pragma once
#include <QObject>
#include <QSocketNotifier>
#include <QByteArray>

/// Reads command lines from the terminal that started the HMI ("scenario warnings", "speed 120", ...)
/// and emits them; main.cpp forwards them to SpiBackend::sendCommand(). Non-blocking (QSocketNotifier on fd 0).
class ConsoleCommandReader final : public QObject {
    Q_OBJECT
public:
    explicit ConsoleCommandReader(QObject *parent = nullptr);
signals:
    void commandLine(const QString &line);
    void quitRequested();
private slots:
    void onReadable();
private:
    QSocketNotifier m_notifier;
    QByteArray m_buffer;
};
