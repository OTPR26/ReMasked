// SPDX-License-Identifier: GPL-2.0-or-later
package org.citra.citra_emu.activities

import android.content.res.ColorStateList
import android.content.Intent
import android.graphics.Color
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Gravity
import android.view.View
import android.widget.*
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.preference.PreferenceManager
import org.citra.citra_emu.features.settings.model.view.InputBindingSetting
import org.citra.citra_emu.BuildConfig
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.display.ReMaskedCast
import org.citra.citra_emu.display.SecondaryDisplayLayout
import org.citra.citra_emu.features.settings.model.*
import org.citra.citra_emu.features.settings.utils.SettingsFile
import org.citra.citra_emu.utils.*
import kotlin.math.roundToInt

/** The same Settings view opens from the launcher and during gameplay. */
class DekuiSettingsActivity : AppCompatActivity() {
    private lateinit var store: DekuiPresentationStore
    private lateinit var menu: ReMaskedSettingsView
    private var page="General"
    private var captureRelease=false
    private var generatingMod=false
    private val prefs by lazy { PreferenceManager.getDefaultSharedPreferences(this) }
    private val purple = ReMaskedSettingsView.ACCENT
    private val sections = linkedMapOf(
        "General" to listOf("General", "Data", "Accessibility", "About"),
        "Graphics" to listOf("Graphics", "HUD"),
        "Audio" to listOf("Audio"),
        "Controls" to listOf("Controls", "Touch"),
        "Gameplay" to listOf("Restoration Fixes", "Quality of Life", "Difficulty"),
        "Editor" to listOf("Editor"),
        "Progress" to listOf("Progress"),
        "Mods" to listOf("Models", "Mods")
    )
    private val pages = sections.keys.toList()
    private val inGame by lazy { intent.getBooleanExtra(GAMEPLAY, false) }
    private var presentationChanged = false
    private var configChanged = false

    companion object {
        const val GAMEPLAY = "remasked.gameplay"
        const val PRESENTATION_CHANGED = "remasked.presentationChanged"
        const val CONFIG_CHANGED = "remasked.configChanged"
        const val GAME_ACTION = "remasked.gameAction"
        const val EDIT_TOUCH_LAYOUT = "editTouchLayout"
        const val CHOOSE_ROM = "chooseRom"
    }

    private var size = 100
    private var restoreScroll: Int? = null
    private var editingSlider = false
    private val tabGroups = mutableMapOf<String, String>()
    private val picker=registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri ->
        if(uri!=null) {
            runCatching { DekuiTextureStorage.select(uri) }.onFailure { error(it) }
            render()
        }
    }
    private val driverPicker = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) changeDriver {
            GpuDriverHelper.activatePackage(uri)
        }
    }

    private fun changeDriver(action: () -> Unit) {
        val dialog = android.app.AlertDialog.Builder(this).setMessage("Updating Vulkan driver…")
            .setCancelable(false).show()
        lifecycleScope.launch {
            try {
                withContext(Dispatchers.IO) { action() }
            } catch (e: Exception) {
                error(e)
            } finally {
                dialog.dismiss()
                if (!isFinishing && !isDestroyed) render()
            }
        }
    }

    private fun driverSetting() {
        if (!GpuDriverHelper.supportsCustomDriverLoading()) return
        val active = GpuDriverHelper.customDriverData.name ?: "System driver"
        menu.add(menu.choiceRow("Vulkan driver", active) {
            if (inGame) {
                Toast.makeText(this, "Change the Vulkan driver from startup Settings.", Toast.LENGTH_LONG).show()
            } else {
                openOptions("Vulkan driver", listOf("System driver", "Choose driver ZIP…"),
                    if (active == "System driver") 0 else -1) { index ->
                    if (index == 0) changeDriver { GpuDriverHelper.installDefaultDriver() }
                    else driverPicker.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
                }
            }
        })
    }

    private val modRomPicker=registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri->
        if(uri!=null)runCatching { DekuiAdultLinkSetup.selectRom(this,uri);render() }.onFailure { error(it) }
    }
    private val modTexturePicker=registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri->
        if(uri!=null)runCatching { DekuiAdultLinkSetup.selectPack(this,uri);render() }.onFailure { error(it) }
    }
    private val tpRomPicker=registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri->
        if(uri!=null)runCatching { DekuiTwilightLinkSetup.selectRom(this,uri);render() }.onFailure { error(it) }
    }
    private val tpTexturePicker=registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri->
        if(uri!=null)runCatching { DekuiTwilightLinkSetup.selectPack(this,uri);render() }.onFailure { error(it) }
    }
    private val pakPicker=registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri->
        if(uri!=null)generateMod(pak=uri)
    }
    private val translationPicker=registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri->
        if(uri!=null)importTranslation(uri)
    }
    private fun importTranslation(uri:android.net.Uri) {
        val dialog = android.app.AlertDialog.Builder(this).setMessage("Importing translation pack…")
            .setCancelable(false).show()
        lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) { runCatching { DekuiTranslationSetup.importZip(this@DekuiSettingsActivity, uri) } }
            dialog.dismiss()
            if (isFinishing || isDestroyed) return@launch
            result.onSuccess { summary ->
                val message = buildString {
                    append("Installed ${summary.packName} (${summary.copiedFiles} files).")
                    if (summary.skippedProtected > 0) {
                        append(" ${summary.skippedProtected} ReMasked HUD layout(s) preserved.")
                    }
                }
                Toast.makeText(this@DekuiSettingsActivity, message, Toast.LENGTH_LONG).show()
                render()
            }.onFailure { error(it) }
        }
    }
    @Suppress("DEPRECATION")
    private fun generateMod(dark:Boolean=false,twilight:Boolean=false,pak:android.net.Uri?=null) {
        if(generatingMod)return
        generatingMod=true
        val dialog=android.app.ProgressDialog(this).apply { setTitle(if(pak!=null)"Importing PAK player model"else if(twilight)"Creating Twilight Princess Link"else if(dark)"Creating Dark Link"else"Creating Adult Link");setMessage("Preparing…");setCancelable(false);show() }
        lifecycleScope.launch {
            val result=withContext(Dispatchers.IO){runCatching {
                val progress:(String)->Unit={message->runOnUiThread { dialog.setMessage(message) }}
                if(pak!=null)DekuiPakSetup.importModel(this@DekuiSettingsActivity,pak,progress)
                else if(twilight)DekuiTwilightLinkSetup.generate(this@DekuiSettingsActivity,progress)
                else if(dark)DekuiAdultLinkSetup.generateDarkLink(this@DekuiSettingsActivity,progress)
                else DekuiAdultLinkSetup.generate(this@DekuiSettingsActivity,progress)
            }}
            generatingMod=false;dialog.dismiss()
            result.onSuccess { Toast.makeText(this@DekuiSettingsActivity,it,Toast.LENGTH_LONG).show() }.onFailure { error(it) }
            render()
        }
    }
    private fun choice(title: String, options: List<String>, selected: Int, change: (Int) -> Unit) {
        menu.add(menu.choiceRow(title, options[selected]) { openOptions(title, options, selected, change) })
    }

    private fun openOptions(title: String, options: List<String>, selected: Int = -1, change: (Int) -> Unit) {
        menu.openDropdown(title, options, selected) { index ->
            restoreScroll = menu.scrollPosition
            val previous = menu
            if (index != selected) change(index)
            if (menu === previous) render()
        }

    }

    private fun goBack() {
        if (::menu.isInitialized && menu.closeDetails()) return
        if (editingSlider) {
            editingSlider = false
            (currentFocus as? SeekBar)?.let { menu.styleSeekBar(it, false) }
            return
        }
        if (::menu.isInitialized && !menu.root.isInTouchMode && !menu.sidebarFocused()) {
            if (menu.focusGroup()) return
        }
        finish()
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        if (NativeLibrary.isRunning() != inGame) { finish(); return }
        presentationChanged = state?.getBoolean(PRESENTATION_CHANGED) ?: false
        configChanged = state?.getBoolean(CONFIG_CHANGED) ?: false
        publishResult()
        requestedOrientation = if (inGame) android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LOCKED
            else android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        onBackPressedDispatcher.addCallback(this, object : androidx.activity.OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (DekuiAndroidMenu.capture >= 0) {
                    DekuiAndroidMenu.cancel()
                    render()
                } else goBack()
            }
        })
        WindowCompat.setDecorFitsSystemWindows(window,false)
        WindowInsetsControllerCompat(window,window.decorView).apply {
            hide(WindowInsetsCompat.Type.systemBars())
            systemBarsBehavior=WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
        store=DekuiPresentationStore(this)
        page=(state?.getString("page") ?: intent.getStringExtra("page"))?.let { target -> sections.entries.firstOrNull { target == it.key || target in it.value }?.key } ?: "General"
        runCatching {
            Settings().loadSettings()
            val legacySize = 80 + store.read().optInt("android_menu_text_size", 20)
            size = prefs.getInt("ReMaskedSettingsScale", legacySize).coerceIn(50, 125)
            render()
        }
            .onFailure { error(it);finish() }
    }
    override fun onSaveInstanceState(state: Bundle) {
        state.putString("page",page)
        state.putBoolean(PRESENTATION_CHANGED, presentationChanged)
        state.putBoolean(CONFIG_CHANGED, configChanged)
        super.onSaveInstanceState(state)
    }
    private fun publishResult(action: String? = null) {
        if (!inGame) return
        setResult(RESULT_OK, Intent().apply {
            putExtra(PRESENTATION_CHANGED, presentationChanged)
            putExtra(CONFIG_CHANGED, configChanged)
            putExtra(GAME_ACTION, action)
        })
    }
    private fun returnToGame(action: String) {
        publishResult(action)
        finish()
    }
    override fun onStop() { DekuiAndroidMenu.launcherCapture=false;DekuiAndroidMenu.cancel();super.onStop() }
    private fun error(t: Throwable) { Toast.makeText(this,t.message ?: "Could not save settings",Toast.LENGTH_LONG).show() }
    private fun update(vararg values: Pair<String,Any>): Boolean =
        runCatching { store.update(values.toMap()) }.onSuccess {
            presentationChanged = true
            publishResult()
        }.onFailure { error(it) }.isSuccess
    private fun save(vararg settings: AbstractSetting) {
        if (!SettingsFile.saveDekuiSettings(settings.asList())) {
            error(IllegalStateException("Could not save settings"))
            Settings().loadSettings()
            render()
        } else {
            configChanged = true
            publishResult()
        }
    }
    private fun addButton(text: String, action: () -> Unit) = menu.add(menu.button(text, action = action))
    private fun note(text: String) = menu.addNote(text)
    private var nestedHeadings = false
    private var renderedPage = ""
    private fun section(text: String) {
        if (nestedHeadings) menu.add(menu.text(text, heading = true)) else menu.group(text)
    }
    private fun info(label: String, value: String) = menu.add(menu.info(label, value))
    private fun percent(value: Float) = "${value.roundToInt()}%"
    private fun multiplier(value: Float) = "%.2f×".format(value)
    private fun pixels(value: Float) = "${value.roundToInt()} px"
    private fun hudPercent(value: Float) = percent(100 + 5 * value)
    private fun toggle(text: String, current: Boolean, change: (Boolean) -> Unit) =
        menu.add(menu.toggle(text, current, change))
    private fun bool(text: String,key: String,default: Boolean=false) { toggle(text,store.read().optBoolean(key,default)) { update(key to it) } }
    private fun nativeBool(text: String,setting: BooleanSetting) { toggle(text,setting.boolean) { setting.boolean=it;save(setting) } }
    private fun slider(text: String,current: Float,min: Float,max: Float,step: Float=1f,
                       format: (Float) -> String = { "%.2f".format(it) },
                       reset: (() -> Float?)? = null, save: (Float)->Unit) {
        val caption = menu.text(format(current), dim = true).apply {
            setTextColor(purple)
        }
        val seek=SeekBar(this).apply {
            this.max=((max-min)/step).toInt();progress=((current-min)/step).toInt().coerceIn(0,this.max)
            menu.styleSeekBar(this, false)
            contentDescription=text
            setOnFocusChangeListener { _, focused ->
                if (!focused && editingSlider) {
                    editingSlider = false
                    if (page == "Editor") post { if (page == "Editor") render() }
                }
                menu.styleSeekBar(this, focused && editingSlider)
            }
            setOnSeekBarChangeListener(object: SeekBar.OnSeekBarChangeListener {
                var touched=false
                override fun onProgressChanged(view: SeekBar,value: Int,fromUser: Boolean) {
                    val chosen=min+value*step;caption.text=format(chosen)
                    if(fromUser && !touched)save(chosen)
                }
                override fun onStartTrackingTouch(view: SeekBar) { touched=true }
                override fun onStopTrackingTouch(view: SeekBar) { touched=false;save(min+view.progress*step) }
            })
        }
        menu.add(menu.sliderRow(text, caption, seek, reset?.let { restore ->
            {
                restore()?.let { value ->
                    seek.progress = ((value - min) / step).roundToInt().coerceIn(0, seek.max)
                    caption.text = format(value)
                }
            }
        }))
    }
    private fun number(text: String,key: String,default: Float,min: Float,max: Float,step: Float=1f,
                       resettable: Boolean = false,
                       format: (Float) -> String = { if (step % 1f == 0f) it.roundToInt().toString() else "%.2f".format(it) }) {
        val reset: (() -> Float?)? = if (resettable) {
            { if (update(key to default)) default else null }
        } else null
        slider(text,store.read().optDouble(key,default.toDouble()).toFloat(),min,max,step,format,reset) {
            update(key to it)
        }
    }
    private var missingOnly = false
    private var trackerSlot = 0
    private val drafts = mutableMapOf<Int, ReMaskedSave>()
    private var atlasAttempted = false
    private var trackerAtlas: android.graphics.Bitmap? = null
    private val maskNames = listOf("Deku", "Goron", "Zora", "Fierce Deity", "Truth", "Kafei", "All-Night",
        "Bunny Hood", "Keaton", "Garo", "Romani", "Circus Leader", "Postman", "Couple", "Great Fairy",
        "Gibdo", "Don Gero", "Kamaro", "Captain", "Stone", "Bremen", "Blast", "Scents", "Giant")
    private val songs = linkedMapOf(6 to "Sonata of Awakening", 7 to "Goron Lullaby", 8 to "New Wave Bossa Nova",
        9 to "Elegy of Emptiness", 10 to "Oath to Order", 12 to "Song of Time", 13 to "Song of Healing",
        14 to "Epona’s Song", 15 to "Song of Soaring", 16 to "Song of Storms", 24 to "Lullaby Intro")
    private val temples = listOf("Woodfall", "Snowhead", "Great Bay", "Stone Tower")
    private val dungeonItems = listOf("Boss key", "Compass", "Map")
    private val houses = listOf("Swamp", "Oceanside")
    private val remains = listOf("Odolwa", "Goht", "Gyorg", "Twinmold")
    private val tools = linkedMapOf(0 to "Ocarina", 1 to "Bow", 2 to "Fire Arrow", 3 to "Ice Arrow",
        4 to "Light Arrow", 6 to "Bomb", 7 to "Bombchu", 8 to "Deku Stick", 9 to "Deku Nut",
        10 to "Magic Bean", 12 to "Powder Keg", 13 to "Pictograph Box", 14 to "Lens of Truth",
        15 to "Hookshot", 16 to "Great Fairy’s Sword")
    private val bottles = listOf("Empty bottle", "Red potion", "Green potion", "Blue potion", "Fairy",
        "Deku Princess", "Milk", "Half milk", "Fish", "Bugs", "Blue fire", "Poe", "Big Poe",
        "Spring water", "Hot spring water", "Zora egg", "Gold dust", "Mushroom", "Seahorse", "Chateau Romani")

    private fun confirmSaveOverwrite(fileNumber: Int, save: ReMaskedSave) {
        val dialog = android.app.AlertDialog.Builder(this)
            .setMessage("Overwrite File $fileNumber with these edits?")
            .setNegativeButton(android.R.string.cancel, null)
            .setPositiveButton("Overwrite File $fileNumber") { _, _ ->
                runCatching { check(!NativeLibrary.isRunning()); save.commit() }
                    .onSuccess { render() }.onFailure { error(it) }
            }.show()
        dialog.getButton(android.app.AlertDialog.BUTTON_NEGATIVE).requestFocus()
    }

    private fun saveTools(editor: Boolean) {
        if (editor) {
            menu.sectionHeading("Live cheats")
            section("Gameplay cheats")
            nestedHeadings = true
            cheats()
            nestedHeadings = false
            menu.sectionHeading("Save editor")
            menu.groupNotice = if (inGame)
                "Edits take effect immediately. Save in game to keep them, or quit without saving to discard them. Changing quest items or dungeon progress can affect story events."
            else
                "Applying changes overwrites the selected save file. Changing quest items or dungeon progress can affect story events."
        }
        if (DekuiStorage.isEuropean(this)) {
            section(if (editor) "Save editor" else "Overall completion")
            note("These save tools currently support USA Rev 1.")
            return
        }
        val save: ReMaskedSave
        if (inGame) {
            val live = NativeLibrary.readLiveSave()
            if (live == null) {
                section(if (editor) "Stats & meters" else "Overall completion")
                note("Load a file in gameplay to use the live save tools.")
                return
            }
            trackerSlot = live.last().toInt()
            save = if (editor) drafts.getOrPut(trackerSlot) { ReMaskedSave(live) } else ReMaskedSave(live)
        } else {
            section("Save file")
            choice("File", (1..3).map { "File $it" }, trackerSlot) { trackerSlot = it }
            val id = "0".repeat(32)
            val dir = java.io.File(DekuiStorage.root(this), "sdmc/Nintendo 3DS/$id/$id/title/00040000/00125500/data/00000001")
            if (!java.io.File(dir, "save$trackerSlot.bin").isFile) { note("This file has no saved game."); return }
            save = try {
                if (editor) drafts.getOrPut(trackerSlot) { ReMaskedSave(dir, trackerSlot) }
                else ReMaskedSave(dir, trackerSlot)
            } catch (e: Exception) { note(e.message ?: "Could not read this save."); return }
        }
        if (editor) {
            if (save.hasCheckpoint()) { note("Load this Classic Saving file to edit it in gameplay."); return }
            fun applyLive() {
                if (!inGame || !save.changed()) return
                if (NativeLibrary.applyLiveSave(save.baseline(), save.edited())) {
                    save.acceptLiveEdit()
                    return
                }
                Toast.makeText(this, "The active file changed. Your edit was not applied.", Toast.LENGTH_LONG).show()
                drafts.remove(trackerSlot)
            }
            if (!inGame && save.changed()) {
                val fileNumber = trackerSlot + 1
                addButton("Apply to File $fileNumber") { confirmSaveOverwrite(fileNumber, save) }
                addButton("Discard edits") { drafts.remove(trackerSlot); render() }
            }
            fun editField(label: String, current: String, hint: String, type: Int,
                          valid: (String) -> Boolean, update: (String) -> Unit) {
                menu.add(menu.choiceRow(label, current) {
                    val input = android.widget.EditText(this).apply {
                        inputType = type
                        setText(current)
                        setSelectAllOnFocus(true)
                    }
                    val dialog = android.app.AlertDialog.Builder(this)
                        .setTitle(label)
                        .setMessage(hint)
                        .setView(input)
                        .setNegativeButton("Cancel", null)
                        .setPositiveButton(if (inGame) "Apply" else "Done", null)
                        .show()
                    dialog.getButton(android.app.AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                        val next = input.text.toString()
                        if (valid(next)) {
                            update(next)
                            applyLive()
                            dialog.dismiss()
                            render()
                        } else {
                            input.error = hint
                        }
                    }
                    input.requestFocus()
                })
            }
            menu.group("Stats & meters", if (inGame) "Editing active File ${trackerSlot+1}. Save in game to keep edits." else "Editing File ${trackerSlot+1}. Apply changes under Save file.")
            editField("Player name", save.playerName(), "Enter a name of 1 to 8 characters.",
                android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS,
                ReMaskedSave::validPlayerName, save::setPlayerName)
            slider("Heart capacity", save.word(ReMaskedSave.HEARTS)/16f, 3f, 20f, format = { it.toInt().toString() }) {
                save.setHearts(it.toInt()); applyLive(); if (!editingSlider) render()
            }
            slider("Current health", (save.word(ReMaskedSave.HEALTH)/4f).coerceAtLeast(1f), 1f,
                save.word(ReMaskedSave.HEARTS)/4f, format = { "%.2f hearts".format(it/4f) }) {
                save.setHealth(it.toInt()); applyLive(); if (!editingSlider) render()
            }
            slider("Rupees", save.word(ReMaskedSave.RUPEES).toFloat(), 0f, save.walletLimit().toFloat(),
                format = { it.toInt().toString() }) { save.setRupees(it.toInt()); applyLive(); if (!editingSlider) render() }
            if (save.value(0x146) != 0) slider("Magic", save.value(0x13f).toFloat(), 0f,
                if (save.value(0x147) != 0) 96f else 48f, format = { it.toInt().toString() }) {
                save.setMagic(it.toInt()); applyLive(); if (!editingSlider) render()
            }
            section("Equipment & upgrades")
            choice("Sword", listOf("None", "Kokiri Sword", "Razor Sword", "Gilded Sword"),
                (save.value(0x17a) and 15).coerceIn(0, 3)) { save.setSword(it); applyLive() }
            choice("Shield", listOf("None", "Hero’s Shield", "Mirror Shield"),
                (save.value(0x17a) ushr 4).coerceIn(0, 2)) { save.setShield(it); applyLive() }
            for (bombs in listOf(false, true)) {
                val tier = save.upgrade(bombs)
                val levels = if (bombs) listOf("20 bombs", "30 bombs", "40 bombs") else listOf("30 arrows", "40 arrows", "50 arrows")
                val values = if (tier in 1..3) levels else listOf("Current upgrade unchanged") + levels
                choice(if (bombs) "Bomb bag" else "Quiver", values, if (tier in 1..3) tier-1 else 0) { pick ->
                    if (tier in 1..3 || pick > 0) save.setUpgrade(bombs, if (tier in 1..3) pick+1 else pick)
                    applyLive()
                }
            }
            section("Inventory & bottles")
            for ((item, name) in tools) toggle(name, save.owns(ReMaskedSave.ITEMS, item)) {
                save.setOwnedItem(item, it); applyLive(); render()
            }
            repeat(7) { i ->
                val index = save.value(ReMaskedSave.BOTTLES+i) - 0x12
                val values = if (index in bottles.indices) bottles else listOf("Current slot unchanged") + bottles
                choice("Bottle ${i+1}", values, if (index in bottles.indices) index else 0) { pick ->
                    if (index in bottles.indices || pick > 0) save.setBottle(i, 0x12 + pick - if (index in bottles.indices) 0 else 1)
                    applyLive()
                }
            }
            section("Masks")
            maskNames.forEachIndexed { i, name ->
                toggle(name, save.owns(ReMaskedSave.MASKS,0x32+i)) {
                    save.setOwnedMask(i,it); applyLive(); render()
                }
            }
            section("Quest & dungeons")
            val code = save.bombersCode()
            if (code.isEmpty()) {
                info("Bombers’ code", "Unavailable")
            } else {
                editField("Bombers’ code", code, "Use each digit from 1 to 5 exactly once.",
                    android.text.InputType.TYPE_CLASS_NUMBER, { it.toList().sorted() == "12345".toList() },
                    save::setBombersCode)
            }
            for ((bit, name) in songs + remains.mapIndexed { i, name -> i to "$name’s Remains" }) {
                toggle(name, save.flag(bit)) { save.setQuestFlag(bit,it); applyLive(); render() }
            }
            temples.forEachIndexed { i, temple ->
                menu.add(menu.text(temple, heading = true))
                dungeonItems.forEachIndexed { bit, name ->
                    toggle(name, save.value(0x1fc+i) and (1 shl bit) != 0) {
                        save.setDungeonItem(i,bit,it); applyLive(); render()
                    }
                }
                slider("Small keys", save.dungeonKeys(i).toFloat(), 0f, 9f, format = { it.toInt().toString() }) {
                    save.setDungeonKeys(i,it.toInt()); applyLive(); if (!editingSlider) render()
                }
                slider("Stray fairies", save.value(0x210+i).toFloat(), 0f, 15f, format = { it.toInt().toString() }) {
                    save.setFairies(i,it.toInt()); applyLive(); if (!editingSlider) render()
                }
            }
            houses.forEachIndexed { i, house ->
                slider("$house Skulltula tokens", save.word(0x1210+2*i).toFloat(), 0f, 30f, format = { it.toInt().toString() }) {
                    save.setTokens(i,it.toInt()); applyLive(); if (!editingSlider) render()
                }
            }
            if (inGame) {
                menu.sectionHeading("Utilities")
                menu.group("Warp & position", "Bookmark Link’s position and return to it within this room.")
                addButton("Bookmark current position") {
                    val captured = NativeLibrary.livePositionBookmark(1)
                    Toast.makeText(this, if (captured) "Position bookmarked" else "No active player", Toast.LENGTH_SHORT).show()
                    render()
                }
                if (NativeLibrary.livePositionBookmark(0)) addButton("Return to bookmarked position") {
                    val moved = NativeLibrary.livePositionBookmark(2)
                    Toast.makeText(this, if (moved) "Returned to bookmark" else "Bookmark unavailable here", Toast.LENGTH_SHORT).show()
                }
            }
            return
        }


        if (!atlasAttempted) {
            atlasAttempted = true
            lifecycleScope.launch {
                trackerAtlas = withContext(Dispatchers.IO) { runCatching { DekuiAdultLinkSetup.readProgressAtlas(this@DekuiSettingsActivity) }.getOrNull() }
                if (page == "Progress" && !isFinishing && !isDestroyed) render()
            }
        }
        val masks = maskNames.mapIndexed { i, name -> Triple(name,48+i,save.owns(ReMaskedSave.MASKS,0x32+i)) }
        val gear = tools.map { (id,name) -> Triple(name, id - (if(id>5) 1 else 0) - (if(id>11) 1 else 0),
            save.owns(ReMaskedSave.ITEMS,id)) }
        val bosses = remains.mapIndexed { i,name -> Triple(name,89+i,save.flag(i)) }
        val melodies = songs.map { (bit,name) -> Triple(name,0,save.flag(bit)) }
        val equipment = listOf(
            Triple("Gilded Sword", 77, (save.value(0x17a) and 15) == 3),
            Triple("Mirror Shield", 80, (save.value(0x17a) ushr 4) == 2),
            Triple("Largest quiver", 83, save.upgrade(false) == 3),
            Triple("Largest bomb bag", 86, save.upgrade(true) == 3))
        val categories = linkedMapOf("Boss remains" to bosses, "Ocarina songs" to melodies,
            "Inventory" to gear, "Equipment" to equipment, "Masks" to masks)
        val all = categories.values.flatten()
        val tokens = houses.indices.sumOf { save.word(0x1210+2*it).coerceIn(0,30) }
        val heartQuarters = ((save.word(ReMaskedSave.HEARTS)/16-3)*4 + (save.value(ReMaskedSave.FLAGS+3) ushr 4)).coerceIn(0,68)
        val have = all.count { it.third } + tokens + heartQuarters
        val total = all.size + 60 + 68
        val source = if (inGame) "Live progress from active File ${trackerSlot+1}." else "Last saved progress for File ${trackerSlot+1}."
        menu.sectionHeading("Completion")
        menu.progressGroup("Overall completion", source, trackerAtlas, 89, "${100*have/total}%")
        menu.completion(have, total)
        for ((name, entries) in categories) {
            val n = entries.count { it.third }
            menu.progressRow(trackerAtlas, entries.first().second, name, n == entries.size, "$n / ${entries.size}")
        }
        menu.progressRow(trackerAtlas,94,"Skulltula tokens",tokens == 60,"$tokens / 60")
        menu.progressRow(trackerAtlas,95,"Heart upgrades (quarters)",heartQuarters == 68,"$heartQuarters / 68")
        menu.sectionHeading("Checklist")
        for ((name, entries) in categories) {
            val n = entries.count { it.third }
            menu.progressGroup(name, source, trackerAtlas, entries.first().second, "$n / ${entries.size}")
            menu.completion(n, entries.size)
            toggle("Show only missing", missingOnly) { missingOnly = it; render() }
            for ((label,tile,owned) in entries) if (!missingOnly || !owned)
                menu.progressRow(trackerAtlas, tile, label, owned, if (owned) "COLLECTED" else "MISSING")
        }
        val tokenTotal = houses.indices.sumOf { save.word(0x1210+2*it) }
        menu.progressGroup("Collectibles", source, trackerAtlas, 94, "$tokenTotal / 60")
        houses.forEachIndexed { i, house ->
            val haveTokens = save.word(0x1210+2*i)
            menu.progressRow(trackerAtlas,94,"$house Skulltula tokens",haveTokens == 30,"$haveTokens / 30")
        }
        temples.forEachIndexed { i, temple ->
            val count = save.value(0x210+i)
            menu.progressRow(trackerAtlas,100,"$temple stray fairies",count == 15,"$count / 15")
        }
        menu.progressGroup("This cycle", source, trackerAtlas, 0, "Day ${save.value(0x14)}")
        info("Heart containers", "${save.word(ReMaskedSave.HEARTS)/16} / 20")
        info("Pieces toward next container", "${save.value(ReMaskedSave.FLAGS+3) ushr 4} / 4")
        info("Day", save.value(0x14).toString())
        info("Carried rupees", save.word(ReMaskedSave.RUPEES).toString())
        repeat(7) { i ->
            val item = save.value(ReMaskedSave.BOTTLES+i)
            info("Bottle ${i+1}", bottles.getOrNull(item-0x12) ?: if (item==255) "No bottle" else "Other contents")
        }
    }

    private fun iconSelection() {
        val icons = intArrayOf(R.mipmap.launcher_icon_0, R.mipmap.launcher_icon_1,
            R.mipmap.launcher_icon_2, R.mipmap.launcher_icon_3, R.mipmap.launcher_icon_4)
        val selected = LauncherIconSelection.selected(this)
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(menu.dp(14), menu.dp(12), menu.dp(14), menu.dp(12))
        }
        icons.forEachIndexed { index, drawable ->
            row.addView(object : ImageButton(this) {
                override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                    val width = View.MeasureSpec.getSize(widthMeasureSpec)
                    super.onMeasure(widthMeasureSpec, View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY))
                }
            }.apply {
                setImageResource(drawable)
                scaleType = ImageView.ScaleType.FIT_CENTER
                contentDescription = if (index == 0) "Combined icon" else "Icon $index"
                isSelected = index == selected
                isFocusable = true
                setPadding(0, 0, 0, 0)
                clipToOutline = true
                fun border(focused: Boolean) {
                    background = android.graphics.drawable.GradientDrawable().apply {
                        setColor(Color.TRANSPARENT)
                        cornerRadius = menu.dp(8).toFloat()
                        if (focused || isSelected) setStroke(menu.dp(3), if (focused) Color.WHITE else purple)
                    }
                }
                border(false)
                setOnFocusChangeListener { _, focused -> border(focused) }
                setOnClickListener {
                    if (index != selected) runCatching {
                        LauncherIconSelection.select(this@DekuiSettingsActivity, index)
                        render()
                    }.onFailure { error(it) }
                }
            }, LinearLayout.LayoutParams(0, -2, 1f).apply { if (index > 0) marginStart = menu.dp(6) })
        }
        row.tag = "App icon"
        menu.add(row)
    }
    private fun render() {
        if (::menu.isInitialized && renderedPage.isNotEmpty() && menu.currentGroup.isNotEmpty()) {
            tabGroups[renderedPage] = menu.currentGroup
        }
        val previous = if (::menu.isInitialized && renderedPage == page) menu.position(page) else null
        renderedPage = page
        editingSlider = false
        menu = ReMaskedSettingsView(this, size, prefs.getBoolean("highContrastSettings", false))
        val root = menu.root
        menu.show(pages, page) { category ->
                if (menu.currentGroup.isNotEmpty()) tabGroups[page] = menu.currentGroup
                page = category
                render()
            }
        androidx.core.view.ViewCompat.setOnApplyWindowInsetsListener(root) { _, insets ->
            val safe = insets.getInsets(WindowInsetsCompat.Type.displayCutout())
            menu.applyInsets(safe.left, safe.top, safe.right, safe.bottom)
            insets
        }
        for (name in sections.getValue(page)) {
            nestedHeadings = name in setOf("Models", "HUD", "Cheats")
            when (name) {
                "General" -> menu.sectionHeading("Interface")
                "Data" -> menu.sectionHeading("Data & Saves")
                "Graphics" -> menu.sectionHeading("Display & Performance")
                "HUD" -> menu.sectionHeading("HUD")
                "Audio" -> menu.sectionHeading("Output")
                "Controls" -> menu.sectionHeading("Controller")
                "Touch" -> menu.sectionHeading("Touch")
                "Restoration Fixes" -> menu.sectionHeading("Enhancements")
                "Cheats" -> menu.sectionHeading("Cheats & Difficulty")
                "Models" -> menu.sectionHeading("Player Models")
                "About" -> menu.sectionHeading("System")
            }
            menu.group(if (name == "Mods") "PAK Loader" else name)
            addSection(name)
        }
        setContentView(root)
        menu.restore(previous, preferredGroup = tabGroups[page])
        restoreScroll?.let(menu::restoreScroll)
        restoreScroll = null
    }
    private fun addSection(name: String) {
        when(name) {
            "General" -> {
                section("Appearance")
                val saveMenuSize: (Float) -> Unit = {
                    size = it.toInt()
                    prefs.edit().putInt("ReMaskedSettingsScale", size).apply()
                    render()
                }
                slider("Menu size", size.toFloat(), 50f, 125f, format = { "%.2f×".format(it / 100f) }, save = saveMenuSize)
                addButton("Reset menu size") { saveMenuSize(100f) }
                iconSelection()
                section("Language")
                val languages = if (DekuiStorage.isEuropean(this)) listOf(1, 2, 5, 3, 4) else listOf(1, 2, 5)
                val names = listOf("English", "Français", "Español", "Deutsch", "Italiano").take(languages.size)
                val language=NativeLibrary.getDekuiGameLanguage()
                choice("Game language",names,languages.indexOf(language).coerceAtLeast(0)) { index->
                    if(!NativeLibrary.setDekuiGameLanguage(languages[index])) {
                        error(IllegalStateException("Could not save the game language. Try selecting it again."))
                    }
                    render()
                }
                note("Applies when you start the game. Settings menus remain in English.")
                bool("Show frame rate","show_performance")
            }
            "Graphics" -> graphics()
            "Mods" -> {
                val ready = DekuiPakSetup.canImport(this)
                val help = when {
                    inGame -> "Return to the launcher and open Settings → Mods to import a player model."
                    !ready -> "Choose your game ROM before importing a player model."
                    else -> "Choose a ModLoader64 .pak file for Human Link. A successful import activates the model for the next game launch."
                }
                menu.add(menu.button("Import PAK file", help) {
                    if (!inGame && ready && !generatingMod) pakPicker.launch(arrayOf("*/*"))
                    else Toast.makeText(this, help, Toast.LENGTH_LONG).show()
                })
                note(DekuiPakSetup.description(this))
            }
            "Models" -> {
                if (inGame) {
                    note("Change the player model in startup Settings. For PAK files, open Mods → PAK Loader.")
                    return
                }
                val data=store.read()
                section("Appearance")
                val model=if(data.optBoolean("pak_link_model",false))4 else if(data.optBoolean("twilight_link_model",false))3 else if(data.optBoolean("dark_link_model",false))2 else if(data.optBoolean("adult_link_model",false))1 else 0
                choice("Player model",listOf("Original Link","Adult Link","Dark Link","Twilight Princess Link","Imported PAK model"),model) { index->
                    update("pak_link_model" to (index==4),"twilight_link_model" to (index==3),"adult_link_model" to (index==1),"dark_link_model" to (index==2));render()
                }
                if(model==3) {
                    toggle("Master Sword",data.optBoolean("twilight_link_master_sword",true)) { enabled->
                        update("twilight_link_master_sword" to enabled);render()
                    }
                    note("On: TP Master Sword and sheath. Off: your native MM3D sword. Appearance only; sword damage stays unchanged.")
                    note("Includes TP action voices. Cap animation, facial expressions and mask fitting are unfinished.")
                    section("Twilight Princess setup")
                    note(DekuiTwilightLinkSetup.description(this))
                    addButton("Select your Twilight Princess ROM") { tpRomPicker.launch(arrayOf("*/*")) }
                    addButton("Choose your TP texture pack") { tpTexturePicker.launch(android.net.Uri.parse("content://com.android.externalstorage.documents/document/primary%3ADusklight%2Ftexture_replacements")) }
                    menu.add(menu.button("Generate Twilight Princess Link mod") { generateMod(twilight=true) }.apply {
                        isEnabled=DekuiTwilightLinkSetup.canGenerate(this@DekuiSettingsActivity)&&!generatingMod
                    })
                    note("Reads your own GameCube ISO or RVZ and searches every subfolder of the selected texture pack. Source files and other mods are preserved.")
                }
                if(model==2) {
                    if(!java.io.File(org.citra.citra_emu.utils.DekuiStorage.root(this),"load/mm3d-models/dark-link/romfs/actors/zelda2_link_child_new.gar.lzs").isFile)
                        note("Dark Link is not installed. Generate the mod below from your OoT3D ROM before starting the game.")
                    note("Original OoT3D Dark Link model, red eyes and sword, with imported adult voice clips. Keeps normal MM3D abilities and your equipped shield. Sword damage stays unchanged.")
                }
                if(model==1) {
                    val colors=listOf("Green (Kokiri)","Blue (Zora)","Red (Goron)","Purple","Black","White","Gold")
                    val current=data.optInt("adult_link_tunic_color",0).coerceIn(0,6)
                    fun available(color:Int,master:Boolean):Boolean {
                        val variant=if(master)"master"else"kokiri"
                        val suffix=if(color==1)"-blue"else if(color==2)"-red"else""
                        return java.io.File(org.citra.citra_emu.utils.DekuiStorage.root(this),"load/mm3d-models/adult-link/variants/$variant$suffix/romfs/actors/zelda2_link_child_new.gar.lzs").isFile
                    }
                    val master=data.optBoolean("adult_link_master_sword",false)
                    if(!available(current,master))note("The selected model is not installed. Generate the mod below from your OoT3D ROM before starting the game.")
                    choice("Link's tunic color",colors,current) { index->
                        if(!available(index,master)) {
                            error(IllegalStateException("Generate the mod from your OoT3D ROM to use the original tunic colors"))
                        }else update("adult_link_tunic_color" to index)
                        render()
                    }
                    toggle("Master Sword",master) { enabled->
                        if(available(current,enabled))update("adult_link_master_sword" to enabled)
                        else error(IllegalStateException("Generate the mod from your OoT3D ROM to use this sword and tunic combination"))
                        render()
                    }
                    note("On: OoT3D Master Sword and sheath. Off: Kokiri sword and sheath. Appearance only; sword damage stays unchanged.")
                }
                if(model!=4)note("Imported models include adult voice clips. Restart the game after changing models. Facial expressions and mask fitting are unfinished.")
                if(model!=3&&model!=4) {
                section("Mod setup")
                note(DekuiAdultLinkSetup.description(this))
                addButton("Select your OoT3D ROM") { modRomPicker.launch(arrayOf("*/*")) }
                addButton("Choose your OoT3D texture pack") { modTexturePicker.launch(android.net.Uri.parse("content://com.android.externalstorage.documents/document/primary%3AROMs%2Fn3DS")) }
                menu.add(menu.button("Generate Adult Link mod") { generateMod() }.apply { isEnabled=DekuiAdultLinkSetup.canGenerate(this@DekuiSettingsActivity)&&!generatingMod })
                menu.add(menu.button("Generate Dark Link mod") { generateMod(true) }.apply { isEnabled=DekuiAdultLinkSetup.canGenerate(this@DekuiSettingsActivity)&&!generatingMod })
                note("Uses your decrypted OoT3D .3ds/.cci ROM and copies only matching textures from your pack. Original files are read-only. No full ROM copy is stored.")
                if(model==1&&!java.io.File(org.citra.citra_emu.utils.DekuiStorage.root(this),"load/mm3d-models/adult-link/romfs/actors/zelda2_link_child_new.gar.lzs").isFile)
                    note("Converted Adult Link model is not installed.")
                }
            }
            "Controls" -> controls()
            "Touch" -> {
                section("Touch controls")
                toggle("Show touch controls",EmulationMenuSettings.showOverlay) { EmulationMenuSettings.showOverlay=it }
                slider("Touch-control opacity", prefs.getInt("controlOpacity", 50).toFloat(), 0f, 100f, format = ::percent) {
                    prefs.edit().putInt("controlOpacity", it.toInt()).apply()
                }
                slider("Touch-control size", prefs.getInt("controlScale", 50) + 50f, 50f, 200f, format = ::percent) {
                    prefs.edit().putInt("controlScale", it.toInt() - 50).apply()
                }
                toggle("Touch vibration",EmulationMenuSettings.hapticFeedback) { EmulationMenuSettings.hapticFeedback=it }
                if (inGame) addButton("Edit touch-control placement") { returnToGame(EDIT_TOUCH_LAYOUT) }
                else note("Touch-control placement can be edited during gameplay.")
                addButton("Reset layout") {
                    androidx.appcompat.app.AlertDialog.Builder(this)
                        .setTitle("Reset touch layout?")
                        .setMessage("Restore the default control positions in all orientations.")
                        .setNegativeButton(android.R.string.cancel, null)
                        .setPositiveButton("Reset") { _, _ ->
                            val editor = prefs.edit()
                            prefs.all.keys.filter { it.startsWith("ReMaskedTouch-v1-") }.forEach { editor.remove(it) }
                            editor.apply()
                        }.show()
                }
                choice("Movement stick position", listOf("Fixed", "Floating"),
                    if (EmulationMenuSettings.joystickRelCenter) 1 else 0) { EmulationMenuSettings.joystickRelCenter = it == 1 }
                toggle("Equipped item artwork", prefs.getBoolean("ReMaskedTouchHud", true)) {
                    prefs.edit().putBoolean("ReMaskedTouchHud", it).apply()
                }
                choice("Face layout", listOf("Nintendo diamond", "Alternate diamond", "GameCube"),
                    prefs.getInt("ReMaskedTouchFaceLayout", 0).coerceIn(0, 2)) {
                    prefs.edit().putInt("ReMaskedTouchFaceLayout", it).apply()
                }
                section("Individual controls")
                val names = listOf("Action", "Sword", "Item X", "Item Y", "Item I", "Item II", "Target",
                    "Shield", "Start / Items menu", null, "D-pad", "Movement stick", "Camera stick")
                val controlIds = listOf(700, 701, 702, 703, 773, 774, 707, 708, 704, 705, 780, 713, 718)
                names.forEachIndexed { index, name ->
                    if (name == null) return@forEachIndexed
                    val visibility = "buttonToggle$index"
                    val scale = "controlScale-${controlIds[index]}"
                    toggle("Show $name", prefs.getBoolean(visibility, index != 12)) {
                        prefs.edit().putBoolean(visibility, it).apply()
                    }
                    slider("$name size", prefs.getInt(scale, 50) + 50f, 50f, 200f, 5f, ::percent) {
                        prefs.edit().putInt(scale, it.toInt() - 50).apply()
                    }
                }
                toggle("Show Pictograph Box", prefs.getBoolean("buttonToggle13", true)) {
                    prefs.edit().putBoolean("buttonToggle13", it).apply()
                }
                slider("Pictograph Box size", prefs.getInt("pictographScale", 50) + 50f, 50f, 200f, 5f, ::percent) {
                    prefs.edit().putInt("pictographScale", it.toInt() - 50).apply()
                }
                section("Android display")
                nativeBool("Swap screens", BooleanSetting.SWAP_SCREEN)
            }
            "Audio" -> audio()
            "HUD" -> hud()
            "Difficulty" -> difficulty()
            "Restoration Fixes" -> {
                bool("Bombers don't approach automatically","disable_bomber_approach");bool("Activate owl statues with a sword","sword_activate_owls")
                if (!DekuiStorage.isEuropean(this)) {
                    bool("Classic Song of Double Time","classic_double_time")
                    if (inGame) note("Classic saving can be changed from startup Settings.")
                    else bool("Classic saving","classic_saving")
                }
                menu.addDetails("Included gameplay fixes", listOf(
                    "Link’s forms" to "Swim quickly as Zora Link without spending magic, carry momentum across water as Deku Link, and hold A to roll as Goron Link. The D-pad gives quick access to transformation masks.",
                    "Boss fights" to "Odolwa, Goht, and Gyorg lose their oversized eye targets. Odolwa blocks less and takes damage more reliably. Twinmold takes fewer cycles, and the red Twinmold keeps its hit count when it burrows.",
                    "Ice Arrows" to "Freeze water throughout Great Bay Temple and in additional outdoor areas. The sparkling hints on freezable water are removed.",
                    "Songs and the Notebook" to "The Inverted Song of Time generally slows time to one-third speed. Repeat performances of the Elegy of Emptiness and Song of Soaring are shortened, and Notebook updates appear faster.",
                    "World and progression" to "Deku Palace and Woodfall platforms move before Link steps on them. Stone Tower blocks move faster, Captain Keeta runs at his original pace, and Link can leave sword training early. Cutscenes have fewer interruptions from Bombers and the hint stone.",
                    "Bug fixes" to "Collecting a fourth Piece of Heart plays the Heart Container sound. Targeting can reset the free camera while swimming or rolling. Fixes also prevent several freezes during the Gyorg and Twinmold fights."
                ))
            }
            "Quality of Life" -> {
                section("Link movement")
                number("Walk speed (x)","walk_speed",1f,.5f,3f,.25f,format=::multiplier)
                number("Climb speed (x)","climb_speed",1f,.5f,3f,.25f,format=::multiplier)
                number("Swim speed (x)","swim_speed",1f,.5f,3f,.25f,format=::multiplier)
                addButton("Reset movement speeds") { update("walk_speed" to 1f,"climb_speed" to 1f,"swim_speed" to 1f);render() }
                note("1x is normal speed. Walk affects grounded movement; climb affects ladders and vines. Swim includes underwater movement.")
                bool("Disable low-heart beeping","disable_low_health_beep");bool("Disable Tatl reminders","disable_tatl_reminders")
                section("Dialogue and combat")
                val dialogueLabels = listOf("Normal", "2×", "Instant")
                val dialogueSpeed = store.read().optInt("dialogue_speed", 0).coerceIn(0, 2)
                choice("Dialogue speed", dialogueLabels, dialogueSpeed) {
                    update("dialogue_speed" to it); render()
                }
                bool("Freeze time in temples & boss rooms", "stop_time_in_dungeons")
                bool("Cycle arrows with ZL/ZR while aiming", "cycle_arrows")
                note("While aiming the bow, tap ZL (Target) or ZR (Shield) to cycle between Normal, Fire, Ice, and Light arrows without equipping separate arrow slots.")
                section("Movement assists")
                bool("Roll dash", "roll_dash")
                bool("Swim burst", "swim_burst")
                bool("Climb hop", "climb_hop")
                note("Roll dash: hold A after rolling to sprint. Swim burst and climb hop: tap B while surface swimming or climbing.") }
            "Cheats" -> cheats()
            "Editor", "Progress" -> saveTools(name == "Editor")
            "Accessibility" -> {
                toggle("High-contrast Settings", prefs.getBoolean("highContrastSettings", false)) {
                    prefs.edit().putBoolean("highContrastSettings", it).apply()
                    render()
                }
                bool("Disable low-heart beeping", "disable_low_health_beep")
                bool("Disable Tatl reminders", "disable_tatl_reminders")
            }
            "About" -> {
                info("Version", BuildConfig.VERSION_NAME)
                info("Build", BuildConfig.VERSION_CODE.toString())
            }
            "Data" -> {
                val location = if (DekuiStorage.root(this) == DekuiStorage.sharedRoot(this)) "Internal storage/${DekuiStorage.sharedRoot(this).name}"
                    else "App storage"
                info("Current data folder", location)
                if (DekuiStorage.game(this).isFile) info("Game file",
                    if (DekuiStorage.isEuropean(this)) "European Rev 1 (experimental)" else "USA Rev 1")
                if (!inGame) addButton("Choose ROM") {
                    setResult(RESULT_OK, Intent().putExtra(GAME_ACTION, CHOOSE_ROM))
                    finish()
                }
                section("Custom translation pack")
                info("Translation pack", DekuiTranslationSetup.description(this))
                if (!inGame) {
                    addButton("Import translation pack (.zip)") {
                        translationPicker.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
                    }
                    if (DekuiTranslationSetup.hasInstalled(this)) {
                        addButton("Remove translation pack") {
                            DekuiTranslationSetup.remove(this)
                            Toast.makeText(this, "Translation pack removed.", Toast.LENGTH_SHORT).show()
                            render()
                        }
                    }
                }
                note("Imports RomFS fan translations (.zip containing romfs/ or message/, font/) into a dedicated layer that preserves ReMasked's single-screen HUD layouts and survives app updates.")
            }
        }
    }
    private fun cheats() {
        if (!inGame) {
            note("Load a game to use cheats.")
            return
        }
        val (ready, continuous, pending, result) = NativeLibrary.getReMaskedCheatState()
        if (ready == 0) note("Load a supported save to use cheats.")
        note("One-time cheats apply when you resume. Inventory changes can be saved with the game.")
        val status = menu.text(when {
            pending != 0 -> "Cheat queued. Resume the game to apply."
            result > 0 -> "Cheat applied."
            result < 0 -> "Cheat could not be applied."
            else -> ""
        }, dim = true)
        if (status.text.isEmpty()) status.visibility = View.GONE
        menu.add(status)
        section("One-time cheats")
        val descriptions = NativeLibrary.getReMaskedCheatLabels(false, help = true)
        NativeLibrary.getReMaskedCheatLabels(false).forEachIndexed { index, label ->
            menu.add(menu.button(label, descriptions[index]) {
                status.text = if (NativeLibrary.queueReMaskedCheat(index))
                    "Cheat queued. Resume the game to apply." else "Load a supported save to use cheats."
                status.visibility = View.VISIBLE
            }.apply { isEnabled = ready != 0; alpha = if (isEnabled) 1f else .55f })
        }
        section("Infinite resources")
        note("These cheats last until you turn them off or quit the game.")
        NativeLibrary.getReMaskedCheatLabels(true).forEachIndexed { index, label ->
            val enabled = continuous and (1 shl index) != 0
            menu.add(menu.toggle(label, enabled) { on ->
                if (!NativeLibrary.setReMaskedContinuousCheat(index, on)) {
                    Toast.makeText(this, "Load a supported save to use cheats.", Toast.LENGTH_SHORT).show()
                    render()
                }
            }.apply { isEnabled = ready != 0 || enabled })
        }
        addButton("Turn off all infinite cheats") {
            NativeLibrary.setReMaskedContinuousCheat(-1, false)
            restoreScroll = menu.scrollPosition
            render()
        }
    }

    private fun prepareHighRefresh() {
        val dialog = android.app.AlertDialog.Builder(this).setMessage("Preparing 120 FPS…")
            .setCancelable(false).show()
        lifecycleScope.launch {
            try {
                withContext(Dispatchers.IO) { ReMaskedHighRefresh.prepare(DekuiStorage.root(this@DekuiSettingsActivity)) }
                if (update(ReMaskedHighRefresh.setting to true, "interpolation_60fps" to false)) {
                    BooleanSetting.HW_SHADER.boolean = true
                    BooleanSetting.VSYNC.boolean = true
                    save(BooleanSetting.HW_SHADER, BooleanSetting.VSYNC)
                }
            } catch (e: java.io.IOException) {
                error(IllegalStateException("Could not download the RF timing patch. Check your connection and try again.", e))
            } catch (e: IllegalStateException) {
                error(e)
            } finally {
                dialog.dismiss()
                if (!isDestroyed && !isFinishing) render()
            }
        }
    }

    private fun graphics() {
        if (BooleanSetting.CUSTOM_TEXTURES.boolean && !DekuiTextureStorage.readable()) {
            val warning = menu.text(getString(R.string.remasked_texture_folder_unavailable))
            warning.accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
            menu.add(warning)
        }
        section("Display")
        val aspectValues = listOf(0, 2, 1, 3, 5)
        val secondaryEnabled = BooleanSetting.ENABLE_SECONDARY_DISPLAY
        val secondaryLayout = IntSetting.SECONDARY_DISPLAY_LAYOUT
        val dualScreen = secondaryEnabled.boolean && secondaryLayout.int != SecondaryDisplayLayout.NONE.int
        val aspectTitle = if (dualScreen) "Top screen aspect ratio" else "Aspect ratio"
        choice(aspectTitle, listOf("Original 3DS (5:3)", "4:3", "16:9", "21:9", "Stretch to fill"),
            aspectValues.indexOf(IntSetting.ASPECT_RATIO.int).coerceAtLeast(0)) {
            IntSetting.ASPECT_RATIO.int = aspectValues[it]
            save(IntSetting.ASPECT_RATIO)
        }
        choice("Screen mode", listOf("Single screen", "Dual screen"), if (dualScreen) 1 else 0) { mode ->
            secondaryEnabled.boolean = mode == 1
            if (mode == 1) secondaryLayout.int = SecondaryDisplayLayout.BOTTOM_SCREEN.int
            save(secondaryEnabled, secondaryLayout)
        }
        note("Dual screen shows the 3DS touchscreen on a second display when one is available.")
        if (dualScreen) {
            val stretch = BooleanSetting.SCREEN_BOTTOM_STRETCH
            choice("Bottom screen aspect ratio", listOf("Original 3DS (4:3)", "Stretch to fill"),
                if (stretch.boolean) 1 else 0) {
                stretch.boolean = it == 1
                save(stretch)
            }
        }
        val resolutions = (1..9).map { "${it}× · ${400 * it} × ${240 * it}" }
        choice("Internal resolution", resolutions, IntSetting.RESOLUTION_FACTOR.int.coerceIn(1, 9) - 1) {
            IntSetting.RESOLUTION_FACTOR.int = it + 1
            save(IntSetting.RESOLUTION_FACTOR)
        }
        section("Frame rate")
        val data = store.read()
        val interpolation = data.optBoolean("interpolation_60fps", true)
        val native120 = data.optBoolean(ReMaskedHighRefresh.setting, false)
        val frameRate = when {
            native120 -> 3
            !interpolation -> 0
            data.optBoolean("interpolation_cpu_vertices", true) -> 1
            else -> 2
        }
        val modes = mutableListOf("Original 30 FPS", "60 FPS CPU interpolation", "60 FPS GPU interpolation")
        val supports120 = !DekuiStorage.isEuropean(this) && ReMaskedHighRefresh.displayMode(this) != null
        if (native120 || supports120) modes.add("120 FPS (experimental)")
        choice("Frame rate", modes, frameRate) { index ->
            if (inGame && (native120 || index == 3)) {
                Toast.makeText(this, "Change 120 FPS from startup Settings.", Toast.LENGTH_LONG).show()
            } else if (index == 3) {
                prepareHighRefresh()
            } else {
                update(ReMaskedHighRefresh.setting to false, "interpolation_60fps" to (index != 0),
                    "interpolation_cpu_vertices" to (index != 2))
                if (index != 0) {
                    BooleanSetting.VSYNC.boolean = true
                    BooleanSetting.HW_SHADER.boolean = index == 2
                    save(BooleanSetting.VSYNC, BooleanSetting.HW_SHADER)
                }
            }
        }
        if (supports120 || native120) {
            note("120 FPS uses Azahar RF’s timing patch for USA Rev 1. Select it at startup. The first use needs internet. Use in-game saves in this mode.")
        }
        section("Renderer")
        driverSetting()
        val filters = resources.getStringArray(R.array.textureFilterNames).toList()
        choice("Texture filter", filters, IntSetting.TEXTURE_FILTER.int.coerceIn(filters.indices)) {
            IntSetting.TEXTURE_FILTER.int = it
            save(IntSetting.TEXTURE_FILTER)
        }
        nativeBool(getString(R.string.use_disk_shader_cache), BooleanSetting.DISK_SHADER_CACHE)
        bool("Fix bloom", "fix_bloom", true)
        bool("High-resolution pause background", "inventory_high_res_pause", true)
        bool("Low-RAM mode (3–4 GB devices)", "low_ram_mode", false)
        note("Low-RAM mode shrinks Vulkan staging memory, caps oversized custom textures at 2048 px, and uses the lightweight pause background. Applies on next launch.")
        nativeBool("VSync", BooleanSetting.VSYNC)
        if (!interpolation) nativeBool("Hardware shaders", BooleanSetting.HW_SHADER)
        nativeBool("Async shader compilation", BooleanSetting.ASYNC_SHADERS)
        menu.sectionHeading("Visuals")
        section("Custom textures")
        nativeBool("Use custom textures",BooleanSetting.CUSTOM_TEXTURES)
        note(DekuiTextureStorage.description())
        addButton("Choose texture folder") { picker.launch(android.net.Uri.parse("content://com.android.externalstorage.documents/document/primary%3AROMs%2Fn3DS")) }
        addButton("Use app texture folder") { DekuiTextureStorage.clear();render() }
        note("Folder changes apply on the next game launch.")
        section("Camera")
        number("Camera Distance (x)","camera_distance",1f,.5f,3f,.05f,resettable=true,format=::multiplier)
        number("Field of view","game_camera_fov",65f,45f,70f,.5f,resettable=true) { "%.1f°".format(it) }
        number("Enemy / NPC draw distance","actor_draw_distance",1f,1f,3f,.05f,resettable=true,format=::multiplier)
        number("Vegetation / prop draw distance","prop_draw_distance",1f,1f,3f,.05f,resettable=true,format=::multiplier)
        section("Casting")
        choice("Cast layout", listOf("Off", "Cast single screen gameplay", "Cast top screen"),
            ReMaskedCast.mode(this)) { ReMaskedCast.setMode(this, it) }
        addButton("Choose cast display…") {
            try {
                startActivity(Intent(android.provider.Settings.ACTION_CAST_SETTINGS))
            } catch (_: android.content.ActivityNotFoundException) {
                note("Open Cast from your Android device’s Quick Settings.")
            }
        }
        note("Single screen uses this device as a touch controller. Top screen keeps the 3DS touchscreen and neutral controls on this device.")
    }
    private fun audio() {
        section("Game audio")
        val volume = ScaledFloatSetting.AUDIO_VOLUME
        slider("Volume", volume.float, 0f, 100f, format = ::percent) {
            val wasMuted = volume.float == 0f
            if (it == 0f && !wasMuted) prefs.edit().putFloat("ReMaskedUnmutedVolume", volume.float).apply()
            volume.float = it
            save(volume)
            if (wasMuted != (it == 0f)) {
                restoreScroll = menu.scrollPosition
                render()
            }
        }
        toggle("Mute", volume.float == 0f) { muted ->
            if (muted) prefs.edit().putFloat("ReMaskedUnmutedVolume", volume.float).apply()
            volume.float = if (muted) 0f else prefs.getFloat("ReMaskedUnmutedVolume", 100f).coerceIn(1f, 100f)
            save(volume)
            restoreScroll = menu.scrollPosition
            render()
        }
        bool("Mute music","mute_music")
        section("Audio emulation")
        bool("Accurate HLE audio","accurate_hle_audio",true)
    }
    private fun difficulty() {
        val modifiers = listOf(
            "Weaker enhanced defense" to "weaker_enhanced_defense",
            "Disable heart drops" to "disable_heart_drops",
            "Disable rupee drops" to "disable_rupee_drops",
            "Disable fairy drops" to "disable_fairy_drops",
            "Disable magic drops" to "disable_magic_drops",
            "Disable ammo pickups" to "disable_ammo_pickups",
            "Lose rupees on death" to "lose_rupees_on_death",
            "Dying moves time forward 6 hours" to "advance_six_hours_on_death",
            "Fast time" to "fast_time",
            "World ends on death" to "world_ends_on_death",
            "Increase purchase prices and fees" to "double_prices",
        )
        number("Damage taken", "damage_multiplier", 1f, 1f, 16f, format = ::multiplier)
        number("Red potion healing", "red_potion_hearts", 20f, 1f, 20f)
        number("Blue potion healing", "blue_potion_hearts", 20f, 1f, 20f)
        number("Bottled fairy healing", "bottled_fairy_hearts", 10f, 1f, 20f)
        modifiers.forEach { bool(it.first, it.second) }
        number("Price multiplier", "price_multiplier", 2f, 2f, 3f, format = ::multiplier)
        addButton("Reset difficulty") {
            update(*modifiers.map { it.second to false }.toTypedArray(),
                "damage_multiplier" to 1, "red_potion_hearts" to 20, "blue_potion_hearts" to 20,
                "bottled_fairy_hearts" to 10, "price_multiplier" to 2)
            render()
        }
    }
    private fun calibrateGyro() {
        val data = store.read()
        val source = data.optInt("android_motion_source", org.citra.citra_emu.utils.ReMaskedControllerMotion.SOURCE_AUTO)
        val hasController = org.citra.citra_emu.utils.ReMaskedControllerMotion.activeControllerName() != null
        val useController = source == org.citra.citra_emu.utils.ReMaskedControllerMotion.SOURCE_CONTROLLER ||
            (source == org.citra.citra_emu.utils.ReMaskedControllerMotion.SOURCE_AUTO && hasController)
        val targetLabel = if (useController) {
            org.citra.citra_emu.utils.ReMaskedControllerMotion.activeControllerName() ?: "Bluetooth controller"
        } else {
            "built-in device gyro"
        }
        var cancelCalibration: (() -> Unit)? = null
        val dialog = androidx.appcompat.app.AlertDialog.Builder(this)
            .setTitle("Calibrate gyro")
            .setMessage("Keep $targetLabel still…")
            .setNegativeButton(android.R.string.cancel) { _, _ -> cancelCalibration?.invoke() }
            .setOnCancelListener { cancelCalibration?.invoke() }
            .show()
        @Suppress("DEPRECATION")
        val rotation = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
            display?.rotation ?: windowManager.defaultDisplay.rotation
        } else {
            windowManager.defaultDisplay.rotation
        }
        cancelCalibration = org.citra.citra_emu.utils.ReMaskedControllerMotion.calibrate(
            this, useController, rotation
        ) { bias, err ->
            if (isFinishing || isDestroyed) return@calibrate
            if (bias != null) {
                val prefix = if (useController) "android_controller_gyro_bias" else "android_device_gyro_bias"
                update(
                    "${prefix}_x" to bias[0].toDouble(),
                    "${prefix}_y" to bias[1].toDouble(),
                    "${prefix}_z" to bias[2].toDouble()
                )
                org.citra.citra_emu.utils.ReMaskedControllerMotion.syncConfig(this)
                dialog.setMessage("Calibration complete for $targetLabel.")
                dialog.getButton(androidx.appcompat.app.AlertDialog.BUTTON_NEGATIVE)?.text = "OK"
            } else {
                dialog.setMessage(err ?: "Calibration failed. Keep it still and try again.")
                dialog.getButton(androidx.appcompat.app.AlertDialog.BUTTON_NEGATIVE)?.text = "OK"
            }
        }
    }

    private fun controls() {
        section("Game prompts")
        bool("Hide item menu button prompts","player_hud_hide_menu_prompts")
        if (!DekuiStorage.isEuropean(this)) {
            bool("Single-screen game instructions","single_screen_text",true)
            bool("Controller neutral item prompts","controller_neutral_item_prompts",true)
        }
        section("Motion / Gyro")
        val motionData = store.read()
        val motionSource = motionData.optInt(
            "android_motion_source",
            org.citra.citra_emu.utils.ReMaskedControllerMotion.SOURCE_AUTO
        ).coerceIn(0, 3)
        info("Controller gyro", org.citra.citra_emu.utils.ReMaskedControllerMotion.statusSummary())
        choice(
            "Motion source",
            listOf("Off", "Auto (Controller → Device)", "Built-in device", "Bluetooth controller"),
            motionSource
        ) { selected ->
            update("android_motion_source" to selected)
            org.citra.citra_emu.utils.ReMaskedControllerMotion.syncConfig(this)
        }
        number("Horizontal sensitivity", "android_gyro_sensitivity_x", 1f, 0.25f, 4f, 0.05f, resettable = true) { percent(it * 100f) }
        number("Vertical sensitivity", "android_gyro_sensitivity_y", 1f, 0.25f, 4f, 0.05f, resettable = true) { percent(it * 100f) }
        val deadzoneReset: () -> Float? = { if (update("android_gyro_deadzone" to 10)) 10f else null }
        slider(
            "Gyro deadzone",
            motionData.optDouble("android_gyro_deadzone", 10.0).toFloat().coerceIn(0f, 50f),
            0f, 50f, 1f, ::percent, deadzoneReset
        ) {
            update("android_gyro_deadzone" to it.roundToInt())
            org.citra.citra_emu.utils.ReMaskedControllerMotion.syncConfig(this)
        }
        bool("Auto-zero resting drift", "android_gyro_auto_zero", true)
        bool("Invert aim X", "android_invert_aim_x", false)
        bool("Invert aim Y", "android_invert_aim_y", false)
        addButton("Calibrate gyro") { calibrateGyro() }
        note("Auto uses a paired Bluetooth or USB controller's gyro (DualSense, DS4, Switch Pro) whether handheld or docked, and falls back to this device's built-in gyro.")
        section("Controller bindings")
        val labels=listOf("A","B","X","Y","Select","Start","Home","ZL / L2: targeting","ZR / R2: shield","L / L1: item I","R / R1: item II","D-pad up","D-pad down","D-pad left","D-pad right","Left stick vertical","Left stick horizontal","Right stick vertical","Right stick horizontal","D-pad vertical axis","D-pad horizontal axis","Pictograph Box")
        fun binding(index: Int) {
            val label = labels[index]
            val capturing = DekuiAndroidMenu.capture == index
            val value = if (capturing) "Press a button or move an axis…" else DekuiAndroidMenu.bindingLabel(index).ifEmpty { "Unbound" }
            menu.add(menu.choiceRow(label, value) {
                if (capturing) {
                    DekuiAndroidMenu.cancel()
                    restoreScroll = menu.scrollPosition
                    render()
                } else {
                    openOptions(label, listOf("Assign control", "Clear binding")) { selected ->
                        if (selected == 0) {
                            DekuiAndroidMenu.launcherCapture = true
                            DekuiAndroidMenu.begin(index)
                        } else DekuiAndroidMenu.clear(index)
                    }
                }
            })
        }
        (0..14).filter { it != 6 }.forEach(::binding)
        binding(labels.lastIndex)
        addButton("Restore ReMasked controller layout") {
            androidx.appcompat.app.AlertDialog.Builder(this)
                .setTitle("Restore controller layout?")
                .setMessage("Replace your current game bindings with the ReMasked defaults.")
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton("Restore") { _, _ ->
                    runCatching {
                        org.citra.citra_emu.features.settings.model.view.InputBindingSetting.applyDekuiPcSnapshotBindings()
                        prefs.edit().remove(DekuiAndroidMenu.PICTOGRAPH_KEY).apply()
                    }.onFailure(::error)
                    restoreScroll = menu.scrollPosition
                    render()
                }.show()
        }
        section("Sticks and triggers")
        (15..20).forEach(::binding)
        section("Android controls")
        binding(6)
        if(DekuiAndroidMenu.capture>=0)addButton("Cancel binding") { DekuiAndroidMenu.cancel();render() }
    }
    private fun hud() {
        section("Overall HUD")
        number("Overall HUD scale","player_hud_scale",0f,-10f,10f,format=::hudPercent)
        number("Overall HUD opacity","player_hud_opacity",1f,0f,1f,.01f) { percent(it * 100) }
        number("Heart spacing","player_hud_heart_spacing",0f,-40f,40f)
        number("Magic meter height","player_hud_magic_height",0f,-10f,10f,format=::hudPercent)
        val elements = listOf("D-pad" to "dpad", "Magic meter" to "magic", "Hearts" to "hearts",
            "Buttons" to "buttons", "Clock" to "clock", "Rupees" to "rupees",
            "Minigame counter" to "minigame", "Epona carrots" to "carrots", "Timer" to "timer")
        fun element(label: String, key: String) {
            section(label)
            number("Size","player_hud_${key}_scale",0f,-10f,10f,format=::hudPercent)
            number("Horizontal offset","player_hud_${key}_x",0f,-400f,400f,format=::pixels)
            number("Vertical offset","player_hud_${key}_y",0f,-240f,240f,format=::pixels)
        }
        elements.forEach { (label, key) -> element(label, key) }
        addButton("Reset gameplay HUD") {
            val positions = elements.flatMap { (_, key) -> listOf("scale", "x", "y").map { "player_hud_${key}_$it" to 0 } }
            update(*positions.toTypedArray(), "player_hud_scale" to 0, "player_hud_opacity" to 1f,
                "player_hud_heart_spacing" to 0, "player_hud_magic_height" to 0, "player_hud_hide_menu_prompts" to false)
            restoreScroll = menu.scrollPosition
            render()
        }
        section("Title screen")
        val poses = listOf("Logo" to "logo", "Copyright" to "copyright", "Press Start" to "press_start", "Loading icon" to "loading_icon")
        fun titleDefaults(key: String) = listOf("startup_${key}_x" to 0f, "startup_${key}_y" to 0f, "startup_${key}_scale" to 1f)
        for ((label, key) in poses) {
            number("$label horizontal offset","startup_${key}_x",0f,-400f,400f,.1f) { "%.2f px".format(it) }
            number("$label vertical offset","startup_${key}_y",0f,-240f,240f,.1f) { "%.2f px".format(it) }
            number("$label size","startup_${key}_scale",1f,.1f,3f,.01f) { percent(it * 100) }
            addButton("Reset $label") {
                update(*titleDefaults(key).toTypedArray())
                restoreScroll = menu.scrollPosition
                render()
            }
        }
        addButton("Reset title screen") {
            update(*poses.flatMap { (_, key) -> titleDefaults(key) }.toTypedArray())
            restoreScroll = menu.scrollPosition
            render()
        }
        section("Android HUD")
        number("Top padding","player_hud_top_padding",0f,0f,40f,format=::pixels)
        number("Bottom padding","player_hud_bottom_padding",0f,0f,40f,format=::pixels)
        number("Location banner vertical offset","player_hud_banner_y",0f,-240f,240f,format=::pixels)
        number("Location banner darkness","player_hud_banner_darkness",0f,0f,1f,.05f) { percent(it * 100) }
        element("Minimap", "minimap")
        number("Minimap opacity","minimap_opacity",.85f,0f,1f,.05f) { percent(it * 100) }
        section("Individual button offsets")
        for (key in listOf("x","y","i","ii","a","b")) {
            val label = key.uppercase()
            number("$label horizontal offset","player_hud_button_${key}_x",0f,-400f,400f,format=::pixels)
            number("$label vertical offset","player_hud_button_${key}_y",0f,-240f,240f,format=::pixels)
        }
    }
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if(DekuiAndroidMenu.capture>=0) {
            DekuiAndroidMenu.onKey(event);if(DekuiAndroidMenu.capture<0) { captureRelease=true;render() };return true
        }
        if(captureRelease && event.action==KeyEvent.ACTION_UP) { captureRelease=false;return true }
        if (inGame && NativeLibrary.ButtonType.BUTTON_SELECT in
            InputBindingSetting.getButtonSet(event)) {
            if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0)
                onBackPressedDispatcher.onBackPressed()
            return true
        }
        val action = DekuiMenuInput.action(event)
        val tabStep = when {
            event.keyCode == KeyEvent.KEYCODE_BUTTON_L1 || action == DekuiMenuInput.Action.Previous -> -1
            event.keyCode == KeyEvent.KEYCODE_BUTTON_R1 || action == DekuiMenuInput.Action.Next -> 1
            else -> 0
        }
        if (tabStep != 0) {
            if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) {
                if (::menu.isInitialized && menu.currentGroup.isNotEmpty()) tabGroups[page] = menu.currentGroup
                page = pages[Math.floorMod(pages.indexOf(page) + tabStep, pages.size)]
                render()
            }
            return true
        }
        when(action) {
            DekuiMenuInput.Action.Back -> {
                if(event.action==KeyEvent.ACTION_UP) onBackPressedDispatcher.onBackPressed()
                return true
            }
            DekuiMenuInput.Action.Confirm,DekuiMenuInput.Action.Start -> {
                if (event.action == KeyEvent.ACTION_UP) {
                    val focused = currentFocus
                    if (focused is SeekBar) {
                        editingSlider = !editingSlider
                        menu.styleSeekBar(focused, editingSlider)
                        if (!editingSlider && page == "Editor") render()
                    } else focused?.performClick()
                }
                return true
            }
            DekuiMenuInput.Action.Left, DekuiMenuInput.Action.Right -> {
                if (action == DekuiMenuInput.Action.Right && menu.sidebarFocused()) {
                    if (event.action == KeyEvent.ACTION_UP) menu.enterGroup()
                    return true
                }
                if (!editingSlider && !menu.sidebarFocused()) {
                    if (action == DekuiMenuInput.Action.Left) {
                        if (event.action == KeyEvent.ACTION_UP) {
                            val focused = currentFocus
                            val nextLeft = focused?.focusSearch(View.FOCUS_LEFT)
                            if (focused is SeekBar || nextLeft == null || nextLeft == focused) {
                                menu.focusGroup()
                            } else {
                                nextLeft.requestFocus()
                            }
                        }
                        return true
                    }
                    if (currentFocus is SeekBar) return true
                }
            }
            else -> Unit
        }
        val direction=DekuiMenuInput.direction(DekuiMenuInput.action(event))
        if(direction!=null)return super.dispatchKeyEvent(KeyEvent(event.downTime,event.eventTime,event.action,direction,event.repeatCount,event.metaState,event.deviceId,event.scanCode,event.flags,event.source))
        if(KeyEvent.isGamepadButton(event.keyCode))return true
        return super.dispatchKeyEvent(event)
    }
    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if(DekuiAndroidMenu.capture>=0) { DekuiAndroidMenu.onMotion(event);if(DekuiAndroidMenu.capture<0)render();return true }
        return super.dispatchGenericMotionEvent(event)
    }
}
