package io.github.gembarskydanylo.opene87_watch

import android.content.ComponentName
import android.content.Intent
import android.provider.Settings
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodChannel

/**
 * Bridges Android-only phone features to Dart:
 *  - opene87/notifications (events): notifications posted/removed by other apps
 *  - opene87/media (events): now-playing state of the active media session
 *  - opene87/platform (methods): permission state, settings shortcut, media keys
 * Nothing leaves the phone except over BLE to the watch.
 */
class MainActivity : FlutterActivity() {
    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        val messenger = flutterEngine.dartExecutor.binaryMessenger
        EventChannel(messenger, "opene87/notifications").setStreamHandler(object : EventChannel.StreamHandler {
            override fun onListen(args: Any?, sink: EventChannel.EventSink) { OpenE87NotificationListener.notificationSink = sink }
            override fun onCancel(args: Any?) { OpenE87NotificationListener.notificationSink = null }
        })
        EventChannel(messenger, "opene87/media").setStreamHandler(object : EventChannel.StreamHandler {
            override fun onListen(args: Any?, sink: EventChannel.EventSink) {
                OpenE87NotificationListener.mediaSink = sink
                OpenE87NotificationListener.instance?.publishMedia()
            }
            override fun onCancel(args: Any?) { OpenE87NotificationListener.mediaSink = null }
        })
        MethodChannel(messenger, "opene87/platform").setMethodCallHandler { call, result ->
            when (call.method) {
                "notificationAccess" -> result.success(hasNotificationAccess())
                "openNotificationAccess" -> {
                    startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
                    result.success(null)
                }
                "mediaCommand" -> result.success(
                    OpenE87NotificationListener.instance?.mediaCommand(call.arguments as Int) ?: false)
                else -> result.notImplemented()
            }
        }
    }

    private fun hasNotificationAccess(): Boolean {
        val flat = Settings.Secure.getString(contentResolver, "enabled_notification_listeners") ?: return false
        val me = ComponentName(this, OpenE87NotificationListener::class.java).flattenToString()
        return flat.split(":").any { it == me }
    }
}
