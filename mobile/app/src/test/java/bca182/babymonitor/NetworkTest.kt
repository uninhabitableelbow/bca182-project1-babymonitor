package bca182.babymonitor

import bca182.babymonitor.core.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okhttp3.Protocol
import okhttp3.mockwebserver.Dispatcher
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okhttp3.mockwebserver.RecordedRequest
import okhttp3.mockwebserver.SocketPolicy
import okhttp3.tls.HandshakeCertificates
import okhttp3.tls.HeldCertificate
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.*
import org.junit.Test
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicInteger

/** Uses a local MockWebServer with throw-away certificates. No real server or device is involved. */
class NetworkTest {
    private val ca = HeldCertificate.Builder().certificateAuthority(0).build()
    private val tls = Tls.load(ca.certificatePem().byteInputStream())
    private val server = MockWebServer()

    private fun https(san: String = "127.0.0.1", signer: HeldCertificate = ca) {
        server.protocols = listOf(Protocol.HTTP_1_1) // like the real backend (uvicorn)
        val cert = HeldCertificate.Builder().addSubjectAlternativeName(san).signedBy(signer).build()
        server.useHttps(HandshakeCertificates.Builder().heldCertificate(cert).build().sslSocketFactory(), false)
    }

    private fun api(trust: Tls? = tls, stream: Long = 5000, call: Long = 5000) =
        Api(Config("127.0.0.1:${server.port}", "test-token"), trust, stream, call)

    private fun failure(block: suspend () -> Unit): ApiException =
        assertThrows(ApiException::class.java) { runBlocking { block() } }

    @After fun stop() = server.shutdown()

    @Test fun sendsTokenAndParsesState() = runBlocking {
        https()
        server.enqueue(MockResponse().setBody(STATE))
        assertEquals(29.4, api().state().reading!!.tempC!!, 0.0)
        val r = server.takeRequest()
        assertEquals("/api/v1/state", r.path)
        assertEquals("Bearer test-token", r.getHeader("Authorization"))
    }

    @Test fun healthIsSentWithoutToken() = runBlocking {
        https()
        server.enqueue(MockResponse().setResponseCode(503).setBody("""{"ok":false,"broker":false,"db":true}"""))
        assertFalse(api().health().broker)
        assertNull(server.takeRequest().getHeader("Authorization"))
    }

    @Test fun eventQueryIsEncoded() = runBlocking {
        https()
        server.enqueue(MockResponse().setBody("""{"items":[],"next_before_id":null}"""))
        api().events(50, 12, "cry_start", " a&b ")
        val u = server.takeRequest().requestUrl!!
        assertEquals("12", u.queryParameter("before_id"))
        assertEquals("cry_start", u.queryParameter("type"))
        assertEquals("a&b", u.queryParameter("q"))
    }

    @Test fun postBodiesFollowTheContract() = runBlocking {
        https()
        val alert = """{"id":3,"type":"cry_start","acked_ts":9}"""
        repeat(3) { server.enqueue(MockResponse().setBody(alert)) }
        val api = api()
        assertEquals(9.0, api.ack(3).ackedTs!!, 0.0)
        api.shown(3, 1766450000.25)
        api.mute(300)
        server.takeRequest().let {
            assertEquals("POST /api/v1/alerts/3/ack HTTP/1.1", it.requestLine)
            assertEquals("caregiver", JSONObject(it.body.readUtf8()).getString("by"))
        }
        assertEquals(1766450000.25, JSONObject(server.takeRequest().body.readUtf8()).getDouble("shown_ts"), 1e-6)
        server.enqueue(MockResponse().setBody("""{"cid":"a","sent":true,"confirmed":false,"ok":null,"err":""}"""))
        assertEquals(CommandResult(false, null, null), api.test())
        assertEquals(300, JSONObject(server.takeRequest().body.readUtf8()).getInt("seconds"))
    }

    @Test fun httpErrorsAreExplained() {
        https()
        server.enqueue(MockResponse().setResponseCode(401).setBody("""{"detail":"bad token"}"""))
        server.enqueue(MockResponse().setResponseCode(503).setBody("""{"detail":"broker down"}"""))
        server.enqueue(MockResponse().setResponseCode(422).setBody("""{"detail":[{"loc":["body","temp_lo"],"msg":"too low"}]}"""))
        val api = api()
        failure { api.state() }.let { assertEquals(401, it.code); assertTrue(it.message!!.contains("token")) }
        assertTrue(failure { api.state() }.message!!.contains("broker down"))
        assertTrue(failure { api.putLimits(Limits(1.0, 2.0, 3.0, 4.0, 0.5)) }.message!!.contains("temp_lo: too low"))
    }

    @Test fun redirectIsNotFollowed() {
        https()
        server.enqueue(MockResponse().setResponseCode(302).setHeader("Location", "https://example.invalid/"))
        assertEquals(302, failure { api().state() }.code)
        assertEquals(1, server.requestCount)
    }

    @Test fun certificateFromAnotherAuthorityIsRefused() {
        https(signer = HeldCertificate.Builder().certificateAuthority(0).build())
        assertTrue(failure { api().state() }.message!!.contains("not trusted"))
        assertEquals("the token was never sent", 0, server.requestCount)
    }

    @Test fun certificateForAnotherAddressIsRefused() {
        https(san = "192.0.2.1")
        assertTrue(failure { api().state() }.message!!.contains("different address"))
    }

    @Test fun missingCertificateFileIsReported() {
        assertNull(Tls.load("".byteInputStream()))
        server.start()
        assertTrue(failure { api(trust = null).state() }.message!!.contains("missing"))
        assertEquals(0, server.requestCount)
    }

    @Test fun timeoutAndUnreachableAreExplained() {
        https()
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.NO_RESPONSE))
        assertTrue(failure { api(call = 500).state() }.message!!.contains("in time"))
        val dead = MockWebServer().let { it.start(); it.port.also { _ -> it.shutdown() } }
        assertTrue(failure { Api(Config("127.0.0.1:$dead", "t"), tls).state() }.message!!.contains("Cannot reach"))
    }

    @Test fun silentStreamTimesOut() {
        https()
        server.enqueue(
            MockResponse().setHeader("Content-Type", "text/event-stream").setBody("event: state\ndata: 1\n\n")
                .setHeader("Content-Length", "1000") // more is promised but never comes
        )
        val e = failure { api(stream = 500).stream().toList() }
        assertTrue(e.message, e.message!!.contains("in time"))
    }

    private class Host : EngineHost {
        val state = MutableStateFlow(MonitorState())
        val shown = CopyOnWriteArrayList<Long>()
        val removed = CopyOnWriteArrayList<Long>()
        val links = CopyOnWriteArrayList<Link>()
        @Volatile var allowed = true
        override fun update(change: (MonitorState) -> MonitorState) {
            state.update(change)
            links += state.value.link
        }
        override fun show(alert: Alert): Boolean = allowed.also { if (it) shown += alert.id }
        override fun remove(alertId: Long) { removed += alertId }
    }

    private fun stateWith(alerts: String) = STATE.replace("\"active_alerts\":[]", "\"active_alerts\":[$alerts]").replace("\n", "")

    private fun engine(host: Host, dedup: AlertDedup = AlertDedup()) = Engine(
        api(), host, dedup, backoff = Backoff(firstMs = 50, maxMs = 100),
        monotonicMs = { System.nanoTime() / 1_000_000 },
        wallSeconds = { System.currentTimeMillis() / 1000.0 },
    )

    private suspend fun until(what: () -> Boolean) = withTimeout(10_000) { while (!what()) delay(20) }

    @Test fun engineReconnectsShowsOnceAndReportsCorrectedTime() = runBlocking {
        https()
        val a5 = """{"id":5,"type":"cry_start","value":0.9,"received_ts":990}"""
        val a6 = """{"id":6,"type":"temp_high","value":33,"received_ts":999}"""
        val streams = AtomicInteger()
        val reports = CopyOnWriteArrayList<Pair<String, Double>>()
        val shownCalls = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse = when {
                request.path == "/api/v1/state" -> MockResponse().setBody(stateWith(""))
                request.path == "/api/v1/stream" -> {
                    val body = if (streams.incrementAndGet() == 1) "event: alert\ndata: $a5\n\nevent: state\ndata: ${stateWith(a5)}\n\n"
                    else "event: state\ndata: ${stateWith("$a5,$a6")}\n\n"
                    MockResponse().setHeader("Content-Type", "text/event-stream; charset=utf-8").setBody(body)
                }
                request.path!!.endsWith("/shown") -> {
                    if (shownCalls.incrementAndGet() == 1) MockResponse().setResponseCode(500)
                    else {
                        reports += request.path!! to JSONObject(request.body.readUtf8()).getDouble("shown_ts")
                        MockResponse().setBody("{}")
                    }
                }
                else -> MockResponse().setResponseCode(404)
            }
        }
        val host = Host()
        val job = launch(Dispatchers.Default) { engine(host).run() }
        until { streams.get() >= 4 && reports.size >= 2 }
        job.cancelAndJoin()
        assertEquals("each alert exactly once", listOf(5L, 6L), host.shown.toList())
        assertEquals(setOf("/api/v1/alerts/5/shown", "/api/v1/alerts/6/shown"), reports.map { it.first }.toSet())
        // The fake server clock says 1000.5; the phone clock is the real time.
        reports.forEach { assertEquals(1000.5, it.second, 5.0) }
        assertTrue(host.links.containsAll(listOf(Link.CONNECTING, Link.CONNECTED, Link.LOST)))
    }

    @Test fun blockedNotificationIsNotReportedAsShown() = runBlocking {
        https()
        val a = """{"id":8,"type":"cry_start","received_ts":990}"""
        val shownCalls = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest) = when {
                request.path == "/api/v1/state" -> MockResponse().setBody(stateWith(a))
                request.path == "/api/v1/stream" -> MockResponse().setHeader("Content-Type", "text/event-stream")
                    .setBody("event: state\ndata: ${stateWith(a)}\n\n")
                else -> MockResponse().setBody("{}").also { shownCalls.incrementAndGet() }
            }
        }
        val host = Host().apply { allowed = false }
        val dedup = AlertDedup()
        val job = launch(Dispatchers.Default) { engine(host, dedup).run() }
        until { server.requestCount >= 6 }
        assertEquals(0, shownCalls.get())
        host.allowed = true // permission given later: the alert appears now
        until { shownCalls.get() >= 1 }
        job.cancelAndJoin()
        assertEquals(listOf(8L), host.shown.toList())
    }

    @Test fun endedProblemsAreNotShownAsNewAndOldNotificationsGo() = runBlocking {
        https()
        val off = """{"id":20,"type":"device_offline","received_ts":900}""" // the device was seen at 997.5
        val healed = """{"id":21,"type":"sensor_fault","value":3,"received_ts":901}"""
        val noProof = """{"id":22,"type":"sensor_fault","value":1,"received_ts":902}"""
        val lateOff = """{"id":23,"type":"device_offline","received_ts":999}"""
        val streams = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val path = request.requestUrl!!.encodedPath
                return when {
                    path == "/api/v1/state" -> MockResponse().setBody(stateWith("$off,$healed,$noProof"))
                    path == "/api/v1/events" -> MockResponse()
                        .setBody("""{"items":[{"id":30,"type":"sensor_ok","value":3,"received_ts":950}],"next_before_id":null}""")
                    path == "/api/v1/stream" -> {
                        // First a new outage, on the next connection the device is back (seen at 1005).
                        val second = streams.incrementAndGet() > 1
                        val state = stateWith("$off,$healed,$noProof,$lateOff").let { if (second) it.replace("997.5", "1005") else it }
                        MockResponse().setHeader("Content-Type", "text/event-stream").setBody("event: state\ndata: $state\n\n")
                    }
                    else -> MockResponse().setBody("{}")
                }
            }
        }
        val host = Host()
        val job = launch(Dispatchers.Default) { engine(host).run() }
        until { host.removed.containsAll(listOf(20L, 21L, 23L)) && 22L in host.shown }
        job.cancelAndJoin()
        assertEquals("only the real problems, each once", listOf(22L, 23L), host.shown.sorted())
        assertFalse("no sensor_ok for this sensor", 22L in host.removed)
        assertTrue(host.state.value.over.containsAll(listOf(20L, 21L, 23L)))
    }

    @Test fun refusedTokenIsShownAsLostConnection() = runBlocking {
        https()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest) = MockResponse().setResponseCode(401)
        }
        val host = Host()
        val job = launch(Dispatchers.Default) { engine(host).run() }
        until { host.state.value.link == Link.LOST }
        job.cancelAndJoin()
        assertTrue(host.state.value.error!!.contains("token"))
        assertNotNull(host.state.value.lostSinceMs)
        assertFalse(host.links.contains(Link.CONNECTED))
    }
}
