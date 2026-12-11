#include "MotorcycleSimulator.h"
#include "../models/MotorcycleDataModel.h"
#include <algorithm>
#include <cmath>

MotorcycleSimulator::MotorcycleSimulator(MotorcycleDataModel*m,QObject*p):QObject(p),m_model(m){
    m_timer.setTimerType(Qt::PreciseTimer);m_timer.setInterval(20);
    connect(&m_timer,&QTimer::timeout,this,&MotorcycleSimulator::tick);
}
void MotorcycleSimulator::setLocked(bool l){m_locked=l;if(l)m_timer.stop();}
void MotorcycleSimulator::start(){if(m_locked)return;restart();m_elapsedClock.start();m_timer.start();m_model->setRunning(true);}
void MotorcycleSimulator::pause(){if(m_locked)return;m_timer.stop();m_model->setRunning(false);}
void MotorcycleSimulator::resume(){if(m_locked)return;if(!m_timer.isActive()){m_elapsedClock.restart();m_timer.start();m_model->setRunning(true);}}
void MotorcycleSimulator::restart(){
    if(m_locked)return;
    m_total=0;m_targetSpeed=0;m_navDistance=350;m_routeIndex=0;m_eventTicks=0;
    m_model->setSpeed(0);m_model->setRpm(1200);m_model->setGear(0);
    m_model->setFuel(72);m_model->setRange(210);m_model->setTemp(89);m_model->setBattery(13.9);
    m_model->setMode("ROAD");m_model->setIndicators(false,false);m_model->setHighBeam(false);
    m_model->setAbs(false);m_model->setOil(false);m_model->setEngineFault(false);
    m_model->setSideStand(false);m_model->setBrake(false);m_model->setBlink(false);
    m_model->setNavigation(m_navEnabled,m_texts[0],m_icons[0],350);
}
void MotorcycleSimulator::setTargetSpeed(double v){if(m_locked)return;m_targetSpeed=std::clamp(v,0.0,220.0);}
void MotorcycleSimulator::setFuel(double v){if(m_locked)return;m_model->setFuel(v);m_model->setRange(v*2.9);}
void MotorcycleSimulator::setTemperature(double v){if(m_locked)return;m_model->setTemp(v);}
void MotorcycleSimulator::setRideMode(const QString&m){if(m=="SPORT"||m=="ROAD"||m=="RAIN")m_model->setMode(m);}
void MotorcycleSimulator::setNavigationEnabled(bool e){if(m_locked)return;m_navEnabled=e;m_model->setNavigation(e,e?m_texts[m_routeIndex]:"Navigation unavailable",e?m_icons[m_routeIndex]:"none",static_cast<int>(m_navDistance));}
void MotorcycleSimulator::triggerDemoEvent(const QString&e){
    if(m_locked)return;
    m_eventTicks=150;
    m_model->setIndicators(false,false);m_model->setHighBeam(false);m_model->setAbs(false);
    m_model->setOil(false);m_model->setEngineFault(false);m_model->setSideStand(false);m_model->setBrake(false);
    if(e=="left")m_model->setIndicators(true,false);
    else if(e=="right")m_model->setIndicators(false,true);
    else if(e=="hazard")m_model->setIndicators(true,true);
    else if(e=="highbeam")m_model->setHighBeam(true);
    else if(e=="abs")m_model->setAbs(true);
    else if(e=="oil")m_model->setOil(true);
    else if(e=="engine")m_model->setEngineFault(true);
    else if(e=="stand")m_model->setSideStand(true);
    else if(e=="brake")m_model->setBrake(true);
    else if(e=="lowfuel")setFuel(8);
    else if(e=="normal")m_eventTicks=0;
}
void MotorcycleSimulator::tick(){
    if(m_locked)return;
    const double dt=std::clamp(m_elapsedClock.restart()/1000.0,0.001,0.1);
    m_total+=dt;m_blinkTimer+=dt;
    if(m_blinkTimer>=0.5){m_blinkTimer=0;m_blink=!m_blink;m_model->setBlink(m_blink);}
    scenario(dt);engineDynamics(dt);navigationDynamics(dt);
    if(m_eventTicks>0&&--m_eventTicks==0){
        m_model->setIndicators(false,false);m_model->setHighBeam(false);m_model->setAbs(false);
        m_model->setOil(false);m_model->setEngineFault(false);m_model->setSideStand(false);m_model->setBrake(false);
    }
}
void MotorcycleSimulator::scenario(double dt){
    const double t=std::fmod(m_total,100.0);
    if(t<8){m_targetSpeed=0;m_model->setGear(0);m_model->setMode("ROAD");m_model->setBrake(false);}
    else if(t<38){const double p=(t-8)/30;m_targetSpeed=220*p;m_model->setGear(std::clamp(1+int(p*6),1,6));m_model->setMode("SPORT");}
    else if(t<55){m_targetSpeed=190;m_model->setGear(6);m_model->setBrake(false);}
    else if(t<75){const double p=(t-55)/20;m_targetSpeed=190*(1-p);m_model->setBrake(p>0.55);}
    else {m_targetSpeed=0;m_model->setGear(0);m_model->setBrake(false);if(t<82)m_model->setIndicators(true,false);else if(t<89)m_model->setIndicators(false,true);else m_model->setIndicators(false,false);}
    const double targetTemp=m_targetSpeed>30?96:88;
    m_model->setTemp(m_model->engineTempC()+(targetTemp-m_model->engineTempC())*dt*0.025);
    if(m_targetSpeed>0)m_model->setFuel(m_model->fuelPercent()-dt*0.0015);
    m_model->setRange(m_model->fuelPercent()*2.9);
    m_model->setBattery(13.8+0.15*std::sin(m_total*0.25));
}
void MotorcycleSimulator::engineDynamics(double dt){
    const double speed=m_model->speedKph();
    const double next=std::clamp(speed+(m_targetSpeed-speed)*0.75*dt,0.0,220.0);
    m_model->setSpeed(next);
    static const double factors[7]={0,105,78,62,51,44,39};
    const int gear=m_model->gear();
    const double targetRpm=gear==0?1200:std::clamp(next*factors[gear],1500.0,14500.0);
    m_model->setRpm(m_model->engineRpm()+(targetRpm-m_model->engineRpm())*std::min(1.0,dt*4.0));
}
void MotorcycleSimulator::navigationDynamics(double dt){
    if(!m_navEnabled)return;
    if(m_model->speedKph()>1)m_navDistance-=m_model->speedKph()/3.6*dt;
    if(m_navDistance<=0){m_routeIndex=(m_routeIndex+1)%m_texts.size();m_navDistance=450+m_routeIndex*115;}
    m_model->setNavigation(true,m_texts[m_routeIndex],m_icons[m_routeIndex],int(std::max(0.0,m_navDistance)));
}
