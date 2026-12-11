package com.mvista.bluetooth

enum class VehicleLink {
    /** BLE link to the dashboard is not READY: nothing about the vehicle is known. */
    DISCONNECTED,
    /** Link is up but no vehicle notification has arrived yet. */
    WAITING,
    /** Fresh data from live STM32 telemetry. */
    LIVE,
    /** Link is up but the Pi reports STM32 data as not live, or notifications stopped arriving. */
    STALE,
}

data class VehicleSnapshot(
    val link: VehicleLink,
    val fuelPercent: Double?,
    val batteryVoltage: Double?,
    val speedKmh: Double?,
) {
    /** Values are only ever non-null when [link] == LIVE: old readings are never shown as current. */
    val isLive: Boolean get() = link == VehicleLink.LIVE
}

/**
 * Turns the stream of vehicle notifications + link state into what the UI may show.
 * The Pi sends a notification at least every ~2 s (keep-alive), so silence for [staleAfterMs] means the link is
 * dead even if Android has not noticed the disconnect yet.
 */
class VehicleDataTracker(private val staleAfterMs: Long = 6_000L) {
    private var linkReady = false
    private var last: VehicleData? = null
    private var lastAtMs = 0L

    fun onLinkReady(ready: Boolean) {
        linkReady = ready
        last = null            // a new link (or a lost one) starts without any remembered values
    }

    fun onData(data: VehicleData, nowMs: Long) {
        if (!linkReady) return
        last = data
        lastAtMs = nowMs
    }

    fun snapshot(nowMs: Long): VehicleSnapshot {
        if (!linkReady) return VehicleSnapshot(VehicleLink.DISCONNECTED, null, null, null)
        val d = last ?: return VehicleSnapshot(VehicleLink.WAITING, null, null, null)
        if (d.stale || nowMs - lastAtMs > staleAfterMs) return VehicleSnapshot(VehicleLink.STALE, null, null, null)
        return VehicleSnapshot(VehicleLink.LIVE, d.fuelPercent, d.batteryVoltage, d.speedKmh)
    }
}
