// SPDX-License-Identifier: GPL-2.0-or-later
package org.citra.citra_emu.utils

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.input.InputManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.Surface
import org.citra.citra_emu.NativeLibrary
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * Discovers external Bluetooth/USB controllers with HID motion sensors (Android 12+ / API 31+)
 * and streams their gyroscope and accelerometer into MM3D::AndroidMotion — working equally
 * whether the Android handheld or phone is handheld or docked.
 */
object ReMaskedControllerMotion {
    const val SOURCE_OFF = 0
    const val SOURCE_AUTO = 1
    const val SOURCE_DEVICE = 2
    const val SOURCE_CONTROLLER = 3

    private const val RAD_TO_DEG = (180.0 / Math.PI).toFloat()

    private val mainHandler = Handler(Looper.getMainLooper())
    private var inputManager: InputManager? = null
    private var deviceListener: InputManager.InputDeviceListener? = null
    private var activeDeviceId: Int = -1
    private var activeDeviceName: String? = null
    private var activeSensorManager: SensorManager? = null
    private var activeSensorListener: SensorEventListener? = null
    private var started = false

    fun syncConfig(context: Context) {
        val json = runCatching { DekuiPresentationStore(context).read() }.getOrNull()
        val source = (json?.optInt("android_motion_source", SOURCE_AUTO) ?: SOURCE_AUTO)
            .coerceIn(SOURCE_OFF, SOURCE_CONTROLLER)
        val sensX = (json?.optDouble("android_gyro_sensitivity_x", 1.0) ?: 1.0)
            .toFloat().coerceIn(0.25f, 4.0f)
        val sensY = (json?.optDouble("android_gyro_sensitivity_y", 1.0) ?: 1.0)
            .toFloat().coerceIn(0.25f, 4.0f)
        val deadzone = (json?.optDouble("android_gyro_deadzone", 10.0) ?: 10.0)
            .roundToInt().coerceIn(0, 50)
        val autoZero = json?.optBoolean("android_gyro_auto_zero", true) ?: true
        val invertX = json?.optBoolean("android_invert_aim_x", false) ?: false
        val invertY = json?.optBoolean("android_invert_aim_y", false) ?: false

        NativeLibrary.setAndroidMotionConfig(
            source, sensX, sensY, deadzone, invertX, invertY, autoZero
        )

        val devBx = (json?.optDouble("android_device_gyro_bias_x", 0.0) ?: 0.0).toFloat()
        val devBy = (json?.optDouble("android_device_gyro_bias_y", 0.0) ?: 0.0).toFloat()
        val devBz = (json?.optDouble("android_device_gyro_bias_z", 0.0) ?: 0.0).toFloat()
        NativeLibrary.setAndroidMotionManualBias(0, devBx, devBy, devBz)

        val ctrlBx = (json?.optDouble("android_controller_gyro_bias_x", 0.0) ?: 0.0).toFloat()
        val ctrlBy = (json?.optDouble("android_controller_gyro_bias_y", 0.0) ?: 0.0).toFloat()
        val ctrlBz = (json?.optDouble("android_controller_gyro_bias_z", 0.0) ?: 0.0).toFloat()
        NativeLibrary.setAndroidMotionManualBias(1, ctrlBx, ctrlBy, ctrlBz)
    }

    fun listMotionControllers(): List<Pair<Int, String>> {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return emptyList()
        val result = mutableListOf<Pair<Int, String>>()
        for (id in InputDevice.getDeviceIds()) {
            val device = InputDevice.getDevice(id) ?: continue
            if (device.isVirtual) continue
            val isController = (device.sources and (InputDevice.SOURCE_GAMEPAD or InputDevice.SOURCE_JOYSTICK)) != 0
            if (!isController) continue
            val gyro = runCatching { device.sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE) }.getOrNull()
            if (gyro != null) {
                result.add(id to (device.name ?: "Controller #$id"))
            }
        }
        return result
    }

    fun activeControllerName(): String? {
        activeDeviceName?.let { return it }
        return listMotionControllers().firstOrNull()?.second
    }

    fun statusSummary(): String {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return "Requires Android 12+ for Bluetooth controller gyro"
        }
        val name = activeControllerName()
        return if (name != null) "Connected: $name" else "No gyro controller detected"
    }

    @Synchronized
    fun start(context: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return
        if (started) {
            if (activeDeviceId < 0) attachBestController()
            return
        }
        started = true
        val im = context.applicationContext.getSystemService(Context.INPUT_SERVICE) as? InputManager
        inputManager = im
        if (im != null) {
            val listener = object : InputManager.InputDeviceListener {
                override fun onInputDeviceAdded(deviceId: Int) {
                    refreshControllers()
                }
                override fun onInputDeviceRemoved(deviceId: Int) {
                    if (deviceId == activeDeviceId) {
                        detachController()
                    }
                    refreshControllers()
                }
                override fun onInputDeviceChanged(deviceId: Int) {
                    refreshControllers()
                }
            }
            deviceListener = listener
            im.registerInputDeviceListener(listener, mainHandler)
        }
        attachBestController()
    }

    @Synchronized
    fun stop() {
        started = false
        deviceListener?.let { listener ->
            runCatching { inputManager?.unregisterInputDeviceListener(listener) }
        }
        deviceListener = null
        inputManager = null
        detachController()
    }

    @Synchronized
    private fun refreshControllers() {
        if (!started) return
        if (activeDeviceId >= 0) {
            val stillPresent = InputDevice.getDevice(activeDeviceId) != null
            if (!stillPresent) {
                detachController()
            } else {
                return
            }
        }
        attachBestController()
    }

    @Synchronized
    private fun attachBestController() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return
        val candidate = listMotionControllers().firstOrNull() ?: run {
            detachController()
            return
        }
        if (candidate.first == activeDeviceId && activeSensorListener != null) return
        detachController()

        val device = InputDevice.getDevice(candidate.first) ?: return
        val sm = runCatching { device.sensorManager }.getOrNull() ?: return
        val gyro = sm.getDefaultSensor(Sensor.TYPE_GYROSCOPE) ?: return
        val accel = sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)

        val listener = object : SensorEventListener {
            override fun onSensorChanged(event: SensorEvent) {
                if (event.values.size < 3) return
                when (event.sensor.type) {
                    Sensor.TYPE_GYROSCOPE -> NativeLibrary.pushControllerGyro(
                        event.values[0], event.values[1], event.values[2]
                    )
                    Sensor.TYPE_ACCELEROMETER -> NativeLibrary.pushControllerAccel(
                        event.values[0], event.values[1], event.values[2]
                    )
                }
            }
            override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
        }

        val gyroOk = sm.registerListener(listener, gyro, SensorManager.SENSOR_DELAY_GAME)
        if (!gyroOk) return
        if (accel != null) {
            sm.registerListener(listener, accel, SensorManager.SENSOR_DELAY_GAME)
        }

        activeDeviceId = candidate.first
        activeDeviceName = candidate.second
        activeSensorManager = sm
        activeSensorListener = listener
        NativeLibrary.setControllerMotionActive(true)
    }

    @Synchronized
    private fun detachController() {
        activeSensorListener?.let { listener ->
            runCatching { activeSensorManager?.unregisterListener(listener) }
        }
        activeSensorListener = null
        activeSensorManager = null
        activeDeviceId = -1
        activeDeviceName = null
        NativeLibrary.setControllerMotionActive(false)
    }

    /**
     * Collects steady resting gyro samples (~0.8s, 3s timeout) and returns the computed 3DS-frame
     * resting bias in deg/s, or null if unavailable / moved too much.
     * Returns a cancel runnable so callers can abort if the dialog closes early.
     */
    fun calibrate(
        context: Context,
        useController: Boolean,
        displayRotation: Int,
        onComplete: (bias3dsDps: FloatArray?, errorMessage: String?) -> Unit
    ): () -> Unit {
        val sm: SensorManager?
        val gyro: Sensor?
        if (useController) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                onComplete(null, "Bluetooth controller gyro requires Android 12 or newer.")
                return {}
            }
            val first = listMotionControllers().firstOrNull()
            val device = first?.let { InputDevice.getDevice(it.first) }
            sm = device?.let { runCatching { it.sensorManager }.getOrNull() }
            gyro = sm?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
            if (sm == null || gyro == null) {
                onComplete(null, "Connect a Bluetooth or USB controller with a gyroscope.")
                return {}
            }
        } else {
            sm = context.applicationContext.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
            gyro = sm?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
            if (sm == null || gyro == null) {
                onComplete(null, "Built-in device gyroscope is unavailable.")
                return {}
            }
        }

        var finished = false
        var hasRef = false
        val ref = FloatArray(3)
        val sum = DoubleArray(3)
        var samples = 0
        lateinit var listener: SensorEventListener

        fun finish(bias: FloatArray?, error: String?) {
            if (finished) return
            finished = true
            runCatching { sm.unregisterListener(listener) }
            mainHandler.post { onComplete(bias, error) }
        }

        val timeoutRunnable = Runnable {
            finish(null, "No steady motion samples. Keep it still and try again.")
        }

        listener = object : SensorEventListener {
            override fun onSensorChanged(event: SensorEvent) {
                if (finished || event.sensor.type != Sensor.TYPE_GYROSCOPE || event.values.size < 3) return
                val x = event.values[0]
                val y = event.values[1]
                val z = event.values[2]
                if (!hasRef) {
                    ref[0] = x; ref[1] = y; ref[2] = z
                    hasRef = true
                }
                val mag = hypot(hypot(x.toDouble(), y.toDouble()), z.toDouble())
                val delta = hypot(
                    hypot((x - ref[0]).toDouble(), (y - ref[1]).toDouble()),
                    (z - ref[2]).toDouble()
                )
                if (mag < 0.35 && delta < 0.06) {
                    sum[0] += x.toDouble()
                    sum[1] += y.toDouble()
                    sum[2] += z.toDouble()
                    samples++
                } else {
                    samples = 0
                    sum[0] = 0.0; sum[1] = 0.0; sum[2] = 0.0
                    ref[0] = x; ref[1] = y; ref[2] = z
                }
                if (samples >= 40) {
                    mainHandler.removeCallbacks(timeoutRunnable)
                    val mx = (sum[0] / samples).toFloat()
                    val my = (sum[1] / samples).toFloat()
                    val mz = (sum[2] / samples).toFloat()
                    val bias3ds = if (useController) {
                        floatArrayOf(-mx * RAD_TO_DEG, my * RAD_TO_DEG, -mz * RAD_TO_DEG)
                    } else {
                        transformDeviceGyroTo3dsDps(mx, my, mz, displayRotation)
                    }
                    finish(bias3ds, null)
                }
            }
            override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
        }

        if (!sm.registerListener(listener, gyro, SensorManager.SENSOR_DELAY_GAME)) {
            onComplete(null, "Could not open gyroscope sensor.")
            return {}
        }
        mainHandler.postDelayed(timeoutRunnable, 3000L)

        return {
            mainHandler.removeCallbacks(timeoutRunnable)
            if (!finished) {
                finished = true
                runCatching { sm.unregisterListener(listener) }
            }
        }
    }

    // Matches InputManager::NDKMotion::TransformAxes in ndk_motion.cpp.
    private fun transformDeviceGyroTo3dsDps(
        inX: Float, inY: Float, inZ: Float, rotation: Int
    ): FloatArray {
        val outY = inZ
        val outX: Float
        val outZ: Float
        when (rotation) {
            Surface.ROTATION_0 -> { outX = -inX; outZ = inY }
            Surface.ROTATION_90 -> { outX = inY; outZ = inX }
            Surface.ROTATION_180 -> { outX = inX; outZ = -inY }
            Surface.ROTATION_270 -> { outX = -inY; outZ = -inX }
            else -> { outX = -inX; outZ = inY }
        }
        return floatArrayOf(outX * RAD_TO_DEG, outY * RAD_TO_DEG, outZ * RAD_TO_DEG)
    }
}
