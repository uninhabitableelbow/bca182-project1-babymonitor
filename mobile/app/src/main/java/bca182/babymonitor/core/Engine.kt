package bca182.babymonitor.core

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel as KChannel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.withTimeoutOrNull
import java.util.concurrent.ConcurrentHashMap

/** What the engine needs from Android. */
interface EngineHost {
    fun update(change: (MonitorState) -> MonitorState)

    /** Shows the notification. Returns false if Android blocks it, for example without the permission. */
    fun show(alert: Alert): Boolean

    /** The alert was acknowledged somewhere else, or its cause is over; its notification can go. */
    fun remove(alertId: Long)
}

/** Keeps the live stream open, reconnects, and turns alerts into notifications exactly once. */
class Engine(
    private val api: Api,
    private val host: EngineHost,
    private val dedup: AlertDedup,
    private val clock: ClockOffset = ClockOffset(),
    private val backoff: Backoff = Backoff(),
    private val monotonicMs: () -> Long,
    private val wallSeconds: () -> Double,
) {
    private val retryNow = KChannel<Unit>(KChannel.CONFLATED)
    private val pendingShown = ArrayDeque<Pair<Long, Double>>()
    private val flushLock = Mutex()

    /** Checking, showing and marking an alert is one step, because the sensor checks run beside the stream. */
    private val showLock = Any()
    private var openIds = emptySet<Long>()

    /** Sensor faults that a sensor_ok event has ended, and those being checked now. */
    private val sensorsBack: MutableSet<Long> = ConcurrentHashMap.newKeySet()
    private val checking: MutableSet<Long> = ConcurrentHashMap.newKeySet()
    private var lastSampleMs = 0L

    /** Called when the phone gets a network again. */
    fun retry() {
        retryNow.trySend(Unit)
    }

    /** Runs until cancelled. */
    suspend fun run(): Unit = coroutineScope {
        host.update { it.copy(link = Link.CONNECTING, error = null, lostSinceMs = it.lostSinceMs ?: monotonicMs()) }
        while (true) {
            val error = try {
                session(this)
            } catch (e: CancellationException) {
                throw e
            } catch (e: ApiException) {
                e.message
            } catch (e: BadDataException) {
                e.message
            }
            host.update { it.copy(link = Link.LOST, error = error, lostSinceMs = it.lostSinceMs ?: monotonicMs()) }
            withTimeoutOrNull(backoff.next()) { retryNow.receive() }
        }
    }

    private suspend fun session(scope: CoroutineScope): String {
        sampleState(scope)
        api.stream().collect { e ->
            when (e.name) {
                "state" -> {
                    onState(Json.state(e.data), scope, live = true)
                    if (monotonicMs() - lastSampleMs > 300_000) scope.launch { resample(scope) }
                }
                "alert" -> onAlert(Json.alert(e.data), scope)
            }
        }
        return "The server closed the connection."
    }

    /** GET /state measures the clock offset with a known round trip and gives the first picture. */
    private suspend fun sampleState(scope: CoroutineScope) {
        lastSampleMs = monotonicMs()
        val sent = wallSeconds()
        val s = api.state()
        clock.add(s.serverTime, sent, wallSeconds(), monotonicMs())
        onState(s, scope, live = false)
    }

    private suspend fun resample(scope: CoroutineScope) {
        try {
            sampleState(scope)
        } catch (_: ApiException) {
        } catch (_: BadDataException) {
        }
    }

    /** Only a message on the live stream ([live]) counts as connected; a good GET alone does not deliver alerts. */
    private fun onState(s: ServerState, scope: CoroutineScope, live: Boolean) {
        val open = s.activeAlerts.filter { it.ackedTs == null }
        val over = open.filter { Recovery.deviceBack(it, s) || it.id in sensorsBack }
        val overIds = over.map { it.id }.toSet()
        if (live) {
            backoff.reset()
            host.update { MonitorState(Link.CONNECTED, null, s, monotonicMs(), null, overIds) }
        } else {
            host.update { it.copy(server = s, receivedMs = monotonicMs(), over = overIds) }
        }
        // The problem is over: no new notification, and an old one goes away. The alert stays in the list until acknowledged.
        over.forEach {
            dedup.mark(it)
            host.remove(it.id)
        }
        val maybe = open.filter { it.id !in overIds && Recovery.sensorMayBeBack(it, s) }
        maybe.filter { checking.add(it.id) }.forEach { scope.launch { checkSensor(it, scope) } }
        // After a long gap there can be many. Show the newest of each type; the Live screen lists all of them.
        val waiting = maybe.map { it.id }.toSet()
        val fresh = open.filter { it.id !in waiting && dedup.isNew(it) }
        // Each sensor is its own problem, so the sensor number is part of the group.
        fresh.groupBy { it.type to it.value.takeIf { _ -> it.type == EventType.SENSOR_FAULT.id } }.values.forEach { same ->
            val newest = same.maxBy { it.id }
            synchronized(showLock) {
                if (dedup.isNew(newest) && present(newest)) same.forEach(dedup::mark)
            }
        }
        val ids = open.map { it.id }.toSet()
        val gone = openIds - ids
        openIds = ids
        scope.launch {
            flushShown()
            gone.forEach { checkAcked(it) }
        }
    }

    /** Looks for the sensor_ok event. If there is none, or the check fails, the fault is shown as usual. */
    private suspend fun checkSensor(a: Alert, scope: CoroutineScope) {
        try {
            val back = try {
                api.events(limit = 50, type = EventType.SENSOR_OK.id).items.any { Recovery.confirms(it, a) }
            } catch (_: ApiException) {
                false
            } catch (_: BadDataException) {
                false
            }
            if (back) {
                sensorsBack.add(a.id)
                dedup.mark(a)
                host.update { it.copy(over = it.over + a.id) }
                host.remove(a.id)
            } else {
                onAlert(a, scope)
            }
        } finally {
            checking.remove(a.id)
        }
    }

    private fun onAlert(a: Alert, scope: CoroutineScope) {
        val shown = synchronized(showLock) { dedup.isNew(a) && present(a).also { if (it) dedup.mark(a) } }
        if (shown) scope.launch { flushShown() }
    }

    private fun present(a: Alert): Boolean {
        if (!host.show(a)) return false
        val shown = clock.toServer(wallSeconds()) ?: return true
        synchronized(pendingShown) {
            pendingShown.addLast(a.id to shown)
            while (pendingShown.size > 100) pendingShown.removeFirst()
        }
        return true
    }

    /** Reports the display times. What fails stays in the list and is sent again after the next state message. */
    private suspend fun flushShown() {
        if (!flushLock.tryLock()) return
        try {
            while (true) {
                val next = synchronized(pendingShown) { pendingShown.firstOrNull() } ?: return
                try {
                    api.shown(next.first, next.second)
                } catch (e: ApiException) {
                    if (e.code !in 400..499 || e.code == 401 || e.code == 403) return
                }
                synchronized(pendingShown) { pendingShown.remove(next) }
            }
        } finally {
            flushLock.unlock()
        }
    }

    /** An alert left the open list. Remove its notification only if someone really acknowledged it. */
    private suspend fun checkAcked(id: Long) {
        try {
            val e = api.events(limit = 1, beforeId = id + 1).items.firstOrNull()
            if (e?.id == id && e.ackedTs != null) host.remove(id)
        } catch (_: ApiException) {
        } catch (_: BadDataException) {
        }
    }
}
