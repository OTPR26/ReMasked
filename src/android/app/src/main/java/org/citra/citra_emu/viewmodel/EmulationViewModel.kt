// Copyright 2023 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

package org.citra.citra_emu.viewmodel

import androidx.lifecycle.ViewModel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow

class EmulationViewModel : ViewModel() {
    val emulationStarted get() = _emulationStarted.asStateFlow()
    private val _emulationStarted = MutableStateFlow(false)

    val showStartup get() = _showStartup.asStateFlow()
    private val _showStartup = MutableStateFlow(false)

    fun setShowStartup(visible: Boolean) {
        _showStartup.value = visible
    }

    data class ShaderProgress(val message: String, val current: Int, val total: Int)

    val shaderProgress get() = _shaderProgress.asStateFlow()
    private val _shaderProgress = MutableStateFlow<ShaderProgress?>(null)

    fun updateShaderProgress(progress: ShaderProgress?) {
        _shaderProgress.value = progress
    }

    fun setEmulationStarted(started: Boolean) {
        _emulationStarted.value = started
    }
}
