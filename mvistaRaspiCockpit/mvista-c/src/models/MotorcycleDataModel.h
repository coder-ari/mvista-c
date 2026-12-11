#pragma once
#include <QObject>
#include <QString>

class MotorcycleDataModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(double speedKph READ speedKph NOTIFY speedKphChanged)
    Q_PROPERTY(double engineRpm READ engineRpm NOTIFY engineRpmChanged)
    Q_PROPERTY(int gear READ gear NOTIFY gearChanged)
    Q_PROPERTY(QString gearLabel READ gearLabel NOTIFY gearChanged)
    Q_PROPERTY(bool neutral READ neutral NOTIFY gearChanged)
    Q_PROPERTY(double fuelPercent READ fuelPercent NOTIFY fuelPercentChanged)
    Q_PROPERTY(double rangeKm READ rangeKm NOTIFY rangeKmChanged)
    Q_PROPERTY(double engineTempC READ engineTempC NOTIFY engineTempCChanged)
    Q_PROPERTY(double batteryVoltage READ batteryVoltage NOTIFY batteryVoltageChanged)
    Q_PROPERTY(QString rideMode READ rideMode NOTIFY rideModeChanged)
    Q_PROPERTY(bool leftIndicator READ leftIndicator NOTIFY telltalesChanged)
    Q_PROPERTY(bool rightIndicator READ rightIndicator NOTIFY telltalesChanged)
    Q_PROPERTY(bool highBeam READ highBeam NOTIFY telltalesChanged)
    Q_PROPERTY(bool absWarning READ absWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool oilPressureWarning READ oilPressureWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool engineFault READ engineFault NOTIFY telltalesChanged)
    Q_PROPERTY(bool sideStandDown READ sideStandDown NOTIFY telltalesChanged)
    Q_PROPERTY(bool brakeActive READ brakeActive NOTIFY telltalesChanged)
    Q_PROPERTY(bool lowFuelWarning READ lowFuelWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool demoBlinkPhase READ demoBlinkPhase NOTIFY telltalesChanged)
    Q_PROPERTY(bool navigationActive READ navigationActive NOTIFY navigationChanged)
    Q_PROPERTY(QString navigationInstruction READ navigationInstruction NOTIFY navigationChanged)
    Q_PROPERTY(QString navigationIcon READ navigationIcon NOTIFY navigationChanged)
    Q_PROPERTY(int navigationDistanceM READ navigationDistanceM NOTIFY navigationChanged)
    // ---- live turn-by-turn from the Android phone (BLE -> backend_service.py -> IPC "navigation") ----
    Q_PROPERTY(QString navigationRoadName READ navigationRoadName NOTIFY navigationChanged)
    Q_PROPERTY(double navigationRemainingDistanceKm READ navigationRemainingDistanceKm NOTIFY navigationChanged)
    Q_PROPERTY(int navigationEtaMinutes READ navigationEtaMinutes NOTIFY navigationChanged)       // -1 = unknown
    Q_PROPERTY(QString navigationStatus READ navigationStatus NOTIFY navigationChanged)           // "active" | "arrived" | "idle"
    Q_PROPERTY(QString navigationDestination READ navigationDestination NOTIFY navigationChanged)
    Q_PROPERTY(int navigationStepIndex READ navigationStepIndex NOTIFY navigationChanged)
    Q_PROPERTY(int navigationTotalSteps READ navigationTotalSteps NOTIFY navigationChanged)
    // ---- BLE link to the phone (real GATT state reported by the Python BlueZ server) ----
    Q_PROPERTY(bool bleRequired READ bleRequired NOTIFY bleChanged)           // hardware mode with BLE enabled
    Q_PROPERTY(bool pairingRequired READ pairingRequired NOTIFY bleChanged)   // bleRequired && hardware: pairing screen applies
    Q_PROPERTY(QString bleState READ bleState NOTIFY bleChanged)    // disabled|starting|unavailable|advertising|connected|ready|disconnected|stopped
    Q_PROPERTY(bool bleAdvertising READ bleAdvertising NOTIFY bleChanged)
    Q_PROPERTY(bool bleConnected READ bleConnected NOTIFY bleChanged)         // a phone holds a BLE connection
    Q_PROPERTY(bool bleSubscribed READ bleSubscribed NOTIFY bleChanged)       // vehicle-data notifications enabled (CCCD)
    Q_PROPERTY(bool bleReady READ bleReady NOTIFY bleChanged)                 // connected AND subscribed: GATT service usable
    Q_PROPERTY(bool bleEverReady READ bleEverReady NOTIFY bleChanged)         // a phone has been ready since start-up
    Q_PROPERTY(QString bleDeviceName READ bleDeviceName NOTIFY bleChanged)
    Q_PROPERTY(QString blePhoneName READ blePhoneName NOTIFY bleChanged)
    Q_PROPERTY(QString blePhoneAddress READ blePhoneAddress NOTIFY bleChanged)
    Q_PROPERTY(QString bleDetail READ bleDetail NOTIFY bleChanged)
    Q_PROPERTY(bool simulationRunning READ simulationRunning NOTIFY simulationRunningChanged)
    // ---- added for the STM32 SPI integration (none of these is used by the frozen QML) ----
    Q_PROPERTY(QString gearSelector READ gearLabel NOTIFY gearChanged)            // "P" "R" "N" "1".."6" "-"
    Q_PROPERTY(bool overheatWarning READ overheatWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool batteryWarning READ batteryWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool seatbeltWarning READ seatbeltWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool coolantLevelWarning READ coolantLevelWarning NOTIFY telltalesChanged)
    Q_PROPERTY(bool hazardActive READ hazardActive NOTIFY telltalesChanged)
    Q_PROPERTY(QString dataSource READ dataSource NOTIFY dataSourceChanged)       // "demo" | "hardware"
    Q_PROPERTY(bool backendConnected READ backendConnected NOTIFY backendStateChanged)
    Q_PROPERTY(QString backendStatus READ backendStatus NOTIFY backendStateChanged)
    Q_PROPERTY(int ignitionState READ ignitionState NOTIFY liveInfoChanged)
    Q_PROPERTY(int scenarioId READ scenarioId NOTIFY liveInfoChanged)
    Q_PROPERTY(int coolantLevelPercent READ coolantLevelPercent NOTIFY liveInfoChanged)
    Q_PROPERTY(int communicationRateHz READ communicationRateHz NOTIFY liveInfoChanged)
    Q_PROPERTY(int crcErrors READ crcErrors NOTIFY liveInfoChanged)
    Q_PROPERTY(int invalidFrames READ invalidFrames NOTIFY liveInfoChanged)
    Q_PROPERTY(int sequenceErrors READ sequenceErrors NOTIFY liveInfoChanged)
    Q_PROPERTY(int lastSequence READ lastSequence NOTIFY liveInfoChanged)
public:
    /// What the gear indicator shows. Gear == a forward gear 1..6 or neutral (m_gear == 0);
    /// Park / Reverse / Unknown are only produced by the STM32 protocol mapping.
    enum class GearSelector { Gear, Park, Reverse, Unknown };

    /// Non-telemetry live information published by the SPI backend.
    struct LiveInfo {
        int ignition = 0, scenario = 0, coolantLevel = 0, rateHz = 0;
        int crcErrors = 0, invalidFrames = 0, sequenceErrors = 0, lastSequence = -1;
        bool operator==(const LiveInfo &o) const {
            return ignition == o.ignition && scenario == o.scenario && coolantLevel == o.coolantLevel &&
                   rateHz == o.rateHz && crcErrors == o.crcErrors && invalidFrames == o.invalidFrames &&
                   sequenceErrors == o.sequenceErrors && lastSequence == o.lastSequence;
        }
    };

    explicit MotorcycleDataModel(QObject *parent = nullptr);
    double speedKph() const { return m_speed; }
    double engineRpm() const { return m_rpm; }
    int gear() const { return m_gear; }
    QString gearLabel() const;
    bool neutral() const { return m_selector == GearSelector::Gear && m_gear == 0; }
    GearSelector gearSelector() const { return m_selector; }
    double fuelPercent() const { return m_fuel; }
    double rangeKm() const { return m_range; }
    double engineTempC() const { return m_temp; }
    double batteryVoltage() const { return m_battery; }
    QString rideMode() const { return m_mode; }
    bool leftIndicator() const { return m_left; }
    bool rightIndicator() const { return m_right; }
    bool highBeam() const { return m_highBeam; }
    bool absWarning() const { return m_abs; }
    bool oilPressureWarning() const { return m_oil; }
    bool engineFault() const { return m_engineFault; }
    bool sideStandDown() const { return m_sideStand; }
    bool brakeActive() const { return m_brake; }
    bool lowFuelWarning() const { return m_lowFuelOverride ? m_lowFuelValue : m_fuel <= 15.0; }
    bool overheatWarning() const { return m_overheat; }
    bool batteryWarning() const { return m_batteryWarn; }
    bool seatbeltWarning() const { return m_seatbelt; }
    bool coolantLevelWarning() const { return m_coolantLevelWarn; }
    bool hazardActive() const { return m_hazard; }
    QString dataSource() const { return m_dataSource; }
    bool backendConnected() const { return m_backendConnected; }
    QString backendStatus() const { return m_backendStatus; }
    int ignitionState() const { return m_live.ignition; }
    int scenarioId() const { return m_live.scenario; }
    int coolantLevelPercent() const { return m_live.coolantLevel; }
    int communicationRateHz() const { return m_live.rateHz; }
    int crcErrors() const { return m_live.crcErrors; }
    int invalidFrames() const { return m_live.invalidFrames; }
    int sequenceErrors() const { return m_live.sequenceErrors; }
    int lastSequence() const { return m_live.lastSequence; }
    LiveInfo liveInfo() const { return m_live; }
    bool demoBlinkPhase() const { return m_blink; }
    bool navigationActive() const { return m_navActive; }
    QString navigationInstruction() const { return m_navText; }
    QString navigationIcon() const { return m_navIcon; }
    int navigationDistanceM() const { return m_navDistance; }
    QString navigationRoadName() const { return m_navRoad; }
    double navigationRemainingDistanceKm() const { return m_navRemainingKm; }
    int navigationEtaMinutes() const { return m_navEtaMin; }
    QString navigationStatus() const { return m_navStatus; }
    QString navigationDestination() const { return m_navDestination; }
    int navigationStepIndex() const { return m_navStep; }
    int navigationTotalSteps() const { return m_navTotalSteps; }
    bool bleRequired() const { return m_bleRequired; }
    bool pairingRequired() const { return m_bleRequired && m_dataSource == QLatin1String("hardware"); }
    QString bleState() const { return m_ble.state; }
    bool bleAdvertising() const { return m_ble.advertising; }
    bool bleConnected() const { return m_ble.connected; }
    bool bleSubscribed() const { return m_ble.subscribed; }
    bool bleReady() const { return m_ble.ready; }
    bool bleEverReady() const { return m_bleEverReady; }
    QString bleDeviceName() const { return m_ble.deviceName; }
    QString blePhoneName() const { return m_ble.phoneName; }
    QString blePhoneAddress() const { return m_ble.phoneAddress; }
    QString bleDetail() const { return m_ble.detail; }
    bool simulationRunning() const { return m_running; }

    void setSpeed(double v);
    void setRpm(double v);
    void setGear(int v);
    void setFuel(double v);
    void setRange(double v);
    void setTemp(double v);
    void setBattery(double v);
    void setMode(const QString &v);
    void setIndicators(bool l, bool r);
    void setHighBeam(bool v);
    void setAbs(bool v);
    void setOil(bool v);
    void setEngineFault(bool v);
    void setSideStand(bool v);
    void setBrake(bool v);
    void setBlink(bool v);
    void setNavigation(bool active, const QString &text, const QString &icon, int distance);
    /// Everything the NavigationPanel shows, applied atomically (one navigationChanged signal).
    struct NavigationInfo {
        bool active = false;
        QString status = QStringLiteral("idle");      // active | arrived | idle
        QString instruction, icon = QStringLiteral("none"), roadName, destination;
        int distanceM = 0, etaMinutes = -1, stepIndex = 0, totalSteps = 0;
        double remainingKm = 0.0;
        bool operator==(const NavigationInfo &o) const {
            return active == o.active && status == o.status && instruction == o.instruction && icon == o.icon
                && roadName == o.roadName && destination == o.destination && distanceM == o.distanceM
                && etaMinutes == o.etaMinutes && stepIndex == o.stepIndex && totalSteps == o.totalSteps
                && qFuzzyCompare(remainingKm + 1.0, o.remainingKm + 1.0);
        }
    };
    void setNavigationInfo(const NavigationInfo &info);
    /// Standby ("Waiting for navigation from phone"): no instruction, no road, nothing invented.
    void clearNavigation();

    /// Connection state of the phone link as reported by the BLE server (see backend_service.build_ble_status_message).
    struct BleStatus {
        QString state = QStringLiteral("starting");
        bool advertising = false, connected = false, subscribed = false, ready = false;
        QString deviceName = QStringLiteral("MVistaPi"), phoneName, phoneAddress, detail;
        int mtu = 0;
        bool operator==(const BleStatus &o) const {
            return state == o.state && advertising == o.advertising && connected == o.connected
                && subscribed == o.subscribed && ready == o.ready && deviceName == o.deviceName
                && phoneName == o.phoneName && phoneAddress == o.phoneAddress && detail == o.detail && mtu == o.mtu;
        }
    };
    void setBleStatus(const BleStatus &status);
    void setBleRequired(bool required);
    void setRunning(bool v);

    // ---- STM32 SPI integration ------------------------------------------------------------------
    /// STM32 protocol gear: 0=P 1=R 2=N 3..8 = gear 1..6; anything else shows "-".
    void setProtocolGear(int code);
    void setGearSelector(GearSelector s);
    /// Explicit low-fuel state from the STM32 warning bitmap (replaces the local fuel <= 15 % rule).
    void setLowFuelWarning(bool v);
    void clearLowFuelOverride();
    void setExtraWarnings(bool overheat, bool battery, bool seatbelt, bool coolantLevel, bool hazard);
    void setDataSource(const QString &v);
    void setBackendState(bool connected, const QString &status);
    void setLiveInfo(const LiveInfo &info);
    /// Neutral "no live data" state used when the backend/STM32 is not delivering telemetry:
    /// zero speed/rpm, gear "-", all telltales/warnings off. Ride mode and placeholders are untouched.
    void clearLiveData();

signals:
    void speedKphChanged();
    void engineRpmChanged();
    void gearChanged();
    void fuelPercentChanged();
    void rangeKmChanged();
    void engineTempCChanged();
    void batteryVoltageChanged();
    void rideModeChanged();
    void telltalesChanged();
    void navigationChanged();
    void bleChanged();
    void simulationRunningChanged();
    void dataSourceChanged();
    void backendStateChanged();
    void liveInfoChanged();

private:
    double m_speed=0, m_rpm=1200, m_fuel=72, m_range=210, m_temp=89, m_battery=13.9;
    int m_gear=0, m_navDistance=350;
    // demo-mode defaults only; hardware mode starts from clearNavigation() and shows nothing until the phone sends it
    QString m_navRoad="Riverside Rd", m_navStatus="active", m_navDestination;
    double m_navRemainingKm=5.8;
    int m_navEtaMin=10, m_navStep=0, m_navTotalSteps=0;
    bool m_bleRequired=false, m_bleEverReady=false;
    BleStatus m_ble;
    QString m_mode="ROAD", m_navText="Continue straight", m_navIcon="straight";
    bool m_left=false, m_right=false, m_highBeam=false, m_abs=false, m_oil=false;
    bool m_engineFault=false, m_sideStand=false, m_brake=false, m_blink=false;
    bool m_navActive=true, m_running=false;
    GearSelector m_selector = GearSelector::Gear;
    bool m_lowFuelOverride=false, m_lowFuelValue=false;
    bool m_overheat=false, m_batteryWarn=false, m_seatbelt=false, m_coolantLevelWarn=false, m_hazard=false;
    QString m_dataSource="demo", m_backendStatus;
    bool m_backendConnected=false;
    LiveInfo m_live;
};
