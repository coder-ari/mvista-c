#pragma once
#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QStringList>
class MotorcycleDataModel;

class MotorcycleSimulator final : public QObject {
    Q_OBJECT
public:
    explicit MotorcycleSimulator(MotorcycleDataModel *model, QObject *parent=nullptr);
    Q_INVOKABLE void start();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void restart();
    Q_INVOKABLE void setTargetSpeed(double value);
    Q_INVOKABLE void setFuel(double value);
    Q_INVOKABLE void setTemperature(double value);
    Q_INVOKABLE void setRideMode(const QString &mode);
    Q_INVOKABLE void triggerDemoEvent(const QString &eventName);
    Q_INVOKABLE void setNavigationEnabled(bool enabled);
    /// HARDWARE source mode: a locked simulator never touches the data model (every Q_INVOKABLE
    /// except setRideMode - which only selects the local HMI theme - becomes a no-op) and its timer is stopped.
    void setLocked(bool locked);
    bool locked() const { return m_locked; }
    bool isActive() const { return m_timer.isActive(); }
private slots:
    void tick();
private:
    void scenario(double dt);
    void engineDynamics(double dt);
    void navigationDynamics(double dt);
    MotorcycleDataModel *m_model;
    QTimer m_timer;
    QElapsedTimer m_elapsedClock;
    double m_total=0, m_targetSpeed=0, m_navDistance=350, m_blinkTimer=0;
    bool m_blink=false, m_navEnabled=true, m_locked=false;
    int m_routeIndex=0, m_eventTicks=0;
    QStringList m_texts{"Continue straight","Turn right","Slight left","Turn left","U-turn"};
    QStringList m_icons{"straight","right","slight-left","left","uturn"};
};
