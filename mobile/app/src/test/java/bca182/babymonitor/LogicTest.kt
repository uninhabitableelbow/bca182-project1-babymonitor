package bca182.babymonitor

import bca182.babymonitor.core.*
import org.junit.Assert.*
import org.junit.Test

// All values in this file are invented test data. They exist only in the test source set.
internal const val STATE = """{"server_time":1000.5,"device":{"online":true,"last_seen":997.5,"age_s":3,"stale":false,"fw":"p1-1.0"},
"reading":{"v":1,"boot":3,"seq":120,"ts":0,"temp_c":29.4,"rh":null,"lux":12.3,"prox":4,"tilt_deg":1.2,"moved":false,"cry_p":0.03,
"cry":"none","alarm":"none","muted":false,"rssi":-60,"up_s":900,"heap_min":16000,"faults":0},"active_alerts":[],
"limits":{"temp_lo":18,"temp_hi":32,"rh_lo":30,"rh_hi":80,"cry_thr":0.6}}"""

class JsonTest {
    @Test fun stateIsParsedAndNullStaysNull() {
        val s = Json.state(STATE)
        assertEquals(1000.5, s.serverTime, 0.0)
        assertEquals(29.4, s.reading!!.tempC!!, 0.0)
        assertNull("null must not become 0", s.reading!!.rh)
        assertNull("ts 0 means clock not set", s.reading!!.ts)
        assertEquals(0.6, s.limits!!.cryThr!!, 0.0)
    }

    @Test fun stateWithoutReadingOrFlagsIsNotFresh() {
        val s = Json.state("""{"server_time":5,"device":{},"reading":null,"active_alerts":null,"limits":null}""")
        assertNull(s.reading)
        assertFalse(s.device.online)
        assertTrue(s.device.stale)
    }

    @Test fun eventsPageAndNullFields() {
        val p = Json.events("""{"items":[{"id":7,"device_event_id":"3-17","type":"cry_start","value":0.91,"device_ts":0,"received_ts":50.5,"acked_ts":null,"acked_by":null}],"next_before_id":7}""")
        val a = p.items.single()
        assertEquals(7L, p.nextBeforeId)
        assertNull(a.ackedBy)
        assertNull(a.deviceTs)
        assertEquals(50.5, a.time!!, 0.0)
        assertNull(Json.events("""{"items":[],"next_before_id":null}""").nextBeforeId)
    }

    @Test fun badMessagesThrowBadData() {
        listOf("", "[]", "{", "{}", """{"server_time":1}""").forEach {
            assertThrows(it, BadDataException::class.java) { Json.state(it) }
        }
        assertThrows(BadDataException::class.java) { Json.alert("""{"type":"test"}""") }
    }

    @Test fun errorDetailTextAndList() {
        assertEquals("no", Json.detail("""{"detail":"no"}"""))
        assertEquals("temp_lo: too low", Json.detail("""{"detail":[{"loc":["body","temp_lo"],"msg":"too low"}]}"""))
        assertNull(Json.detail("<html>"))
    }
}

class SseTest {
    private fun parse(text: String) = SseParser().let { p -> text.split("\n").mapNotNull(p::line) }

    @Test fun eventsCommentsAndMultiLineData() {
        assertEquals(
            listOf(SseEvent("state", "{\"a\":1}"), SseEvent("message", "x\ny"), SseEvent("alert", "z")),
            parse(": ping\n\nevent: state\ndata: {\"a\":1}\n\ndata: x\ndata: y\n\nid: 5\nretry: 10\nevent:alert\ndata:z\n\n"),
        )
    }

    @Test fun eventWithoutDataOrWithoutEndIsNotSent() = assertEquals(emptyList<SseEvent>(), parse("event: state\n\ndata: cut off"))

    @Test fun byteOrderMarkIsIgnored() = assertEquals(listOf(SseEvent("message", "1")), parse("\uFEFFdata: 1\n\n"))
}

class TimingTest {
    @Test fun backoffGrowsStopsAt30sAndResets() {
        val b = Backoff(random = { 0.5 })
        assertEquals(listOf(1000L, 2000L, 4000L, 8000L, 16000L, 30000L, 30000L), List(7) { b.next() })
        repeat(100) { assertEquals(30000L, b.next()) }
        b.reset()
        assertEquals(1000L, b.next())
        assertEquals(800L, Backoff(random = { 0.0 }).next())
    }

    @Test fun clockOffsetUsesShortestRoundTrip() {
        val c = ClockOffset()
        assertNull(c.toServer(1.0))
        c.add(serverTime = 109.0, sent = 100.0, received = 104.0, nowMs = 0) // 7 s, slow
        c.add(serverTime = 115.1, sent = 110.0, received = 110.2, nowMs = 1000) // 5 s, fast
        assertEquals(5.0, c.offset()!!, 1e-9)
        assertEquals(205.0, c.toServer(200.0)!!, 1e-9)
    }

    @Test fun clockOffsetForgetsOldSamplesAndIgnoresClockJumps() {
        val c = ClockOffset()
        c.add(101.0, 100.0, 100.0, 0)
        c.add(300.0, 200.0, 150.0, 10)
        assertEquals(1.0, c.offset()!!, 0.0)
        c.add(903.0, 899.0, 901.0, 700_000)
        assertEquals(3.0, c.offset()!!, 0.0)
    }

    @Test fun staleAfter20Seconds() {
        val s = Json.state(STATE) // age 3 s at arrival
        assertEquals(Fresh.LIVE, Freshness.of(s, 0, 17_000))
        assertEquals(Fresh.OLD, Freshness.of(s, 0, 17_001))
        assertEquals(Fresh.OLD, Freshness.of(s.copy(device = s.device.copy(stale = true)), 0, 0))
        assertEquals(Fresh.NEVER, Freshness.of(s.copy(reading = null), 0, 0))
        assertEquals(Fresh.NEVER, Freshness.of(null, 0, 0))
        assertEquals(Fresh.NEVER, Freshness.of(s.copy(device = s.device.copy(ageS = null, lastSeen = null)), 0, 0))
    }
}

class DedupTest {
    private val a = Alert(1, "cry_start", receivedTs = 100.0)

    @Test fun sameAlertOnceAlsoAfterRestart() {
        var saved = emptyList<String>()
        val d = AlertDedup { saved = it }
        assertTrue(d.isNew(a))
        d.mark(a)
        assertFalse(d.isNew(a))
        assertFalse(AlertDedup(saved).isNew(a))
    }

    @Test fun reusedIdFromNewDatabaseIsNew() {
        val d = AlertDedup().apply { mark(a) }
        assertTrue(d.isNew(a.copy(receivedTs = 5000.0)))
    }

    @Test fun listIsLimited() {
        var saved = emptyList<String>()
        val d = AlertDedup(max = 3) { saved = it }
        (1L..5L).forEach { d.mark(Alert(it, "test")) }
        assertEquals(listOf("3:0", "4:0", "5:0"), saved)
    }
}

class StatusTest {
    private val s = Json.state(STATE)
    private val live = MonitorState(Link.CONNECTED, null, s, 0)
    private fun level(m: MonitorState, now: Long = 0) = Status.headline(true, m, now).level

    @Test fun onlyFreshConnectedDataIsOk() {
        assertEquals(Level.OK, level(live))
        assertEquals(Level.UNKNOWN, Status.headline(false, live, 0).level)
        listOf(Link.OFF, Link.CONNECTING, Link.LOST).forEach { assertEquals(Level.UNKNOWN, level(live.copy(link = it))) }
        assertEquals(Level.UNKNOWN, level(live, 60_000))
        assertEquals(Level.UNKNOWN, level(live.copy(server = null)))
        assertEquals(Level.UNKNOWN, level(live.copy(server = s.copy(device = s.device.copy(online = false)))))
    }

    @Test fun cryAndFaults() {
        fun with(r: Reading) = live.copy(server = s.copy(reading = r))
        val r = s.reading!!
        assertEquals("Baby crying", Status.headline(true, with(r.copy(cry = "crying")), 0).title)
        assertEquals(Level.NOTICE, level(with(r.copy(cry = "possible"))))
        assertEquals(Level.UNKNOWN, level(with(r.copy(cry = null))))
        assertEquals("microphone fault bit", Level.UNKNOWN, level(with(r.copy(faults = 8))))
        assertEquals(Level.NOTICE, level(with(r.copy(faults = 1))))
        assertEquals("Crying was detected", Status.headline(true, live.copy(server = s.copy(activeAlerts = listOf(Alert(1, "cry_start")))), 0).title)
        assertEquals(listOf("microphone", "clock not set"), Faults.list(0b101000))
    }

    @Test fun phoneNoticesLostServerAndSilentDevice() {
        assertNull(FaultWatch.check(live, 0))
        assertNull("the server warns first", FaultWatch.check(live, 27_000))
        assertEquals(LocalFault.DEVICE_OFFLINE, FaultWatch.check(live, 27_001))
        assertNull("the server already sent this alert", FaultWatch.check(live, 60_000, offlineAlertTs = 1018.0))
        assertEquals("an alert from an earlier outage does not count", LocalFault.DEVICE_OFFLINE, FaultWatch.check(live, 60_000, offlineAlertTs = 900.0))
        val lost = live.copy(link = Link.LOST, lostSinceMs = 1000)
        assertNull(FaultWatch.check(lost, 30_999))
        assertEquals(LocalFault.SERVER_LOST, FaultWatch.check(lost, 31_000))
        assertNull(FaultWatch.check(lost.copy(link = Link.OFF), 99_000))
    }

    @Test fun backendDeviceEventsAreFaultAndRecovery() {
        assertEquals(Channel.DEVICE, EventType.channel("device_offline"))
        assertTrue(EventType.of("device_online")!!.infoOnly)
        assertFalse(FaultWatch.deviceSilent(live, 0))
        assertTrue(FaultWatch.deviceSilent(live.copy(server = s.copy(device = s.device.copy(online = false))), 0))
        assertFalse("unknown while the server is lost", FaultWatch.deviceSilent(live.copy(link = Link.LOST), 60_000))
    }

    @Test fun endedOfflineAlertIsNotTheHeadline() {
        val off = Alert(4, "device_offline", receivedTs = 900.0) // the device was seen at 997.5
        val state = s.copy(activeAlerts = listOf(off))
        assertTrue(Recovery.deviceBack(off, state))
        assertFalse("offline again after the last message", Recovery.deviceBack(off.copy(receivedTs = 999.0), state))
        assertFalse(Recovery.deviceBack(off, state.copy(device = s.device.copy(online = false))))
        assertEquals(Level.ALERT, level(live.copy(server = state)))
        assertEquals(Level.OK, level(live.copy(server = state, over = setOf(4))))
    }

    @Test fun sensorRecoveryNeedsTheSameSensorAndALaterEvent() {
        val fault = Alert(10, "sensor_fault", value = 3.0)
        assertTrue(Recovery.sensorMayBeBack(fault, s))
        assertFalse(Recovery.sensorMayBeBack(fault, s.copy(reading = s.reading!!.copy(faults = 8))))
        assertFalse("unknown is not recovered", Recovery.sensorMayBeBack(fault, s.copy(reading = s.reading!!.copy(faults = null))))
        assertTrue(Recovery.confirms(Alert(11, "sensor_ok", value = 3.0), fault))
        assertFalse(Recovery.confirms(Alert(11, "sensor_ok", value = 1.0), fault))
        assertFalse(Recovery.confirms(Alert(9, "sensor_ok", value = 3.0), fault))
        assertEquals("Part: microphone", Text.eventValue("sensor_fault", 3.0))
    }

    @Test fun unknownEventTypeIsNeverSilent() = assertEquals(Channel.DEVICE, EventType.channel("something_new"))
}

class InputTest {
    @Test fun addresses() {
        assertEquals("https://192.168.1.20:8443/", Address.parse(" 192.168.1.20 ").toString())
        assertEquals("https://192.168.1.20:9000/", Address.parse("https://192.168.1.20:9000/").toString())
        listOf("", "http://192.168.1.20", "ftp://a", "a/b", "user@host", "a b", "host:99999").forEach {
            assertThrows(it, IllegalArgumentException::class.java) { Address.parse(it) }
        }
    }

    @Test fun tokenRules() {
        assertEquals("abc", Address.checkToken(" abc\n"))
        listOf("", "a b", "é").forEach { assertThrows(IllegalArgumentException::class.java) { Address.checkToken(it) } }
        assertFalse(Config("a", "secret-value").toString().contains("secret-value"))
    }

    @Test fun limitChecks() {
        val f = LimitForm("18", "32", "30", "80", "0,6")
        assertEquals(Limits(18.0, 32.0, 30.0, 80.0, 0.6), f.toLimits())
        listOf(f.copy(tempLo = "33"), f.copy(rhHi = "101"), f.copy(cryThr = "x"), f.copy(cryThr = "NaN"), f.copy(rhLo = "80")).forEach {
            assertThrows(IllegalArgumentException::class.java) { it.toLimits() }
        }
    }
}
