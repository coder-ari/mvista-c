package com.mvista.ui

import android.content.Context
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import com.mvista.nav.Place

/**
 * Screen 2: "Where would you like to go?" - search box, result list, GPS and dashboard status lines.
 * Never shows an endless spinner: busy state is explicit and every failure ends in a readable message.
 */
class DestinationView(
    context: Context,
    private val onSearch: (String) -> Unit,
    private val onChoose: (Place) -> Unit,
    private val onFixLocation: () -> Unit,
) : FrameLayout(context) {

    private val input = EditText(context)
    private val status = Ui.text(context, "", 14f, Ui.MUTED)
    private val gps = Ui.text(context, "", 12f, Ui.MUTED)
    private val dash = Ui.text(context, "", 12f, Ui.MUTED)
    private val spinner = ProgressBar(context).apply { isIndeterminate = true; visibility = View.GONE }
    private val results = Ui.vertical(context)
    private val fixButton = Ui.button(context, "Open location settings", false) { onFixLocation() }

    init {
        val c = context
        setBackgroundColor(Ui.BG)
        val col = Ui.vertical(c).apply { setPadding(Ui.dp(c, 24), Ui.dp(c, 56), Ui.dp(c, 24), Ui.dp(c, 16)) }
        col.addView(Ui.text(c, "Where would you like to go?", 26f, Ui.TEXT, true))
        input.apply {
            hint = "Search address or place"
            setHintTextColor(Ui.MUTED)
            setTextColor(Ui.TEXT)
            textSize = 17f
            setSingleLine(true)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_CAP_WORDS
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            background = Ui.rounded(Ui.PANEL, 14, c, Ui.MUTED)
            setPadding(Ui.dp(c, 16), Ui.dp(c, 14), Ui.dp(c, 16), Ui.dp(c, 14))
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEARCH) { submit(); true } else false
            }
        }
        col.addView(input, Ui.lp(-1, -2, 18, c))
        col.addView(Ui.button(c, "Search", true) { submit() }, Ui.lp(-1, -2, 10, c))
        val statusRow = LinearLayout(c).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        statusRow.addView(spinner, LinearLayout.LayoutParams(Ui.dp(c, 22), Ui.dp(c, 22)))
        status.setPadding(Ui.dp(c, 8), 0, 0, 0)
        statusRow.addView(status)
        col.addView(statusRow, Ui.lp(-1, -2, 14, c))
        col.addView(ScrollView(c).apply { addView(results) }, Ui.lp(-1, 0, 8, c, weight = 1f))
        fixButton.visibility = View.GONE
        col.addView(fixButton, Ui.lp(-1, -2, 4, c))
        col.addView(gps, Ui.lp(-1, -2, 6, c))
        col.addView(dash, Ui.lp(-1, -2, 2, c))
        addView(col, LayoutParams(-1, -1))
    }

    private fun submit() {
        val q = input.text.toString().trim()
        if (q.isEmpty()) { setStatus("Type a destination first", Ui.WARN, false); return }
        onSearch(q)
    }

    fun setStatus(message: String, color: Int = Ui.MUTED, busy: Boolean = false) {
        status.text = message
        status.setTextColor(color)
        spinner.visibility = if (busy) View.VISIBLE else View.GONE
    }

    fun showResults(places: List<Place>) {
        results.removeAllViews()
        for (p in places) {
            val row = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                background = Ui.rounded(Ui.PANEL, 12, context)
                setPadding(Ui.dp(context, 14), Ui.dp(context, 12), Ui.dp(context, 14), Ui.dp(context, 12))
                setOnClickListener { onChoose(p) }
            }
            row.addView(Ui.text(context, p.shortName, 16f, Ui.TEXT, true))
            row.addView(Ui.text(context, p.displayName, 12f, Ui.MUTED).apply { maxLines = 2 })
            results.addView(row, Ui.lp(-1, -2, 8, context))
        }
    }

    fun clearResults() = results.removeAllViews()

    fun setGpsStatus(text: String, color: Int, showSettingsButton: Boolean) {
        gps.text = text
        gps.setTextColor(color)
        fixButton.visibility = if (showSettingsButton) View.VISIBLE else View.GONE
    }

    fun setDashboardStatus(text: String, color: Int) {
        dash.text = text
        dash.setTextColor(color)
    }
}
