package bca182.babymonitor.core

data class SseEvent(val name: String, val data: String)

/** Line-by-line parser for Server-Sent Events (WHATWG HTML, "event stream interpretation"). */
class SseParser {
    private var name = ""
    private val data = StringBuilder()
    private var hasData = false
    private var first = true

    /** Feed one line without its line ending. Returns an event when a blank line completes one. */
    fun line(raw: String): SseEvent? {
        val line = if (first) raw.removePrefix("\uFEFF") else raw
        first = false
        if (line.isEmpty()) {
            val done = if (hasData) SseEvent(name.ifEmpty { "message" }, data.toString()) else null
            name = ""
            data.setLength(0)
            hasData = false
            return done
        }
        if (line[0] == ':') return null // comment, used as keep-alive
        val field = line.substringBefore(':')
        val value = line.substringAfter(':', "").removePrefix(" ")
        when (field) {
            "event" -> name = value
            "data" -> {
                if (hasData) data.append('\n')
                data.append(value)
                hasData = true
            }
        }
        return null
    }
}
