package com.mvista.bluetooth

import org.json.JSONObject
import java.util.UUID

/**
 * MVISTA BLE application protocol (Android side). Pure Kotlin + org.json - no Android framework classes -
 * so it is unit-testable on the JVM. The Raspberry Pi implements the same schema in Raspberry_Pi/ble_protocol.py;
 * the UUIDs, JSON field names, size limits and the manoeuvre->icon table MUST stay identical on both sides.
 */
object MvistaProtocol {
    val SERVICE_UUID: UUID = UUID.fromString("12345678-1234-5678-1234-56789abcdef0")
    /** Android -> Pi. Write + Write-Without-Response. */
    val NAVIGATION_UUID: UUID = UUID.fromString("12345678-1234-5678-1234-56789abcdef1")
    /** Pi -> Android. Read + Notify. */
    val VEHICLE_UUID: UUID = UUID.fromString("12345678-1234-5678-1234-56789abcdef2")
    val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    const val DEVICE_NAME = "MVistaPi"

    /** ATT MTU we ask for before discovering services. The Pi's vehicle notification is up to ~118 bytes. */
    const val REQUESTED_MTU = 247
    /** Below this MTU the Pi refuses to send (it would have to truncate JSON), so we treat it as a failed link. */
    const val MIN_USABLE_MTU = 128

    /** The Pi rejects navigation writes above this size (a GATT attribute can never exceed 512 bytes). */
    const val MAX_NAV_BYTES = 512
    /** The Pi truncates display strings at 60 characters; we do it first so nothing is silently cut mid-word. */
    const val MAX_TEXT_CHARS = 60

    val ICONS = listOf("left", "right", "straight", "slight-left", "slight-right", "uturn", "none")

    private val MODIFIER_ICON = mapOf(
        "left" to "left", "sharp left" to "left",
        "slight left" to "slight-left",
        "right" to "right", "sharp right" to "right",
        "slight right" to "slight-right",
        "straight" to "straight",
        "uturn" to "uturn",
    )

    /** OSRM manoeuvre type/modifier -> dashboard icon. Identical to `icon_for` in ble_protocol.py. */
    fun iconFor(maneuverType: String?, modifier: String?): String {
        val t = (maneuverType ?: "").trim().lowercase()
        val m = (modifier ?: "").trim().lowercase()
        if (t == "arrive") return "none"
        if (t == "depart") return "straight"
        return MODIFIER_ICON[m] ?: "straight"
    }

    /** Short driver-facing instruction from an OSRM step. */
    fun instructionFor(maneuverType: String?, modifier: String?, roadName: String?): String {
        val t = (maneuverType ?: "").trim().lowercase()
        val m = (modifier ?: "").trim().lowercase()
        val road = (roadName ?: "").trim()
        return when (t) {
            "arrive" -> "You have arrived"
            "depart" -> if (road.isNotEmpty()) "Head on $road" else "Start driving"
            "roundabout", "rotary", "roundabout turn" -> "Take the roundabout"
            "exit roundabout", "exit rotary" -> "Exit the roundabout"
            "merge" -> "Merge " + (if (m.isNotEmpty()) m else "ahead")
            "on ramp" -> "Take the ramp"
            "off ramp" -> "Take the exit"
            "fork" -> if (m.contains("left")) "Keep left" else if (m.contains("right")) "Keep right" else "Keep straight"
            "end of road" -> if (m.isNotEmpty()) "Turn $m" else "Turn"
            "continue", "new name" ->
                if (m == "straight" || m.isEmpty()) "Continue straight"
                else if (m == "uturn") "Make a U-turn" else "Continue " + m
            else -> when (m) {
                "uturn" -> "Make a U-turn"
                "left" -> "Turn left"
                "right" -> "Turn right"
                "sharp left" -> "Turn sharp left"
                "sharp right" -> "Turn sharp right"
                "slight left" -> "Bear left"
                "slight right" -> "Bear right"
                "straight" -> "Continue straight"
                else -> "Continue"
            }
        }
    }

    /** UTF-16-safe truncation to [limit] chars (never splits a surrogate pair). */
    fun clip(text: String?, limit: Int = MAX_TEXT_CHARS): String {
        val s = (text ?: "").filter { it >= ' ' && it != '\u007f' }.trim()
        if (s.length <= limit) return s
        var end = limit
        if (Character.isHighSurrogate(s[end - 1])) end--
        return s.substring(0, end).trimEnd()
    }
}

enum class NavStatus(val wire: String) { ACTIVE("active"), ARRIVED("arrived"), IDLE("idle") }

/** One navigation update, exactly the fields of the Android -> Pi JSON schema v1. */
data class NavigationUpdate(
    val status: NavStatus,
    val instruction: String,
    val maneuverType: String,
    val modifier: String,
    val icon: String,
    val roadName: String,
    val distanceToManeuverM: Int,
    val remainingDistanceM: Int,
    val etaMinutes: Int,
    val stepIndex: Int,
    val totalSteps: Int,
    val destination: String,
) {
    /** Compact JSON (no whitespace). Always < 512 bytes: text fields are clipped and numbers are bounded. */
    fun toJson(): String {
        val o = JSONObject()
        o.put("type", "navigation")
        o.put("status", status.wire)
        if (status == NavStatus.IDLE) return o.toString()
        o.put("instruction", MvistaProtocol.clip(instruction).ifEmpty { "Continue" })
        o.put("maneuver_type", MvistaProtocol.clip(maneuverType, 24))
        o.put("modifier", MvistaProtocol.clip(modifier, 24))
        o.put("icon", if (icon in MvistaProtocol.ICONS) icon else "straight")
        o.put("road_name", MvistaProtocol.clip(roadName))
        o.put("distance_to_maneuver_m", distanceToManeuverM.coerceIn(0, 40_000_000))
        o.put("remaining_distance_m", remainingDistanceM.coerceIn(0, 40_000_000))
        o.put("eta_minutes", etaMinutes.coerceIn(0, 60 * 24 * 30))
        o.put("step_index", stepIndex.coerceIn(0, 100_000))
        o.put("total_steps", totalSteps.coerceIn(0, 100_000))
        o.put("destination", MvistaProtocol.clip(destination))
        return o.toString()
    }

    companion object {
        fun idle() = NavigationUpdate(NavStatus.IDLE, "", "", "", "none", "", 0, 0, 0, 0, 0, "")
    }
}

/**
 * One decoded Vehicle-characteristic notification.
 * [stale] = the Pi says the STM32 data is not live; fuel/battery/speed are then null and MUST NOT be shown as live.
 */
data class VehicleData(
    val speedKmh: Double?,
    val fuelPercent: Double?,
    val batteryVoltage: Double?,
    val stm32Connected: Boolean,
    val stale: Boolean,
) {
    companion object {
        /** @throws IllegalArgumentException for anything that is not a well-formed vehicle_data object. */
        fun parse(bytes: ByteArray): VehicleData {
            val o = try {
                JSONObject(String(bytes, Charsets.UTF_8))
            } catch (e: Exception) {
                throw IllegalArgumentException("not JSON: ${e.message}")
            }
            if (o.optString("type") != "vehicle_data") throw IllegalArgumentException("not a vehicle_data message")
            fun num(key: String): Double? {
                if (!o.has(key) || o.isNull(key)) return null
                val d = o.optDouble(key, Double.NaN)
                return if (d.isNaN() || d.isInfinite()) null else d
            }
            val stale = o.optBoolean("stale", false)
            val connected = o.optBoolean("stm32_connected", !stale)
            val fuel = num("fuel_percent")?.coerceIn(0.0, 100.0)
            val volts = num("battery_voltage")
            val speed = num("speed_kmh")
            val live = !stale && connected
            return VehicleData(
                speedKmh = if (live) speed else null,
                fuelPercent = if (live) fuel else null,
                batteryVoltage = if (live) volts else null,
                stm32Connected = connected,
                stale = !live,
            )
        }
    }
}
