package bca182.babymonitor

import android.app.Application
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.Api
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.Config
import bca182.babymonitor.core.MonitorState
import bca182.babymonitor.core.Tls
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.security.cert.CertificateException

data class Setup(val loaded: Boolean = false, val config: Config? = null, val monitoring: Boolean = false)

/** Shared state of the app process. */
class App : Application() {
    val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    val monitor = MutableStateFlow(MonitorState())
    val setup = MutableStateFlow(Setup())
    val store by lazy { Store(this) }
    val notifier by lazy { Notifier(this) }
    private val ready = CompletableDeferred<Unit>()
    @Volatile private var cached: Pair<Config, Api>? = null

    /** Null when the app was built without the CA certificate, or when that file is damaged. */
    val tls: Tls? by lazy {
        try {
            Tls.load(resources.openRawResource(R.raw.bca182_ca))
        } catch (_: CertificateException) {
            null
        }
    }

    override fun onCreate() {
        super.onCreate()
        notifier.createChannels()
        scope.launch {
            setup.value = withContext(Dispatchers.IO) { Setup(true, store.load(), store.monitoring) }
            ready.complete(Unit)
        }
    }

    suspend fun awaitReady() = ready.await()

    /** The API client for the saved settings. */
    suspend fun api(): Api {
        ready.await()
        val c = setup.value.config ?: throw ApiException("Enter the server address and token in Settings first.")
        cached?.let { if (it.first == c) return it.second }
        return newApi(c).also { cached = c to it }
    }

    suspend fun newApi(c: Config): Api = withContext(Dispatchers.IO) { Api(c, tls) }

    suspend fun saveConfig(c: Config) {
        withContext(Dispatchers.IO) { store.save(c) }
        setup.update { it.copy(config = c) }
    }

    suspend fun setMonitoring(on: Boolean) {
        withContext(Dispatchers.IO) { store.monitoring = on }
        setup.update { it.copy(monitoring = on) }
    }

    /** Acknowledges on the server, then updates the screen and removes the notification. */
    suspend fun acknowledge(id: Long): Alert {
        val answer = api().ack(id)
        notifier.cancelAlert(id)
        monitor.update { m ->
            m.copy(server = m.server?.let { s -> s.copy(activeAlerts = s.activeAlerts.filter { it.id != id }) })
        }
        return answer
    }
}
