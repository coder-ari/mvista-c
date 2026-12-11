#!/usr/bin/env python3
"""TEST-ONLY fake BlueZ + fake BLE central ("simulated Android phone") for hardware-independent BLE tests.

!! This is NOT Bluetooth. It is a small D-Bus service that claims the well-known name `org.bluez` on a PRIVATE bus and
!! behaves like bluetoothd as far as the MVISTA GATT server is concerned:
!!   * org.bluez.Adapter1 properties (Powered, Alias),
!!   * org.bluez.GattManager1.RegisterApplication  - like the real thing it calls the application's GetManagedObjects
!!     *before* replying (so a server that registers synchronously on its own loop thread would dead-lock here),
!!   * org.bluez.LEAdvertisingManager1.RegisterAdvertisement - reads the advertisement properties, can be told to reject,
!!   * org.bluez.Device1 objects with Connected property changes (InterfacesAdded / PropertiesChanged),
!!   * and it plays the BLE *central*: it invokes WriteValue / ReadValue / StartNotify / StopNotify on the registered
!!     GATT characteristics (with BlueZ-style options: device, mtu, type) and records the PropertiesChanged "Value"
!!     notifications the server emits.
!!
!! What this can NOT prove: radio behaviour, real BlueZ/ATT quirks, Android's GATT stack. See INTEGRATION_GUIDE.md.

Control channel: one JSON object per line on stdin, one JSON reply per line on stdout:
    {"id": 1, "cmd": "state"}                     -> {"id": 1, "ok": true, "result": {...}}
Commands: state, connect{address,name,mtu}, disconnect, write_nav{data|text,response,mtu}, read_vehicle, subscribe,
          unsubscribe, notifications, clear_notifications, reject_adv{count}, bluez_down, bluez_up, power{on},
          stop_notify_on_disconnect{on}, quit
Run with a python that has dbus-python + PyGObject (e.g. /usr/bin/python3.12) and DBUS_SYSTEM_BUS_ADDRESS pointing to the
private bus.
"""
import json
import sys
import threading
import time

import dbus
import dbus.exceptions
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

BLUEZ = "org.bluez"
OM = "org.freedesktop.DBus.ObjectManager"
PROPS = "org.freedesktop.DBus.Properties"
ADAPTER = "org.bluez.Adapter1"
GATT_MGR = "org.bluez.GattManager1"
ADV_MGR = "org.bluez.LEAdvertisingManager1"
DEVICE = "org.bluez.Device1"
CHRC = "org.bluez.GattCharacteristic1"
ADV = "org.bluez.LEAdvertisement1"
ADAPTER_PATH = "/org/bluez/hci0"

NAV_UUID = "12345678-1234-5678-1234-56789abcdef1"
VEH_UUID = "12345678-1234-5678-1234-56789abcdef2"
SERVICE_UUID = "12345678-1234-5678-1234-56789abcdef0"


class BluezError(dbus.exceptions.DBusException):
    _dbus_error_name = "org.bluez.Error.Failed"


class InvalidArguments(dbus.exceptions.DBusException):
    _dbus_error_name = "org.bluez.Error.InvalidArguments"


class Fake:
    """Shared state (loop thread only)."""

    def __init__(self, bus):
        self.bus = bus
        self.powered = True
        self.alias = "raspberrypi"
        self.app_sender = None
        self.app_path = None
        self.app_objects = {}
        self.adv_path = None
        self.adv_props = {}
        self.adv_registrations = 0
        self.app_registrations = 0
        self.reject_adv = 0
        self.devices = {}
        self.notifications = []
        self.stop_notify_on_disconnect = False
        self.notify_match = None
        self.mtu = 247
        self.name_owned = False
        self.root = None
        self.adapter = None
        self.last_nav_error = ""

    # -- helpers --------------------------------------------------------------------------------------------------
    def char_path(self, uuid):
        for path, ifaces in self.app_objects.items():
            if CHRC in ifaces and str(ifaces[CHRC]["UUID"]) == uuid:
                return str(path)
        return None

    def char_proxy(self, uuid):
        path = self.char_path(uuid)
        if not path or not self.app_sender:
            raise RuntimeError("GATT application not registered")
        return dbus.Interface(self.bus.get_object(self.app_sender, path), CHRC)


class Root(dbus.service.Object):
    def __init__(self, fake):
        self.fake = fake
        dbus.service.Object.__init__(self, fake.bus, "/")

    @dbus.service.method(OM, out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        out = {dbus.ObjectPath(ADAPTER_PATH): {ADAPTER: self.fake.adapter.props(), GATT_MGR: {}, ADV_MGR: {}}}
        for path, dev in self.fake.devices.items():
            out[dbus.ObjectPath(path)] = {DEVICE: dev.props()}
        return out

    @dbus.service.signal(OM, signature="oa{sa{sv}}")
    def InterfacesAdded(self, path, ifaces):
        pass

    @dbus.service.signal(OM, signature="oas")
    def InterfacesRemoved(self, path, ifaces):
        pass


class Adapter(dbus.service.Object):
    def __init__(self, fake):
        self.fake = fake
        dbus.service.Object.__init__(self, fake.bus, ADAPTER_PATH)

    def props(self):
        return {"Powered": dbus.Boolean(self.fake.powered), "Alias": dbus.String(self.fake.alias),
                "Address": dbus.String("DC:A6:32:00:00:01"), "Name": dbus.String("raspberrypi")}

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, iface, name):
        if name == "ActiveInstances":
            return dbus.Byte(1 if self.fake.adv_path else 0)
        return self.props()[name]

    @dbus.service.method(PROPS, in_signature="ssv", out_signature="")
    def Set(self, iface, name, value):
        if name == "Powered":
            self.fake.powered = bool(value)
        elif name == "Alias":
            self.fake.alias = str(value)
        else:
            raise InvalidArguments(name)

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, iface):
        return self.props()

    # ---- GattManager1 ------------------------------------------------------------------------------------------
    @dbus.service.method(GATT_MGR, in_signature="oa{sv}", out_signature="", sender_keyword="sender",
                         async_callbacks=("ok", "err"))
    def RegisterApplication(self, app, options, sender=None, ok=None, err=None):
        f = self.fake
        proxy = dbus.Interface(f.bus.get_object(sender, str(app)), OM)

        def got(objects):
            have = {str(v[CHRC]["UUID"]) for v in objects.values() if CHRC in v}
            if NAV_UUID not in have or VEH_UUID not in have:
                err(InvalidArguments("application lacks the MVISTA characteristics"))
                return
            f.app_sender, f.app_path, f.app_objects = sender, str(app), objects
            f.app_registrations += 1
            f.notify_match = f.bus.add_signal_receiver(self_notify, dbus_interface=PROPS, signal_name="PropertiesChanged",
                                                       sender_keyword="sender", path_keyword="path")
            ok()

        def self_notify(interface, changed, invalidated, sender=None, path=None):
            if interface == CHRC and "Value" in changed and sender == f.app_sender:
                f.notifications.append(bytes(bytearray(changed["Value"])).decode("utf-8", "replace"))

        # BlueZ asks the application for its objects BEFORE it answers RegisterApplication.
        proxy.GetManagedObjects(reply_handler=got, error_handler=lambda e: err(BluezError(str(e))))

    @dbus.service.method(GATT_MGR, in_signature="o", out_signature="")
    def UnregisterApplication(self, app):
        f = self.fake
        if f.app_path != str(app):
            raise BluezError("Does Not Exist")
        f.app_sender = f.app_path = None
        f.app_objects = {}
        if f.notify_match is not None:
            f.notify_match.remove()
            f.notify_match = None

    # ---- LEAdvertisingManager1 ------------------------------------------------------------------------------------
    @dbus.service.method(ADV_MGR, in_signature="oa{sv}", out_signature="", sender_keyword="sender",
                         async_callbacks=("ok", "err"))
    def RegisterAdvertisement(self, adv, options, sender=None, ok=None, err=None):
        f = self.fake
        proxy = dbus.Interface(f.bus.get_object(sender, str(adv)), PROPS)

        def got(props):
            f.adv_registrations += 1
            if f.reject_adv > 0:
                f.reject_adv -= 1
                err(InvalidArguments("Invalid advertisement (test: rejected)"))
                return
            f.adv_path = str(adv)
            f.adv_props = {str(k): (list(map(str, v)) if isinstance(v, (list, dbus.Array)) else
                                    (bool(v) if isinstance(v, dbus.Boolean) else str(v))) for k, v in props.items()}
            ok()

        proxy.GetAll(ADV, reply_handler=got, error_handler=lambda e: err(BluezError(str(e))))

    @dbus.service.method(ADV_MGR, in_signature="o", out_signature="")
    def UnregisterAdvertisement(self, adv):
        if self.fake.adv_path != str(adv):
            raise BluezError("Does Not Exist")
        self.fake.adv_path = None


class Device(dbus.service.Object):
    def __init__(self, fake, path, address, name):
        self.fake, self.address, self.name, self.connected = fake, address, name, False
        dbus.service.Object.__init__(self, fake.bus, path)

    def props(self):
        p = {"Address": dbus.String(self.address), "Connected": dbus.Boolean(self.connected),
             "Alias": dbus.String(self.name or self.address.replace(":", "-"))}
        if self.name:
            p["Name"] = dbus.String(self.name)
        return p

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, iface):
        return self.props()

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, iface, changed, invalidated):
        pass


# ------------------------------------------------------------------------------------------------------------------
class Controller:
    def __init__(self):
        dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
        self.bus = dbus.SystemBus()
        self.fake = Fake(self.bus)
        self.fake.adapter = Adapter(self.fake)
        self.fake.root = Root(self.fake)
        self.claim_name()
        self.loop = GLib.MainLoop()

    def claim_name(self):
        self.bus.request_name(BLUEZ, dbus.bus.NAME_FLAG_DO_NOT_QUEUE)
        self.fake.name_owned = True

    # ---- commands (loop thread) ----------------------------------------------------------------------------------
    def reply(self, rid, ok, result):
        sys.stdout.write(json.dumps({"id": rid, "ok": ok, "result": result}) + "\n")
        sys.stdout.flush()

    def run_cmd(self, msg):
        rid, cmd = msg.get("id"), msg.get("cmd")
        f = self.fake
        try:
            if cmd == "state":
                self.reply(rid, True, {
                    "app_registered": f.app_path is not None, "app_sender": f.app_sender, "adv_registered": f.adv_path is not None,
                    "adv_props": f.adv_props, "alias": f.alias, "powered": f.powered,
                    "app_registrations": f.app_registrations, "adv_registrations": f.adv_registrations,
                    "notifications": len(f.notifications), "name_owned": f.name_owned,
                    "devices": {p: d.connected for p, d in f.devices.items()}})
            elif cmd == "connect":
                addr = msg.get("address", "AA:BB:CC:DD:EE:01")
                path = ADAPTER_PATH + "/dev_" + addr.replace(":", "_")
                f.mtu = int(msg.get("mtu", 247))
                dev = f.devices.get(path)
                if dev is None:
                    dev = Device(f, path, addr, msg.get("name", ""))
                    f.devices[path] = dev
                    dev.connected = True
                    f.root.InterfacesAdded(dbus.ObjectPath(path), {DEVICE: dev.props()})
                else:
                    dev.connected = True
                    dev.PropertiesChanged(DEVICE, {"Connected": dbus.Boolean(True)}, [])
                self.reply(rid, True, {"path": path})
            elif cmd == "disconnect":
                for path, dev in f.devices.items():
                    if dev.connected:
                        dev.connected = False
                        if f.stop_notify_on_disconnect and f.app_sender:
                            try:
                                f.char_proxy(VEH_UUID).StopNotify(timeout=2)
                            except Exception:  # noqa: BLE001
                                pass
                        dev.PropertiesChanged(DEVICE, {"Connected": dbus.Boolean(False)}, [])
                self.reply(rid, True, {})
            elif cmd in ("write_nav", "read_vehicle", "subscribe", "unsubscribe"):
                self.gatt_call(rid, cmd, msg)
            elif cmd == "notifications":
                self.reply(rid, True, list(f.notifications))
            elif cmd == "clear_notifications":
                f.notifications.clear()
                self.reply(rid, True, {})
            elif cmd == "reject_adv":
                f.reject_adv = int(msg.get("count", 1))
                self.reply(rid, True, {})
            elif cmd == "power":
                f.powered = bool(msg.get("on", True))
                self.reply(rid, True, {})
            elif cmd == "stop_notify_on_disconnect":
                f.stop_notify_on_disconnect = bool(msg.get("on", True))
                self.reply(rid, True, {})
            elif cmd == "bluez_down":          # bluetoothd crashes: registrations vanish, name released
                f.app_sender = f.app_path = f.adv_path = None
                f.app_objects = {}
                self.bus.release_name(BLUEZ)
                f.name_owned = False
                self.reply(rid, True, {})
            elif cmd == "bluez_up":
                self.claim_name()
                self.reply(rid, True, {})
            elif cmd == "quit":
                self.reply(rid, True, {})
                self.loop.quit()
            else:
                self.reply(rid, False, f"unknown command {cmd}")
        except Exception as exc:  # noqa: BLE001
            self.reply(rid, False, f"{type(exc).__name__}: {exc}")
        return False

    def device_path(self):
        for path, dev in self.fake.devices.items():
            if dev.connected:
                return path
        return None

    def gatt_call(self, rid, cmd, msg):
        """Asynchronous GATT calls into the server (the server may call back into us while handling them)."""
        f = self.fake
        dev = self.device_path()
        if dev is None:
            self.reply(rid, False, "no connected device")
            return
        opts = {"device": dbus.ObjectPath(dev), "mtu": dbus.UInt16(f.mtu)}
        done = lambda *a: self.reply(rid, True, a[0] if a else {})      # noqa: E731
        fail = lambda e: self.reply(rid, False, f"{e.get_dbus_name()}: {e.get_dbus_message()}")  # noqa: E731
        try:
            if cmd == "write_nav":
                raw = msg["text"].encode("utf-8") if "text" in msg else bytes(msg["data"])
                opts["type"] = dbus.String("request" if msg.get("response", True) else "command")
                if "mtu" in msg:
                    opts["mtu"] = dbus.UInt16(int(msg["mtu"]))
                value = dbus.Array([dbus.Byte(b) for b in raw], signature="y")
                f.char_proxy(NAV_UUID).WriteValue(value, opts, reply_handler=lambda: done({}), error_handler=fail)
            elif cmd == "read_vehicle":
                f.char_proxy(VEH_UUID).ReadValue(opts, reply_handler=lambda v: done(bytes(bytearray(v)).decode()),
                                                 error_handler=fail)
            elif cmd == "subscribe":
                f.char_proxy(VEH_UUID).StartNotify(reply_handler=lambda: done({}), error_handler=fail)
            elif cmd == "unsubscribe":
                f.char_proxy(VEH_UUID).StopNotify(reply_handler=lambda: done({}), error_handler=fail)
        except Exception as exc:  # noqa: BLE001
            self.reply(rid, False, f"{type(exc).__name__}: {exc}")

    def stdin_reader(self):
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            GLib.idle_add(self.run_cmd, msg)
        GLib.idle_add(self.loop.quit)

    def run(self):
        threading.Thread(target=self.stdin_reader, daemon=True).start()
        sys.stdout.write(json.dumps({"id": 0, "ok": True, "result": "ready"}) + "\n")
        sys.stdout.flush()
        self.loop.run()


if __name__ == "__main__":
    Controller().run()
