#!/usr/bin/env python3
"""BlueZ BLE GATT peripheral for the MVISTA-C dashboard ("MVistaPi").

    Android MVISTA app  --BLE-->  [this module, BlueZ over D-Bus]  --events queue-->  backend_service.py  --JSON IPC-->  Qt

Responsibilities
  * advertise as "MVistaPi" with the MVISTA service UUID and register the GATT application with BlueZ,
  * Navigation characteristic  (write / write-without-response): validate JSON, hand it to the backend,
  * Vehicle characteristic     (read / notify): publish the latest STM32-derived values at a sensible rate,
  * track the real connection state:  advertising -> connected -> ready (notifications subscribed) -> disconnected,
  * survive bluetoothd restarts / missing adapters (retry, report "unavailable"), shut down cleanly.

Threading model
  Everything that touches D-Bus runs on ONE private thread that runs a GLib main loop. Other threads only call
  start(), stop(), publish_vehicle() and status(); publish_vehicle() merely stores the newest payload (lock-protected) and
  a GLib timer on the loop thread sends it. Results go back to the backend through a thread-safe queue.Queue of plain
  dicts - this module never calls into Qt and never writes to stdout (all logging goes to the `cockpit.ble` logger).

Events put on the queue (dicts):
    {"kind": "status",     "status": {...}}        connection state changed (see BleGattServer.status())
    {"kind": "navigation", "message": {...}}       a validated navigation message (ble_protocol.parse_navigation)
    {"kind": "error",      "code": str, "message": str}

Requirements: BlueZ >= 5.50 (bluetoothd running, adapter powered), python3-dbus, python3-gi (PyGObject).
"""
from __future__ import annotations

import argparse
import logging
import queue
import sys
import threading
import time
from typing import Callable, Dict, List, Optional

from ble_protocol import (DEVICE_NAME, NAVIGATION_CHAR_UUID, SERVICE_UUID, VEHICLE_CHAR_UUID, ProtocolError,
                          VehicleNotifier, build_vehicle_payload, encode_vehicle_payload, navigation_summary,
                          parse_navigation, worst_case_vehicle_payload_len)

log = logging.getLogger("cockpit.ble")

try:  # pragma: no cover - exercised on the Pi / in the fake-BlueZ tests
    import dbus
    import dbus.exceptions
    import dbus.mainloop.glib
    import dbus.service
    from gi.repository import GLib
    HAVE_DBUS = True
    DBUS_IMPORT_ERROR = ""
except Exception as _exc:  # noqa: BLE001  (ImportError, or a broken _dbus_bindings / gi typelib)
    HAVE_DBUS = False
    DBUS_IMPORT_ERROR = f"{type(_exc).__name__}: {_exc}"

BLUEZ = "org.bluez"
OM_IFACE = "org.freedesktop.DBus.ObjectManager"
PROP_IFACE = "org.freedesktop.DBus.Properties"
ADAPTER_IFACE = "org.bluez.Adapter1"
DEVICE_IFACE = "org.bluez.Device1"
GATT_MANAGER_IFACE = "org.bluez.GattManager1"
GATT_SERVICE_IFACE = "org.bluez.GattService1"
GATT_CHRC_IFACE = "org.bluez.GattCharacteristic1"
LE_ADV_MANAGER_IFACE = "org.bluez.LEAdvertisingManager1"
LE_ADV_IFACE = "org.bluez.LEAdvertisement1"

APP_PATH = "/org/mvista/app"
SERVICE_PATH = APP_PATH + "/service0"
NAV_CHAR_PATH = SERVICE_PATH + "/char0"
VEH_CHAR_PATH = SERVICE_PATH + "/char1"
ADV_PATH_FMT = "/org/mvista/advertisement%d"

SETUP_RETRY_S = 5.0
DISCONNECT_BANNER_S = 1.5         # how long state=="disconnected" is reported before falling back to "advertising"
TICK_MS = 100                     # notification scheduler resolution
# worst-case vehicle JSON + 3 bytes ATT header; the Android client requests MTU 247 *before* subscribing
MIN_NOTIFY_MTU = worst_case_vehicle_payload_len() + 3

# Advertisement variants tried in order. 128-bit UUID (18 B) + complete name "MVistaPi" (10 B) = 28 B, which is the largest
# payload BlueZ accepts when it also has to add the 3-byte Flags field. Fallbacks keep the SERVICE UUID (what the Android
# scanner filters on) and drop the optional parts if the controller / BlueZ refuses the full packet.
ADV_VARIANTS = (
    {"name": True, "discoverable": True},
    {"name": True, "discoverable": False},
    {"name": False, "discoverable": False},
)

if HAVE_DBUS:

    class InvalidArgsException(dbus.exceptions.DBusException):
        _dbus_error_name = "org.freedesktop.DBus.Error.InvalidArgs"

    class NotSupportedException(dbus.exceptions.DBusException):
        _dbus_error_name = "org.bluez.Error.NotSupported"

    class FailedException(dbus.exceptions.DBusException):
        _dbus_error_name = "org.bluez.Error.Failed"

    class InvalidValueLengthException(dbus.exceptions.DBusException):
        _dbus_error_name = "org.bluez.Error.InvalidValueLength"

    def _byte_array(data: bytes):
        return dbus.Array([dbus.Byte(b) for b in data], signature="y")

    class Application(dbus.service.Object):
        def __init__(self, bus) -> None:
            self.path = APP_PATH
            self.services: List["Service"] = []
            dbus.service.Object.__init__(self, bus, self.path)

        def get_path(self):
            return dbus.ObjectPath(self.path)

        def add_service(self, service: "Service") -> None:
            self.services.append(service)

        @dbus.service.method(OM_IFACE, out_signature="a{oa{sa{sv}}}")
        def GetManagedObjects(self):
            response = {}
            for service in self.services:
                response[service.get_path()] = service.get_properties()
                for chrc in service.characteristics:
                    response[chrc.get_path()] = chrc.get_properties()
            return response

        def dispose(self) -> None:
            for service in self.services:
                for chrc in service.characteristics:
                    try:
                        chrc.remove_from_connection()
                    except Exception:  # noqa: BLE001
                        pass
                try:
                    service.remove_from_connection()
                except Exception:  # noqa: BLE001
                    pass
            try:
                self.remove_from_connection()
            except Exception:  # noqa: BLE001
                pass

    class Service(dbus.service.Object):
        def __init__(self, bus, path: str, uuid: str, primary: bool = True) -> None:
            self.path = path
            self.uuid = uuid
            self.primary = primary
            self.characteristics: List["Characteristic"] = []
            dbus.service.Object.__init__(self, bus, path)

        def get_path(self):
            return dbus.ObjectPath(self.path)

        def add_characteristic(self, chrc: "Characteristic") -> None:
            self.characteristics.append(chrc)

        def get_properties(self):
            return {GATT_SERVICE_IFACE: {
                "UUID": dbus.String(self.uuid),
                "Primary": dbus.Boolean(self.primary),
                "Characteristics": dbus.Array([c.get_path() for c in self.characteristics], signature="o"),
            }}

        @dbus.service.method(PROP_IFACE, in_signature="s", out_signature="a{sv}")
        def GetAll(self, interface):
            if interface != GATT_SERVICE_IFACE:
                raise InvalidArgsException()
            return self.get_properties()[GATT_SERVICE_IFACE]

    class Characteristic(dbus.service.Object):
        def __init__(self, bus, path: str, uuid: str, flags: List[str], service: Service, server: "BleGattServer") -> None:
            self.path = path
            self.uuid = uuid
            self.flags = flags
            self.service = service
            self.server = server
            dbus.service.Object.__init__(self, bus, path)

        def get_path(self):
            return dbus.ObjectPath(self.path)

        def get_properties(self):
            return {GATT_CHRC_IFACE: {
                "Service": self.service.get_path(),
                "UUID": dbus.String(self.uuid),
                "Flags": dbus.Array(self.flags, signature="s"),
                "Descriptors": dbus.Array([], signature="o"),
            }}

        @dbus.service.method(PROP_IFACE, in_signature="s", out_signature="a{sv}")
        def GetAll(self, interface):
            if interface != GATT_CHRC_IFACE:
                raise InvalidArgsException()
            return self.get_properties()[GATT_CHRC_IFACE]

        @dbus.service.method(PROP_IFACE, in_signature="ss", out_signature="v")
        def Get(self, interface, prop):
            if interface != GATT_CHRC_IFACE:
                raise InvalidArgsException()
            try:
                return self.get_properties()[GATT_CHRC_IFACE][prop]
            except KeyError:
                raise InvalidArgsException() from None

        @dbus.service.signal(PROP_IFACE, signature="sa{sv}as")
        def PropertiesChanged(self, interface, changed, invalidated):
            pass

    class NavigationCharacteristic(Characteristic):
        """Android -> Pi. Write / Write Without Response. BlueZ assembles long (prepared) writes before calling us."""

        def __init__(self, bus, service: Service, server: "BleGattServer") -> None:
            Characteristic.__init__(self, bus, NAV_CHAR_PATH, NAVIGATION_CHAR_UUID,
                                    ["write", "write-without-response"], service, server)

        @dbus.service.method(GATT_CHRC_IFACE, in_signature="aya{sv}", out_signature="")
        def WriteValue(self, value, options):
            try:
                self.server._gatt_navigation_write(bytes(bytearray(value)), options)
            except ProtocolError as exc:
                msg = str(exc)
                if "too long" in msg:
                    raise InvalidValueLengthException(msg) from None
                raise FailedException(msg) from None

        @dbus.service.method(GATT_CHRC_IFACE, in_signature="a{sv}", out_signature="ay")
        def ReadValue(self, options):
            raise NotSupportedException()

    class VehicleCharacteristic(Characteristic):
        """Pi -> Android. Read + Notify (CCCD is created by BlueZ; StartNotify/StopNotify mirror the CCCD)."""

        def __init__(self, bus, service: Service, server: "BleGattServer") -> None:
            Characteristic.__init__(self, bus, VEH_CHAR_PATH, VEHICLE_CHAR_UUID, ["read", "notify"], service, server)
            self.notifying = False

        @dbus.service.method(GATT_CHRC_IFACE, in_signature="a{sv}", out_signature="ay")
        def ReadValue(self, options):
            data = self.server._gatt_vehicle_read(options)
            offset = int(options.get("offset", 0)) if options else 0
            if offset > len(data):
                raise InvalidArgsException()
            return _byte_array(data[offset:])

        @dbus.service.method(GATT_CHRC_IFACE)
        def StartNotify(self):
            if self.notifying:
                return
            self.notifying = True
            self.server._gatt_start_notify()

        @dbus.service.method(GATT_CHRC_IFACE)
        def StopNotify(self):
            if not self.notifying:
                return
            self.notifying = False
            self.server._gatt_stop_notify()

        def send(self, data: bytes) -> None:
            self.PropertiesChanged(GATT_CHRC_IFACE, {"Value": _byte_array(data)}, [])

    class Advertisement(dbus.service.Object):
        def __init__(self, bus, index: int, name: str, variant: dict) -> None:
            self.path = ADV_PATH_FMT % index
            self.local_name = name
            self.variant = variant
            dbus.service.Object.__init__(self, bus, self.path)

        def get_path(self):
            return dbus.ObjectPath(self.path)

        def get_properties(self):
            props = {
                "Type": dbus.String("peripheral"),
                "ServiceUUIDs": dbus.Array([SERVICE_UUID], signature="s"),
            }
            if self.variant.get("name"):
                props["LocalName"] = dbus.String(self.local_name)
            if self.variant.get("discoverable"):
                props["Discoverable"] = dbus.Boolean(True)
            return {LE_ADV_IFACE: props}

        @dbus.service.method(PROP_IFACE, in_signature="s", out_signature="a{sv}")
        def GetAll(self, interface):
            if interface != LE_ADV_IFACE:
                raise InvalidArgsException()
            return self.get_properties()[LE_ADV_IFACE]

        @dbus.service.method(LE_ADV_IFACE, in_signature="", out_signature="")
        def Release(self):
            log.info("BlueZ released the advertisement")


def _dbus_error_text(exc) -> str:
    try:
        return f"{exc.get_dbus_name()}: {exc.get_dbus_message()}"
    except Exception:  # noqa: BLE001
        return str(exc)


class BleGattServer:
    """The MVistaPi GATT peripheral. See the module docstring for the threading and event contract."""

    def __init__(self, events: "queue.Queue[dict]", name: str = DEVICE_NAME, adapter: Optional[str] = None,
                 notify_min_interval_s: float = 0.5, notify_keepalive_s: float = 2.0) -> None:
        self.events = events
        self.name = name
        self.adapter = adapter                      # "hci0" or None = first adapter that supports GATT + LE advertising
        self.notifier = VehicleNotifier(notify_min_interval_s, notify_keepalive_s)

        self._lock = threading.Lock()               # guards _status_snapshot / counters read from other threads
        self._thread: Optional[threading.Thread] = None
        self._loop = None
        self._bus = None
        self._started = threading.Event()
        self._stopping = False
        self._stop_done = threading.Event()

        # --- state owned by the loop thread ---
        self._adapter_path: Optional[str] = None
        self._app = None
        self._nav_char = None
        self._veh_char = None
        self._adv = None
        self._adv_index = 0
        self._adv_variant = 0
        self._app_registered = False
        self._adv_registered = False
        self._unavailable = "starting"
        self._setup_source = None
        self._phone_path: Optional[str] = None
        self._phone_name = ""
        self._phone_address = ""
        self._connected = False
        self._subscribed = False
        self._mtu: Optional[int] = None
        self._just_disconnected = False
        self._detail = ""
        self._last_key = None
        self._status_snapshot: Dict = self._build_status()
        self.nav_messages = 0
        self.nav_rejected = 0
        self.notifications_sent = 0

    # ------------------------------------------------------------------------------------------------------------
    # public API (any thread)
    # ------------------------------------------------------------------------------------------------------------
    def start(self) -> None:
        if self._thread is not None:
            return
        self._thread = threading.Thread(target=self._run, name="ble-gatt", daemon=True)
        self._thread.start()

    def stop(self, timeout: float = 4.0) -> None:
        """Unregister advertisement + GATT application and stop the loop. Idempotent."""
        t = self._thread
        if t is None:
            return
        self._stopping = True
        if self._loop is not None and t.is_alive():
            GLib.idle_add(self._do_stop)
            self._stop_done.wait(timeout)
        t.join(timeout=1.0)
        self._thread = None

    def publish_vehicle(self, payload: dict) -> None:
        """Hand over the newest vehicle payload (thread-safe, never blocks, never touches D-Bus)."""
        self.notifier.offer(payload)

    def status(self) -> dict:
        with self._lock:
            return dict(self._status_snapshot)

    # ------------------------------------------------------------------------------------------------------------
    # status / events (loop thread)
    # ------------------------------------------------------------------------------------------------------------
    def _compute_state(self) -> str:
        if self._unavailable:
            return "unavailable" if self._unavailable != "starting" else "starting"
        if self._connected and self._subscribed:
            return "ready"
        if self._connected:
            return "connected"
        if self._just_disconnected:
            return "disconnected"
        if self._adv_registered:
            return "advertising"
        return "starting"

    def _build_status(self) -> dict:
        state = self._compute_state()
        detail = self._unavailable if self._unavailable not in ("", "starting") else self._detail
        return {
            "state": state,
            "advertising": bool(self._adv_registered),
            "connected": bool(self._connected),
            "subscribed": bool(self._subscribed),
            "ready": state == "ready",
            "device_name": self.name,
            "phone_name": self._phone_name,
            "phone_address": self._phone_address,
            "mtu": int(self._mtu) if self._mtu else 0,
            "detail": detail,
        }

    def _emit_status(self, force: bool = False) -> None:
        st = self._build_status()
        key = tuple(sorted(st.items()))
        with self._lock:
            self._status_snapshot = dict(st)
        if key == self._last_key and not force:
            return
        self._last_key = key
        log.info("BLE state=%s connected=%s subscribed=%s phone=%s %s", st["state"], st["connected"], st["subscribed"],
                 st["phone_name"] or st["phone_address"] or "-", st["detail"])
        self.events.put({"kind": "status", "status": st})

    def _emit_error(self, code: str, message: str) -> None:
        log.warning("%s: %s", code, message)
        self.events.put({"kind": "error", "code": code, "message": message})

    # ------------------------------------------------------------------------------------------------------------
    # loop thread
    # ------------------------------------------------------------------------------------------------------------
    def _run(self) -> None:
        if not HAVE_DBUS:
            self._unavailable = f"python3-dbus / python3-gi not available ({DBUS_IMPORT_ERROR})"
            self._emit_status(force=True)
            self._started.set()
            return
        try:
            self._loop = GLib.MainLoop()
            GLib.timeout_add(TICK_MS, self._tick)
            if self._connect_bus():
                pass                                    # watch_name_owner() below triggers the first setup
            else:
                self._schedule_setup(SETUP_RETRY_S)     # no system bus yet (early boot / container): keep trying
            self._emit_status(force=True)
            self._started.set()
            if not self._stopping:                      # stop() may have been called while we were setting up
                self._loop.run()
        except Exception:  # noqa: BLE001
            log.exception("BLE main loop crashed")
            self._unavailable = "BLE main loop crashed (see log)"
            self._emit_status()
        finally:
            try:
                if self._bus is not None:
                    self._bus.close()
            except Exception:  # noqa: BLE001
                pass
            self._started.set()
            self._stop_done.set()

    def _connect_bus(self) -> bool:
        """(Re)connect to the D-Bus system bus. A *private* connection that is closed again in stop().
        exit_on_disconnect MUST be off: libdbus' default is exit(1) when the connection goes away, which would take the whole
        backend (and with it the UART link) down on a bus restart or on our own close()."""
        try:
            bus = dbus.SystemBus(mainloop=dbus.mainloop.glib.DBusGMainLoop(), private=True)
            bus.set_exit_on_disconnect(False)
        except Exception as exc:  # noqa: BLE001  (no system bus in a container / chroot)
            self._unavailable = f"cannot connect to the D-Bus system bus ({type(exc).__name__}: {exc})"
            return False
        self._bus = bus
        bus.add_signal_receiver(self._on_bus_disconnected, signal_name="Disconnected",
                                dbus_interface="org.freedesktop.DBus.Local")
        bus.add_signal_receiver(self._on_properties_changed, dbus_interface=PROP_IFACE,
                                signal_name="PropertiesChanged", bus_name=BLUEZ, path_keyword="path")
        bus.add_signal_receiver(self._on_interfaces_added, dbus_interface=OM_IFACE,
                                signal_name="InterfacesAdded", bus_name=BLUEZ)
        bus.add_signal_receiver(self._on_interfaces_removed, dbus_interface=OM_IFACE,
                                signal_name="InterfacesRemoved", bus_name=BLUEZ)
        bus.watch_name_owner(BLUEZ, self._on_bluez_owner)           # fires once immediately, then on every change
        return True

    def _on_bus_disconnected(self) -> None:
        if self._stopping:
            return
        log.warning("D-Bus connection lost")
        self._bus = None
        self._bluez_lost("D-Bus connection lost (reconnecting)")
        self._schedule_setup(2.0)

    def _do_stop(self) -> bool:
        """On the loop thread: unregister everything, then leave the loop."""
        self._stopping = True
        try:
            self._teardown_registrations()
        except Exception:  # noqa: BLE001
            log.exception("BLE teardown")
        self._connected = self._subscribed = False
        self._unavailable = "stopped"
        self._emit_status()
        self._stop_done.set()
        if self._loop is not None:
            self._loop.quit()
        return False

    # ---- BlueZ discovery / registration -----------------------------------------------------------------------
    def _on_bluez_owner(self, owner) -> None:
        if self._stopping:
            return
        if owner:
            log.info("bluetoothd present (%s)", owner)
            self._schedule_setup(0.3)
        else:
            log.warning("bluetoothd is not running")
            self._bluez_lost("bluetoothd is not running (sudo systemctl start bluetooth)")

    def _bluez_lost(self, why: str) -> None:
        self._dispose_objects()
        self._app_registered = self._adv_registered = False
        self._connected = self._subscribed = False
        self._phone_path = None
        self._phone_name = self._phone_address = ""
        self._mtu = None
        self._unavailable = why
        self._emit_status()

    def _schedule_setup(self, delay_s: float) -> None:
        if self._setup_source is not None or self._stopping:
            return
        self._setup_source = GLib.timeout_add(int(delay_s * 1000), self._setup)

    def _setup_failed(self, why: str) -> bool:
        self._dispose_objects()
        self._app_registered = self._adv_registered = False
        self._unavailable = why
        self._emit_status()
        self._schedule_setup(SETUP_RETRY_S)
        return False

    def _pick_adapter(self, objects) -> Optional[str]:
        wanted = None
        if self.adapter:
            wanted = self.adapter if self.adapter.startswith("/") else "/org/bluez/" + self.adapter
        for path in sorted(objects):
            ifaces = objects[path]
            if GATT_MANAGER_IFACE in ifaces and LE_ADV_MANAGER_IFACE in ifaces:
                if wanted is None or str(path) == wanted:
                    return str(path)
        return None

    def _setup(self) -> bool:
        self._setup_source = None
        if self._stopping:
            return False
        if self._app_registered:
            return False
        if self._bus is None or not self._bus.get_is_connected():
            if not self._connect_bus():
                return self._setup_failed(self._unavailable)
            return False                                 # watch_name_owner() will schedule the real setup
        try:
            om = dbus.Interface(self._bus.get_object(BLUEZ, "/"), OM_IFACE)
            objects = om.GetManagedObjects()
        except dbus.exceptions.DBusException as exc:
            return self._setup_failed(f"BlueZ not reachable: {_dbus_error_text(exc)}")
        adapter = self._pick_adapter(objects)
        if adapter is None:
            return self._setup_failed("no Bluetooth adapter with GATT + LE advertising support "
                                      "(check 'bluetoothctl list', rfkill, BlueZ >= 5.50)")
        self._adapter_path = adapter
        try:
            props = dbus.Interface(self._bus.get_object(BLUEZ, adapter), PROP_IFACE)
            try:
                props.Set(ADAPTER_IFACE, "Powered", dbus.Boolean(True))
            except dbus.exceptions.DBusException as exc:
                log.warning("cannot power the adapter on: %s", _dbus_error_text(exc))
            try:
                props.Set(ADAPTER_IFACE, "Alias", dbus.String(self.name))     # GAP Device Name -> "MVistaPi"
            except dbus.exceptions.DBusException as exc:
                log.warning("cannot set the adapter alias: %s", _dbus_error_text(exc))
            if not bool(props.Get(ADAPTER_IFACE, "Powered")):
                return self._setup_failed("Bluetooth adapter is powered off (try: sudo rfkill unblock bluetooth)")
        except dbus.exceptions.DBusException as exc:
            return self._setup_failed(f"adapter query failed: {_dbus_error_text(exc)}")

        self._build_objects()
        mgr = dbus.Interface(self._bus.get_object(BLUEZ, adapter), GATT_MANAGER_IFACE)
        # MUST be asynchronous: BlueZ calls GetManagedObjects on our application while handling this request and our
        # (single) loop thread has to be free to answer it.
        mgr.RegisterApplication(self._app.get_path(), {}, reply_handler=self._on_app_registered,
                                error_handler=self._on_app_register_error)
        return False

    def _build_objects(self) -> None:
        self._dispose_objects()
        app = Application(self._bus)
        service = Service(self._bus, SERVICE_PATH, SERVICE_UUID, True)
        self._nav_char = NavigationCharacteristic(self._bus, service, self)
        self._veh_char = VehicleCharacteristic(self._bus, service, self)
        service.add_characteristic(self._nav_char)
        service.add_characteristic(self._veh_char)
        app.add_service(service)
        self._app = app

    def _dispose_objects(self) -> None:
        if self._adv is not None:
            try:
                self._adv.remove_from_connection()
            except Exception:  # noqa: BLE001
                pass
            self._adv = None
        if self._app is not None:
            self._app.dispose()
            self._app = None
        self._nav_char = self._veh_char = None

    def _on_app_registered(self) -> None:
        log.info("GATT application registered on %s", self._adapter_path)
        self._app_registered = True
        self._adv_variant = 0
        self._register_advertisement()

    def _on_app_register_error(self, error) -> None:
        self._setup_failed(f"GATT RegisterApplication failed: {_dbus_error_text(error)}")

    def _register_advertisement(self) -> None:
        if self._stopping or not self._app_registered:
            return
        if self._adv is not None:
            try:
                self._adv.remove_from_connection()
            except Exception:  # noqa: BLE001
                pass
        self._adv_index += 1
        variant = ADV_VARIANTS[min(self._adv_variant, len(ADV_VARIANTS) - 1)]
        self._adv = Advertisement(self._bus, self._adv_index, self.name, variant)
        mgr = dbus.Interface(self._bus.get_object(BLUEZ, self._adapter_path), LE_ADV_MANAGER_IFACE)
        mgr.RegisterAdvertisement(self._adv.get_path(), {}, reply_handler=self._on_adv_registered,
                                  error_handler=self._on_adv_register_error)

    def _on_adv_registered(self) -> None:
        variant = ADV_VARIANTS[min(self._adv_variant, len(ADV_VARIANTS) - 1)]
        log.info("advertising as %r service=%s (%s)", self.name, SERVICE_UUID,
                 "full packet" if variant["name"] and variant["discoverable"] else f"fallback variant {self._adv_variant}")
        self._adv_registered = True
        self._unavailable = ""
        self._emit_status()

    def _on_adv_register_error(self, error) -> None:
        text = _dbus_error_text(error)
        self._adv_registered = False
        if self._adv_variant + 1 < len(ADV_VARIANTS):
            self._adv_variant += 1
            log.warning("advertisement rejected (%s) - retrying with a smaller packet", text)
            self._register_advertisement()
            return
        self._setup_failed_keep_app(f"LE advertisement failed: {text}")

    def _setup_failed_keep_app(self, why: str) -> None:
        # GATT is registered but nothing can find us: report it and retry the whole setup.
        self._teardown_registrations()
        self._setup_failed(why)

    def _teardown_registrations(self) -> None:
        """Best effort, synchronous (BlueZ answers Unregister* without calling back into us)."""
        if self._bus is None or self._adapter_path is None:
            self._dispose_objects()
            return
        try:
            if self._adv is not None and self._adv_registered:
                mgr = dbus.Interface(self._bus.get_object(BLUEZ, self._adapter_path), LE_ADV_MANAGER_IFACE)
                mgr.UnregisterAdvertisement(self._adv.get_path(), timeout=2)
        except dbus.exceptions.DBusException as exc:
            log.debug("UnregisterAdvertisement: %s", _dbus_error_text(exc))
        try:
            if self._app is not None and self._app_registered:
                mgr = dbus.Interface(self._bus.get_object(BLUEZ, self._adapter_path), GATT_MANAGER_IFACE)
                mgr.UnregisterApplication(self._app.get_path(), timeout=2)
        except dbus.exceptions.DBusException as exc:
            log.debug("UnregisterApplication: %s", _dbus_error_text(exc))
        self._adv_registered = False
        self._app_registered = False
        self._dispose_objects()

    # ---- connection tracking -------------------------------------------------------------------------------------
    @staticmethod
    def _is_connected_prop(changed) -> Optional[bool]:
        if "Connected" in changed:
            return bool(changed["Connected"])
        return None

    def _on_properties_changed(self, interface, changed, invalidated, path=None) -> None:
        if interface != DEVICE_IFACE or path is None or self._stopping:
            return
        connected = self._is_connected_prop(changed)
        if connected is True:
            self._phone_connected(str(path), changed)
        elif connected is False:
            self._phone_disconnected(str(path))
        elif str(path) == self._phone_path:
            self._update_phone_identity(changed)
            self._emit_status()

    def _on_interfaces_added(self, path, interfaces) -> None:
        if DEVICE_IFACE in interfaces and not self._stopping:
            props = interfaces[DEVICE_IFACE]
            if bool(props.get("Connected", False)):
                self._phone_connected(str(path), props)

    def _on_interfaces_removed(self, path, interfaces) -> None:
        if DEVICE_IFACE in interfaces and str(path) == self._phone_path:
            self._phone_disconnected(str(path))

    def _update_phone_identity(self, props) -> None:
        addr = props.get("Address")
        if addr:
            self._phone_address = str(addr)
        name = props.get("Name") or props.get("Alias")
        if name and str(name) != self._phone_address.replace(":", "-"):
            self._phone_name = str(name)

    def _read_device_props(self, path: str) -> dict:
        try:
            iface = dbus.Interface(self._bus.get_object(BLUEZ, path), PROP_IFACE)
            return dict(iface.GetAll(DEVICE_IFACE))
        except dbus.exceptions.DBusException:
            return {}

    def _phone_connected(self, path: str, props) -> None:
        if self._phone_path is not None and self._phone_path != path:
            return                                            # a second central: the first phone stays "the phone"
        first = self._phone_path is None
        self._phone_path = path
        self._connected = True
        self._just_disconnected = False
        merged = dict(self._read_device_props(path)) if first else {}
        merged.update({str(k): v for k, v in dict(props).items()})
        self._update_phone_identity(merged)
        if not self._phone_address and path.rsplit("/dev_", 1)[-1]:
            self._phone_address = path.rsplit("/dev_", 1)[-1].replace("_", ":")
        self._emit_status()

    def _phone_disconnected(self, path: str) -> None:
        if path != self._phone_path:
            return
        log.info("phone %s disconnected", self._phone_address or path)
        self._phone_path = None
        self._connected = False
        self._subscribed = False
        if self._veh_char is not None:
            self._veh_char.notifying = False
        self._mtu = None
        self._phone_name = self._phone_address = ""
        self._just_disconnected = True
        self.notifier.reset()
        self._emit_status()
        GLib.timeout_add(int(DISCONNECT_BANNER_S * 1000), self._clear_disconnected_banner)
        GLib.timeout_add(500, self._restart_advertising)

    def _clear_disconnected_banner(self) -> bool:
        self._just_disconnected = False
        self._emit_status()
        return False

    def _restart_advertising(self) -> bool:
        """Some BlueZ/controller combinations do not resume advertising after a disconnect: register it again."""
        if self._stopping or not self._app_registered or self._adapter_path is None:
            return False
        try:
            if self._adv is not None:
                mgr = dbus.Interface(self._bus.get_object(BLUEZ, self._adapter_path), LE_ADV_MANAGER_IFACE)
                try:
                    mgr.UnregisterAdvertisement(self._adv.get_path(), timeout=2)
                except dbus.exceptions.DBusException as exc:
                    log.debug("UnregisterAdvertisement: %s", _dbus_error_text(exc))
            self._adv_registered = False
            self._register_advertisement()
        except dbus.exceptions.DBusException as exc:
            log.warning("could not restart advertising: %s", _dbus_error_text(exc))
        return False

    def _find_connected_device(self) -> Optional[str]:
        try:
            om = dbus.Interface(self._bus.get_object(BLUEZ, "/"), OM_IFACE)
            for path, ifaces in sorted(om.GetManagedObjects().items()):
                if DEVICE_IFACE in ifaces and bool(ifaces[DEVICE_IFACE].get("Connected", False)):
                    return str(path)
        except dbus.exceptions.DBusException:
            pass
        return None

    # ---- GATT callbacks (loop thread, called from the characteristic objects) -------------------------------------
    def _note_central(self, options) -> None:
        """Every Read/Write carries the calling device and (BlueZ >= 5.50) the ATT MTU: bind the phone to it."""
        if not options:
            return
        dev = options.get("device")
        if dev is not None and str(dev) != self._phone_path:
            if self._phone_path is None:
                self._phone_connected(str(dev), {})
        mtu = options.get("mtu")
        if mtu:
            self._mtu = int(mtu)

    def _gatt_navigation_write(self, raw: bytes, options) -> None:
        self._note_central(options)
        try:
            nav = parse_navigation(raw)
        except ProtocolError as exc:
            self.nav_rejected += 1
            self._emit_error("ble_invalid_navigation", f"{exc} ({raw[:60]!r})")
            raise
        self.nav_messages += 1
        log.info("navigation: %s", navigation_summary(nav))
        self.events.put({"kind": "navigation", "message": nav})
        self._emit_status()

    def _gatt_vehicle_read(self, options) -> bytes:
        self._note_central(options)
        self._emit_status()
        return self.notifier.latest() or encode_vehicle_payload(build_vehicle_payload(None, False))

    def _gatt_start_notify(self) -> None:
        if self._phone_path is None:
            dev = self._find_connected_device()
            if dev is not None:
                self._phone_connected(dev, {})
        self._connected = True               # a CCCD write is only possible on a live connection
        self._subscribed = True
        self._just_disconnected = False
        self.notifier.reset()                # the new subscriber gets the current state immediately
        log.info("vehicle notifications ENABLED by %s", self._phone_address or "phone")
        self._emit_status()

    def _gatt_stop_notify(self) -> None:
        log.info("vehicle notifications disabled")
        self._subscribed = False
        self._emit_status()

    # ---- notifications -------------------------------------------------------------------------------------------
    def _tick(self) -> bool:
        if self._stopping:
            return False
        veh = self._veh_char
        if veh is not None and veh.notifying:
            data = self.notifier.poll()
            if data is not None:
                if self._mtu and len(data) > self._mtu - 3:
                    self._detail = f"ATT MTU {self._mtu} too small for vehicle data ({len(data)} B): not notifying"
                    self._emit_error("ble_mtu_too_small", self._detail)
                    self._emit_status()
                else:
                    try:
                        veh.send(data)
                        self.notifications_sent += 1
                    except Exception:  # noqa: BLE001
                        log.exception("notify failed")
        return True


class NullBleServer:
    """Used with --no-ble: same interface, does nothing, reports state 'disabled'."""

    def __init__(self, events: "queue.Queue[dict]", *_, **__) -> None:
        self.events = events
        self.notifier = VehicleNotifier()

    def start(self) -> None:
        self.events.put({"kind": "status", "status": {
            "state": "disabled", "advertising": False, "connected": False, "subscribed": False, "ready": False,
            "device_name": DEVICE_NAME, "phone_name": "", "phone_address": "", "mtu": 0, "detail": "BLE disabled (--no-ble)"}})

    def stop(self, timeout: float = 0) -> None:
        pass

    def publish_vehicle(self, payload: dict) -> None:
        pass

    def status(self) -> dict:
        return {"state": "disabled"}


# ---------------------------------------------------------------------------------------------------------------
# stand-alone bring-up tool:  python3 ble_gatt_server.py [--name MVistaPi] [--adapter hci0]
# advertises, prints every event, and notifies a synthetic *clearly labelled test* payload (NOT used by the dashboard).
# ---------------------------------------------------------------------------------------------------------------
def _main(argv=None) -> int:  # pragma: no cover - manual hardware bring-up
    p = argparse.ArgumentParser(description="MVistaPi BLE GATT server bring-up tool")
    p.add_argument("--name", default=DEVICE_NAME)
    p.add_argument("--adapter", default=None)
    p.add_argument("--test-vehicle", action="store_true",
                   help="notify synthetic fuel/battery values (bring-up only; the dashboard never does this)")
    args = p.parse_args(argv)
    logging.basicConfig(level=logging.INFO, stream=sys.stderr, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    q: "queue.Queue[dict]" = queue.Queue()
    server = BleGattServer(q, name=args.name, adapter=args.adapter)
    server.start()
    n = 0
    try:
        while True:
            try:
                ev = q.get(timeout=1.0)
                print(ev, file=sys.stderr)
            except queue.Empty:
                pass
            if args.test_vehicle:
                n += 1
                server.publish_vehicle({"type": "vehicle_data", "speed_kmh": float(n % 100), "fuel_percent": 50.0,
                                        "battery_voltage": 12.6, "stm32_connected": True, "stale": False})
    except KeyboardInterrupt:
        pass
    finally:
        server.stop()
    return 0


if __name__ == "__main__":
    sys.exit(_main())
