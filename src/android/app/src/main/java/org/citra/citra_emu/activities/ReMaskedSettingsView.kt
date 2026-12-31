// SPDX-License-Identifier: GPL-2.0-or-later
package org.citra.citra_emu.activities

import android.content.Context
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.drawable.ClipDrawable
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.graphics.drawable.StateListDrawable
import android.text.TextUtils
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.ViewOutlineProvider
import android.view.accessibility.AccessibilityNodeInfo
import android.widget.HorizontalScrollView
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView
import androidx.core.content.res.ResourcesCompat
import kotlin.math.roundToInt
import org.citra.citra_emu.R

/**
 * ReTuned-parity settings surface in Majora ReMasked's ReFramed purple theme.
 * Matches Ocarina ReTuned 1.2.0 geometry: unified rounded outer container, flat
 * top tab strip with vertical fade + active underline, 42/58 abutting two-pane
 * split, uppercase section headings, outlined option bars with leading accent
 * stripes, inline OFF | ON toggle pills, thick rounded pill sliders, and
 * DetailHeader right panes.
 */
internal class ReMaskedSettingsView(private val context: Context, menuSize: Int, highContrast: Boolean = false) {
    private val density = context.resources.displayMetrics.density
    private val scale = menuSize.coerceIn(50, 125) / 100f
    private val bold = ResourcesCompat.getFont(context, R.font.fira_sans_bold)
    private val regular = ResourcesCompat.getFont(context, R.font.fira_sans_regular)
    private val landscape = context.resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE
    private val menuPixels = density * scale
    private val paneFont = 15f * menuPixels

    private val MUTED = (if (highContrast) 0xFFF2EFF8 else 0xFFB0A4C4).toInt()
    private val BORDER_IDLE = (if (highContrast) 0xFFD6B2FF else 0x4A946CC4).toInt()
    private val SECTION_TEXT = (if (highContrast) 0xFFF3DFFF else 0xD2B492DC).toInt()
    private val PILL_TEXT_DIM = (if (highContrast) 0xFFF2EFF8 else 0x9BB0A4C4).toInt()
    private val content = column()
    val root = column()
    private lateinit var contentScroll: ScrollView
    private var headerLegend: TextView? = null

    companion object {
        const val ACCENT = 0xFFB97DF2.toInt()
        const val ACCENT_BRIGHT = 0xFFD6B2FF.toInt()
        const val ACCENT_TITLE = 0xFFC998FF.toInt()
        private const val TEXT = 0xFFF2EFF8.toInt()
        private const val TEXT_SOFT = 0xFFE6DFF0.toInt()
        private const val BACKGROUND = 0xFF08070D.toInt()
        private const val TAB_BAR_BG = 0xFF151021.toInt()
        private const val LEFT_PANE_BG = 0xFF0C0914.toInt()
        private const val RIGHT_PANE_BG = 0xFF110D1B.toInt()
        private const val POPUP_BG = 0xFF171124.toInt()
        private const val BAR_IDLE = 0xFF151022.toInt()
        private const val BAR_SELECTED = 0xFF311B50.toInt()
        private const val BAR_FOCUSED = 0xFF42226B.toInt()
        private const val CONTROL_WELL = 0xFF1B142B.toInt()
        private const val BORDER_OUTER = 0x80946CC4.toInt()
        private const val BORDER_DIVIDER = 0x7A946CC4.toInt()
        private const val BORDER_SELECTED = 0xE2B97DF2.toInt()
        private const val BORDER_FOCUSED = 0xFFDAB8FF.toInt()
        private const val PILL_WELL = 0xFF0A0712.toInt()
        private const val PILL_BORDER = 0x6A946CC4.toInt()
        private const val PILL_ON = 0xFF8F4EE6.toInt()
        private const val PILL_OFF = 0xFF3B304F.toInt()
    }

    fun dp(value: Int) = (value * density).roundToInt()
    fun dpF(value: Float) = value * density

    fun applyInsets(left: Int, top: Int, right: Int, bottom: Int) {
        val outerH = if (landscape) (34f * menuPixels).roundToInt() else dp(10)
        val outerV = if (landscape) (20f * menuPixels).roundToInt() else dp(10)
        root.setPadding(
            left + outerH,
            top + outerV,
            right + outerH,
            maxOf(bottom, dp(if (landscape) 14 else 8)) + outerV
        )
    }

    private fun column() = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private fun horizontal() = LinearLayout(context).apply { gravity = Gravity.CENTER_VERTICAL }

    private fun fill(color: Int, radiusDp: Float = 0f, strokeColor: Int = 0, strokeWidthPx: Int = 0) =
        GradientDrawable().apply {
            setColor(color)
            if (radiusDp > 0f) cornerRadius = dpF(radiusDp)
            if (strokeColor != 0 && strokeWidthPx > 0) setStroke(strokeWidthPx, strokeColor)
        }

    /** ReTuned OptionBar drawable: outlined 12dp card + leading accent stripe when selected/focused. */
    private fun optionBarDrawable(fillColor: Int, borderColor: Int, borderDp: Float, showStripe: Boolean): Drawable {
        val card = fill(fillColor, 12f, borderColor, maxOf(1, dpF(borderDp).roundToInt()))
        if (!showStripe) return card
        val stripe = GradientDrawable().apply {
            setColor(ACCENT_TITLE)
            cornerRadius = dpF(2f)
        }
        return LayerDrawable(arrayOf(card, stripe)).apply {
            val leftInset = dp(5)
            val vInset = dp(9)
            setLayerInset(1, leftInset, vInset, 0, vInset)
            setLayerWidth(1, maxOf(3, dpF(3.5f).roundToInt()))
            setLayerGravity(1, Gravity.START or Gravity.FILL_VERTICAL)
        }
    }

    private fun leftBarBackground(selected: Boolean) = StateListDrawable().apply {
        addState(
            intArrayOf(android.R.attr.state_pressed),
            optionBarDrawable(BAR_FOCUSED, BORDER_FOCUSED, 2f, true)
        )
        addState(
            intArrayOf(android.R.attr.state_focused),
            optionBarDrawable(BAR_FOCUSED, BORDER_FOCUSED, 2f, true)
        )
        addState(
            intArrayOf(),
            if (selected) optionBarDrawable(BAR_SELECTED, BORDER_SELECTED, 2f, true)
            else optionBarDrawable(BAR_IDLE, BORDER_IDLE, 1f, false)
        )
    }

    private fun cardBackground(active: Boolean = false) = StateListDrawable().apply {
        addState(
            intArrayOf(android.R.attr.state_pressed),
            fill(BAR_FOCUSED, 12f, BORDER_FOCUSED, maxOf(2, dp(2)))
        )
        addState(
            intArrayOf(android.R.attr.state_focused),
            fill(BAR_FOCUSED, 12f, BORDER_FOCUSED, maxOf(2, dp(2)))
        )
        addState(
            intArrayOf(),
            if (active) fill(BAR_SELECTED, 12f, BORDER_SELECTED, maxOf(2, dp(2)))
            else fill(BAR_IDLE, 12f, BORDER_IDLE, maxOf(1, dp(1)))
        )
    }

    fun text(value: CharSequence, dim: Boolean = false, heading: Boolean = false) = TextView(context).apply {
        text = value
        includeFontPadding = false
        typeface = if (heading) bold else regular
        textSize = (if (heading) 14f else if (dim) 13f else 15.5f) * scale
        setTextColor(if (heading) SECTION_TEXT else if (dim) MUTED else TEXT_SOFT)
        gravity = Gravity.CENTER_VERTICAL
        if (heading) {
            isAllCaps = true
            letterSpacing = 0.06f
            setPadding(dp(4), dp(10), dp(4), dp(4))
        } else {
            setPadding(dp(2), dp(3), dp(2), dp(6))
        }
    }

    fun styleSeekBar(seek: SeekBar, editing: Boolean = false) {
        val trackHeight = maxOf(dp(26), (paneFont * 1.65f).roundToInt())
        val radius = dpF(10f)
        val bgTrack = GradientDrawable().apply {
            setColor(CONTROL_WELL)
            cornerRadius = radius
            setStroke(
                maxOf(1, dp(if (editing) 2 else 1)),
                if (editing) BORDER_FOCUSED else BORDER_IDLE
            )
        }
        val fillTrack = GradientDrawable().apply {
            setColor(if (editing) 0x77B97DF2 else 0x52B97DF2)
            cornerRadius = radius
        }
        val layers = LayerDrawable(arrayOf(bgTrack, ClipDrawable(fillTrack, Gravity.START, ClipDrawable.HORIZONTAL))).apply {
            setId(0, android.R.id.background)
            setId(1, android.R.id.progress)
        }
        seek.progressDrawable = layers
        seek.splitTrack = false
        val thumbW = maxOf(dp(18), (paneFont * 1.15f).roundToInt())
        val thumbH = trackHeight
        seek.thumb = GradientDrawable().apply {
            setColor(if (editing) ACCENT_BRIGHT else ACCENT)
            setSize(thumbW, thumbH)
            cornerRadius = dpF(8f)
            setStroke(maxOf(1, dp(1)), 0x55FFFFFF)
        }
        val overhang = seek.thumbOffset
        seek.setPadding(overhang, 0, overhang, 0)
        seek.minimumHeight = trackHeight
    }

    fun choiceRow(title: String, value: String, action: () -> Unit): View {
        val barHeight = maxOf(dp(46), (paneFont * 2.55f).roundToInt())
        val capW = maxOf(dp(36), (paneFont * 2.1f).roundToInt())
        val field = horizontal().apply {
            tag = title
            isFocusable = true
            isClickable = true
            contentDescription = "$title, $value"
            background = StateListDrawable().apply {
                addState(
                    intArrayOf(android.R.attr.state_focused),
                    fill(BAR_FOCUSED, 10f, BORDER_FOCUSED, maxOf(2, dp(2)))
                )
                addState(
                    intArrayOf(android.R.attr.state_pressed),
                    fill(BAR_FOCUSED, 10f, BORDER_FOCUSED, maxOf(2, dp(2)))
                )
                addState(
                    intArrayOf(),
                    fill(CONTROL_WELL, 10f, BORDER_IDLE, maxOf(1, dp(1)))
                )
            }
            setOnClickListener { action() }
            addView(TextView(context).apply {
                text = value
                includeFontPadding = false
                typeface = regular
                textSize = 14f * scale
                setTextColor(TEXT)
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(14), 0, dp(8), 0)
                isSingleLine = true
                ellipsize = TextUtils.TruncateAt.END
            }, LinearLayout.LayoutParams(0, -1, 1f))
            addView(TextView(context).apply {
                text = "▼"
                includeFontPadding = false
                typeface = regular
                textSize = 12f * scale
                setTextColor(TEXT)
                gravity = Gravity.CENTER
                background = fill(0xFF4C247D.toInt(), 9f)
            }, LinearLayout.LayoutParams(capW, -1).apply {
                setMargins(dp(2), dp(2), dp(2), dp(2))
            })
        }
        return object : LinearLayout(context) {
            override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                val totalW = MeasureSpec.getSize(widthMeasureSpec)
                val targetW = if (landscape) {
                    minOf((totalW * 0.56f).roundToInt(), (paneFont * 18f).roundToInt())
                } else {
                    (totalW * 0.54f).roundToInt()
                }
                field.layoutParams.width = maxOf(dp(140), targetW)
                super.onMeasure(widthMeasureSpec, heightMeasureSpec)
            }
        }.apply {
            tag = "choice:$title"
            gravity = Gravity.CENTER_VERTICAL
            addView(field, LinearLayout.LayoutParams(0, barHeight))
            addView(TextView(context).apply {
                text = title
                includeFontPadding = false
                typeface = regular
                textSize = 14.5f * scale
                setTextColor(TEXT_SOFT)
                setPadding(dp(14), 0, dp(4), 0)
            }, LinearLayout.LayoutParams(0, -2, 1f))
        }
    }

    fun button(value: String, detail: String? = null, action: () -> Unit): View =
        actionRow(value, null, "›", false, action).also {
            if (!detail.isNullOrBlank()) descriptions[it] = detail
        }

    fun info(title: String, detail: String): View = column().apply {
        background = fill(BAR_IDLE, 12f, BORDER_IDLE, maxOf(1, dp(1)))
        setPadding(dp(16), dp(10), dp(16), dp(10))
        addView(TextView(context).apply {
            text = title
            includeFontPadding = false
            typeface = regular
            textSize = 14.5f * scale
            setTextColor(MUTED)
        })
        addView(TextView(context).apply {
            text = detail
            includeFontPadding = false
            typeface = bold
            textSize = 15.5f * scale
            setTextColor(TEXT)
            setPadding(0, dp(3), 0, 0)
        })
    }

    private fun actionRow(
        title: String,
        detail: String?,
        accessory: String?,
        active: Boolean,
        action: () -> Unit
    ): View {
        val barHeight = maxOf(dp(46), (paneFont * 2.55f).roundToInt())
        return horizontal().apply {
            minimumHeight = barHeight
            setPadding(dp(16), dp(8), dp(16), dp(8))
            addView(column().apply {
                addView(TextView(context).apply {
                    text = title
                    includeFontPadding = false
                    typeface = regular
                    textSize = 15f * scale
                    setTextColor(TEXT)
                })
                if (detail != null) {
                    addView(TextView(context).apply {
                        text = detail
                        includeFontPadding = false
                        typeface = regular
                        textSize = 13f * scale
                        setTextColor(MUTED)
                        setPadding(0, dp(3), 0, 0)
                    })
                }
            }, LinearLayout.LayoutParams(0, -2, 1f))
            if (accessory != null) {
                addView(TextView(context).apply {
                    text = accessory
                    includeFontPadding = false
                    typeface = regular
                    textSize = 16f * scale
                    setTextColor(if (accessory == "✓") ACCENT_TITLE else MUTED)
                    setPadding(dp(10), 0, 0, 0)
                })
            }
            isClickable = true
            isFocusable = true
            isSelected = active
            background = cardBackground(active)
            accessibilityDelegate = object : View.AccessibilityDelegate() {
                override fun onInitializeAccessibilityNodeInfo(host: View, info: AccessibilityNodeInfo) {
                    super.onInitializeAccessibilityNodeInfo(host, info)
                    info.className = android.widget.Button::class.java.name
                }
            }
            setOnClickListener { action() }
        }
    }

    /** ReTuned inline OFF | ON pill toggle bar (both states remain visible). */
    fun toggle(value: String, current: Boolean, change: (Boolean) -> Unit): View {
        val barHeight = maxOf(dp(46), (paneFont * 2.55f).roundToInt())
        val pillW = maxOf(dp(84), (paneFont * 5.0f).roundToInt())
        val pillH = maxOf(dp(28), (paneFont * 1.55f).roundToInt())
        var checked = current

        val offLabel = TextView(context).apply {
            text = "OFF"
            includeFontPadding = false
            typeface = bold
            textSize = 11.5f * scale
            gravity = Gravity.CENTER
        }
        val onLabel = TextView(context).apply {
            text = "ON"
            includeFontPadding = false
            typeface = bold
            textSize = 11.5f * scale
            gravity = Gravity.CENTER
        }
        val pill = horizontal().apply {
            background = fill(PILL_WELL, 7f, PILL_BORDER, maxOf(1, dp(1)))
            setPadding(dp(2), dp(2), dp(2), dp(2))
            addView(offLabel, LinearLayout.LayoutParams(0, -1, 1f))
            addView(onLabel, LinearLayout.LayoutParams(0, -1, 1f))
        }

        fun paintState() {
            offLabel.background = if (!checked) fill(PILL_OFF, 5f) else null
            onLabel.background = if (checked) fill(PILL_ON, 5f) else null
            offLabel.setTextColor(if (!checked) TEXT else PILL_TEXT_DIM)
            onLabel.setTextColor(if (checked) TEXT else PILL_TEXT_DIM)
        }
        paintState()

        return horizontal().apply {
            tag = "toggle:$value"
            minimumHeight = barHeight
            setPadding(dp(16), dp(8), dp(14), dp(8))
            isClickable = true
            isFocusable = true
            background = cardBackground(false)
            addView(TextView(context).apply {
                text = value
                includeFontPadding = false
                typeface = regular
                textSize = 15f * scale
                setTextColor(TEXT)
                setPadding(0, 0, dp(12), 0)
            }, LinearLayout.LayoutParams(0, -2, 1f))
            addView(pill, LinearLayout.LayoutParams(pillW, pillH))
            contentDescription = "$value, ${if (checked) "On" else "Off"}"
            setOnClickListener {
                if (!isEnabled) return@setOnClickListener
                checked = !checked
                paintState()
                contentDescription = "$value, ${if (checked) "On" else "Off"}"
                change(checked)
            }
            accessibilityDelegate = object : View.AccessibilityDelegate() {
                override fun onInitializeAccessibilityNodeInfo(host: View, info: AccessibilityNodeInfo) {
                    super.onInitializeAccessibilityNodeInfo(host, info)
                    info.className = android.widget.Switch::class.java.name
                    info.isCheckable = true
                    info.isChecked = checked
                }
            }
        }
    }

    /** ReTuned SliderRow: label left + accent value right above thick rounded pill track. */
    fun sliderRow(title: String, caption: TextView, slider: View, reset: (() -> Unit)? = null): View {
        if (slider is SeekBar) styleSeekBar(slider, false)
        return column().apply {
            tag = "slider:$title"
            setPadding(dp(2), dp(4), dp(2), dp(6))
            addView(horizontal().apply {
                addView(TextView(context).apply {
                    text = title
                    includeFontPadding = false
                    typeface = regular
                    textSize = 15f * scale
                    setTextColor(TEXT_SOFT)
                }, LinearLayout.LayoutParams(0, -2, 1f))
                caption.apply {
                    typeface = bold
                    textSize = 14.5f * scale
                    setTextColor(ACCENT_TITLE)
                    gravity = Gravity.END or Gravity.CENTER_VERTICAL
                    setPadding(dp(8), 0, if (reset != null) dp(6) else 0, 0)
                }
                addView(caption)
                if (reset != null) {
                    addView(ImageButton(context).apply {
                        setImageResource(R.drawable.ic_refresh)
                        imageTintList = ColorStateList.valueOf(ACCENT_TITLE)
                        scaleType = ImageView.ScaleType.CENTER
                        background = cardBackground(false)
                        setPadding(0, 0, 0, 0)
                        contentDescription = "Reset $title"
                        tooltipText = contentDescription
                        isFocusable = true
                        setOnClickListener { reset() }
                    }, LinearLayout.LayoutParams(dp(36), dp(36)))
                }
            }, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(8) })
            addView(slider, LinearLayout.LayoutParams(-1, maxOf(dp(28), (paneFont * 1.75f).roundToInt())))
        }
    }

    private fun addRow(list: LinearLayout, view: View, bottomMarginDp: Int = 10) {
        list.addView(view, LinearLayout.LayoutParams(-1, -2).apply {
            bottomMargin = maxOf(dp(bottomMarginDp), (paneFont * 0.52f).roundToInt())
        })
    }

    private val settingsList = column()
    private val editorTitle = TextView(context).apply {
        includeFontPadding = false
        typeface = bold
        textSize = 18.5f * scale
        setTextColor(ACCENT_TITLE)
    }
    private val editorSubtitle = TextView(context).apply {
        includeFontPadding = false
        typeface = regular
        textSize = 13.5f * scale
        setTextColor(MUTED)
        setPadding(0, dp(4), 0, 0)
    }

    private class Group(
        val name: String,
        val subtitle: String,
        val row: LinearLayout,
        val titleView: TextView,
        val trailingView: TextView,
        val controls: LinearLayout
    )

    private val groups = linkedMapOf<String, Group>()
    private var pendingGroup = ""
    private var pendingGroupSubtitle = ""
    private var activeGroup = ""
    private var hasSectionHeadings = false

    fun sectionHeading(title: String) {
        val first = !hasSectionHeadings && settingsList.childCount == 0
        hasSectionHeadings = true
        val heading = TextView(context).apply {
            text = title.uppercase()
            includeFontPadding = false
            typeface = bold
            textSize = 12f * scale
            letterSpacing = 0.08f
            setTextColor(SECTION_TEXT)
            setPadding(dp(4), if (first) dp(2) else dp(14), dp(4), dp(6))
        }
        settingsList.addView(heading, LinearLayout.LayoutParams(-1, -2))
    }

    var groupNotice: String? = null

    fun group(name: String, subtitle: String = "") {
        pendingGroup = name
        pendingGroupSubtitle = subtitle.ifBlank { groupSubtitle(name) }
    }

    private fun groupSubtitle(name: String): String = when (name) {
        "Appearance" -> "Scale the Settings interface and choose the launcher icon."
        "Language" -> "Choose the in-game language and performance overlay."
        "Data" -> "Manage your ROM, save storage location, and custom translations."
        "Custom translation pack" -> "Import or remove RomFS fan translation packs while keeping ReMasked HUD layouts."
        "Display" -> "Configure aspect ratio, dual-screen layout, and internal rendering resolution."
        "Frame rate" -> "Choose the target game frame rate and interpolation mode."
        "Renderer" -> "Configure GPU driver, texture filtering, shader caching, and low-RAM options."
        "Custom textures" -> "Enable replacement textures and choose your texture pack folder."
        "Camera" -> "Adjust camera distance, field of view, and draw distances."
        "Casting" -> "Configure external display casting and screen layout."
        "Models" -> "Choose or generate optional player character models."
        "HUD" -> "Scale, fade, and reposition individual gameplay HUD elements."
        "Game audio" -> "Adjust master volume, mute state, and background music."
        "Audio emulation" -> "Configure high-level audio emulation accuracy."
        "Game prompts" -> "Configure on-screen button prompts and single-screen instructions."
        "Motion / Gyro" -> "Configure gyro aiming source, H/V sensitivity, deadzone, and drift calibration."
        "Controller bindings" -> "Map controller buttons and restore the default ReMasked layout."
        "Sticks and triggers" -> "Map analog stick and D-pad axes."
        "Android controls" -> "Assign system actions such as the Home button."
        "Touch controls" -> "Configure virtual touch overlay layout, opacity, size, and face buttons."
        "Individual controls" -> "Show, hide, and resize individual on-screen touch controls."
        "Android display" -> "Swap top and bottom 3DS screens on your Android display."
        "Restoration Fixes" -> "Classic Majora's Mask mechanics and Project Restoration options."
        "Link movement" -> "Adjust movement speed multipliers and quality-of-life audio toggles."
        "Cheats" -> "Apply one-time item grants or toggle continuous gameplay cheats."
        "Difficulty" -> "Customize damage taken, healing amounts, drops, and world rules."
        "PAK Loader" -> "Import a ModLoader64 .pak model file for Human Link."
        "About" -> "Majora ReMasked build and version information."
        else -> ""
    }

    private fun controls(): LinearLayout = groups.getOrPut(pendingGroup) {
        val name = pendingGroup
        val subtitle = pendingGroupSubtitle
        val barHeight = maxOf(dp(46), (paneFont * 2.55f).roundToInt())
        val titleView = TextView(context).apply {
            text = name
            includeFontPadding = false
            typeface = regular
            textSize = 15f * scale
            setTextColor(TEXT_SOFT)
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.END
        }
        val trailingView = TextView(context).apply {
            text = ">"
            includeFontPadding = false
            typeface = regular
            textSize = 14.5f * scale
            setTextColor(MUTED)
            setPadding(dp(10), 0, 0, 0)
        }
        val row = horizontal().apply {
            minimumHeight = barHeight
            setPadding(dp(18), dp(8), dp(16), dp(8))
            isClickable = true
            isFocusable = true
            background = leftBarBackground(false)
            addView(titleView, LinearLayout.LayoutParams(0, -2, 1f))
            addView(trailingView)
            setOnClickListener {
                selectGroup(name)
                enterGroup()
            }
            setOnFocusChangeListener { _, focused ->
                if (focused) selectGroup(name)
                updateGroupVisual(name, focused)
            }
            accessibilityDelegate = object : View.AccessibilityDelegate() {
                override fun onInitializeAccessibilityNodeInfo(host: View, info: AccessibilityNodeInfo) {
                    super.onInitializeAccessibilityNodeInfo(host, info)
                    info.className = android.widget.Button::class.java.name
                }
            }
        }
        addRow(settingsList, row, bottomMarginDp = 10)
        val pane = column()
        groupNotice?.let { addRow(pane, text(it), bottomMarginDp = 12) }
        Group(name, subtitle, row, titleView, trailingView, pane)
    }.controls

    private fun updateGroupVisual(name: String, focused: Boolean) {
        val g = groups[name] ?: return
        val selected = activeGroup == name
        g.row.isSelected = selected
        g.row.background = leftBarBackground(selected)
        g.titleView.setTextColor(if (selected || focused) TEXT else TEXT_SOFT)
        g.trailingView.setTextColor(if (selected || focused) ACCENT_TITLE else MUTED)
        val padStart = if (selected || focused) dp(20) else dp(18)
        g.row.setPadding(padStart, dp(8), dp(16), dp(8))
    }

    private fun selectGroup(name: String) {
        if (activeGroup == name && detailEntry == null) return
        detailEntry = null
        val previous = activeGroup
        val group = groups[name] ?: return
        activeGroup = name
        if (previous.isNotEmpty()) updateGroupVisual(previous, groups[previous]?.row?.hasFocus() == true)
        updateGroupVisual(name, group.row.hasFocus())
        editorTitle.text = group.name
        if (group.subtitle.isNotBlank()) {
            editorSubtitle.text = group.subtitle
            editorSubtitle.visibility = View.VISIBLE
        } else {
            editorSubtitle.visibility = View.GONE
        }
        content.removeAllViews()
        content.addView(group.controls)
        contentScroll.scrollTo(0, 0)
    }

    private fun targets(): List<View> = arrayListOf<View>().also {
        content.addFocusables(it, View.FOCUS_FORWARD, View.FOCUSABLES_ALL)
    }

    fun enterGroup(): Boolean = targets().firstOrNull()?.requestFocus() == true
    fun sidebarFocused() = groups[activeGroup]?.row?.hasFocus() == true
    fun focusGroup() = groups[activeGroup]?.row?.requestFocus() == true

    private fun firstLabel(view: View): String? = when (view) {
        is TextView -> view.text.toString().takeIf { it.isNotBlank() }
        is ViewGroup -> (0 until view.childCount).firstNotNullOfOrNull { firstLabel(view.getChildAt(it)) }
        else -> null
    }

    private val descriptions = mutableMapOf<View, String>()

    private fun describe(title: String): String = when (title) {
        "Volume" -> "Adjust the volume of all game audio."
        "Mute" -> "Silence all game audio. Turn this off to restore the previous volume."
        "Mute music" -> "Silence the background music while keeping sound effects audible."
        "Accurate HLE audio" -> "Use the more accurate high-level audio emulation mode."
        "Aspect ratio", "Top screen aspect ratio" -> "Choose the proportions of the game picture. Stretch to fill uses the entire available area."
        "Bottom screen aspect ratio" -> "Keep the original touchscreen proportions or stretch the picture across the lower display."
        "Menu size" -> "Scale the Settings interface independently of the gameplay HUD."
        "Screen mode" -> "Choose where the upper and lower 3DS screens appear."
        "App icon" -> "Choose the icon shown in the Android launcher."
        "Internal resolution" -> "Set the resolution used to render the 3D scene. Higher values draw more detail and require more GPU time."
        "Frame rate" -> "Choose the target game frame rate. Higher targets require the device to finish each frame sooner."
        "Use custom textures" -> "Load matching replacement textures from the selected texture folder."
        "Field of view" -> "Adjust how much of the scene is visible around Link."
        "Camera Distance (x)" -> "Set how far the third-person camera sits from Link."
        "Hide item menu button prompts" -> "Hide the equip-button hints in the Items menu."
        "Controller neutral item prompts" -> "Use item prompts that do not assume a particular controller layout."
        "Single-screen game instructions" -> "Show instructions for reaching the menus from single-screen gameplay."
        "Show touch controls" -> "Display the virtual controller over gameplay."
        "Touch vibration" -> "Give vibration feedback when you press a virtual button."
        "Face layout" -> "Choose the arrangement of the virtual face buttons."
        "Touch-control opacity" -> "Adjust how visible the virtual buttons are over the game."
        "Touch-control size" -> "Resize the on-screen buttons."
        "Movement stick position" -> "Use a fixed stick position or place the stick where you touch."
        "Game language" -> "Choose a language supported by the prepared ROM."
        "Motion source" -> "Choose the motion sensor used for aiming."
        "VSync" -> "Synchronize presentation with the display refresh."
        "Walk speed (x)", "Climb speed (x)", "Swim speed (x)" -> "Adjust the movement speed multiplier. 1.00× is the original speed."
        "Calibrate gyro" -> "Keep the controller still while its resting motion is measured."
        "Invert aim X" -> "Reverse horizontal motion aiming."
        "Invert aim Y" -> "Reverse vertical motion aiming."
        "Cast layout" -> "Choose which game screen appears on the cast display and what remains on the handheld."
        "Show frame rate" -> "Display the performance counter during gameplay."
        "Disk shader cache" -> "Reuse shaders from earlier sessions. Loading a large cache can increase startup time."
        "Async shader compilation" -> "Prepare shaders in the background when a new effect first appears."
        "Texture filter" -> "Choose how textures are sampled when scaled."
        "Vegetation / prop draw distance" -> "Set how far away vegetation and props remain visible."
        "Enemy / NPC draw distance" -> "Set how far away enemies and characters remain visible."
        "Damage taken" -> "Set the multiplier applied when Link takes damage."
        "Disable heart drops" -> "Prevent recovery hearts from dropping during gameplay."
        "Disable rupee drops" -> "Prevent rupees from dropping during gameplay."
        "Disable low-heart beeping" -> "Silence the warning that plays when Link is low on health."
        "Overall HUD opacity" -> "Set the transparency of the gameplay HUD."
        "Overall HUD scale" -> "Resize the gameplay HUD as a group."
        else -> when {
            title.endsWith("horizontal offset", true) -> "Move this HUD element left or right."
            title.endsWith("vertical offset", true) -> "Move this HUD element up or down."
            title.startsWith("Reset ") -> "Restore the default values for ${title.removePrefix("Reset ").lowercase()}."
            else -> ""
        }
    }

    private var detailEntry: View? = null
    private var detailScroll = 0

    fun addDetails(title: String, sections: List<Pair<String, String>>) {
        lateinit var entry: View
        entry = button(title) {
            detailScroll = contentScroll.scrollY
            detailEntry = entry
            editorTitle.text = title
            editorSubtitle.text = "These changes are built into the Project Restoration gameplay patch."
            editorSubtitle.visibility = View.VISIBLE
            content.removeAllViews()
            sections.forEach { (heading, description) ->
                val item = info(heading, description).apply {
                    isFocusable = true
                    background = cardBackground()
                }
                addRow(content, item)
            }
            contentScroll.scrollTo(0, 0)
            if (!root.isInTouchMode) content.getChildAt(0).requestFocus()
        }
        add(entry)
    }

    fun closeDetails(): Boolean {
        val entry = detailEntry ?: return false
        val name = activeGroup
        detailEntry = null
        activeGroup = ""
        selectGroup(name)
        if (!root.isInTouchMode) entry.requestFocus()
        restoreScroll(detailScroll)
        return true
    }

    private fun gameIcon(atlas: android.graphics.Bitmap?, tile: Int, owned: Boolean): ImageView =
        ImageView(context).apply {
            if (atlas != null) setImageBitmap(android.graphics.Bitmap.createBitmap(atlas,
                tile % 12 * 42, tile / 12 * 42, 42, 42))
            if (!owned) alpha = .5f
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        }

    fun progressGroup(name: String, subtitle: String, atlas: android.graphics.Bitmap?, tile: Int, count: String) {
        group(name, subtitle)
        controls()
        val bar = groups.getValue(name)
        bar.row.addView(gameIcon(atlas, tile, true), 0, LinearLayout.LayoutParams(dp(20), dp(20)).apply {
            marginEnd = dp(8)
        })
        bar.trailingView.text = count
    }

    fun progressRow(atlas: android.graphics.Bitmap?, tile: Int, name: String, owned: Boolean, status: String) {
        val row = horizontal().apply {
            minimumHeight = dp(44)
            setPadding(dp(14), dp(5), dp(14), dp(5))
            isFocusable = true
            background = cardBackground()
            contentDescription = "$name, $status"
            addView(gameIcon(atlas, tile, owned), LinearLayout.LayoutParams(dp(22), dp(22)).apply { marginEnd = dp(8) })
            addView(text(name), LinearLayout.LayoutParams(0, -2, 1f))
            addView(text(status, dim = !owned))
        }
        addRow(controls(), row, bottomMarginDp = 6)
    }

    fun completion(have: Int, total: Int) {
        val bar = android.widget.ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = total
            progress = have
            progressTintList = ColorStateList.valueOf(ACCENT)
            contentDescription = "$have of $total collected"
        }
        addRow(controls(), bar)
    }

    fun addNote(value: String) {
        addRow(controls(), text(value, dim = true), bottomMarginDp = 12)
    }

    fun add(view: View) {
        addRow(controls(), view, bottomMarginDp = 8)
        if (view is TextView) return
        val tagStr = view.tag as? String
        val title = tagStr?.removePrefix("choice:")?.removePrefix("toggle:")?.removePrefix("slider:")
            ?: firstLabel(view) ?: return
        val help = descriptions.remove(view) ?: describe(title)
        if (help.isNotBlank()) addNote(help)
    }

    fun openDropdown(title: String, options: List<String>, selected: Int, pick: (Int) -> Unit) {
        val anchor = groups[activeGroup]?.controls?.findViewWithTag<View>(title) ?: return
        if (options.isEmpty()) return
        val list = column()
        val scroll = ScrollView(context).apply {
            addView(list)
            isVerticalScrollBarEnabled = true
            setBackgroundColor(Color.TRANSPARENT)
        }
        val popup = PopupWindow(scroll, anchor.width, -2, true).apply {
            isOutsideTouchable = true
            elevation = dpF(16f)
            inputMethodMode = PopupWindow.INPUT_METHOD_NOT_NEEDED
            setBackgroundDrawable(fill(POPUP_BG, 12f, BORDER_OUTER, maxOf(2, dp(1))))
        }
        val inset = dp(8)
        list.setPadding(inset, inset, inset, inset)
        options.forEachIndexed { index, name ->
            val isActive = index == selected
            val item = horizontal().apply {
                minimumHeight = maxOf(dp(38), (paneFont * 2.0f).roundToInt())
                setPadding(dp(12), dp(6), dp(12), dp(6))
                isSelected = isActive
                isFocusable = true
                isClickable = true
                background = StateListDrawable().apply {
                    addState(
                        intArrayOf(android.R.attr.state_focused),
                        fill(BAR_FOCUSED, 8f, BORDER_FOCUSED, maxOf(2, dp(1)))
                    )
                    addState(
                        intArrayOf(android.R.attr.state_pressed),
                        fill(BAR_FOCUSED, 8f, BORDER_FOCUSED, maxOf(2, dp(1)))
                    )
                    addState(
                        intArrayOf(),
                        if (isActive) fill(BAR_SELECTED, 8f, BORDER_SELECTED, maxOf(1, dp(1)))
                        else fill(Color.TRANSPARENT, 8f)
                    )
                }
                addView(TextView(context).apply {
                    text = name
                    includeFontPadding = false
                    typeface = if (isActive) bold else regular
                    textSize = 13.5f * scale
                    setTextColor(if (isActive) TEXT else TEXT_SOFT)
                }, LinearLayout.LayoutParams(0, -2, 1f))
                if (isActive) {
                    addView(TextView(context).apply {
                        text = "✓"
                        includeFontPadding = false
                        typeface = bold
                        textSize = 13.5f * scale
                        setTextColor(ACCENT_TITLE)
                        setPadding(dp(8), 0, 0, 0)
                    })
                }
                setOnClickListener { popup.dismiss(); pick(index) }
                setOnKeyListener { _, key, event ->
                    when (key) {
                        KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_ESCAPE -> {
                            if (event.action == KeyEvent.ACTION_UP) popup.dismiss()
                            true
                        }
                        KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER -> {
                            if (event.action == KeyEvent.ACTION_UP) performClick()
                            true
                        }
                        else -> false
                    }
                }
            }
            list.addView(item, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(3) })
        }
        list.measure(
            View.MeasureSpec.makeMeasureSpec(anchor.width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED)
        )
        popup.height = minOf(list.measuredHeight + dp(4), popup.getMaxAvailableHeight(anchor))
        popup.showAsDropDown(anchor, 0, dp(4))
        val current = list.getChildAt(selected.coerceIn(options.indices))
        current.requestFocus()
        scroll.post { scroll.scrollTo(0, (current.bottom - scroll.height + inset).coerceAtLeast(0)) }
    }

    fun show(categories: Collection<String>, current: String, select: (String) -> Unit) {
        applyInsets(0, 0, 0, 0)
        root.setBackgroundColor(BACKGROUND)

        // Header row matching Ocarina ReTuned: clean white "Settings" left, controller legend right.
        val header = horizontal().apply {
            setPadding(dp(2), 0, dp(2), maxOf(dp(10), (8f * menuPixels).roundToInt()))
        }
        header.addView(TextView(context).apply {
            text = "Settings"
            includeFontPadding = false
            typeface = bold
            textSize = 18.5f * scale
            setTextColor(TEXT)
        }, LinearLayout.LayoutParams(0, -2, 1f))
        if (landscape) {
            val legend = TextView(context).apply {
                text = "L / R: Tabs     Stick / D-pad: Move     Right / A: Edit     B: Back"
                includeFontPadding = false
                typeface = regular
                textSize = 12.5f * scale
                setTextColor(MUTED)
            }
            headerLegend = legend
            header.addView(legend)
        }
        root.addView(header)

        // Unified rounded bordered outer container holding top tabs + abutting two-pane split.
        val container = column().apply {
            background = fill(LEFT_PANE_BG, 14f)
            foreground = fill(Color.TRANSPARENT, 14f, BORDER_OUTER, maxOf(1, dp(1)))
            outlineProvider = ViewOutlineProvider.BACKGROUND
            clipToOutline = true
        }

        val tabHeight = maxOf((paneFont * 2.65f).roundToInt(), dp(50))
        val tabs = horizontal().apply { setBackgroundColor(TAB_BAR_BG) }
        val strip = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            isFillViewport = true
            setBackgroundColor(TAB_BAR_BG)
            addView(tabs)
        }
        for (name in categories) {
            val activeTab = name == current
            fun tabBackground(active: Boolean): LayerDrawable {
                val rgb = ACCENT and 0xFFFFFF
                val fade = GradientDrawable(
                    GradientDrawable.Orientation.TOP_BOTTOM,
                    intArrayOf(rgb, rgb or ((if (active) 64 else 36) shl 24))
                )
                val underline = GradientDrawable().apply {
                    setColor(if (active) ACCENT else (rgb or (170 shl 24)))
                    cornerRadius = dpF(2f)
                }
                return LayerDrawable(arrayOf(fade, underline)).apply {
                    val inset = dp(if (active) 8 else 12)
                    setLayerInset(1, inset, 0, inset, 0)
                    setLayerHeight(1, maxOf(3, dpF(if (active) 3.5f else 2.5f).roundToInt()))
                    setLayerGravity(1, Gravity.BOTTOM or Gravity.FILL_HORIZONTAL)
                }
            }
            val tab = TextView(context).apply {
                background = if (activeTab) tabBackground(true) else StateListDrawable().apply {
                    for (state in listOf(
                        android.R.attr.state_focused,
                        android.R.attr.state_pressed,
                        android.R.attr.state_hovered
                    )) {
                        addState(intArrayOf(state), tabBackground(false))
                    }
                    addState(intArrayOf(), fill(Color.TRANSPARENT))
                }
                text = name
                gravity = Gravity.CENTER
                includeFontPadding = false
                typeface = if (activeTab) bold else regular
                textSize = 14.5f * scale
                isSingleLine = true
                isSelected = activeTab
                setTextColor(if (activeTab) TEXT else MUTED)
                isFocusable = false
                setPadding(dp(8), 0, dp(8), 0)
                setOnClickListener { select(name) }
                minimumWidth = dp(64)
            }
            tabs.addView(tab, LinearLayout.LayoutParams(0, tabHeight, 1f))
            if (activeTab) strip.post { strip.scrollTo(tab.left - (strip.width - tab.width) / 2, 0) }
        }
        container.addView(strip, LinearLayout.LayoutParams(-1, tabHeight))
        container.addView(
            View(context).apply { setBackgroundColor(BORDER_DIVIDER) },
            LinearLayout.LayoutParams(-1, maxOf(1, dpF(1.5f).roundToInt()))
        )

        val body = object : LinearLayout(context) {
            override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                val width = MeasureSpec.getSize(widthMeasureSpec)
                val preferred = width * 0.42f
                val leftWidth = preferred.coerceIn(15f * paneFont, 26f * paneFont)
                getChildAt(0).layoutParams.width =
                    (if (landscape) leftWidth else minOf(preferred, leftWidth)).roundToInt()
                super.onMeasure(widthMeasureSpec, heightMeasureSpec)
            }
        }
        body.gravity = Gravity.TOP

        fun scrolling(list: LinearLayout) = ScrollView(context).apply {
            isVerticalScrollBarEnabled = true
            isScrollbarFadingEnabled = true
            scrollBarStyle = View.SCROLLBARS_OUTSIDE_OVERLAY
            addView(list)
            isFillViewport = true
        }

        val padX = maxOf(dpF(22f), paneFont * 1.35f)
        val padY = maxOf(dpF(18f), paneFont * 1.15f).roundToInt()
        val groupScroll = scrolling(settingsList).apply {
            setBackgroundColor(LEFT_PANE_BG)
            clipToPadding = false
            setPadding(padX.roundToInt(), padY, padX.roundToInt(), padY)
        }
        body.addView(groupScroll, LinearLayout.LayoutParams(0, -1))
        body.addView(
            View(context).apply { setBackgroundColor(BORDER_DIVIDER) },
            LinearLayout.LayoutParams(maxOf(1, dp(1)), -1)
        )

        val rightPadX = (padX * 1.2f).roundToInt()
        val detailHeader = column().apply {
            setPadding(rightPadX, padY, rightPadX, dp(10))
            addView(editorTitle)
            addView(editorSubtitle)
            addView(
                View(context).apply { setBackgroundColor(BORDER_DIVIDER) },
                LinearLayout.LayoutParams(-1, maxOf(1, dp(1))).apply { topMargin = dp(12) }
            )
        }
        val panel = column().apply {
            setBackgroundColor(RIGHT_PANE_BG)
            addView(detailHeader, LinearLayout.LayoutParams(-1, -2))
            contentScroll = scrolling(content).apply {
                clipToPadding = false
                setPadding(rightPadX, dp(6), rightPadX, padY)
            }
            addView(contentScroll, LinearLayout.LayoutParams(-1, 0, 1f))
        }
        body.addView(panel, LinearLayout.LayoutParams(0, -1, 1f))
        container.addView(body, LinearLayout.LayoutParams(-1, 0, 1f))
        root.addView(container, LinearLayout.LayoutParams(-1, 0, 1f))
    }

    val scrollPosition: Int get() = contentScroll.scrollY
    val currentGroup: String get() = activeGroup

    fun restoreScroll(position: Int) {
        contentScroll.post { contentScroll.scrollTo(0, position) }
    }

    data class Position(val category: String, val group: String, val control: Int, val scroll: Int)

    fun position(category: String) =
        Position(category, activeGroup, targets().indexOf(root.findFocus()), scrollPosition)

    fun restore(position: Position?, preferredGroup: String? = null) {
        val group = position?.group?.takeIf(groups::containsKey)
            ?: preferredGroup?.takeIf(groups::containsKey)
            ?: groups.keys.firstOrNull()
            ?: return
        selectGroup(group)
        if (!root.isInTouchMode) {
            val target = position?.let { targets().getOrNull(it.control) }
            if (target?.requestFocus() != true) focusGroup()
        }
        position?.let { restoreScroll(it.scroll) }
    }
}
