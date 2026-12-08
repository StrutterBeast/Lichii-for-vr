// SPDX-License-Identifier: GPL-3.0-or-later

package io.github.zortos293.lichii.quest

import android.app.Activity
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.hardware.input.InputManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.Surface
import io.github.zortos293.lichii.BuildConfig
import io.github.zortos293.lichii.utils.Log

/**
 * Meta Quest support (only active in the `quest` build flavor).
 *
 *  - Starts the OpenXR host when a game opens. The host gives Lichii a compositor Surface to
 *    draw into, shown as a big screen in the headset.
 *  - Flat mode: any gamepad press. Lichii's normal controller input drives player 1.
 *  - VR mode: pick up the Touch controllers. Touch is mapped to a Switch Pro Controller.
 *  - Menu + right stick click quits back to the game list.
 */
object QuestBridge : InputManager.InputDeviceListener {
    /** True only in the quest flavor (native side compiled with -DLICHII_QUEST=ON). */
    @JvmStatic
    val isActive: Boolean = BuildConfig.IS_QUEST

    private const val PREFS = "lichii_quest"
    private const val KEY_PRESET = "last_preset"
    private const val KEY_MAX_PRESET = "max_preset"
    private const val OCULUS_VENDOR_ID = 0x2833

    private val main = Handler(Looper.getMainLooper())
    private var running = false
    private var activity: Activity? = null
    private var inputManager: InputManager? = null

    private var pendingSurface: Surface? = null

    /** Set by EmulationFragment: receives the headset surface instead of the SurfaceView's. */
    var surfaceListener: ((Surface) -> Unit)? = null
        set(value) {
            field = value
            val s = pendingSurface
            if (value != null && s != null) {
                pendingSurface = null
                value(s)
            }
        }

    /** Set by EmulationActivity: Menu + R3 in VR. */
    var exitListener: (() -> Unit)? = null

    /** 0 flat, 1 vr. Lets the UI react (e.g. hide the touch overlay). */
    var modeListener: ((Int) -> Unit)? = null

    fun start(activity: Activity) {
        if (!isActive || running) return
        this.activity = activity
        val prefs = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val deviceDefault = nativeDefaultPreset(Build.MODEL ?: "")
        val maxPreset = prefs.getInt(KEY_MAX_PRESET, deviceDefault)
        // Boot at the level the governor settled on last time (never above the max).
        val startPreset = prefs.getInt(KEY_PRESET, maxPreset).coerceAtMost(maxPreset)
        if (!nativeStart(activity, startPreset, maxPreset)) {
            Log.error("[Quest] OpenXR host failed to start")
            return
        }
        running = true
        inputManager = (activity.getSystemService(Context.INPUT_SERVICE) as InputManager).also {
            it.registerInputDeviceListener(this, main)
        }
        refreshGamepads()
    }

    fun stop() {
        if (!running) return
        running = false
        inputManager?.unregisterInputDeviceListener(this)
        inputManager = null
        val preset = nativeStop()
        activity?.let {
            if (preset >= 0) {
                it.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
                    .putInt(KEY_PRESET, preset).apply()
            }
        }
        activity = null
        pendingSurface = null
    }

    /** 0 Potato, 1 Low, 2 Balanced, 3 High. Takes effect next game. */
    fun setMaxPreset(context: Context, preset: Int) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putInt(KEY_MAX_PRESET, preset).remove(KEY_PRESET).apply()
    }

    /** -1 automatic, 0 always flat, 1 always VR. */
    fun setModeLock(lock: Int) {
        if (running) nativeSetModeLock(lock)
    }

    /** Call for every key/motion event from a physical game controller. */
    fun notifyGamepadInput() {
        if (running) nativeGamepadActivity()
    }

    /**
     * Called as the immersive game activity finishes: asks Quest Home to reopen Lichii's game
     * list as a panel (Meta's hybrid-app pattern), instead of dropping the user in an empty Home.
     */
    fun relaunchPanelInHome(from: Activity) {
        if (!isActive) return
        val panel = from.packageManager.getLaunchIntentForPackage(from.packageName) ?: return
        val pending = PendingIntent.getActivity(
            from, 0, panel, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        val home = Intent(Intent.ACTION_MAIN)
            .addCategory(Intent.CATEGORY_HOME)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            .putExtra("extra_launch_in_home_pending_intent", pending)
        from.startActivity(home)
    }

    override fun onInputDeviceAdded(deviceId: Int) = refreshGamepads()
    override fun onInputDeviceRemoved(deviceId: Int) = refreshGamepads()
    override fun onInputDeviceChanged(deviceId: Int) = refreshGamepads()

    private fun refreshGamepads() {
        if (!running) return
        val connected = InputDevice.getDeviceIds().any { isGamepad(InputDevice.getDevice(it)) }
        nativeSetGamepadConnected(connected)
    }

    private fun isGamepad(d: InputDevice?): Boolean {
        if (d == null || d.isVirtual) return false
        if (d.vendorId == OCULUS_VENDOR_ID) return false // the headset's own controllers
        val s = d.sources
        return (s and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (s and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
    }

    // ---- called from native (XR thread) ------------------------------------------------------

    @JvmStatic
    fun onXrSurface(surface: Surface) {
        main.post {
            val l = surfaceListener
            if (l != null) l(surface) else pendingSurface = surface
        }
    }

    @JvmStatic
    fun onExitRequested() {
        main.post { exitListener?.invoke() }
    }

    @JvmStatic
    fun onModeChanged(mode: Int) {
        main.post { modeListener?.invoke(mode) }
    }

    // ---- native ------------------------------------------------------------------------------

    @JvmStatic private external fun nativeStart(activity: Activity, startPreset: Int, maxPreset: Int): Boolean
    @JvmStatic private external fun nativeStop(): Int
    @JvmStatic private external fun nativeSetGamepadConnected(connected: Boolean)
    @JvmStatic private external fun nativeGamepadActivity()
    @JvmStatic private external fun nativeSetModeLock(lock: Int)
    @JvmStatic private external fun nativeDefaultPreset(model: String): Int
}
