package bca182.babymonitor.core

import java.util.Locale

enum class Link { OFF, CONNECTING, CONNECTED, LOST }

/** Everything the Live screen and the notifications need. Times ending in Ms are monotonic. */
data class MonitorState(
    val link: Link = Link.OFF,
    val error: String? = null,
    val server: ServerState? = null,
    val receivedMs: Long = 0,
    /** Monotonic time since when there is no server connection; null while connected or off. */
    val lostSinceMs: Long? = null,
    /** Ids of open alerts whose cause is over: the device is back online or the sensor works again. */
    val over: Set<Long> = emptySet(),
)

enum class Channel { CRY, ENVIRONMENT, DEVICE, TEST, INFO }

/** Names and grouping of the event types in docs/contract.md. */
enum class EventType(val id: String, val label: String, val channel: Channel) {
    CRY_START("cry_start", "Baby crying", Channel.CRY),
    CRY_END("cry_end", "Crying stopped", Channel.INFO),
    TEMP_HIGH("temp_high", "Room too warm", Channel.ENVIRONMENT),
    TEMP_LOW("temp_low", "Room too cold", Channel.ENVIRONMENT),
    HUM_HIGH("hum_high", "Air too humid", Channel.ENVIRONMENT),
    HUM_LOW("hum_low", "Air too dry", Channel.ENVIRONMENT),
    DARK("dark", "Room became dark", Channel.ENVIRONMENT),
    LIGHT("light", "Room became bright", Channel.ENVIRONMENT),
    MOVED("moved", "Monitor device was moved", Channel.DEVICE),
    SENSOR_FAULT("sensor_fault", "Sensor fault", Channel.DEVICE),
    SENSOR_OK("sensor_ok", "Sensor works again", Channel.INFO),
    ACK_LOCAL("ack_local", "Acknowledged on the device", Channel.INFO),
    DEVICE_OFFLINE("device_offline", "Device fault: monitor device went offline", Channel.DEVICE), // made by the backend, not by the board
    DEVICE_ONLINE("device_online", "Recovery: monitor device is online again", Channel.INFO), // made by the backend
    BOOT("boot", "Device started", Channel.INFO),
    TEST("test", "Test alarm", Channel.TEST);

    /** Events that never ask for an acknowledgement. */
    val infoOnly: Boolean get() = channel == Channel.INFO || this == DARK || this == LIGHT

    companion object {
        fun of(id: String): EventType? = entries.firstOrNull { it.id == id }
        fun label(id: String): String = of(id)?.label ?: "Unknown event ($id)"

        /** An unknown type is treated as a device problem, so it is never silent. */
        fun channel(id: String): Channel = of(id)?.channel ?: Channel.DEVICE
    }
}

object Text {
    fun num(v: Double?, unit: String, digits: Int = 1): String =
        if (v == null) "No reading" else String.format(Locale.US, "%.${digits}f %s", v, unit)

    fun age(seconds: Double): String {
        val s = seconds.toLong()
        return when {
            s < 60 -> "$s s"
            s < 3600 -> "${s / 60} min"
            s < 86400 -> "${s / 3600} h ${s % 3600 / 60} min"
            else -> "${s / 86400} d"
        }
    }

    fun eventValue(type: String, v: Double?): String? = if (v == null) null else when (type) {
        "cry_start", "cry_end" -> "Cry score ${num(v * 100, "%", 0)}"
        "temp_high", "temp_low" -> num(v, "°C")
        "hum_high", "hum_low" -> num(v, "%")
        "dark", "light" -> num(v, "lux")
        "sensor_fault", "sensor_ok" -> "Part: ${Faults.name(v.toInt())}"
        else -> null
    }

    fun cry(r: Reading?): String = when {
        r == null -> "Unknown"
        Faults.microphone(r.faults) -> "Unknown: microphone fault"
        r.cry == "none" -> "No crying detected"
        r.cry == "possible" -> "Possible crying"
        r.cry == "crying" -> "Crying detected"
        else -> "Unknown"
    }

    fun alarm(r: Reading?): String {
        val a = r?.alarm ?: return "Unknown"
        val name = if (a == "none") "No alarm on the device" else "Alarm on: " + (EventType.of(a)?.label ?: a)
        return if (r.muted == true) "$name (buzzer muted)" else name
    }
}

object Faults {
    private val names = listOf(
        "temperature and humidity sensor", "light sensor", "motion sensor", "microphone",
        "event storage", "clock not set", "sound data was lost",
    )

    fun list(bits: Int?): List<String> =
        if (bits == null) emptyList() else (0 until 31).filter { bits shr it and 1 == 1 }.map(::name)

    fun name(bit: Int): String = names.getOrElse(bit) { "fault $it" }

    fun microphone(bits: Int?): Boolean = bits != null && bits and (1 shl 3) != 0
}

/** Decides from the server state whether the cause of an open alert is over. */
object Recovery {
    /** The device sent data after the offline alert was made. */
    fun deviceBack(a: Alert, s: ServerState): Boolean {
        val seen = s.device.lastSeen ?: return false
        return a.type == EventType.DEVICE_OFFLINE.id && s.device.online && !s.device.stale && a.receivedTs != null && seen > a.receivedTs
    }

    /** The current fault bits no longer show this sensor. A matching sensor_ok event must confirm it. */
    fun sensorMayBeBack(a: Alert, s: ServerState): Boolean {
        val bit = a.value?.toInt() ?: return false
        val faults = s.reading?.faults ?: return false
        return a.type == EventType.SENSOR_FAULT.id && s.device.online && !s.device.stale && bit in 0..30 && faults shr bit and 1 == 0
    }

    fun confirms(ok: Alert, fault: Alert): Boolean =
        ok.type == EventType.SENSOR_OK.id && ok.id > fault.id && ok.value?.toInt() == fault.value?.toInt()
}

enum class Level { UNKNOWN, ALERT, NOTICE, OK }

data class Headline(val level: Level, val title: String, val detail: String)

/** The single big status line. Rule: a missing connection or old data is always UNKNOWN, never OK. */
object Status {
    fun headline(configured: Boolean, m: MonitorState, nowMs: Long): Headline {
        if (!configured) return Headline(Level.UNKNOWN, "Not set up", "Open Settings and enter the server address and token.")
        val s = m.server
        when (m.link) {
            Link.OFF -> return Headline(Level.UNKNOWN, "Monitoring is off", "You will get no alerts. The state of the room is unknown.")
            Link.CONNECTING -> return Headline(Level.UNKNOWN, "Connecting", "The state of the room is unknown.")
            Link.LOST -> return Headline(Level.UNKNOWN, "No server connection", "The state of the room is unknown. " + (m.error ?: ""))
            Link.CONNECTED -> Unit
        }
        if (s == null) return Headline(Level.UNKNOWN, "Waiting for data", "The state of the room is unknown.")
        if (!s.device.online) return Headline(Level.UNKNOWN, "Monitor device is offline", "The state of the room is unknown. Check its power and Wi-Fi.")
        when (Freshness.of(s, m.receivedMs, nowMs)) {
            Fresh.NEVER -> return Headline(Level.UNKNOWN, "No readings yet", "The state of the room is unknown.")
            Fresh.OLD -> return Headline(Level.UNKNOWN, "Old data", "The device stopped sending. The state of the room is unknown.")
            Fresh.LIVE -> Unit
        }
        val r = s.reading
        val open = s.activeAlerts.filter { it.ackedTs == null && it.id !in m.over }
        if (r?.cry == "crying") return Headline(Level.ALERT, "Baby crying", "The monitor detects crying now. Please check the baby.")
        if (open.any { EventType.channel(it.type) == Channel.CRY }) {
            return Headline(Level.ALERT, "Crying was detected", "Not acknowledged yet. Please check the baby. See the alert below.")
        }
        if (Faults.microphone(r?.faults) || r?.cry == null) {
            return Headline(Level.UNKNOWN, "Cry detection is not working", "The microphone gives no valid sound. Crying cannot be detected.")
        }
        if (r.cry == "possible") return Headline(Level.NOTICE, "Possible crying", "Not confirmed yet.")
        open.firstOrNull { EventType.channel(it.type) != Channel.INFO }?.let {
            return Headline(Level.ALERT, EventType.label(it.type), "Not acknowledged yet. See the alert below.")
        }
        val faults = Faults.list(r.faults)
        if (faults.isNotEmpty()) return Headline(Level.NOTICE, "Device fault", "Problem: " + faults.joinToString(", ") + ".")
        if (r.cry != "none") return Headline(Level.UNKNOWN, "Unknown cry state", "The device sent a state this app does not know.")
        return Headline(Level.OK, "No alert now", "Readings are current. This does not prove that all is well.")
    }
}

/** Faults the phone must notice by itself, because the server cannot report them. */
enum class LocalFault(val title: String, val text: String) {
    SERVER_LOST("Baby monitor: no server connection", "You get no cry alerts until the connection is back. The state of the room is unknown."),
    DEVICE_OFFLINE("Baby monitor: device offline", "The monitor device stopped sending. You get no new cry alerts. The state of the room is unknown."),
}

object FaultWatch {
    /** True only when the phone knows that the device is silent; false when the server itself cannot be reached. */
    fun deviceSilent(m: MonitorState, nowMs: Long): Boolean =
        m.link == Link.CONNECTED && m.server != null &&
            (!m.server.device.online || Freshness.of(m.server, m.receivedMs, nowMs) != Fresh.LIVE)

    const val SERVER_LOST_AFTER_MS = 30_000L

    /** The server normally sends its own device_offline alert after 20 s. The phone steps in only when that did not come. */
    const val DEVICE_OFFLINE_AFTER_S = 30.0

    /** [offlineAlertTs]: receive time of the newest device_offline alert that was shown, or null. */
    fun check(m: MonitorState, nowMs: Long, offlineAlertTs: Double? = null): LocalFault? {
        if (m.link == Link.OFF) return null
        if (m.lostSinceMs != null) return if (nowMs - m.lostSinceMs >= SERVER_LOST_AFTER_MS) LocalFault.SERVER_LOST else null
        val s = m.server ?: return null
        val age = Freshness.age(s, m.receivedMs, nowMs) ?: return LocalFault.DEVICE_OFFLINE
        if (age <= DEVICE_OFFLINE_AFTER_S) return null
        val lastSeen = s.device.lastSeen ?: 0.0
        return if (offlineAlertTs != null && offlineAlertTs >= lastSeen) null else LocalFault.DEVICE_OFFLINE
    }
}
