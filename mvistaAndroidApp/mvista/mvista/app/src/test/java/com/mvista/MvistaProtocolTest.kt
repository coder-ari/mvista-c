package com.mvista

import com.mvista.bluetooth.MvistaProtocol
import com.mvista.bluetooth.NavStatus
import com.mvista.bluetooth.NavigationUpdate
import com.mvista.bluetooth.VehicleData
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class MvistaProtocolTest {
    @Test fun uuidsAreTheOnesTheDashboardAdvertises() {
        assertEquals("12345678-1234-5678-1234-56789abcdef0", MvistaProtocol.SERVICE_UUID.toString())
        assertEquals("12345678-1234-5678-1234-56789abcdef1", MvistaProtocol.NAVIGATION_UUID.toString())
        assertEquals("12345678-1234-5678-1234-56789abcdef2", MvistaProtocol.VEHICLE_UUID.toString())
    }

    // The same table is asserted in tests/python/test_ble_protocol.py (IconTests.test_table) on the Pi side.
    @Test fun iconTableMatchesThePi() {
        val cases = listOf(
            Triple("turn", "left", "left"), Triple("turn", "sharp left", "left"), Triple("turn", "slight left", "slight-left"),
            Triple("turn", "right", "right"), Triple("turn", "sharp right", "right"), Triple("turn", "slight right", "slight-right"),
            Triple("turn", "straight", "straight"), Triple("turn", "uturn", "uturn"), Triple("continue", "straight", "straight"),
            Triple("depart", "right", "straight"), Triple("arrive", "left", "none"), Triple("new name", "", "straight"),
            Triple("roundabout", "right", "right"), Triple("end of road", "left", "left"), Triple("fork", "slight right", "slight-right"),
            Triple("", "", "straight"), Triple("turn", "LEFT", "left"),
        )
        for ((t, m, icon) in cases) assertEquals("$t/$m", icon, MvistaProtocol.iconFor(t, m))
        assertEquals("straight", MvistaProtocol.iconFor(null, null))
    }

    private fun sample(instruction: String = "Turn right", road: String = "Park Street") = NavigationUpdate(
        NavStatus.ACTIVE, instruction, "turn", "right", "right", road, 250, 4800, 12, 2, 8, "City Hall")

    @Test fun navigationJsonHasEveryFieldTheDashboardReads() {
        val o = JSONObject(sample().toJson())
        assertEquals("navigation", o.getString("type"))
        assertEquals("active", o.getString("status"))
        assertEquals("Turn right", o.getString("instruction"))
        assertEquals("right", o.getString("icon"))
        assertEquals("Park Street", o.getString("road_name"))
        assertEquals(250, o.getInt("distance_to_maneuver_m"))
        assertEquals(4800, o.getInt("remaining_distance_m"))
        assertEquals(12, o.getInt("eta_minutes"))
        assertEquals(2, o.getInt("step_index"))
        assertEquals(8, o.getInt("total_steps"))
        assertEquals("City Hall", o.getString("destination"))
    }

    @Test fun navigationJsonIsCompactAndSmallEvenForHugeText() {
        val long = "x".repeat(500)
        val json = sample(long, long).toJson()
        assertFalse(json.contains(" \"") || json.contains("\n"))
        assertTrue("size ${json.toByteArray().size}", json.toByteArray(Charsets.UTF_8).size <= MvistaProtocol.MAX_NAV_BYTES)
        assertEquals(MvistaProtocol.MAX_TEXT_CHARS, JSONObject(json).getString("instruction").length)
    }

    @Test fun clipNeverSplitsASurrogatePairAndDropsControlChars() {
        val s = "a".repeat(59) + "😀"          // 59 chars + one emoji (2 UTF-16 units) = 61
        val c = MvistaProtocol.clip(s)
        assertEquals(59, c.length)
        assertEquals("ab", MvistaProtocol.clip("a\u0000b\n"))
    }

    @Test fun unknownIconFallsBackToStraight() {
        assertEquals("straight", JSONObject(sample().copy(icon = "teleport").toJson()).getString("icon"))
    }

    @Test fun idleIsJustTypeAndStatus() {
        val o = JSONObject(NavigationUpdate.idle().toJson())
        assertEquals("idle", o.getString("status"))
        assertEquals(2, o.length())
    }

    @Test fun instructionsAreReadable() {
        assertEquals("Turn left", MvistaProtocol.instructionFor("turn", "left", "Main St"))
        assertEquals("Bear right", MvistaProtocol.instructionFor("turn", "slight right", ""))
        assertEquals("Make a U-turn", MvistaProtocol.instructionFor("turn", "uturn", ""))
        assertEquals("You have arrived", MvistaProtocol.instructionFor("arrive", "", ""))
        assertEquals("Take the roundabout", MvistaProtocol.instructionFor("roundabout", "right", ""))
    }

    @Test fun parsesLiveVehicleData() {
        val d = VehicleData.parse(
            """{"type":"vehicle_data","speed_kmh":51.0,"fuel_percent":80.0,"battery_voltage":13.8,"stm32_connected":true,"stale":false}""".toByteArray())
        assertEquals(80.0, d.fuelPercent!!, 0.0)
        assertEquals(13.8, d.batteryVoltage!!, 0.0)
        assertEquals(51.0, d.speedKmh!!, 0.0)
        assertFalse(d.stale)
    }

    @Test fun staleVehicleDataNeverExposesValues() {
        val d = VehicleData.parse("""{"type":"vehicle_data","stm32_connected":false,"stale":true}""".toByteArray())
        assertTrue(d.stale); assertNull(d.fuelPercent); assertNull(d.batteryVoltage)
        // even if a buggy sender included values next to stale=true they must not be treated as live
        val e = VehicleData.parse("""{"type":"vehicle_data","fuel_percent":50,"battery_voltage":12,"stale":true}""".toByteArray())
        assertTrue(e.stale); assertNull(e.fuelPercent)
    }

    @Test fun fuelIsClampedAndGarbageIsRejected() {
        assertEquals(100.0, VehicleData.parse("""{"type":"vehicle_data","fuel_percent":180,"battery_voltage":13,"stale":false}""".toByteArray()).fuelPercent!!, 0.0)
        for (bad in listOf("not json", """{"type":"navigation"}""", "[]", "")) {
            try { VehicleData.parse(bad.toByteArray()); fail("accepted: $bad") } catch (e: IllegalArgumentException) { /* expected */ }
        }
    }
}
