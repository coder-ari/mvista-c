package com.mvista.ui

import android.content.Context
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import com.mvista.bluetooth.GattClient

/**
 * Screen 1: find and connect to the MVistaPi dashboard.
 * Shows scan results (only MVista devices), live connection progress (connect -> MTU -> services -> subscribe),
 * and clear errors with retry. The Activity moves on only when GattClient reports READY.
 */
class ConnectView(
    context: Context,
    private val onScan: () -> Unit,
    private val onSelect: (address: String, name: String) -> Unit,
    private val onSkip: () -> Unit,
) : FrameLayout(context) {

    private val title = Ui.text(context, "MVISTA", 34f, Ui.ACCENT, true)
    private val subtitle = Ui.text(context, "Connect to your motorcycle dashboard", 16f, Ui.TEXT)
    private val status = Ui.text(context, "", 15f, Ui.MUTED)
    private val spinner = ProgressBar(context).apply { isIndeterminate = true }
    private val list = Ui.vertical(context)
    private val scanButton = Ui.button(context, "Scan again", true) { onScan() }
    private val hint = Ui.text(
        context,
        "Switch on the dashboard. It shows up here as \"MVistaPi\".",
        13f, Ui.MUTED
    )
    private val steps = listOf("Connected", "Link speed (MTU)", "Dashboard service", "Vehicle data subscription")
        .map { Ui.text(context, "○  $it", 13f, Ui.MUTED) }
    private val rows = HashMap<String, TextView>()

    init {
        val c = context
        setBackgroundColor(Ui.BG)
        val col = Ui.vertical(c).apply {
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(Ui.dp(c, 24), Ui.dp(c, 56), Ui.dp(c, 24), Ui.dp(c, 24))
        }
        col.addView(title)
        col.addView(subtitle, Ui.lp(-2, -2, 6, c))
        col.addView(spinner, Ui.lp(Ui.dp(c, 40), Ui.dp(c, 40), 28, c))
        status.gravity = Gravity.CENTER
        col.addView(status, Ui.lp(-1, -2, 12, c))
        val stepBox = Ui.vertical(c).apply {
            background = Ui.rounded(Ui.PANEL, 14, c)
            setPadding(Ui.dp(c, 16), Ui.dp(c, 12), Ui.dp(c, 16), Ui.dp(c, 12))
        }
        steps.forEach { stepBox.addView(it, Ui.lp(-2, -2, 4, c)) }
        stepBox.visibility = View.GONE
        stepBox.tag = "steps"
        col.addView(stepBox, Ui.lp(-1, -2, 16, c))
        col.addView(ScrollView(c).apply { addView(list) }, Ui.lp(-1, 0, 16, c, weight = 1f))
        hint.gravity = Gravity.CENTER
        col.addView(hint, Ui.lp(-1, -2, 8, c))
        col.addView(scanButton, Ui.lp(-1, -2, 12, c))
        col.addView(Ui.button(c, "Continue without dashboard", false) { onSkip() }, Ui.lp(-1, -2, 8, c))
        addView(col, LayoutParams(-1, -1))
        showScanning()
    }

    private val stepBox: View get() = findViewWithTag("steps")

    fun showScanning() {
        list.removeAllViews(); rows.clear()
        spinner.visibility = View.VISIBLE
        status.text = "Scanning for MVistaPi…"
        status.setTextColor(Ui.MUTED)
        stepBox.visibility = View.GONE
        scanButton.visibility = View.GONE
        hint.visibility = View.VISIBLE
    }

    fun showDevice(name: String, address: String, rssi: Int) {
        val label = "$name\n$address  •  $rssi dBm"
        val existing = rows[address]
        if (existing != null) { existing.text = label; return }
        val row = Ui.text(context, label, 15f, Ui.TEXT).apply {
            background = Ui.rounded(Ui.PANEL, 14, context, Ui.ACCENT)
            setPadding(Ui.dp(context, 16), Ui.dp(context, 14), Ui.dp(context, 16), Ui.dp(context, 14))
            setOnClickListener { onSelect(address, name) }
        }
        rows[address] = row
        list.addView(row, Ui.lp(-1, -2, 8, context))
        status.text = "Tap MVistaPi to connect"
        status.setTextColor(Ui.TEXT)
    }

    fun showScanStopped(foundAny: Boolean) {
        spinner.visibility = View.GONE
        scanButton.visibility = View.VISIBLE
        if (!foundAny) {
            status.text = "No dashboard found. Is the Raspberry Pi powered and advertising?"
            status.setTextColor(Ui.WARN)
        }
    }

    fun showError(message: String) {
        spinner.visibility = View.GONE
        status.text = message
        status.setTextColor(Ui.ERR)
        scanButton.visibility = View.VISIBLE
        stepBox.visibility = View.GONE
    }

    /** Live progress while GattClient walks through connect -> MTU -> discovery -> subscription. */
    fun showLinkState(state: GattClient.State, detail: String) {
        list.removeAllViews(); rows.clear()
        hint.visibility = View.GONE
        stepBox.visibility = View.VISIBLE
        spinner.visibility = if (state == GattClient.State.READY || state == GattClient.State.FAILED) View.GONE else View.VISIBLE
        status.text = detail
        status.setTextColor(when (state) {
            GattClient.State.READY -> Ui.OK
            GattClient.State.FAILED -> Ui.ERR
            GattClient.State.RECONNECTING -> Ui.WARN
            else -> Ui.TEXT
        })
        val done = when (state) {
            GattClient.State.NEGOTIATING -> 1
            GattClient.State.DISCOVERING -> 2
            GattClient.State.SUBSCRIBING -> 3
            GattClient.State.READY -> 4
            else -> 0
        }
        val names = listOf("Connected", "Link speed (MTU)", "Dashboard service", "Vehicle data subscription")
        steps.forEachIndexed { i, t ->
            val mark = if (i < done) "✓" else if (i == done && state != GattClient.State.READY) "…" else "○"
            t.text = "$mark  ${names[i]}"
            t.setTextColor(if (i < done) Ui.OK else if (i == done) Ui.TEXT else Ui.MUTED)
        }
        scanButton.visibility = if (state == GattClient.State.FAILED || state == GattClient.State.RECONNECTING) View.VISIBLE else View.GONE
    }
}
