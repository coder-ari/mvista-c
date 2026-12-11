package com.mvista.nav

/**
 * Chooses between fixes from several providers (GPS + network). Pure Kotlin so it is unit-testable.
 * Rule of thumb from the Android location docs: take the newer fix unless it is much less accurate and only slightly newer.
 */
object LocationSelector {
    private const val SIGNIFICANTLY_NEWER_MS = 20_000L
    private const val MAX_ACCURACY_LOSS_M = 200f

    fun isBetter(newTimeMs: Long, newAccuracyM: Float, curTimeMs: Long?, curAccuracyM: Float?): Boolean {
        if (curTimeMs == null || curAccuracyM == null) return true
        val dt = newTimeMs - curTimeMs
        if (dt > SIGNIFICANTLY_NEWER_MS) return true            // the old fix is too old to trust
        if (dt < -SIGNIFICANTLY_NEWER_MS) return false          // the new one is ancient
        val worse = newAccuracyM - curAccuracyM
        return when {
            worse < 0f -> true                                  // more accurate
            dt > 0 && worse == 0f -> true                       // newer, same accuracy
            dt > 0 && worse <= MAX_ACCURACY_LOSS_M && newAccuracyM <= curAccuracyM * 2 + 50 -> true   // newer, a bit worse
            else -> false
        }
    }
}
