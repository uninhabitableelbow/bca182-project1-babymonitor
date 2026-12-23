package bca182.babymonitor.core

import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.channels.trySendBlocking
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.Call
import okhttp3.Callback
import okhttp3.ConnectionSpec
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import org.json.JSONObject
import java.io.IOException
import java.io.InterruptedIOException
import java.net.UnknownHostException
import java.security.cert.CertPathValidatorException
import java.security.cert.CertificateException
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLException
import javax.net.ssl.SSLPeerUnverifiedException
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

/** Server address and token. toString hides the token so it cannot reach a log. */
data class Config(val address: String, val token: String) {
    override fun toString() = "Config(address=$address, token=hidden)"
}

/** [message] is written for the person using the app. [code] is the HTTP status, or 0. */
class ApiException(message: String, val code: Int = 0, cause: Throwable? = null) : Exception(message, cause)

object Address {
    const val DEFAULT_PORT = 8443

    /** Accepts "192.168.1.20", "192.168.1.20:8443" or "https://name:8443". Returns the normal form or throws with a clear text. */
    fun parse(input: String): HttpUrl {
        val t = input.trim().trimEnd('/')
        if (t.isEmpty()) throw IllegalArgumentException("Enter the server address, for example 192.168.1.20.")
        if (t.startsWith("http://", true)) throw IllegalArgumentException("Only https is allowed. Remove http:// from the address.")
        val rest = t.replaceFirst(Regex("^https://", RegexOption.IGNORE_CASE), "")
        if (rest.contains("://") || rest.contains('/') || rest.contains('@') || rest.contains('?') || rest.contains('#') || rest.any { it.isWhitespace() }) {
            throw IllegalArgumentException("Enter only the address and port, for example 192.168.1.20:8443.")
        }
        val hasPort = Regex(":\\d+$").containsMatchIn(rest)
        return ("https://" + (if (hasPort) rest else "$rest:$DEFAULT_PORT")).toHttpUrlOrNull()
            ?: throw IllegalArgumentException("This address is not valid. Example: 192.168.1.20:8443.")
    }

    fun checkToken(input: String): String {
        val t = input.trim()
        if (t.isEmpty()) throw IllegalArgumentException("Enter the access token.")
        if (t.any { it.code !in 33..126 }) throw IllegalArgumentException("The token has a space or a character that is not allowed. Copy it again.")
        return t
    }
}

class Api(config: Config, private val tls: Tls?, streamReadTimeoutMs: Long = 25_000, callTimeoutMs: Long = 15_000) {
    private val base = Address.parse(config.address)
    private val token = Address.checkToken(config.token)

    private val client: OkHttpClient = OkHttpClient.Builder()
        .connectionSpecs(listOf(ConnectionSpec.MODERN_TLS)) // HTTPS only
        .followRedirects(false) // never carry the token to another address
        .followSslRedirects(false)
        .connectTimeout(8, TimeUnit.SECONDS)
        .readTimeout(10, TimeUnit.SECONDS)
        .writeTimeout(10, TimeUnit.SECONDS)
        .callTimeout(callTimeoutMs, TimeUnit.MILLISECONDS)
        .apply {
            if (tls != null) {
                val ctx = SSLContext.getInstance("TLS").apply { init(null, arrayOf(tls.trustManager), null) }
                sslSocketFactory(ctx.socketFactory, tls.trustManager)
            }
        }
        .build()

    /** The server sends a state at least every 10 s, so a longer silence means the link is dead. */
    private val streamClient = client.newBuilder()
        .callTimeout(0, TimeUnit.MILLISECONDS)
        .readTimeout(streamReadTimeoutMs, TimeUnit.MILLISECONDS)
        .build()

    /** No token is sent. The server answers 503 with the same JSON when a part of it does not work. */
    suspend fun health(): Health = Json.health(send(Request.Builder().url(url("health")).build(), alsoAccept = 503))
    suspend fun state(): ServerState = Json.state(get(url("api/v1/state")))
    suspend fun limits(): Limits = Json.limits(get(url("api/v1/limits")))

    suspend fun putLimits(l: Limits): Limits {
        val answer = send(request(url("api/v1/limits")).put(Json.limitsBody(l).toRequestBody(JSON)).build())
        return Json.limits(answer)
    }

    suspend fun events(limit: Int = 50, beforeId: Long? = null, type: String? = null, q: String? = null): EventPage {
        val u = url("api/v1/events").newBuilder().addQueryParameter("limit", limit.toString())
        beforeId?.let { u.addQueryParameter("before_id", it.toString()) }
        type?.let { u.addQueryParameter("type", it) }
        q?.trim()?.takeIf { it.isNotEmpty() }?.let { u.addQueryParameter("q", it) }
        return Json.events(get(u.build()))
    }

    suspend fun readings(from: Double, to: Double, limit: Int = 500): List<Reading> = Json.readings(
        get(
            url("api/v1/readings").newBuilder()
                .addQueryParameter("from", from.toLong().toString())
                .addQueryParameter("to", to.toLong().toString())
                .addQueryParameter("limit", limit.toString()).build()
        )
    )

    suspend fun ack(id: Long): Alert = Json.alert(post("api/v1/alerts/$id/ack", JSONObject().put("by", "caregiver")))
    suspend fun shown(id: Long, shownTs: Double) {
        post("api/v1/alerts/$id/shown", JSONObject().put("shown_ts", shownTs))
    }

    suspend fun mute(seconds: Int): CommandResult = Json.command(post("api/v1/mute", JSONObject().put("seconds", seconds)))
    suspend fun test(): CommandResult = Json.command(post("api/v1/test", JSONObject()))

    /** Server-Sent Events. The flow always ends with an [ApiException]; cancelling it closes the connection. */
    fun stream(): Flow<SseEvent> = callbackFlow {
        requireTls()
        val call = streamClient.newCall(request(url("api/v1/stream")).header("Accept", "text/event-stream").build())
        call.enqueue(object : Callback {
            override fun onFailure(call: Call, e: IOException) {
                close(explain(e))
            }

            override fun onResponse(call: Call, response: Response) {
                try {
                    response.use { r ->
                        if (!r.isSuccessful) throw httpError(r)
                        if (r.body?.contentType()?.subtype != "event-stream") throw ApiException("The server did not open a live stream. Check the address.")
                        val source = r.body!!.source()
                        val parser = SseParser()
                        while (!source.exhausted()) {
                            parser.line(source.readUtf8LineStrict(1L shl 20))?.let { trySendBlocking(it) }
                        }
                        throw ApiException("The server closed the connection.")
                    }
                } catch (e: ApiException) {
                    close(e)
                } catch (e: IOException) {
                    close(explain(e))
                }
            }
        })
        awaitClose { call.cancel() }
    }

    private fun url(path: String): HttpUrl = base.newBuilder().addPathSegments(path).build()
    private fun request(url: HttpUrl) = Request.Builder().url(url).header("Authorization", "Bearer $token")
    private suspend fun get(url: HttpUrl) = send(request(url).build())
    private suspend fun post(path: String, body: JSONObject) =
        send(request(url(path)).post(body.toString().toRequestBody(JSON)).build())

    private fun requireTls() {
        if (tls == null) throw ApiException("The server certificate is missing in this app. Build the app again on the PC that has the certificate file.")
    }

    private suspend fun send(req: Request, alsoAccept: Int = 0): String {
        requireTls()
        return suspendCancellableCoroutine { cont ->
            val call = client.newCall(req)
            cont.invokeOnCancellation { call.cancel() }
            call.enqueue(object : Callback {
                override fun onFailure(call: Call, e: IOException) {
                    if (cont.isActive) cont.resumeWithException(explain(e))
                }

                override fun onResponse(call: Call, response: Response) {
                    val result = try {
                        response.use { r -> if (r.isSuccessful || r.code == alsoAccept) Result.success(r.body?.string().orEmpty()) else throw httpError(r) }
                    } catch (e: ApiException) {
                        Result.failure(e)
                    } catch (e: IOException) {
                        Result.failure(explain(e))
                    }
                    if (cont.isActive) result.fold({ cont.resume(it) }, { cont.resumeWithException(it) })
                }
            })
        }
    }

    private fun httpError(r: Response): ApiException {
        val detail = try {
            Json.detail(r.peekBody(8192).string())
        } catch (_: IOException) {
            null
        }
        val text = when (r.code) {
            401, 403 -> "The server refused the access token. Check the token in Settings."
            404 -> "Not found on the server." + (detail?.let { " ($it)" } ?: "")
            in 500..599 -> "The server has a problem (error ${r.code})." + (detail?.let { " $it" } ?: "")
            else -> detail?.let { "The server did not accept this: $it" } ?: "The server answered with error ${r.code}."
        }
        return ApiException(text, r.code)
    }

    companion object {
        private val JSON = "application/json".toMediaType()

        fun explain(e: IOException): ApiException {
            val chain = generateSequence<Throwable>(e) { it.cause }.take(10).toList()
            val text = when {
                e is SSLPeerUnverifiedException ->
                    "The server certificate is for a different address. Make a new server certificate for this address."
                chain.any { it is CertificateException || it is CertPathValidatorException } ->
                    "The server certificate is not trusted by this app. Build the app again with the current certificate, and check the date of the phone."
                e is SSLException -> "The secure connection failed. Check that the port is the HTTPS port (8443)."
                e is UnknownHostException -> "The server name was not found. Use the IP address of the PC."
                e is InterruptedIOException -> "The server did not answer in time. Check that the phone and the PC use the same Wi-Fi."
                e is java.net.ConnectException || e is java.net.NoRouteToHostException ->
                    "Cannot reach the server. Check the address, that the server is running, and that the phone uses the same Wi-Fi."
                else -> "The connection was interrupted."
            }
            return ApiException(text, 0, e)
        }
    }
}
