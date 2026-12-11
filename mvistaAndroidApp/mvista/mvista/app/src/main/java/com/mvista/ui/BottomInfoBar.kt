package com.mvista.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import com.mvista.bluetooth.VehicleLink
import com.mvista.bluetooth.VehicleSnapshot
import com.mvista.bluetooth.NavigationUpdate
import com.mvista.bluetooth.NavStatus
import java.util.Locale

/** Horizontal level bar (fuel). */
private class LevelBar(context: Context) : View(context) {
    var fraction: Float = 0f
        set(v) { field = v.coerceIn(0f, 1f); invalidate() }
    var color: Int = Ui.OK
        set(v) { field = v; invalidate() }
    private val p = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onDraw(canvas: Canvas) {
        val r = height / 2f
        p.color = 0x33FFFFFF
        canvas.drawRoundRect(RectF(0f, 0f, width.toFloat(), height.toFloat()), r, r, p)
        if (fraction > 0f) {
            p.color = color
            canvas.drawRoundRect(RectF(0f, 0f, maxOf(height.toFloat(), width * fraction), height.toFloat()), r, r, p)
        }
    }
}

/**
 * Persistent dark, translucent, rounded bar at the bottom of the map screen with three sections:
 *   FUEL (icon, %, level bar) | BATTERY (icon, V) | TURN-BY-TURN (arrow, instruction, distance, road).
 * Fuel and battery come ONLY from the BLE vehicle notifications. Without live data they show "--" in grey with a
 * caption saying why (dashboard disconnected / waiting / data not live) - never an old value.
 */
class BottomInfoBar(context: Context) : FrameLayout(context) {
    private val fuelIcon = StatusIconView(context, "fuel")
    private val fuelValue = Ui.text(context, "--", 20f, Ui.MUTED, true)
    private val fuelBar = LevelBar(context)
    private val fuelCaption = Ui.text(context, "FUEL", 10f, Ui.MUTED)

    private val batIcon = StatusIconView(context, "battery")
    private val batValue = Ui.text(context, "--", 20f, Ui.MUTED, true)
    private val batCaption = Ui.text(context, "BATTERY", 10f, Ui.MUTED)

    private val arrow = ManeuverView(context)
    private val instruction = Ui.text(context, "No active route", 15f, Ui.TEXT, true)
    private val distance = Ui.text(context, "", 13f, Ui.ACCENT, true)
    private val road = Ui.text(context, "", 12f, Ui.MUTED)

    private val statusLine = Ui.text(context, "", 11f, Ui.WARN)

    init {
        val c = context
        background = Ui.rounded(0xE6121820.toInt(), 24, c, 0x33FFFFFF)
        elevation = Ui.dp(c, 10).toFloat()

        val column = Ui.vertical(c)
        val row = LinearLayout(c).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }

        // --- fuel
        val fuel = Ui.vertical(c).apply { gravity = Gravity.CENTER_HORIZONTAL }
        val fuelTop = LinearLayout(c).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        fuelTop.addView(fuelIcon, LinearLayout.LayoutParams(Ui.dp(c, 24), Ui.dp(c, 24)))
        fuelTop.addView(fuelValue, Ui.lp(-2, -2).apply { leftMargin = Ui.dp(c, 6) })
        fuel.addView(fuelTop)
        fuel.addView(fuelBar, Ui.lp(Ui.dp(c, 72), Ui.dp(c, 6), 6, c))
        fuel.addView(fuelCaption, Ui.lp(-2, -2, 2, c))
        row.addView(fuel, Ui.lp(0, -2, weight = 1.1f))
        row.addView(divider(c), Ui.lp(Ui.dp(c, 1), Ui.dp(c, 54)))

        // --- battery
        val bat = Ui.vertical(c).apply { gravity = Gravity.CENTER_HORIZONTAL }
        val batTop = LinearLayout(c).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        batTop.addView(batIcon, LinearLayout.LayoutParams(Ui.dp(c, 26), Ui.dp(c, 26)))
        batTop.addView(batValue, Ui.lp(-2, -2).apply { leftMargin = Ui.dp(c, 6) })
        bat.addView(batTop)
        bat.addView(batCaption, Ui.lp(-2, -2, 8, c))
        row.addView(bat, Ui.lp(0, -2, weight = 1f))
        row.addView(divider(c), Ui.lp(Ui.dp(c, 1), Ui.dp(c, 54)))

        // --- turn-by-turn
        val turn = LinearLayout(c).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        turn.addView(arrow, LinearLayout.LayoutParams(Ui.dp(c, 44), Ui.dp(c, 44)))
        val turnText = Ui.vertical(c).apply { setPadding(Ui.dp(c, 8), 0, 0, 0) }
        instruction.maxLines = 2
        instruction.ellipsize = android.text.TextUtils.TruncateAt.END
        road.maxLines = 1
        road.ellipsize = android.text.TextUtils.TruncateAt.END
        turnText.addView(instruction)
        turnText.addView(distance)
        turnText.addView(road)
        turn.addView(turnText, Ui.lp(0, -2, weight = 1f))
        row.addView(turn, Ui.lp(0, -2, weight = 2.2f))

        column.addView(row, Ui.lp(-1, -2))
        statusLine.gravity = Gravity.CENTER
        column.addView(statusLine, Ui.lp(-1, -2, 4, c))
        statusLine.visibility = View.GONE
        column.setPadding(Ui.dp(c, 14), Ui.dp(c, 12), Ui.dp(c, 14), Ui.dp(c, 12))
        addView(column, LayoutParams(-1, -2))
    }

    private fun divider(c: Context) = View(c).apply { setBackgroundColor(0x33FFFFFF) }

    /** @param bleLinkText optional extra line (e.g. "Dashboard disconnected - reconnecting..."). */
    fun showVehicle(s: VehicleSnapshot, bleLinkText: String?) {
        val live = s.link == VehicleLink.LIVE
        val fuel = s.fuelPercent
        val volts = s.batteryVoltage
        if (live && fuel != null) {
            fuelValue.text = String.format(Locale.US, "%d%%", Math.round(fuel).toInt())
            fuelValue.setTextColor(Ui.TEXT)
            fuelBar.fraction = (fuel / 100.0).toFloat()
            fuelBar.color = if (fuel < 15) Ui.ERR else if (fuel < 30) Ui.WARN else Ui.OK
            fuelIcon.tint = Ui.TEXT
            fuelCaption.text = "FUEL"
        } else {
            fuelValue.text = "--"
            fuelValue.setTextColor(Ui.MUTED)
            fuelBar.fraction = 0f
            fuelIcon.tint = Ui.MUTED
            fuelCaption.text = captionFor(s.link)
        }
        if (live && volts != null) {
            batValue.text = String.format(Locale.US, "%.1f V", volts)
            batValue.setTextColor(if (volts < 11.8) Ui.ERR else if (volts < 12.2) Ui.WARN else Ui.TEXT)
            batIcon.tint = Ui.TEXT
            batCaption.text = "BATTERY"
        } else {
            batValue.text = "--"
            batValue.setTextColor(Ui.MUTED)
            batIcon.tint = Ui.MUTED
            batCaption.text = captionFor(s.link)
        }
        statusLine.text = bleLinkText ?: ""
        statusLine.visibility = if (bleLinkText.isNullOrEmpty()) View.GONE else View.VISIBLE
    }

    private fun captionFor(l: VehicleLink) = when (l) {
        VehicleLink.DISCONNECTED -> "NO DASHBOARD"
        VehicleLink.WAITING -> "WAITING…"
        VehicleLink.STALE -> "NO LIVE DATA"
        VehicleLink.LIVE -> ""
    }

    /** @param u null = no route active. */
    fun showTurn(u: NavigationUpdate?) {
        if (u == null || u.status == NavStatus.IDLE) {
            arrow.icon = "none"
            arrow.tint = Ui.MUTED
            instruction.text = "No active route"
            distance.text = ""
            road.text = ""
            return
        }
        arrow.tint = Ui.TEXT
        arrow.icon = u.icon
        instruction.text = u.instruction
        distance.text = if (u.status == NavStatus.ARRIVED) "" else formatDistance(u.distanceToManeuverM)
        road.text = if (u.roadName.isEmpty()) "" else u.roadName
    }

    companion object {
        fun formatDistance(m: Int): String =
            if (m < 1000) "In ${(Math.round(m / 10.0) * 10).toInt().coerceAtLeast(0)} m"
            else String.format(Locale.US, "In %.1f km", m / 1000.0)
    }
}
