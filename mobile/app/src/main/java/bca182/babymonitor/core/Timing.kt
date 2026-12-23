package bca182.babymonitor.core

import kotlin.math.min
import kotlin.random.Random

/** Wait times between reconnects: 1, 2, 4, 8, 16, 30, 30 ... seconds, each changed by up to 20 %. */
class Backoff(
    private val firstMs: Long = 1_000,
    private val maxMs: Long = 30_000,
    private val random: () -> Double = { Random.nextDouble() },
) {
    private var attempt = 0

    fun next(): Long {
        val base = min(maxMs, firstMs shl min(attempt, 20))
        attempt++
        return (base * (0.8 + 0.4 * random())).toLong()
    }

    fun reset() {
        attempt = 0
    }
}

/**
 * Difference between the server clock and this phone's clock, in seconds.
 * Uses the sample with the shortest round trip of the last ten minutes; the error is at most half of that round trip.
 */
class ClockOffset(private val keepMs: Long = 600_000) {
    private data class Sample(val offset: Double, val rttMs: Long, val atMs: Long)

    private val samples = ArrayDeque<Sample>()

    /** Phone wall-clock seconds at send and receive; [nowMs] is a monotonic clock. */
    @Synchronized
    fun add(serverTime: Double, sent: Double, received: Double, nowMs: Long) {
        if (received < sent) return // the phone clock was changed during the request
        samples.addLast(Sample(serverTime - (sent + received) / 2, ((received - sent) * 1000).toLong(), nowMs))
        while (samples.size > 1 && (nowMs - samples.first().atMs > keepMs || samples.size > 20)) samples.removeFirst()
    }

    @Synchronized
    fun offset(): Double? = samples.minByOrNull { it.rttMs }?.offset

    /** Converts phone seconds to server seconds, or null if the offset is not known. */
    fun toServer(phoneSeconds: Double): Double? = offset()?.let { phoneSeconds + it }
}

enum class Fresh { LIVE, OLD, NEVER }

object Freshness {
    const val LIMIT_S = 20.0

    /** Age of the last board message. Uses the server's age plus monotonic time since, so a wrong phone clock does not matter. */
    fun age(state: ServerState?, receivedMs: Long, nowMs: Long): Double? {
        val d = state?.device ?: return null
        val atArrival = d.ageS ?: d.lastSeen?.let { state.serverTime - it } ?: return null
        return atArrival.coerceAtLeast(0.0) + (nowMs - receivedMs).coerceAtLeast(0) / 1000.0
    }

    fun of(state: ServerState?, receivedMs: Long, nowMs: Long): Fresh {
        if (state?.reading == null) return Fresh.NEVER
        val age = age(state, receivedMs, nowMs) ?: return Fresh.NEVER
        // The server's stale flag counts too, for example after a clock problem.
        return if (age > LIMIT_S || state.device.stale) Fresh.OLD else Fresh.LIVE
    }
}

/** Remembers which alerts were already shown. [save] stores the list so a restart does not show them again. */
class AlertDedup(initial: List<String> = emptyList(), private val max: Int = 500, private val save: (List<String>) -> Unit = {}) {
    private val seen = LinkedHashSet(initial)

    @Synchronized
    fun isNew(a: Alert): Boolean = a.key !in seen

    @Synchronized
    fun mark(a: Alert) {
        if (!seen.add(a.key)) return
        while (seen.size > max) seen.remove(seen.first())
        save(seen.toList())
    }
}
