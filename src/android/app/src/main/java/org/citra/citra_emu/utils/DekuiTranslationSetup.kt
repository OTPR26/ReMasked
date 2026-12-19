// SPDX-License-Identifier: GPL-2.0-or-later
package org.citra.citra_emu.utils

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import java.io.File
import java.util.zip.ZipInputStream

/** Imports RomFS fan translation packs (.zip) into a dedicated LayeredFS layer
 *  while preserving ReMasked's single-screen HUD layouts across app updates. */
object DekuiTranslationSetup {
    private val protectedLayouts = setOf(
        "layout/joker.main.new.gar",
        "layout/joker.main.play.gar",
        "layout/joker.main.play.submenu.gar",
        "layout/joker.main.gar",
        "layout/joker.gar",
        "layout/joker.mfpj",
    )

    private val knownRoots = listOf(
        "message/", "font/", "layout/", "actors/", "ui/", "sound/", "region/",
    )

    private const val maxFiles = 20000
    private const val maxTotalBytes = 512L * 1024 * 1024

    data class Summary(
        val packName: String,
        val copiedFiles: Int,
        val skippedProtected: Int,
    )

    private fun baseDir(context: Context) =
        File(DekuiStorage.root(context), "load/mm3d-translations")

    private fun activeDir(context: Context) =
        File(baseDir(context), "active")

    fun hasInstalled(context: Context): Boolean {
        val romfs = File(activeDir(context), "romfs")
        if (!romfs.isDirectory) return false
        return romfs.walkTopDown().any { it.isFile }
    }

    fun description(context: Context): String {
        if (!hasInstalled(context)) return "No custom translation pack installed."
        val meta = File(activeDir(context), "pack.txt")
        if (meta.isFile) {
            val line = runCatching { meta.readLines().firstOrNull()?.trim() }.getOrNull()
            if (!line.isNullOrEmpty()) return line
        }
        return "Custom translation pack installed."
    }

    fun remove(context: Context): Boolean {
        val active = activeDir(context)
        return !active.exists() || active.deleteRecursively()
    }

    private fun normalizeRelativePath(raw: String): String? {
        var path = raw.replace('\\', '/').trim('/')
        if (path.isEmpty() || path.contains(':')) return null
        val lower = path.lowercase()
        if (lower.contains("__macosx/") || lower == ".ds_store" || lower.endsWith("/.ds_store")) {
            return null
        }

        val rel = when {
            lower.startsWith("romfs/") -> path.substring(6)
            lower.contains("/romfs/") -> path.substring(lower.indexOf("/romfs/") + 7)
            else -> {
                var found: String? = null
                for (root in knownRoots) {
                    if (lower.startsWith(root)) {
                        found = path
                        break
                    }
                    val idx = lower.indexOf("/$root")
                    if (idx >= 0) {
                        found = path.substring(idx + 1)
                        break
                    }
                }
                found ?: return null
            }
        }

        if (rel.isEmpty() || rel.startsWith('/')) return null
        val parts = rel.split('/')
        if (parts.any { it.isEmpty() || it == "." || it == ".." }) return null
        return rel
    }

    private fun displayName(context: Context, uri: Uri): String {
        runCatching {
            context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
                ?.use { cursor ->
                    if (cursor.moveToFirst()) {
                        val name = cursor.getString(0)
                        if (!name.isNullOrBlank()) return name.removeSuffix(".zip").removeSuffix(".ZIP")
                    }
                }
        }
        return "Translation pack"
    }

    fun importZip(context: Context, uri: Uri): Summary {
        val parent = baseDir(context)
        val stage = File(parent, ".staging")
        val stageRomfs = File(stage, "romfs")
        stage.deleteRecursively()
        check(stageRomfs.mkdirs()) { "Could not create translation staging folder." }

        val packName = displayName(context, uri)
        val canonicalStage = stageRomfs.canonicalFile
        var copied = 0
        var skippedProtected = 0
        var totalBytes = 0L

        try {
            val stream = context.contentResolver.openInputStream(uri)
                ?: error("Could not open the selected archive.")
            stream.use { raw ->
                ZipInputStream(raw.buffered()).use { zip ->
                    val buffer = ByteArray(64 * 1024)
                    while (true) {
                        val entry = zip.nextEntry ?: break
                        if (entry.isDirectory) {
                            zip.closeEntry()
                            continue
                        }
                        val norm = normalizeRelativePath(entry.name)
                        if (norm == null) {
                            zip.closeEntry()
                            continue
                        }
                        if (norm.lowercase() in protectedLayouts) {
                            skippedProtected++
                            zip.closeEntry()
                            continue
                        }
                        copied++
                        require(copied <= maxFiles) { "Translation archive contains too many files." }

                        val outFile = File(canonicalStage, norm).canonicalFile
                        require(outFile.path.startsWith(canonicalStage.path + File.separator)) {
                            "Invalid path in translation archive."
                        }
                        outFile.parentFile?.mkdirs()
                        outFile.outputStream().use { out ->
                            while (true) {
                                val read = zip.read(buffer)
                                if (read <= 0) break
                                totalBytes += read
                                require(totalBytes <= maxTotalBytes) {
                                    "Translation archive exceeds maximum supported size (512 MB)."
                                }
                                out.write(buffer, 0, read)
                            }
                        }
                        zip.closeEntry()
                    }
                }
            }

            require(copied > 0) {
                "No RomFS translation files found in archive (expected romfs/ or message/, font/, layout/ folders)."
            }

            val summaryLine = buildString {
                append("Installed: ").append(packName).append(" (").append(copied)
                append(if (copied == 1) " file)" else " files)")
                if (skippedProtected > 0) {
                    append(" — ").append(skippedProtected).append(" ReMasked HUD layout(s) preserved")
                }
            }
            File(stage, "pack.txt").writeText("$summaryLine\n")

            val active = activeDir(context)
            active.deleteRecursively()
            check(stage.renameTo(active)) { "Could not activate imported translation pack." }
            return Summary(packName, copied, skippedProtected)
        } catch (e: Throwable) {
            stage.deleteRecursively()
            throw e
        }
    }
}
