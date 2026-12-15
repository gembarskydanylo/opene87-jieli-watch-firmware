package io.github.gembarskydanylo.opene87_watch

import android.app.Notification
import android.content.ComponentName
import android.media.AudioManager
import android.media.MediaMetadata
import android.media.session.MediaController
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.os.Handler
import android.os.Looper
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import io.flutter.plugin.common.EventChannel

/**
 * Enabled by the user in Settings > Notification access. Gives the app the
 * notification text of other apps (to forward to the watch) and access to the
 * active media sessions (now playing + transport controls).
 */
class OpenE87NotificationListener : NotificationListenerService() {
    companion object {
        var instance: OpenE87NotificationListener? = null
        var notificationSink: EventChannel.EventSink? = null
        var mediaSink: EventChannel.EventSink? = null
    }

    private val main = Handler(Looper.getMainLooper())
    private var controller: MediaController? = null
    private val callback = object : MediaController.Callback() {
        override fun onPlaybackStateChanged(state: PlaybackState?) = publishMedia()
        override fun onMetadataChanged(metadata: MediaMetadata?) = publishMedia()
    }

    override fun onListenerConnected() {
        instance = this
        val msm = getSystemService(MediaSessionManager::class.java)
        val me = ComponentName(this, OpenE87NotificationListener::class.java)
        msm.addOnActiveSessionsChangedListener({ list -> attach(list?.firstOrNull()) }, me)
        attach(msm.getActiveSessions(me).firstOrNull())
    }

    override fun onListenerDisconnected() {
        controller?.unregisterCallback(callback)
        controller = null
        if (instance === this) instance = null
    }

    private fun attach(c: MediaController?) {
        controller?.unregisterCallback(callback)
        controller = c
        c?.registerCallback(callback, main)
        publishMedia()
    }

    private fun category(n: Notification): Int = when (n.category) {
        Notification.CATEGORY_CALL -> 1
        Notification.CATEGORY_MISSED_CALL -> 2
        Notification.CATEGORY_MESSAGE -> 3
        Notification.CATEGORY_EMAIL -> 4
        Notification.CATEGORY_SOCIAL -> 5
        Notification.CATEGORY_EVENT, Notification.CATEGORY_REMINDER -> 6
        Notification.CATEGORY_NAVIGATION -> 7
        else -> 0
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        val n = sbn.notification
        if (sbn.packageName == packageName) return
        if (n.flags and Notification.FLAG_ONGOING_EVENT != 0 && n.category != Notification.CATEGORY_CALL) return
        if (n.flags and Notification.FLAG_GROUP_SUMMARY != 0) return
        val extras = n.extras
        val app = try {
            packageManager.getApplicationLabel(packageManager.getApplicationInfo(sbn.packageName, 0)).toString()
        } catch (e: Exception) { sbn.packageName }
        val event = mapOf(
            "type" to "posted",
            "key" to sbn.key,
            "app" to app,
            "package" to sbn.packageName,
            "title" to (extras.getCharSequence(Notification.EXTRA_TITLE)?.toString() ?: ""),
            "body" to (extras.getCharSequence(Notification.EXTRA_BIG_TEXT)
                ?: extras.getCharSequence(Notification.EXTRA_TEXT))?.toString().orEmpty(),
            "category" to category(n),
        )
        main.post { notificationSink?.success(event) }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        val event = mapOf("type" to "removed", "key" to sbn.key)
        main.post { notificationSink?.success(event) }
    }

    fun publishMedia() {
        val c = controller
        val md = c?.metadata
        val st = c?.playbackState
        val audio = getSystemService(AudioManager::class.java)
        val max = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC).coerceAtLeast(1)
        val event = mapOf(
            "state" to when (st?.state) {
                PlaybackState.STATE_PLAYING -> 1
                PlaybackState.STATE_PAUSED, PlaybackState.STATE_STOPPED -> 2
                else -> 0
            },
            "title" to (md?.getString(MediaMetadata.METADATA_KEY_TITLE) ?: ""),
            "artist" to (md?.getString(MediaMetadata.METADATA_KEY_ARTIST) ?: ""),
            "durationSec" to ((md?.getLong(MediaMetadata.METADATA_KEY_DURATION) ?: 0L) / 1000).toInt(),
            "positionSec" to ((st?.position ?: 0L) / 1000).toInt(),
            "volumePct" to audio.getStreamVolume(AudioManager.STREAM_MUSIC) * 100 / max,
        )
        main.post { mediaSink?.success(event) }
    }

    /** 1 play/pause, 2 next, 3 previous, 4 volume up, 5 volume down (MusicCmd). */
    fun mediaCommand(cmd: Int): Boolean {
        val audio = getSystemService(AudioManager::class.java)
        when (cmd) {
            4 -> { audio.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_RAISE, 0); publishMedia(); return true }
            5 -> { audio.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_LOWER, 0); publishMedia(); return true }
        }
        val t = controller?.transportControls ?: return false
        when (cmd) {
            1 -> if (controller?.playbackState?.state == PlaybackState.STATE_PLAYING) t.pause() else t.play()
            2 -> t.skipToNext()
            3 -> t.skipToPrevious()
            else -> return false
        }
        return true
    }
}
