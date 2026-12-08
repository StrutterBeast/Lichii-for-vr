package dev.lichii.quest

import android.app.Activity
import android.content.Context
import android.hardware.input.InputManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.abs

/**
 * Quest glue for Lichii's emulation activity.
 *
 *  - Starts the OpenXR host (virtual screen, Touch controls, perf presets).
 *  - Watches for Bluetooth/USB gamepads. A gamepad press switches to Flat mode; picking up the
 *    Touch controllers switches to VR mode (that half is detected natively).
 *
 * Use from Lichii's EmulationActivity:
 *   private val quest = QuestBridge(this)
 *   onCreate:  quest.start()
 *   onDestroy: quest.stop()
 *   dispatchKeyEvent(e):          quest.onKey(e);    return super.dispatchKeyEvent(e)
 *   dispatchGenericMotionEvent(e): quest.onMotion(e); return super.dispatchGenericMotionEvent(e)
 * Gamepad events still go to Lichii's normal input code, which drives player 1 in Flat mode.
 */
class QuestBridge(private val activity: Activity) : InputManager.InputDeviceListener {

    /** Called on the main thread if the XR host ends on its own (EXITING, LOSS_PENDING). */
    var onHostTerminated: (() -> Unit)? = null

    private val inputManager = activity.getSystemService(Context.INPUT_SERVICE) as InputManager

    fun start(): Boolean {
        val preset = nativeDefaultPreset(Build.MODEL ?: "")
        instance = this
        if (!nativeStart(activity, preset)) {
            instance = null
            return false
        }
        inputManager.registerInputDeviceListener(this, Handler(Looper.getMainLooper()))
        refreshGamepads()
        return true
    }

    fun stop() {
        inputManager.unregisterInputDeviceListener(this)
        nativeStop()
        if (instance === this) instance = null
    }

    private fun handleHostTerminated() {
        stop()  // joins the (already finished) native thread and frees the host
        onHostTerminated?.invoke()  // let the activity fall back to its normal render path
    }

    /** 0 Potato, 1 Low, 2 Balanced, 3 High — the governor never goes above this. */
    fun setMaxPreset(preset: Int) = nativeSetMaxPreset(preset)

    /** -1 automatic, 0 always flat, 1 always VR. */
    fun setModeLock(lock: Int) = nativeSetModeLock(lock)

    fun onKey(e: KeyEvent) {
        if (e.action == KeyEvent.ACTION_DOWN && isGamepad(e.device)) nativeGamepadActivity()
    }

    fun onMotion(e: MotionEvent) {
        if (!isGamepad(e.device)) return
        val axes = intArrayOf(
            MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ,
            MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y,
            MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER,
        )
        if (axes.any { abs(e.getAxisValue(it)) > 0.35f }) nativeGamepadActivity()
    }

    override fun onInputDeviceAdded(deviceId: Int) = refreshGamepads()
    override fun onInputDeviceRemoved(deviceId: Int) = refreshGamepads()
    override fun onInputDeviceChanged(deviceId: Int) = refreshGamepads()

    private fun refreshGamepads() {
        val connected = InputDevice.getDeviceIds().any { isGamepad(InputDevice.getDevice(it)) }
        nativeSetGamepadConnected(connected)
    }

    private fun isGamepad(d: InputDevice?): Boolean {
        if (d == null || d.isVirtual) return false
        if (d.vendorId == OCULUS_VENDOR_ID) return false  // ignore the headset's own controllers
        val s = d.sources
        return (s and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (s and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
    }

    companion object {
        private const val OCULUS_VENDOR_ID = 0x2833

        @Volatile private var instance: QuestBridge? = null

        /** Called from native code on the XR thread; looked up by name, see quest-proguard-rules.pro. */
        @JvmStatic fun onHostTerminated() {
            val q = instance ?: return
            Handler(Looper.getMainLooper()).post { q.handleHostTerminated() }
        }

        init {
            System.loadLibrary("lichii_quest")
        }

        @JvmStatic external fun nativeStart(activity: Activity, preset: Int): Boolean
        @JvmStatic external fun nativeStop()
        @JvmStatic external fun nativeSetGamepadConnected(connected: Boolean)
        @JvmStatic external fun nativeGamepadActivity()
        @JvmStatic external fun nativeSetMaxPreset(preset: Int)
        @JvmStatic external fun nativeSetModeLock(lock: Int)
        @JvmStatic external fun nativeDefaultPreset(model: String): Int
    }
}
