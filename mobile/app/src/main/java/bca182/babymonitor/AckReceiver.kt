package bca182.babymonitor

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.BadDataException
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/** The Acknowledge button of a notification. If the server cannot be reached the notification stays and says so. */
class AckReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getLongExtra(ID, -1)
        val type = intent.getStringExtra(TYPE) ?: return
        if (id < 0) return
        val app = context.applicationContext as App
        val pending = goAsync()
        app.scope.launch {
            try {
                val problem = try {
                    // Android allows a receiver about ten seconds.
                    if (withTimeoutOrNull(8_000) { app.acknowledge(id) } == null) "The server did not answer." else null
                } catch (e: ApiException) {
                    e.message
                } catch (e: BadDataException) {
                    e.message
                }
                if (problem != null) {
                    val time = intent.getDoubleExtra(TIME, 0.0).takeIf { it > 0 }
                    app.notifier.showAlert(Alert(id, type, receivedTs = time), null, "NOT acknowledged. $problem Try again.")
                }
            } finally {
                pending.finish()
            }
        }
    }

    companion object {
        const val ID = "id"
        const val TYPE = "type"
        const val TIME = "time"
    }
}
