package bca182.babymonitor.core

import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject

/** Thrown when the server sends something that does not match docs/contract.md. */
class BadDataException(message: String, cause: Throwable? = null) : Exception(message, cause)

/** One telemetry record. A null value means "the sensor gave no valid value", never zero. */
data class Reading(
    val tempC: Double? = null,
    val rh: Double? = null,
    val lux: Double? = null,
    val prox: Double? = null,
    val tiltDeg: Double? = null,
    val moved: Boolean? = null,
    val cryP: Double? = null,
    val cry: String? = null,
    val alarm: String? = null,
    val muted: Boolean? = null,
    val rssi: Int? = null,
    val faults: Int? = null,
    val ts: Double? = null,
    val receivedTs: Double? = null,
) {
    /** Best known time: the server receive time, else the board clock. */
    val time: Double? get() = receivedTs ?: ts
}

data class Device(
    val online: Boolean,
    val lastSeen: Double?,
    val ageS: Double?,
    val stale: Boolean,
    val fw: String?,
)

data class Alert(
    val id: Long,
    val type: String,
    val value: Double? = null,
    val deviceEventId: String? = null,
    val deviceTs: Double? = null,
    val receivedTs: Double? = null,
    val ackedTs: Double? = null,
    val ackedBy: String? = null,
) {
    /** When it happened: the board clock if it was set, else the server receive time. */
    val time: Double? get() = deviceTs ?: receivedTs

    /** The id plus the receive second, so a server with a new database cannot hide a new alert behind an old id. */
    val key: String get() = "$id:${receivedTs?.toLong() ?: 0}"
}

data class Limits(
    val tempLo: Double?,
    val tempHi: Double?,
    val rhLo: Double?,
    val rhHi: Double?,
    val cryThr: Double?,
)

data class ServerState(
    val serverTime: Double,
    val device: Device,
    val reading: Reading?,
    val activeAlerts: List<Alert>,
    val limits: Limits?,
)

data class EventPage(val items: List<Alert>, val nextBeforeId: Long?)

/** Answer to mute and test. Null fields: the server did not say. */
data class CommandResult(val confirmed: Boolean?, val ok: Boolean?, val error: String?)

data class Health(val ok: Boolean, val broker: Boolean, val db: Boolean)

object Json {
    fun state(text: String): ServerState = guard("state") {
        val o = JSONObject(text)
        val d = o.getJSONObject("device")
        ServerState(
            serverTime = o.num("server_time") ?: throw BadDataException("state has no server_time"),
            device = Device(
                online = d.bool("online") ?: false,
                lastSeen = d.time("last_seen"),
                ageS = d.num("age_s"),
                // Missing "stale" must not look like fresh data.
                stale = d.bool("stale") ?: true,
                fw = d.str("fw"),
            ),
            reading = o.optJSONObject("reading")?.takeIf { it.length() > 0 }?.let(::reading),
            activeAlerts = o.optJSONArray("active_alerts").objects().map(::alert),
            limits = o.optJSONObject("limits")?.let(::limits),
        )
    }

    fun alert(text: String): Alert = guard("alert") { alert(JSONObject(text)) }

    fun events(text: String): EventPage = guard("events") {
        val o = JSONObject(text)
        EventPage(o.getJSONArray("items").objects().map(::alert), o.num("next_before_id")?.toLong())
    }

    fun readings(text: String): List<Reading> = guard("readings") {
        JSONObject(text).getJSONArray("items").objects().map(::reading)
    }

    fun limits(text: String): Limits = guard("limits") {
        val o = JSONObject(text)
        limits(o.optJSONObject("limits") ?: o)
    }

    fun health(text: String): Health = guard("health") {
        val o = JSONObject(text)
        Health(o.bool("ok") ?: false, o.bool("broker") ?: false, o.bool("db") ?: false)
    }

    fun command(text: String): CommandResult = guard("command") {
        val o = JSONObject(text)
        CommandResult(o.bool("confirmed"), o.bool("ok"), o.str("err")?.ifEmpty { null })
    }

    /** Text of {"detail": "..."}; FastAPI validation errors use a list of {"loc","msg"}. */
    fun detail(text: String): String? = try {
        val o = JSONObject(text)
        val list = o.optJSONArray("detail")
        if (list != null) {
            list.objects().mapNotNull { e ->
                val field = e.optJSONArray("loc")?.let { a -> if (a.length() > 0) a.opt(a.length() - 1)?.toString() else null }
                e.str("msg")?.let { if (field == null) it else "$field: $it" }
            }.joinToString("; ").ifEmpty { null }
        } else {
            o.str("detail")
        }
    } catch (_: JSONException) {
        null
    }

    fun limitsBody(l: Limits): String = JSONObject()
        .put("temp_lo", l.tempLo).put("temp_hi", l.tempHi)
        .put("rh_lo", l.rhLo).put("rh_hi", l.rhHi)
        .put("cry_thr", l.cryThr).toString()

    private fun alert(o: JSONObject) = Alert(
        id = o.num("id")?.toLong() ?: throw BadDataException("alert has no id"),
        type = o.str("type") ?: throw BadDataException("alert has no type"),
        value = o.num("value"),
        deviceEventId = o.str("device_event_id"),
        deviceTs = o.time("device_ts"),
        receivedTs = o.time("received_ts"),
        ackedTs = o.time("acked_ts"),
        ackedBy = o.str("acked_by"),
    )

    private fun reading(o: JSONObject) = Reading(
        tempC = o.num("temp_c"), rh = o.num("rh"), lux = o.num("lux"), prox = o.num("prox"),
        tiltDeg = o.num("tilt_deg"), moved = o.bool("moved"), cryP = o.num("cry_p"), cry = o.str("cry"),
        alarm = o.str("alarm"), muted = o.bool("muted"), rssi = o.num("rssi")?.toInt(),
        faults = o.num("faults")?.toInt(), ts = o.time("ts"), receivedTs = o.time("received_ts"),
    )

    private fun limits(o: JSONObject) =
        Limits(o.num("temp_lo"), o.num("temp_hi"), o.num("rh_lo"), o.num("rh_hi"), o.num("cry_thr"))

    private inline fun <T> guard(what: String, block: () -> T): T = try {
        block()
    } catch (e: JSONException) {
        throw BadDataException("The server sent a $what message this app cannot read.", e)
    }

    private fun JSONObject.num(k: String): Double? = (opt(k) as? Number)?.toDouble()?.takeIf { it.isFinite() }

    /** The contract uses 0 for "clock not set". */
    private fun JSONObject.time(k: String): Double? = num(k)?.takeIf { it > 0 }

    private fun JSONObject.str(k: String): String? = opt(k) as? String

    /** SQLite backends may send 0/1 for a boolean. */
    private fun JSONObject.bool(k: String): Boolean? = when (val v = opt(k)) {
        is Boolean -> v
        is Number -> v.toInt() != 0
        else -> null
    }

    private fun JSONArray?.objects(): List<JSONObject> =
        if (this == null) emptyList() else (0 until length()).map { getJSONObject(it) }
}
