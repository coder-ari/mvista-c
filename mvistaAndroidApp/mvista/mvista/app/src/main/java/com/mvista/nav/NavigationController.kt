package com.mvista.nav

import com.mvista.bluetooth.MvistaProtocol
import com.mvista.bluetooth.NavStatus
import com.mvista.bluetooth.NavigationUpdate
import kotlin.math.ceil
import kotlin.math.min

/**
 * Turn-by-turn progress along an OSRM [route].
 *
 * OSRM semantics: steps[i].location is where step i's maneuver happens, steps[i].distance is the length of the
 * step that STARTS there. steps[0] is "depart"; the last step is "arrive". While driving, the "target" step is the
 * next maneuver still ahead of the rider.
 *
 * The target only ever moves forward (GPS jitter cannot rewind guidance). Pure Kotlin: no Android classes.
 */
class NavigationController(
    private val route: Route,
    private val destinationName: String,
    private val maneuverReachedM: Double = 25.0,
    private val arrivalM: Double = 30.0,
) {
    private val steps = route.steps
    private val lastIndex = steps.size - 1

    /** Index of the next maneuver (>= 1 when the route has more than one step). */
    var targetIndex: Int = if (steps.size > 1) 1 else 0
        private set

    var arrived: Boolean = false
        private set

    /** Guidance for the very start of the route (before any GPS fix inside the route is processed). */
    fun initial(): NavigationUpdate {
        val dist = if (targetIndex > 0) steps[0].distanceM else steps[lastIndex].distanceM
        return build(dist, remainingTo(dist), false)
    }

    /** Guidance for the rider currently at ([lat], [lon]). */
    fun update(lat: Double, lon: Double): NavigationUpdate {
        if (!arrived) {
            while (targetIndex < lastIndex &&
                Geo.distanceM(lat, lon, steps[targetIndex].location.lat, steps[targetIndex].location.lon) <= maneuverReachedM) {
                targetIndex++
            }
        }
        val toTarget = Geo.distanceM(lat, lon, steps[targetIndex].location.lat, steps[targetIndex].location.lon)
        if (targetIndex == lastIndex && toTarget <= arrivalM) arrived = true
        return build(toTarget, remainingTo(toTarget), arrived)
    }

    private fun remainingTo(distToTarget: Double): Pair<Double, Double> {
        var dist = distToTarget
        var secs = 0.0
        if (targetIndex > 0) {
            val prev = steps[targetIndex - 1]
            val frac = if (prev.distanceM > 0) min(1.0, distToTarget / prev.distanceM) else 1.0
            secs += prev.durationS * frac
        }
        for (i in targetIndex until steps.size) {
            dist += steps[i].distanceM
            secs += steps[i].durationS
        }
        return Pair(dist, secs)
    }

    private fun build(distToTarget: Double, remaining: Pair<Double, Double>, arrived: Boolean): NavigationUpdate {
        val step = steps[targetIndex]
        if (arrived) {
            return NavigationUpdate(
                NavStatus.ARRIVED, "You have arrived", "arrive", "", "none", step.roadName,
                0, 0, 0, targetIndex, steps.size, destinationName,
            )
        }
        val isLast = targetIndex == lastIndex
        return NavigationUpdate(
            status = NavStatus.ACTIVE,
            instruction = MvistaProtocol.instructionFor(step.type, step.modifier, step.roadName),
            maneuverType = step.type,
            modifier = step.modifier,
            icon = MvistaProtocol.iconFor(step.type, step.modifier),
            roadName = step.roadName,
            distanceToManeuverM = distToTarget.toInt(),
            remainingDistanceM = (if (isLast) distToTarget else remaining.first).toInt(),
            etaMinutes = ceil(remaining.second / 60.0).toInt().coerceAtLeast(1),
            stepIndex = targetIndex,
            totalSteps = steps.size,
            destination = destinationName,
        )
    }
}
