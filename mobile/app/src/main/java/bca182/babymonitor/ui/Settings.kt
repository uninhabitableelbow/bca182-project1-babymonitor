package bca182.babymonitor.ui

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.os.PowerManager
import android.provider.Settings
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewModelScope
import androidx.lifecycle.viewmodel.compose.viewModel
import bca182.babymonitor.App
import bca182.babymonitor.MonitorService
import bca182.babymonitor.Setup
import bca182.babymonitor.core.Address
import bca182.babymonitor.core.Api
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.BadDataException
import bca182.babymonitor.core.CommandResult
import bca182.babymonitor.core.Config
import bca182.babymonitor.core.LimitForm
import bca182.babymonitor.core.Link
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.security.GeneralSecurityException

data class Note(val text: String, val bad: Boolean = false)

data class SettingsState(
    val address: String? = null,
    /** Only what is typed now. The saved token is never shown again. */
    val token: String = "",
    val form: LimitForm? = null,
    val busy: Boolean = false,
    val server: Note? = null,
    val limits: Note? = null,
    val device: Note? = null,
)

class SettingsModel : ViewModel() {
    val state = MutableStateFlow(SettingsState())

    fun begin(app: App) = viewModelScope.launch {
        app.awaitReady()
        if (state.value.address == null) {
            val a = withContext(Dispatchers.IO) { app.store.address() }
            state.update { it.copy(address = a) }
        }
        if (state.value.form == null && app.setup.value.config != null) loadLimits(app)
    }

    private fun typed(app: App): Config {
        val s = state.value
        val url = Address.parse(s.address.orEmpty())
        val token = if (s.token.isBlank()) {
            // The saved token belongs to the saved address. Never send it to another server.
            app.setup.value.config?.takeIf { it.address == "${url.host}:${url.port}" }?.token
                ?: throw IllegalArgumentException("Enter the access token for this server.")
        } else {
            s.token
        }
        return Config("${url.host}:${url.port}", Address.checkToken(token))
    }

    fun save(app: App) = action({ n -> copy(server = n) }) {
        val c = typed(app)
        app.saveConfig(c)
        state.update { it.copy(address = c.address, token = "") }
        "Saved. Use Test connection to check it."
    }

    fun check(app: App) = action({ n -> copy(server = n) }) {
        val api: Api = app.newApi(typed(app))
        val h = api.health()
        val s = api.state() // needs the token
        val parts = mutableListOf("Connection works. The certificate and the token are accepted.")
        if (!h.db) parts += "Problem: the server database is not working."
        if (!h.broker) parts += "Problem: the server has no MQTT broker, so device messages cannot arrive."
        parts += if (s.device.online) "The monitor device is online." else "The monitor device is offline."
        parts.joinToString(" ")
    }

    fun loadLimits(app: App) = action({ n -> copy(limits = n) }) {
        val l = app.api().limits()
        state.update { it.copy(form = LimitForm.of(l)) }
        null
    }

    fun saveLimits(app: App) = action({ n -> copy(limits = n) }) {
        val l = state.value.form?.toLimits() ?: return@action null
        val saved = app.api().putLimits(l)
        state.update { it.copy(form = LimitForm.of(saved)) }
        "The server saved the limits and sends them to the device."
    }

    fun mute(app: App, seconds: Int) = action({ n -> copy(device = n) }) {
        val what = if (seconds == 0) "Unmute" else "Mute for ${seconds / 60} min"
        "$what: ${answer(app.api().mute(seconds))} Phone alerts stay on."
    }

    fun test(app: App) = action({ n -> copy(device = n) }) {
        val answer = answer(app.api().test())
        "Test alarm: $answer A \"Test alarm\" notification should appear if the device is online and monitoring is on."
    }

    private fun answer(r: CommandResult): String = when {
        r.ok == true -> "the device confirmed it."
        r.ok == false -> throw ApiException("The device refused the command." + (r.error?.let { " ($it)" } ?: ""))
        else -> "sent, but the device has not confirmed it."
    }

    private fun action(put: SettingsState.(Note?) -> SettingsState, block: suspend () -> String?) = viewModelScope.launch {
        state.update { it.copy(busy = true).put(Note("Please wait")) }
        val note = try {
            block()?.let { Note(it) }
        } catch (e: ApiException) {
            Note(e.message.orEmpty(), true)
        } catch (e: BadDataException) {
            Note(e.message.orEmpty(), true)
        } catch (e: IllegalArgumentException) {
            Note(e.message.orEmpty(), true)
        } catch (_: GeneralSecurityException) {
            Note("This phone could not store the token safely. Nothing was saved.", true)
        }
        state.update { it.copy(busy = false).put(note) }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun SettingsScreen(app: App, modifier: Modifier, model: SettingsModel = viewModel()) {
    val s by model.state.collectAsStateWithLifecycle()
    val setup by app.setup.collectAsStateWithLifecycle()
    LaunchedEffect(Unit) { model.begin(app) }
    val gap = Arrangement.spacedBy(8.dp)

    Column(
        modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        AllowNotifications(app)
        Section("Server") {
            Column(verticalArrangement = gap) {
                if (app.tls == null) Message(Note("The server certificate is missing in this app. No connection is possible. Build the app again on the PC that has the certificate file.", true))
                OutlinedTextField(
                    s.address.orEmpty(), { t -> model.state.update { it.copy(address = t) } }, Modifier.fillMaxWidth(),
                    label = { Text("Server address") }, supportingText = { Text("IP address of the PC, for example 192.168.1.20:8443") },
                    singleLine = true, keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = KeyboardType.Uri),
                )
                OutlinedTextField(
                    s.token, { t -> model.state.update { it.copy(token = t) } }, Modifier.fillMaxWidth(),
                    label = { Text("Access token") },
                    supportingText = { Text(if (setup.config != null) "A token is saved. Leave empty to keep it." else "No token is saved.") },
                    singleLine = true, visualTransformation = PasswordVisualTransformation(),
                    keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = KeyboardType.Password),
                )
                FlowRow(horizontalArrangement = gap, verticalArrangement = gap) {
                    MainButton("Save", enabled = !s.busy) { model.save(app) }
                    SideButton("Test connection", enabled = !s.busy) { model.check(app) }
                }
                Message(s.server)
            }
        }

        MonitoringSection(app, setup)

        Section("Alert limits") {
            Column(verticalArrangement = gap) {
                val f = s.form
                if (f == null) {
                    Text("The limits are stored on the server and are not loaded.")
                    SideButton("Load limits", enabled = !s.busy && setup.config != null) { model.loadLimits(app) }
                } else {
                    fun set(n: LimitForm) = model.state.update { it.copy(form = n, limits = null) }
                    NumberField("Lowest temperature (°C)", f.tempLo) { set(f.copy(tempLo = it)) }
                    NumberField("Highest temperature (°C)", f.tempHi) { set(f.copy(tempHi = it)) }
                    NumberField("Lowest humidity (%)", f.rhLo) { set(f.copy(rhLo = it)) }
                    NumberField("Highest humidity (%)", f.rhHi) { set(f.copy(rhHi = it)) }
                    NumberField("Cry score needed (0.05 to 0.99)", f.cryThr) { set(f.copy(cryThr = it)) }
                    Text("A lower cry score finds more cries but gives more false alarms.", style = MaterialTheme.typography.bodySmall)
                    FlowRow(horizontalArrangement = gap, verticalArrangement = gap) {
                        MainButton("Save limits", enabled = !s.busy) { model.saveLimits(app) }
                        SideButton("Load again", enabled = !s.busy) { model.loadLimits(app) }
                    }
                }
                Message(s.limits)
            }
        }

        Section("Device buzzer") {
            Column(verticalArrangement = gap) {
                Text("Mute stops only the buzzer on the device. Phone alerts stay on.")
                val on = !s.busy && setup.config != null
                FlowRow(horizontalArrangement = gap, verticalArrangement = gap) {
                    SideButton("Mute 5 min", enabled = on) { model.mute(app, 300) }
                    SideButton("Mute 30 min", enabled = on) { model.mute(app, 1800) }
                    SideButton("Unmute", enabled = on) { model.mute(app, 0) }
                    SideButton("Test alarm", enabled = on) { model.test(app) }
                }
                Message(s.device)
            }
        }

        Section("About") {
            Text(PROTOTYPE + " It can miss crying and it can give false alarms.")
        }
    }
}

@Composable
private fun MonitoringSection(app: App, setup: Setup) {
    val context = LocalContext.current
    val m by app.monitor.collectAsStateWithLifecycle()
    var limited by remember { mutableStateOf(false) }
    LifecycleResumeEffect(Unit) {
        limited = !context.getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(context.packageName)
        onPauseOrDispose {}
    }
    Section("Monitoring and notifications") {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            if (m.link == Link.OFF) {
                Text("Monitoring is off. You get no alerts.")
                MainButton("Start monitoring", enabled = setup.config != null) {
                    app.scope.launch {
                        app.setMonitoring(true)
                        MonitorService.start(context)
                    }
                }
            } else {
                Text("Monitoring is on. It continues when the app is closed.")
                SideButton("Stop monitoring") {
                    app.scope.launch {
                        app.setMonitoring(false)
                        MonitorService.stop(context)
                    }
                }
            }
            SideButton("Notification settings") {
                openNotificationSettings(context)
            }
            if (limited) {
                Text("Battery saving is on for this app. Android may delay alerts. Set the app to \"Not optimized\" or \"Unrestricted\". Some phones, such as Tecno, also have an auto-start list: allow this app there.")
                SideButton("Battery settings") { open(context, Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) }
            }
        }
    }
}

internal fun open(context: Context, intent: Intent) {
    try {
        context.startActivity(intent)
    } catch (_: ActivityNotFoundException) {
        context.startActivity(Intent(Settings.ACTION_SETTINGS))
    }
}

@Composable
private fun NumberField(label: String, value: String, change: (String) -> Unit) = OutlinedTextField(
    value, change, Modifier.fillMaxWidth(), label = { Text(label) }, singleLine = true,
    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
)

@Composable
private fun Message(n: Note?) {
    if (n != null) {
        Text(
            if (n.bad) "Problem: ${n.text}" else n.text,
            Modifier.semantics { liveRegion = LiveRegionMode.Polite },
            color = if (n.bad) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
        )
    }
}
