package com.mvista

import com.mvista.bluetooth.NavStatus
import com.mvista.bluetooth.NavigationUpdate
import com.mvista.bluetooth.VehicleData
import com.mvista.bluetooth.VehicleDataTracker
import com.mvista.bluetooth.VehicleLink
import com.mvista.nav.LocationSelector
import com.mvista.nav.NavigationBleSender
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SenderTrackerSelectorTest {
    private fun nav(dist: Int = 500, step: Int = 1, instr: String = "Turn right", remaining: Int = 3000, eta: Int = 10,
                    status: NavStatus = NavStatus.ACTIVE) =
        NavigationUpdate(status, instr, "turn", "right", "right", "Park Street", dist, remaining, eta, step, 5, "City Hall")

    private class Rig(var linkReady: Boolean = true) {
        var now = 0L
        val sent = ArrayList<String>()
        val sender = NavigationBleSender({ now }, { json -> if (linkReady) { sent.add(json); true } else false })
    }

    @Test fun firstUpdateIsSentImmediately() {
        val r = Rig(); r.sender.submit(nav()); assertEquals(1, r.sent.size)
    }

    @Test fun identicalPayloadIsNeverResent() {
        val r = Rig(); r.sender.submit(nav()); r.now += 5000; r.sender.submit(nav()); r.sender.flush()
        assertEquals(1, r.sent.size)
    }

    @Test fun distanceDriftIsThrottledAndThresholded() {
        val r = Rig(); r.sender.submit(nav(dist = 500))
        r.now += 300; r.sender.submit(nav(dist = 450)); assertEquals("rate limit", 1, r.sent.size)
        r.now += 1000; r.sender.flush(); assertEquals("after the interval", 2, r.sent.size)
        r.now += 2000; r.sender.submit(nav(dist = 448)); assertEquals("moved 2 m only", 2, r.sent.size)
    }

    @Test fun maneuverChangeBypassesTheRateLimit() {
        val r = Rig(); r.sender.submit(nav(step = 1))
        r.now += 50; r.sender.submit(nav(step = 2, instr = "Turn left")); assertEquals(2, r.sent.size)
    }

    @Test fun arrivalIsImmediate() {
        val r = Rig(); r.sender.submit(nav(dist = 40))
        r.now += 10; r.sender.submit(nav(dist = 0, status = NavStatus.ARRIVED, instr = "You have arrived")); assertEquals(2, r.sent.size)
    }

    @Test fun nothingIsSentWhileTheLinkIsDownThenTheLatestIsSentOnReady() {
        val r = Rig(linkReady = false)
        r.sender.submit(nav(dist = 900)); r.now += 2000; r.sender.submit(nav(dist = 300, step = 2))
        assertTrue(r.sent.isEmpty())
        r.linkReady = true; r.sender.onLinkReady()
        assertEquals(1, r.sent.size)
        assertTrue(r.sent[0].contains("\"distance_to_maneuver_m\":300"))     // only the newest, not a backlog
    }

    @Test fun reconnectResendsEvenIfNothingChanged() {
        val r = Rig(); r.sender.submit(nav()); r.sender.onLinkLost(); r.sender.onLinkReady()
        assertEquals(2, r.sent.size)
    }

    @Test fun abandonedWriteIsRetried() {
        val r = Rig(); r.sender.submit(nav())
        r.sender.onDelivery(r.sent[0], false)
        r.now += 1500; r.sender.flush()
        assertEquals(2, r.sent.size)
    }

    @Test fun stopSendsIdleOnceAndForgetsTheRoute() {
        val r = Rig(); r.sender.submit(nav()); r.sender.stop()
        assertTrue(r.sent.last().contains("\"status\":\"idle\""))
        val n = r.sent.size; r.sender.flush(); r.sender.onLinkReady()
        assertEquals(n, r.sent.size)
    }

    // ---- vehicle data tracker
    private fun live(fuel: Double = 80.0, volts: Double = 13.8) = VehicleData(51.0, fuel, volts, true, false)

    @Test fun trackerNeverShowsValuesWithoutALiveLink() {
        val t = VehicleDataTracker(6000)
        assertEquals(VehicleLink.DISCONNECTED, t.snapshot(0).link)
        t.onData(live(), 0)                                  // data before READY is ignored
        t.onLinkReady(true)
        assertEquals(VehicleLink.WAITING, t.snapshot(1).link)
        t.onData(live(), 10)
        val s = t.snapshot(20)
        assertEquals(VehicleLink.LIVE, s.link); assertEquals(80.0, s.fuelPercent!!, 0.0); assertEquals(13.8, s.batteryVoltage!!, 0.0)
    }

    @Test fun trackerGoesStaleOnSilenceAndOnPiStaleFlag() {
        val t = VehicleDataTracker(6000); t.onLinkReady(true); t.onData(live(), 0)
        assertEquals(VehicleLink.LIVE, t.snapshot(5999).link)
        val s = t.snapshot(6001); assertEquals(VehicleLink.STALE, s.link); assertNull(s.fuelPercent)
        t.onData(VehicleData(null, null, null, false, true), 7000)
        assertEquals(VehicleLink.STALE, t.snapshot(7001).link)
        t.onData(live(), 8000); assertEquals(VehicleLink.LIVE, t.snapshot(8001).link)
    }

    @Test fun trackerForgetsEverythingWhenTheLinkDrops() {
        val t = VehicleDataTracker(); t.onLinkReady(true); t.onData(live(), 0); t.onLinkReady(false)
        val s = t.snapshot(1); assertEquals(VehicleLink.DISCONNECTED, s.link); assertNull(s.fuelPercent)
        t.onLinkReady(true); assertEquals(VehicleLink.WAITING, t.snapshot(2).link)   // old value not resurrected
    }

    // ---- location selection
    @Test fun selectorPrefersAccurateAndFreshFixes() {
        assertTrue(LocationSelector.isBetter(1000, 30f, null, null))
        assertTrue(LocationSelector.isBetter(2000, 5f, 1000, 800f))          // GPS beats a coarse network fix
        assertFalse(LocationSelector.isBetter(2000, 800f, 1000, 5f))         // ...but not the other way round
        assertTrue(LocationSelector.isBetter(60_000, 800f, 1000, 5f))        // unless the good one is too old
        assertFalse(LocationSelector.isBetter(0, 5f, 100_000, 50f))          // an ancient fix never replaces a current one
    }
}
