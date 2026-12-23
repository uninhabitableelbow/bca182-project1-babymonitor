package bca182.babymonitor

import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.ConnectivityManager
import android.net.Network
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.AlertDedup
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.ClockOffset
import bca182.babymonitor.core.Engine
import bca182.babymonitor.core.EngineHost
import bca182.babymonitor.core.EventType
import bca182.babymonitor.core.FaultWatch
import bca182.babymonitor.core.Link
import bca182.babymonitor.core.LocalFault
import bca182.babymonitor.core.MonitorState
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Foreground service: keeps the live stream, shows alerts, and warns when it cannot do its job. */
class MonitorService : Service(), EngineHost {
    private val app get() = application as App
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val clock = ClockOffset()
    @Volatile private var offlineAlertTs: Double? = null
    private var work: Job? = null
    @Volatile private var engine: Engine? = null
    private lateinit var wake: PowerManager.WakeLock

    private val network = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            engine?.retry()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        wake = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "babymonitor:stream").apply { setReferenceCounted(false) }
        getSystemService(ConnectivityManager::class.java).registerDefaultNetworkCallback(network)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        try {
            ServiceCompat.startForeground(
                this, Notifier.SERVICE_ID, app.notifier.service("Connecting"),
                if (Build.VERSION.SDK_INT >= 29) ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE else 0,
            )
        } catch (e: IllegalStateException) { // ForegroundServiceStartNotAllowedException on Android 12+
            Log.w(TAG, "Android did not allow the foreground service", e)
            stopSelf()
            return START_NOT_STICKY
        }
        if (work == null) work = scope.launch { run() }
        return START_STICKY
    }

    private suspend fun run() {
        app.awaitReady()
        if (!app.setup.value.monitoring) return stopSelf()
        val dedup = withContext(Dispatchers.IO) { AlertDedup(app.store.seenAlerts(), save = app.store::saveSeen) }
        scope.launch { watch() }
        // New settings cancel the old connection and start a new one.
        app.setup.map { it.config }.distinctUntilChanged().collectLatest { config ->
            app.monitor.value = MonitorState()
            if (config == null) return@collectLatest
            val e = try {
                Engine(
                    app.api(), this, dedup, clock,
                    monotonicMs = SystemClock::elapsedRealtime,
                    wallSeconds = { System.currentTimeMillis() / 1000.0 },
                )
            } catch (x: ApiException) {
                update { it.copy(link = Link.LOST, error = x.message, lostSinceMs = SystemClock.elapsedRealtime()) }
                return@collectLatest
            } catch (x: IllegalArgumentException) {
                update { it.copy(link = Link.LOST, error = x.message, lostSinceMs = SystemClock.elapsedRealtime()) }
                return@collectLatest
            }
            engine = e
            e.run()
        }
    }

    /** Checks every 5 s for old data and a lost server, also when no message arrives. */
    private suspend fun watch() {
        var shown: LocalFault? = null
        var line = ""
        var problem = false
        while (true) {
            wake.acquire(60_000) // released by itself if this loop ever stops
            val m = app.monitor.value
            val nowMs = SystemClock.elapsedRealtime()
            val open = m.server?.activeAlerts?.filter { it.type == EventType.DEVICE_OFFLINE.id }?.mapNotNull { it.receivedTs }?.maxOrNull()
            val fault = FaultWatch.check(m, nowMs, listOfNotNull(open, offlineAlertTs).maxOrNull())
            val silent = FaultWatch.deviceSilent(m, nowMs)
            if (fault != shown) {
                app.notifier.showFault(fault)
                shown = fault
            }
            // Say it once when everything works again, also after an outage the server reported.
            if (fault != null || silent) {
                problem = true
            } else if (problem && m.link == Link.CONNECTED) {
                app.notifier.showRecovered()
                problem = false
            }
            val now = when {
                m.link != Link.CONNECTED -> "Not connected to the server. Room state unknown."
                silent -> "Server connected. Monitor device offline."
                else -> "Connected. Device online."
            }
            if (now != line) {
                app.notifier.updateService(now)
                line = now
            }
            delay(5_000)
        }
    }

    override fun update(change: (MonitorState) -> MonitorState) = app.monitor.update(change)

    override fun show(alert: Alert): Boolean {
        val ok = app.notifier.showAlert(alert, clock.offset())
        if (ok && alert.type == EventType.DEVICE_OFFLINE.id) offlineAlertTs = alert.receivedTs
        // No token, address or readings in the log: only what the latency test needs.
        Log.i(TAG, "alert id=${alert.id} type=${alert.type} event=${alert.deviceEventId} shown=$ok phone_ms=${System.currentTimeMillis()}")
        return ok
    }

    override fun remove(alertId: Long) = app.notifier.cancelAlert(alertId)

    override fun onDestroy() {
        getSystemService(ConnectivityManager::class.java).unregisterNetworkCallback(network)
        scope.cancel()
        if (wake.isHeld) wake.release()
        app.notifier.showFault(null)
        app.monitor.update { it.copy(link = Link.OFF, lostSinceMs = null, error = null) }
        super.onDestroy()
    }

    companion object {
        private const val TAG = "BabyMonitor"

        /** Android 12+ refuses this when the app is no longer on the screen. The Live screen then still says "Monitoring is off". */
        fun start(c: Context) {
            try {
                ContextCompat.startForegroundService(c, Intent(c, MonitorService::class.java))
            } catch (e: IllegalStateException) {
                Log.w(TAG, "Android did not allow the start from the background", e)
            }
        }

        fun stop(c: Context) {
            c.stopService(Intent(c, MonitorService::class.java))
        }
    }
}
