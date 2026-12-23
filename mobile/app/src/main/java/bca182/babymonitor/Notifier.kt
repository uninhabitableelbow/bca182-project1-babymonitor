package bca182.babymonitor

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.media.AudioAttributes
import android.media.RingtoneManager
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.Channel
import bca182.babymonitor.core.EventType
import bca182.babymonitor.core.LocalFault
import bca182.babymonitor.core.Text
import bca182.babymonitor.ui.clock

class Notifier(private val context: Context) {
    private val manager = NotificationManagerCompat.from(context)

    fun createChannels() {
        val system = context.getSystemService(NotificationManager::class.java)
        fun make(id: String, name: String, about: String, importance: Int, edit: NotificationChannel.() -> Unit = {}) =
            system.createNotificationChannel(NotificationChannel(id, name, importance).apply { description = about; edit() })

        make(CRY, "Baby crying", "A cry was detected. Uses the alarm sound and alarm volume.", NotificationManager.IMPORTANCE_HIGH) {
            setSound(
                RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM),
                AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build(),
            )
            enableVibration(true)
            vibrationPattern = longArrayOf(0, 600, 300, 600, 300, 600)
            lockscreenVisibility = Notification.VISIBILITY_PUBLIC
        }
        make(ENVIRONMENT, "Room conditions", "Temperature, humidity and light alerts.", NotificationManager.IMPORTANCE_DEFAULT)
        make(DEVICE, "Device and connection faults", "Sensor faults, device offline, no server connection.", NotificationManager.IMPORTANCE_HIGH)
        make(TEST, "Test alarms", "Alarms that you start in Settings.", NotificationManager.IMPORTANCE_HIGH)
        make(INFO, "Information", "Messages that need no action.", NotificationManager.IMPORTANCE_LOW)
        make(SERVICE, "Monitoring status", "Shown while monitoring is on.", NotificationManager.IMPORTANCE_LOW)
    }

    /** Why the cry notification would not appear, or null if it can. */
    fun blockedReason(): String? = when {
        !permitted() || !manager.areNotificationsEnabled() -> "Notifications are blocked. You will get no cry alerts."
        manager.getNotificationChannel(CRY)?.importance == NotificationManager.IMPORTANCE_NONE ->
            "The \"Baby crying\" notifications are turned off. You will get no cry alerts."
        else -> null
    }

    fun permitted() = Build.VERSION.SDK_INT < 33 ||
        ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED

    private fun canShow(channel: String) = permitted() && manager.areNotificationsEnabled() &&
        manager.getNotificationChannel(channel)?.importance != NotificationManager.IMPORTANCE_NONE

    /** Returns true only if the notification was really handed to Android and is not blocked. */
    fun showAlert(a: Alert, offsetS: Double?, problem: String? = null): Boolean {
        val channel = when (EventType.channel(a.type)) {
            Channel.CRY -> CRY
            Channel.ENVIRONMENT -> ENVIRONMENT
            Channel.DEVICE -> DEVICE
            Channel.TEST -> TEST
            Channel.INFO -> INFO
        }
        if (!canShow(channel)) return false
        // Show the event time on the phone's clock.
        val whenS = a.time?.let { it - (offsetS ?: 0.0) }
        val late = whenS?.let { System.currentTimeMillis() / 1000.0 - it }?.takeIf { it > 60 }
        val text = listOfNotNull(
            problem,
            if (a.type == "test") "This is only a test, not a real alert." else null,
            Text.eventValue(a.type, a.value),
            whenS?.let { "Time: ${clock(it)}" },
            late?.let { "It happened ${Text.age(it)} before this message." },
        ).joinToString("\n")

        val ack = PendingIntent.getBroadcast(
            context, a.id.toInt(),
            Intent(context, AckReceiver::class.java).setAction("ack.${a.id}")
                .putExtra(AckReceiver.ID, a.id).putExtra(AckReceiver.TYPE, a.type)
                .putExtra(AckReceiver.TIME, a.time ?: 0.0),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val cry = channel == CRY
        val n = NotificationCompat.Builder(context, channel)
            .setSmallIcon(R.drawable.ic_alert)
            .setContentTitle((if (late != null) "Earlier alert: " else "") + EventType.label(a.type))
            .setContentText(text.lines().take(2).joinToString(". "))
            .setStyle(NotificationCompat.BigTextStyle().bigText(text))
            .setContentIntent(openApp())
            .setCategory(if (cry) NotificationCompat.CATEGORY_ALARM else NotificationCompat.CATEGORY_STATUS)
            .setPriority(if (channel == INFO) NotificationCompat.PRIORITY_LOW else NotificationCompat.PRIORITY_HIGH)
            .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
            .setOnlyAlertOnce(problem != null)
            .addAction(R.drawable.ic_ok, "Acknowledge", ack)
        whenS?.let { n.setWhen((it * 1000).toLong()).setShowWhen(true) }
        post(alertTag(a.id), 1, n.build())
        return true
    }

    fun cancelAlert(id: Long) = manager.cancel(alertTag(id), 1)

    fun showFault(f: LocalFault?) {
        if (f == null) return manager.cancel(FAULT_ID)
        if (!canShow(DEVICE)) return
        post(
            null, FAULT_ID,
            NotificationCompat.Builder(context, DEVICE)
                .setSmallIcon(R.drawable.ic_unknown)
                .setContentTitle(f.title).setContentText(f.text)
                .setStyle(NotificationCompat.BigTextStyle().bigText(f.text))
                .setContentIntent(openApp()).setCategory(NotificationCompat.CATEGORY_ERROR)
                .setPriority(NotificationCompat.PRIORITY_HIGH).build(),
        )
    }

    /** Silent message that replaces the fault message. */
    fun showRecovered() {
        if (!canShow(INFO)) return
        val text = "Connected to the server and the monitor device again. Check History for alerts you missed."
        post(
            null, FAULT_ID,
            NotificationCompat.Builder(context, INFO)
                .setSmallIcon(R.drawable.ic_ok)
                .setContentTitle("Baby monitor: working again").setContentText(text)
                .setStyle(NotificationCompat.BigTextStyle().bigText(text))
                .setContentIntent(openApp()).setAutoCancel(true)
                .setPriority(NotificationCompat.PRIORITY_LOW).build(),
        )
    }

    fun service(text: String): Notification = NotificationCompat.Builder(context, SERVICE)
        .setSmallIcon(R.drawable.ic_live)
        .setContentTitle("Baby monitor is listening")
        .setContentText(text)
        .setContentIntent(openApp())
        .setOngoing(true).setOnlyAlertOnce(true).setShowWhen(false)
        .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
        .build()

    fun updateService(text: String) {
        if (permitted()) post(null, SERVICE_ID, service(text))
    }

    @SuppressLint("MissingPermission") // every caller checks permitted() first
    private fun post(tag: String?, id: Int, n: Notification) = manager.notify(tag, id, n)

    private fun openApp() = PendingIntent.getActivity(
        context, 0, Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
    )

    private fun alertTag(id: Long) = "alert-$id"

    companion object {
        const val SERVICE_ID = 10
        private const val FAULT_ID = 11
        const val CRY = "cry"
        private const val ENVIRONMENT = "environment"
        private const val DEVICE = "device"
        private const val TEST = "test"
        private const val INFO = "info"
        private const val SERVICE = "service"
    }
}
