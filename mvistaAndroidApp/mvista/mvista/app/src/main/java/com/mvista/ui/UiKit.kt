package com.mvista.ui

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView

/** Small helpers shared by the programmatic screens. */
object Ui {
    const val BG = 0xFF0B0F14.toInt()
    const val PANEL = 0xFF161C24.toInt()
    const val ACCENT = 0xFF29B6F6.toInt()
    const val OK = 0xFF66BB6A.toInt()
    const val WARN = 0xFFFFB74D.toInt()
    const val ERR = 0xFFEF5350.toInt()
    const val TEXT = 0xFFFFFFFF.toInt()
    const val MUTED = 0xFF9AA5B1.toInt()

    fun dp(c: Context, v: Int): Int = (v * c.resources.displayMetrics.density + 0.5f).toInt()

    fun rounded(color: Int, radiusDp: Int, c: Context, strokeColor: Int? = null): GradientDrawable =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(c, radiusDp).toFloat()
            if (strokeColor != null) setStroke(dp(c, 1), strokeColor)
        }

    fun text(c: Context, s: String, sizeSp: Float, color: Int = TEXT, bold: Boolean = false): TextView =
        TextView(c).apply {
            text = s
            textSize = sizeSp
            setTextColor(color)
            if (bold) setTypeface(typeface, android.graphics.Typeface.BOLD)
        }

    fun button(c: Context, label: String, primary: Boolean = true, onClick: () -> Unit): Button =
        Button(c).apply {
            text = label
            isAllCaps = false
            textSize = 15f
            setTextColor(if (primary) Color.BLACK else TEXT)
            background = rounded(if (primary) ACCENT else PANEL, 12, c, if (primary) null else MUTED)
            setPadding(dp(c, 16), dp(c, 10), dp(c, 16), dp(c, 10))
            setOnClickListener { onClick() }
        }

    fun vertical(c: Context): LinearLayout = LinearLayout(c).apply { orientation = LinearLayout.VERTICAL }

    fun lp(w: Int, h: Int, top: Int = 0, c: Context? = null, weight: Float = 0f): LinearLayout.LayoutParams {
        val p = if (weight > 0f) LinearLayout.LayoutParams(w, h, weight) else LinearLayout.LayoutParams(w, h)
        if (c != null) p.topMargin = dp(c, top)
        return p
    }

    fun gone(v: View, gone: Boolean) { v.visibility = if (gone) View.GONE else View.VISIBLE }

    fun center(v: View) { (v as? TextView)?.gravity = Gravity.CENTER }
}
