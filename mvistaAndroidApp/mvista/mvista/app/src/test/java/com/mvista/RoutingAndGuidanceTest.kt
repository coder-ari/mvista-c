package com.mvista

import com.mvista.bluetooth.NavStatus
import com.mvista.nav.Geo
import com.mvista.nav.NavigationController
import com.mvista.nav.RoutePlanner
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class RoutingAndGuidanceTest {
    // A tiny OSRM-shaped response: depart north on Main St, turn right at (0.010, 0) onto Park St, arrive at (0.010, 0.010).
    private val osrm = """
    {"code":"Ok","routes":[{"distance":2230.0,"duration":260.0,
      "geometry":{"type":"LineString","coordinates":[[0.0,0.0],[0.0,0.010],[0.010,0.010]]},
      "legs":[{"steps":[
        {"distance":1112.0,"duration":120.0,"name":"Main Street","maneuver":{"type":"depart","location":[0.0,0.0]}},
        {"distance":1118.0,"duration":140.0,"name":"Park Street","maneuver":{"type":"turn","modifier":"right","location":[0.0,0.010]}},
        {"distance":0.0,"duration":0.0,"name":"Park Street","maneuver":{"type":"arrive","location":[0.010,0.010]}}
      ]}]}]}""".trimIndent()

    @Test fun parsesRouteAndSteps() {
        val r = RoutePlanner.parseRoute(osrm)
        assertEquals(3, r.points.size)
        assertEquals(0.010, r.points[1].lat, 1e-9)          // GeoJSON [lon,lat] -> lat is the 2nd number
        assertEquals(3, r.steps.size)
        assertEquals("turn", r.steps[1].type)
        assertEquals("right", r.steps[1].modifier)
        assertEquals(0.010, r.steps[1].location.lat, 1e-9)
    }

    @Test fun routeErrorsAreExplained() {
        for (bad in listOf("""{"code":"NoRoute","message":"Impossible route"}""", """{"code":"Ok","routes":[]}""")) {
            try { RoutePlanner.parseRoute(bad); fail() } catch (e: IllegalArgumentException) { assertTrue(e.message!!.isNotEmpty()) }
        }
    }

    @Test fun parsesNominatimStringCoordinates() {
        val p = RoutePlanner.parsePlaces("""[{"lat":"12.9716","lon":"77.5946","display_name":"Bengaluru, Karnataka, India"},{"lat":"x"}]""")
        assertEquals(1, p.size)
        assertEquals(12.9716, p[0].lat, 1e-9)
        assertEquals("Bengaluru", p[0].shortName)
    }

    @Test fun urlsKeepLonLatOrderForOsrm() {
        assertTrue(RoutePlanner.routeUrl(10.0, 20.0, 11.0, 21.0).contains("/driving/20.0,10.0;21.0,11.0?"))
        assertTrue(RoutePlanner.searchUrl("a b&c").contains("q=a+b%26c"))
    }

    @Test fun haversineIsAboutRight() {
        assertEquals(1112.0, Geo.distanceM(0.0, 0.0, 0.010, 0.0), 5.0)
    }

    @Test fun guidanceWalksThroughTheRoute() {
        val c = NavigationController(RoutePlanner.parseRoute(osrm), "City Hall")
        val start = c.initial()
        assertEquals("right", start.icon); assertEquals("Turn right", start.instruction); assertEquals("Park Street", start.roadName)
        assertEquals(1112, start.distanceToManeuverM)

        val mid = c.update(0.005, 0.0)                       // halfway to the turn
        assertEquals(1, mid.stepIndex)
        assertEquals(556.0, mid.distanceToManeuverM.toDouble(), 10.0)
        assertTrue(mid.remainingDistanceM in 1600..1700)
        assertTrue(mid.etaMinutes in 3..5)

        val afterTurn = c.update(0.0099, 0.0)                // within 25 m of the turn point -> next target = arrival
        assertEquals(2, afterTurn.stepIndex)
        assertEquals("none", afterTurn.icon)
        assertEquals(NavStatus.ACTIVE, afterTurn.status)

        val done = c.update(0.010, 0.0099)                   // ~11 m from the end
        assertEquals(NavStatus.ARRIVED, done.status)
        assertEquals("You have arrived", done.instruction)
        assertEquals("City Hall", done.destination)
    }

    @Test fun guidanceNeverGoesBackwards() {
        val c = NavigationController(RoutePlanner.parseRoute(osrm), "X")
        c.update(0.0099, 0.0)
        assertEquals(2, c.targetIndex)
        c.update(0.0, 0.0)                                   // GPS jumps back to the start
        assertEquals(2, c.targetIndex)
    }
}
