package com.mvista.bluetooth

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Log

/**
 * GATT client for the MVistaPi peripheral.
 *
 * Link set-up is a strict sequence - every step waits for the previous step's callback (Android allows ONE
 * outstanding GATT operation):
 *   connect -> requestMtu(247) -> discoverServices -> setCharacteristicNotification + write CCCD -> READY
 * READY is only reported after the Pi has acknowledged the CCCD write, i.e. the vehicle-data subscription is verified.
 * If the negotiated MTU is below [MvistaProtocol.MIN_USABLE_MTU] the link is rejected (the Pi would not be able to
 * send complete JSON notifications).
 *
 * Navigation writes: at most one in flight; while one is in flight only the NEWEST pending payload is kept
 * (a stale instruction is worthless). A failed write is retried up to [MAX_WRITE_TRIES] times.
 *
 * Disconnects (Pi powered off, out of range, bluetoothd restart) trigger automatic reconnection with back-off
 * until [disconnect]/[close] is called.
 *
 * THREADING: every public method must be called from the main thread, and every [Listener] callback is delivered on
 * the main thread. Binder-thread GATT callbacks are re-posted to the main looper before touching any state.
 */
@SuppressLint("MissingPermission")
class GattClient(
    context: Context,
    private val listener: Listener,
) {
    enum class State { IDLE, CONNECTING, NEGOTIATING, DISCOVERING, SUBSCRIBING, READY, RECONNECTING, FAILED }

    interface Listener {
        fun onStateChanged(state: State, detail: String)
        fun onVehicleData(data: VehicleData)
        /** [json] either reached the Pi (ATT write acknowledged) or was given up on after retries. */
        fun onNavigationDelivery(json: String, delivered: Boolean) {}
    }

    companion object {
        private const val TAG = "MVistaGatt"
        private const val CONNECT_TIMEOUT_MS = 25_000L
        private const val STEP_TIMEOUT_MS = 10_000L
        private const val WRITE_TIMEOUT_MS = 6_000L
        private const val MTU_REQUEST_DELAY_MS = 300L
        private const val MAX_WRITE_TRIES = 3
        private const val BACKOFF_BASE_MS = 1_000L
        private const val BACKOFF_MAX_MS = 10_000L
    }

    private val appContext = context.applicationContext
    private val manager = appContext.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
    private val handler = Handler(Looper.getMainLooper())

    private var gatt: BluetoothGatt? = null
    private var navChar: BluetoothGattCharacteristic? = null
    private var vehicleChar: BluetoothGattCharacteristic? = null

    private var address: String? = null
    private var wantConnected = false
    private var attempt = 0

    var state: State = State.IDLE
        private set
    var mtu: Int = 23
        private set
    val isReady: Boolean get() = state == State.READY

    private var inFlight: String? = null
    private var inFlightTries = 0
    private var pendingNav: String? = null

    private val timeoutRunnable = Runnable { onStepTimeout() }
    private val writeTimeoutRunnable = Runnable { handleLinkLost("Navigation write timed out") }
    private val reconnectRunnable = Runnable { startConnect() }
    private var timeoutWhat = ""

    // ------------------------------------------------------------------ public API

    /** Connect (or switch) to [address]. Keeps reconnecting until [disconnect]. */
    fun connect(address: String) {
        this.address = address
        wantConnected = true
        attempt = 0
        handler.removeCallbacks(reconnectRunnable)
        startConnect()
    }

    /** User-initiated disconnect: no reconnection afterwards. */
    fun disconnect() {
        wantConnected = false
        handler.removeCallbacks(reconnectRunnable)
        cancelTimeout()
        closeGatt()
        setState(State.IDLE, "Disconnected")
    }

    /** Release everything (Activity.onDestroy). */
    fun close() {
        wantConnected = false
        handler.removeCallbacks(reconnectRunnable)
        cancelTimeout()
        handler.removeCallbacks(writeTimeoutRunnable)
        closeGatt()
        state = State.IDLE
    }

    /**
     * Queue a navigation JSON for the Pi. Returns false (and does nothing) unless the link is READY, so the caller
     * knows it must re-send when READY is reported again.
     */
    fun sendNavigation(json: String): Boolean {
        if (state != State.READY || navChar == null || gatt == null) return false
        pendingNav = json
        pump()
        return true
    }

    // ------------------------------------------------------------------ connection

    private fun startConnect() {
        cancelTimeout()
        closeGatt()
        val addr = address
        if (!wantConnected || addr == null) return
        val adapter = manager.adapter
        if (adapter == null || !adapter.isEnabled) {
            scheduleReconnect("Bluetooth is turned off")
            return
        }
        try {
            val device: BluetoothDevice = adapter.getRemoteDevice(addr)
            setState(if (attempt == 0) State.CONNECTING else State.RECONNECTING,
                if (attempt == 0) "Connecting to ${deviceLabel(device)}…" else "Reconnecting (attempt ${attempt + 1})…")
            gatt = device.connectGatt(appContext, false, callback, BluetoothDevice.TRANSPORT_LE)
            if (gatt == null) {
                scheduleReconnect("Could not start the connection")
                return
            }
            armTimeout(CONNECT_TIMEOUT_MS, "Connection timed out")
        } catch (e: SecurityException) {
            wantConnected = false
            setState(State.FAILED, "Bluetooth permission denied")
        } catch (e: IllegalArgumentException) {
            wantConnected = false
            setState(State.FAILED, "Invalid Bluetooth address")
        } catch (e: Exception) {
            scheduleReconnect("Connection error: ${e.message}")
        }
    }

    private fun deviceLabel(d: BluetoothDevice): String =
        try { d.name ?: d.address } catch (e: SecurityException) { d.address }

    private fun closeGatt() {
        handler.removeCallbacks(writeTimeoutRunnable)
        val g = gatt
        gatt = null
        navChar = null
        vehicleChar = null
        inFlight = null
        pendingNav = null
        inFlightTries = 0
        mtu = 23
        if (g != null) {
            try { g.disconnect() } catch (e: Exception) { Log.w(TAG, "disconnect: $e") }
            // close() right after disconnect() can drop the disconnect request on some stacks: give it a moment.
            handler.postDelayed({ try { g.close() } catch (e: Exception) { Log.w(TAG, "close: $e") } }, 300)
        }
    }

    /** The link is gone or unusable (any phase): tear down and, if still wanted, reconnect with back-off. */
    private fun handleLinkLost(reason: String) {
        cancelTimeout()
        closeGatt()
        if (wantConnected) scheduleReconnect(reason) else setState(State.IDLE, reason)
    }

    private fun scheduleReconnect(reason: String) {
        if (!wantConnected) return
        attempt++
        var delay = BACKOFF_BASE_MS
        repeat((attempt - 1).coerceAtMost(4)) { delay *= 2 }
        delay = delay.coerceAtMost(BACKOFF_MAX_MS)
        setState(State.RECONNECTING, "$reason – retrying in ${delay / 1000}s")
        handler.removeCallbacks(reconnectRunnable)
        handler.postDelayed(reconnectRunnable, delay)
    }

    private fun armTimeout(ms: Long, what: String) {
        handler.removeCallbacks(timeoutRunnable)
        timeoutWhat = what
        handler.postDelayed(timeoutRunnable, ms)
    }

    private fun cancelTimeout() = handler.removeCallbacks(timeoutRunnable)

    private fun onStepTimeout() = handleLinkLost(timeoutWhat)

    private fun setState(s: State, detail: String) {
        state = s
        Log.d(TAG, "state=$s  $detail")
        listener.onStateChanged(s, detail)
    }

    // ------------------------------------------------------------------ GATT callbacks (binder thread -> main)

    private val callback = object : BluetoothGattCallback() {

        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            handler.post {
                if (g !== gatt) {                       // callback of a GATT object we already released
                    if (newState == BluetoothProfile.STATE_DISCONNECTED) try { g.close() } catch (e: Exception) { Log.w(TAG, "close: $e") }
                    return@post
                }
                if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED) {
                    cancelTimeout()
                    setState(State.NEGOTIATING, "Connected – negotiating MTU…")
                    armTimeout(STEP_TIMEOUT_MS, "MTU negotiation timed out")
                    handler.postDelayed({
                        if (g === gatt && state == State.NEGOTIATING) {
                            if (!g.requestMtu(MvistaProtocol.REQUESTED_MTU)) handleLinkLost("MTU request rejected")
                        }
                    }, MTU_REQUEST_DELAY_MS)
                } else {
                    val wasReady = state == State.READY
                    handleLinkLost(
                        if (newState == BluetoothProfile.STATE_DISCONNECTED && status == BluetoothGatt.GATT_SUCCESS)
                            (if (wasReady) "Pi disconnected" else "Disconnected")
                        else "Link lost (status $status)")
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, newMtu: Int, status: Int) {
            handler.post {
                if (g !== gatt || state != State.NEGOTIATING) return@post
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    handleLinkLost("MTU negotiation failed (status $status)")
                    return@post
                }
                mtu = newMtu
                if (newMtu < MvistaProtocol.MIN_USABLE_MTU) {
                    handleLinkLost("MTU too small ($newMtu, need ${MvistaProtocol.MIN_USABLE_MTU}+)")
                    return@post
                }
                setState(State.DISCOVERING, "Discovering services (MTU $newMtu)…")
                armTimeout(STEP_TIMEOUT_MS, "Service discovery timed out")
                if (!g.discoverServices()) handleLinkLost("Service discovery could not start")
            }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            handler.post {
                if (g !== gatt || state != State.DISCOVERING) return@post
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    handleLinkLost("Service discovery failed (status $status)")
                    return@post
                }
                val service = g.getService(MvistaProtocol.SERVICE_UUID)
                val nav = service?.getCharacteristic(MvistaProtocol.NAVIGATION_UUID)
                val veh = service?.getCharacteristic(MvistaProtocol.VEHICLE_UUID)
                if (service == null || nav == null || veh == null) {
                    failPermanently("This device is not an MVista dashboard (service/characteristics missing)")
                    return@post
                }
                val canNotify = (veh.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0
                val canWrite = (nav.properties and (BluetoothGattCharacteristic.PROPERTY_WRITE or
                        BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE)) != 0
                if (!canNotify || !canWrite) {
                    failPermanently("Dashboard characteristics have the wrong properties")
                    return@post
                }
                navChar = nav
                vehicleChar = veh
                val cccd = veh.getDescriptor(MvistaProtocol.CCCD_UUID)
                if (cccd == null || !g.setCharacteristicNotification(veh, true)) {
                    failPermanently("Cannot subscribe to vehicle data (no CCCD)")
                    return@post
                }
                setState(State.SUBSCRIBING, "Subscribing to vehicle data…")
                armTimeout(STEP_TIMEOUT_MS, "Subscription timed out")
                val started = if (Build.VERSION.SDK_INT >= 33) {
                    g.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS
                } else {
                    @Suppress("DEPRECATION")
                    run {
                        cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                        g.writeDescriptor(cccd)
                    }
                }
                if (!started) handleLinkLost("Subscription could not start")
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
            handler.post {
                if (g !== gatt || state != State.SUBSCRIBING || descriptor.uuid != MvistaProtocol.CCCD_UUID) return@post
                cancelTimeout()
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    attempt = 0
                    setState(State.READY, "Connected – vehicle data link ready")
                    pump()
                } else {
                    handleLinkLost("Subscription rejected by the dashboard (status $status)")
                }
            }
        }

        // API 33+
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, value: ByteArray) {
            val copy = value.copyOf()
            handler.post { handleNotification(g, characteristic, copy) }
        }

        // API < 33
        @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            val copy = characteristic.value?.copyOf() ?: return
            handler.post { handleNotification(g, characteristic, copy) }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, status: Int) {
            handler.post {
                if (g !== gatt || characteristic.uuid != MvistaProtocol.NAVIGATION_UUID) return@post
                handler.removeCallbacks(writeTimeoutRunnable)
                val sent = inFlight ?: return@post
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    inFlight = null
                    inFlightTries = 0
                    listener.onNavigationDelivery(sent, true)
                    pump()
                } else {
                    writeFailed("status $status")
                }
            }
        }
    }

    private fun handleNotification(g: BluetoothGatt, c: BluetoothGattCharacteristic, bytes: ByteArray) {
        if (g !== gatt || c.uuid != MvistaProtocol.VEHICLE_UUID) return
        try {
            listener.onVehicleData(VehicleData.parse(bytes))
        } catch (e: IllegalArgumentException) {
            Log.w(TAG, "ignoring malformed vehicle notification: ${e.message}")
        }
    }

    /** Wrong device / incompatible firmware: reconnecting would not help. */
    private fun failPermanently(reason: String) {
        wantConnected = false
        cancelTimeout()
        closeGatt()
        setState(State.FAILED, reason)
    }

    // ------------------------------------------------------------------ navigation writes

    private fun pump() {
        if (inFlight != null || state != State.READY) return
        val json = pendingNav ?: return
        pendingNav = null
        inFlight = json
        inFlightTries = 1
        startWrite(json)
    }

    private fun startWrite(json: String) {
        val g = gatt
        val c = navChar
        if (g == null || c == null) { writeFailed("not connected"); return }
        val data = json.toByteArray(Charsets.UTF_8)
        // acknowledged write (supports long writes for payloads above MTU-3) unless the peer only offers write-without-response
        val type = if ((c.properties and BluetoothGattCharacteristic.PROPERTY_WRITE) != 0)
            BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT else BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        val started = try {
            if (Build.VERSION.SDK_INT >= 33) {
                g.writeCharacteristic(c, data, type) == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                run {
                    c.writeType = type
                    c.value = data
                    g.writeCharacteristic(c)
                }
            }
        } catch (e: SecurityException) {
            false
        }
        if (started) {
            handler.removeCallbacks(writeTimeoutRunnable)
            handler.postDelayed(writeTimeoutRunnable, WRITE_TIMEOUT_MS)
        } else {
            writeFailed("could not start write")
        }
    }

    private fun writeFailed(why: String) {
        handler.removeCallbacks(writeTimeoutRunnable)
        val failed = inFlight ?: return
        Log.w(TAG, "navigation write failed ($why), try $inFlightTries/$MAX_WRITE_TRIES")
        if (pendingNav != null) {                       // a newer instruction supersedes the failed one
            inFlight = null
            inFlightTries = 0
            listener.onNavigationDelivery(failed, false)
            pump()
            return
        }
        if (inFlightTries >= MAX_WRITE_TRIES) {
            inFlight = null
            inFlightTries = 0
            listener.onNavigationDelivery(failed, false)
            return
        }
        val tries = inFlightTries++
        handler.postDelayed({
            if (state == State.READY && inFlight === failed) {
                if (pendingNav != null) writeFailed("superseded") else startWrite(failed)
            }
        }, 250L * tries)
    }
}
