package com.mvista.nav

import org.json.JSONArray
import org.json.JSONObject
import java.net.URLEncoder

data class Place(val lat: Double, val lon: Double, val displayName: String) {
    /** First comma-separated part: "City Hall, Main Street, Springfield, ..." -> "City Hall". */
    val shortName: String get() = displayName.substringBefore(',').trim().ifEmpty { displayName }
}

/** One OSRM step. [location] is where this step's maneuver happens (= where the step STARTS). */
data class RouteStep(
    val type: String,
    val modifier: String,
    val roadName: String,
    val distanceM: Double,
    val durationS: Double,
    val location: GeoPoint,
)

data class Route(
    val points: List<GeoPoint>,
    val steps: List<RouteStep>,
    val distanceM: Double,
    val durationS: Double,
)

/** URL building + JSON parsing for Nominatim (geocoding) and OSRM (routing). No networking here. */
object RoutePlanner {
    fun searchUrl(query: String, limit: Int = 5): String =
        "https://nominatim.openstreetmap.org/search?q=${URLEncoder.encode(query, "UTF-8")}&format=jsonv2&limit=$limit"

    fun routeUrl(fromLat: Double, fromLon: Double, toLat: Double, toLon: Double): String =
        "https://router.project-osrm.org/route/v1/driving/$fromLon,$fromLat;$toLon,$toLat" +
                "?overview=full&geometries=geojson&steps=true"

    fun parsePlaces(json: String): List<Place> {
        val arr = JSONArray(json)
        val out = ArrayList<Place>()
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            // Nominatim returns lat/lon as strings; getDouble accepts both.
            val lat = o.optDouble("lat", Double.NaN)
            val lon = o.optDouble("lon", Double.NaN)
            if (lat.isNaN() || lon.isNaN()) continue
            out.add(Place(lat, lon, o.optString("display_name", "").ifEmpty { o.optString("name", "Destination") }))
        }
        return out
    }

    /** @throws IllegalArgumentException when OSRM found no usable route. */
    fun parseRoute(json: String): Route {
        val root = JSONObject(json)
        if (root.optString("code", "Ok") != "Ok") {
            throw IllegalArgumentException(root.optString("message", "No route found"))
        }
        val routes = root.optJSONArray("routes")
        if (routes == null || routes.length() == 0) throw IllegalArgumentException("No route found")
        val route = routes.getJSONObject(0)

        val coords = route.getJSONObject("geometry").getJSONArray("coordinates")
        val points = ArrayList<GeoPoint>(coords.length())
        for (i in 0 until coords.length()) {
            val c = coords.getJSONArray(i)
            points.add(GeoPoint(c.getDouble(1), c.getDouble(0)))        // GeoJSON is [lon, lat]
        }
        if (points.size < 2) throw IllegalArgumentException("Route has no geometry")

        val steps = ArrayList<RouteStep>()
        val legs = route.optJSONArray("legs")
        if (legs != null) {
            for (l in 0 until legs.length()) {
                val jsonSteps = legs.getJSONObject(l).optJSONArray("steps") ?: continue
                for (i in 0 until jsonSteps.length()) {
                    val s = jsonSteps.getJSONObject(i)
                    val m = s.getJSONObject("maneuver")
                    val loc = m.getJSONArray("location")
                    steps.add(
                        RouteStep(
                            type = m.optString("type", "continue"),
                            modifier = m.optString("modifier", ""),
                            roadName = s.optString("name", ""),
                            distanceM = s.optDouble("distance", 0.0),
                            durationS = s.optDouble("duration", 0.0),
                            location = GeoPoint(loc.getDouble(1), loc.getDouble(0)),
                        )
                    )
                }
            }
        }
        if (steps.isEmpty()) throw IllegalArgumentException("Route has no instructions")
        return Route(points, steps, route.optDouble("distance", 0.0), route.optDouble("duration", 0.0))
    }
}
