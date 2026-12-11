package com.mvista.nav

import com.mvista.bluetooth.NavStatus
import com.mvista.bluetooth.NavigationUpdate
import kotlin.math.abs

/**
 * Decides WHEN a navigation update is worth a BLE write. Pure Kotlin (clock and transport injected).
 *
 * - identical payloads are never re-sent (dedupe on the exact JSON),
 * - a changed instruction / icon / step / status is sent immediately,
 * - pure distance/ETA drift is sent at most once per [minIntervalMs] and only when it moved enough to be visible
 *   (10 m under 200 m, 25 m under 1 km, otherwise 100 m; remaining distance 100 m; ETA 1 min),
 * - when the link is not ready nothing is sent and the latest update is remembered; [onLinkReady] sends it,
 * - a write that was given up on re-arms the update so it is retried on the next [submit]/[flush].
 *
 * [send] must return false when the BLE link cannot take a write right now.
 */
class NavigationBleSender(
    private val clockMs: () -> Long,
    private val send: (String) -> Boolean,
    private val minIntervalMs: Long = 1_000L,
) {
    private var latest: NavigationUpdate? = null
    private var lastSentJson: String? = null
    private var lastSent: NavigationUpdate? = null
    private var lastSentAtMs = 0L
    private var dirty = false

    fun submit(update: NavigationUpdate) {
        latest = update
        dirty = true
        flush()
    }

    /** Send the latest update if the policy allows it. Call periodically (about 1 Hz) as well. */
    fun flush() {
        val u = latest ?: return
        if (!dirty) return
        val json = u.toJson()
        if (json == lastSentJson) { dirty = false; return }
        val now = clockMs()
        val prev = lastSent
        val urgent = prev == null || structuralChange(prev, u)
        if (!urgent) {
            if (now - lastSentAtMs < minIntervalMs) return
            if (!visibleDrift(prev!!, u)) return
        }
        if (send(json)) {
            lastSentJson = json
            lastSent = u
            lastSentAtMs = now
            dirty = false
        }
        // send() == false: link not ready; stay dirty, onLinkReady() will retry.
    }

    /** The BLE link just became READY (first time or after a reconnect): the Pi knows nothing yet, so re-send. */
    fun onLinkReady() {
        lastSentJson = null
        lastSent = null
        val u = latest
        if (u != null && u.status != NavStatus.IDLE) { dirty = true; flush() }
    }

    /** The BLE link dropped: forget what the Pi has seen. */
    fun onLinkLost() {
        lastSentJson = null
        lastSent = null
        if (latest != null) dirty = true
    }

    /** Result of an earlier [send]. A write that was abandoned must be retried even if the data did not change. */
    fun onDelivery(json: String, delivered: Boolean) {
        if (!delivered && json == lastSentJson) {
            lastSentJson = null
            lastSent = null
            dirty = true
        }
    }

    /** Navigation ended / cancelled: tell the Pi once, then forget the route. */
    fun stop() {
        latest = NavigationUpdate.idle()
        lastSentJson = null
        lastSent = null
        dirty = true
        flush()
        // if the link was down the Pi clears navigation on its own when the phone disconnects
        latest = null
        dirty = false
    }

    private fun structuralChange(a: NavigationUpdate, b: NavigationUpdate) =
        a.status != b.status || a.stepIndex != b.stepIndex || a.instruction != b.instruction ||
                a.icon != b.icon || a.roadName != b.roadName || a.destination != b.destination ||
                a.totalSteps != b.totalSteps

    private fun visibleDrift(a: NavigationUpdate, b: NavigationUpdate): Boolean {
        val d = b.distanceToManeuverM
        val threshold = if (d < 200) 10 else if (d < 1000) 25 else 100
        return abs(a.distanceToManeuverM - d) >= threshold ||
                abs(a.remainingDistanceM - b.remainingDistanceM) >= 100 ||
                a.etaMinutes != b.etaMinutes
    }
}
