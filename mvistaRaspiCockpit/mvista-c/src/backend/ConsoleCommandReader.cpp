#include "ConsoleCommandReader.h"
#include <QString>
#include <unistd.h>

ConsoleCommandReader::ConsoleCommandReader(QObject *parent)
    : QObject(parent), m_notifier(STDIN_FILENO, QSocketNotifier::Read)
{
    connect(&m_notifier, &QSocketNotifier::activated, this, &ConsoleCommandReader::onReadable);
}

void ConsoleCommandReader::onReadable()
{
    char chunk[256];
    const ssize_t n = ::read(STDIN_FILENO, chunk, sizeof(chunk));
    if (n <= 0) {                       // EOF (e.g. started from a service / /dev/null): stop listening
        m_notifier.setEnabled(false);
        return;
    }
    m_buffer.append(chunk, static_cast<int>(n));
    int nl;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(m_buffer.left(nl)).trimmed();
        m_buffer.remove(0, nl + 1);
        if (line.isEmpty()) continue;
        if (line == QLatin1String("quit") || line == QLatin1String("exit")) emit quitRequested();
        else emit commandLine(line);
    }
    if (m_buffer.size() > 4096) m_buffer.clear();
}
