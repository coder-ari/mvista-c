#include "MotorcycleDataModel.h"
#include <algorithm>
#include <cmath>
MotorcycleDataModel::MotorcycleDataModel(QObject *p) : QObject(p) {}
#define SET_NUM(fn, member, sig, lo, hi, eps) \
void MotorcycleDataModel::fn(double v) { v=std::clamp(v,lo,hi); if(std::abs(member-v)<eps)return; member=v; emit sig(); }
SET_NUM(setSpeed,m_speed,speedKphChanged,0.0,300.0,0.05)
SET_NUM(setRpm,m_rpm,engineRpmChanged,0.0,15000.0,1.0)
SET_NUM(setFuel,m_fuel,fuelPercentChanged,0.0,100.0,0.02)
SET_NUM(setRange,m_range,rangeKmChanged,0.0,999.0,0.1)
SET_NUM(setTemp,m_temp,engineTempCChanged,-20.0,150.0,0.05)
SET_NUM(setBattery,m_battery,batteryVoltageChanged,0.0,20.0,0.01)
void MotorcycleDataModel::setGear(int v){
    v=std::clamp(v,0,6);
    if(m_gear==v&&m_selector==GearSelector::Gear)return;
    m_gear=v;m_selector=GearSelector::Gear;emit gearChanged();
}
QString MotorcycleDataModel::gearLabel() const {
    switch(m_selector){
    case GearSelector::Park: return QStringLiteral("P");
    case GearSelector::Reverse: return QStringLiteral("R");
    case GearSelector::Unknown: return QStringLiteral("-");
    case GearSelector::Gear: break;
    }
    return m_gear==0?QStringLiteral("N"):QString::number(m_gear);
}
void MotorcycleDataModel::setGearSelector(GearSelector s){
    if(s==GearSelector::Gear){setGear(m_gear);return;}
    if(m_selector==s&&m_gear==0)return;
    m_selector=s;m_gear=0;emit gearChanged();
}
void MotorcycleDataModel::setProtocolGear(int code){
    // STM32 protocol (protocol.py / cdc_protocol.h): 0=P 1=R 2=N 3..8=gear 1..6. NOT the HMI numbering (0=N).
    if(code==0)setGearSelector(GearSelector::Park);
    else if(code==1)setGearSelector(GearSelector::Reverse);
    else if(code==2)setGear(0);
    else if(code>=3&&code<=8)setGear(code-2);
    else setGearSelector(GearSelector::Unknown);
}
void MotorcycleDataModel::setMode(const QString&v){if(m_mode==v)return;m_mode=v;emit rideModeChanged();}
void MotorcycleDataModel::setIndicators(bool l,bool r){if(m_left==l&&m_right==r)return;m_left=l;m_right=r;emit telltalesChanged();}
#define SET_BOOL(fn, member) void MotorcycleDataModel::fn(bool v){if(member==v)return;member=v;emit telltalesChanged();}
SET_BOOL(setHighBeam,m_highBeam)
SET_BOOL(setAbs,m_abs)
SET_BOOL(setOil,m_oil)
SET_BOOL(setEngineFault,m_engineFault)
SET_BOOL(setSideStand,m_sideStand)
SET_BOOL(setBrake,m_brake)
SET_BOOL(setBlink,m_blink)
void MotorcycleDataModel::setNavigation(bool a,const QString&t,const QString&i,int d){d=std::max(0,d);if(m_navActive==a&&m_navText==t&&m_navIcon==i&&m_navDistance==d)return;m_navActive=a;m_navText=t;m_navIcon=i;m_navDistance=d;emit navigationChanged();}
void MotorcycleDataModel::setRunning(bool v){if(m_running==v)return;m_running=v;emit simulationRunningChanged();}

// ---- STM32 SPI integration -----------------------------------------------------------------------
void MotorcycleDataModel::setLowFuelWarning(bool v){
    if(m_lowFuelOverride&&m_lowFuelValue==v)return;
    m_lowFuelOverride=true;m_lowFuelValue=v;emit telltalesChanged();
}
void MotorcycleDataModel::clearLowFuelOverride(){
    if(!m_lowFuelOverride)return;
    m_lowFuelOverride=false;emit telltalesChanged();
}
void MotorcycleDataModel::setExtraWarnings(bool o,bool b,bool s,bool c,bool h){
    if(m_overheat==o&&m_batteryWarn==b&&m_seatbelt==s&&m_coolantLevelWarn==c&&m_hazard==h)return;
    m_overheat=o;m_batteryWarn=b;m_seatbelt=s;m_coolantLevelWarn=c;m_hazard=h;emit telltalesChanged();
}
void MotorcycleDataModel::setDataSource(const QString&v){if(m_dataSource==v)return;m_dataSource=v;emit dataSourceChanged();emit bleChanged();}

void MotorcycleDataModel::setNavigationInfo(const NavigationInfo&n){
    NavigationInfo cur;
    cur.active=m_navActive;cur.status=m_navStatus;cur.instruction=m_navText;cur.icon=m_navIcon;cur.roadName=m_navRoad;
    cur.destination=m_navDestination;cur.distanceM=m_navDistance;cur.etaMinutes=m_navEtaMin;cur.stepIndex=m_navStep;
    cur.totalSteps=m_navTotalSteps;cur.remainingKm=m_navRemainingKm;
    NavigationInfo next=n;next.distanceM=std::max(0,next.distanceM);next.remainingKm=std::max(0.0,next.remainingKm);
    if(cur==next)return;
    m_navActive=next.active;m_navStatus=next.status;m_navText=next.instruction;m_navIcon=next.icon;m_navRoad=next.roadName;
    m_navDestination=next.destination;m_navDistance=next.distanceM;m_navEtaMin=next.etaMinutes;m_navStep=next.stepIndex;
    m_navTotalSteps=next.totalSteps;m_navRemainingKm=next.remainingKm;
    emit navigationChanged();
}
void MotorcycleDataModel::clearNavigation(){setNavigationInfo(NavigationInfo{});}

void MotorcycleDataModel::setBleRequired(bool r){if(m_bleRequired==r)return;m_bleRequired=r;emit bleChanged();}
void MotorcycleDataModel::setBleStatus(const BleStatus&s){
    const bool wasReady=m_ble.ready;
    if(m_ble==s&&(!s.ready||m_bleEverReady))return;
    m_ble=s;
    if(s.ready)m_bleEverReady=true;
    // Navigation received over a link that is gone is stale: back to standby instead of showing an old instruction.
    if(wasReady&&!s.ready&&m_dataSource==QLatin1String("hardware"))clearNavigation();
    emit bleChanged();
}
void MotorcycleDataModel::setBackendState(bool connected,const QString&status){
    if(m_backendConnected==connected&&m_backendStatus==status)return;
    m_backendConnected=connected;m_backendStatus=status;emit backendStateChanged();
}
void MotorcycleDataModel::setLiveInfo(const LiveInfo&i){if(m_live==i)return;m_live=i;emit liveInfoChanged();}
void MotorcycleDataModel::clearLiveData(){
    setSpeed(0);setRpm(0);setGearSelector(GearSelector::Unknown);
    setIndicators(false,false);setHighBeam(false);setAbs(false);setOil(false);setEngineFault(false);
    setLowFuelWarning(false);setExtraWarnings(false,false,false,false,false);
    setRunning(false);
    setLiveInfo(LiveInfo{});
}
