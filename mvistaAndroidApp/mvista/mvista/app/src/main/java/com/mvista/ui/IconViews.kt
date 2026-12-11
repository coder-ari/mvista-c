package com.mvista.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.view.View

/** Vector-style icons drawn with Canvas (no image assets needed). Kinds: "fuel", "battery". */
class StatusIconView(context: Context, private val kind: String) : View(context) {
    var tint: Int = Ui.TEXT
        set(v) { field = v; invalidate() }

    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        val s = minOf(w, h)
        canvas.save()
        canvas.translate((w - s) / 2f, (h - s) / 2f)
        fill.color = tint
        line.color = tint
        line.strokeWidth = s * 0.09f
        when (kind) {
            "fuel" -> {
                // pump body, window, hose and nozzle
                canvas.drawRoundRect(RectF(s * .12f, s * .1f, s * .62f, s * .9f), s * .08f, s * .08f, line)
                canvas.drawRect(RectF(s * .22f, s * .2f, s * .52f, s * .42f), fill)
                val hose = Path().apply {
                    moveTo(s * .62f, s * .35f); lineTo(s * .78f, s * .35f); lineTo(s * .86f, s * .45f); lineTo(s * .86f, s * .75f)
                }
                canvas.drawPath(hose, line)
                canvas.drawLine(s * .04f, s * .9f, s * .70f, s * .9f, line)
            }
            else -> {
                // battery with terminals and +/- marks
                canvas.drawRoundRect(RectF(s * .06f, s * .26f, s * .94f, s * .84f), s * .08f, s * .08f, line)
                canvas.drawRect(RectF(s * .22f, s * .14f, s * .34f, s * .26f), fill)
                canvas.drawRect(RectF(s * .66f, s * .14f, s * .78f, s * .26f), fill)
                canvas.drawLine(s * .2f, s * .55f, s * .38f, s * .55f, line)
                canvas.drawLine(s * .62f, s * .55f, s * .80f, s * .55f, line)
                canvas.drawLine(s * .71f, s * .46f, s * .71f, s * .64f, line)
            }
        }
        canvas.restore()
    }
}

/** Maneuver arrow. [icon] uses the Pi/Android vocabulary: left, right, straight, slight-left, slight-right, uturn, none. */
class ManeuverView(context: Context) : View(context) {
    var icon: String = "none"
        set(v) { if (field != v) { field = v; invalidate() } }
    var tint: Int = Ui.TEXT
        set(v) { field = v; invalidate() }

    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        val s = minOf(w, h)
        canvas.save()
        canvas.translate((w - s) / 2f, (h - s) / 2f)
        paint.color = tint
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = s * 0.14f
        paint.strokeCap = Paint.Cap.ROUND
        paint.strokeJoin = Paint.Join.ROUND
        when (icon) {
            "uturn" -> drawUTurn(canvas, s)
            "none" -> drawFlag(canvas, s)
            else -> {
                val angle = when (icon) {
                    "left" -> -90f
                    "right" -> 90f
                    "slight-left" -> -40f
                    "slight-right" -> 40f
                    else -> 0f
                }
                // an up-arrow rotated about the centre; turns read as a bent arrow: shaft from the bottom, head rotated
                canvas.save()
                if (angle == 0f) {
                    drawArrow(canvas, s)
                } else {
                    // shaft up to the middle, then the arrow continues in the turn direction
                    val shaft = Path().apply { moveTo(s * .5f, s * .92f); lineTo(s * .5f, s * .5f) }
                    canvas.drawPath(shaft, paint)
                    canvas.rotate(angle, s * .5f, s * .5f)
                    val head = Path().apply { moveTo(s * .5f, s * .5f); lineTo(s * .5f, s * .12f) }
                    canvas.drawPath(head, paint)
                    drawHead(canvas, s * .5f, s * .1f, s)
                }
                canvas.restore()
            }
        }
        canvas.restore()
    }

    private fun drawArrow(canvas: Canvas, s: Float) {
        canvas.drawLine(s * .5f, s * .92f, s * .5f, s * .14f, paint)
        drawHead(canvas, s * .5f, s * .1f, s)
    }

    private fun drawHead(canvas: Canvas, x: Float, y: Float, s: Float) {
        val head = Path().apply {
            moveTo(x - s * .24f, y + s * .26f); lineTo(x, y); lineTo(x + s * .24f, y + s * .26f)
        }
        canvas.drawPath(head, paint)
    }

    private fun drawUTurn(canvas: Canvas, s: Float) {
        val p = Path().apply {
            moveTo(s * .30f, s * .92f)
            lineTo(s * .30f, s * .36f)
            arcTo(RectF(s * .30f, s * .12f, s * .72f, s * .56f), 180f, 180f)
            lineTo(s * .72f, s * .70f)
        }
        canvas.drawPath(p, paint)
        val head = Path().apply {
            moveTo(s * .52f, s * .56f); lineTo(s * .72f, s * .78f); lineTo(s * .92f, s * .56f)
        }
        canvas.drawPath(head, paint)
    }

    private fun drawFlag(canvas: Canvas, s: Float) {
        canvas.drawLine(s * .26f, s * .92f, s * .26f, s * .1f, paint)
        paint.style = Paint.Style.FILL
        val f = Path().apply {
            moveTo(s * .26f, s * .12f); lineTo(s * .86f, s * .26f); lineTo(s * .26f, s * .5f); close()
        }
        canvas.drawPath(f, paint)
        paint.style = Paint.Style.STROKE
    }
}
