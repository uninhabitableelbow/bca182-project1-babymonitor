package bca182.babymonitor.ui

import android.os.SystemClock
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import bca182.babymonitor.App
import bca182.babymonitor.MonitorService
import bca182.babymonitor.R
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.BadDataException
import bca182.babymonitor.core.EventType
import bca182.babymonitor.core.Faults
import bca182.babymonitor.core.Fresh
import bca182.babymonitor.core.Freshness
import bca182.babymonitor.core.Headline
import bca182.babymonitor.core.Level
import bca182.babymonitor.core.Link
import bca182.babymonitor.core.Status
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import bca182.babymonitor.core.Text as Words

@Composable
fun LiveScreen(app: App, modifier: Modifier, openSettings: () -> Unit) {
    val context = LocalContext.current
    val m by app.monitor.collectAsStateWithLifecycle()
    val setup by app.setup.collectAsStateWithLifecycle()
    val now by produceState(SystemClock.elapsedRealtime()) {
        while (true) {
            value = SystemClock.elapsedRealtime()
            delay(1_000)
        }
    }
    // Alert id to "" (sending) or an error text.
    val acks = remember { mutableStateMapOf<Long, String>() }
    if (!setup.loaded) {
        Text("Loading", modifier.padding(16.dp))
        return
    }

    Column(
        modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        AllowNotifications(app)
        HeadlineCard(Status.headline(setup.config != null, m, now))
        if (setup.config == null) {
            MainButton("Open Settings", onClick = openSettings)
        } else if (m.link == Link.OFF) {
            MainButton("Start monitoring") {
                app.scope.launch {
                    app.setMonitoring(true)
                    MonitorService.start(context)
                }
            }
        }

        val s = m.server
        val open = s?.activeAlerts.orEmpty().filter { it.ackedTs == null }
        if (open.isNotEmpty()) {
            Section("Alerts not acknowledged") {
                open.sortedByDescending { it.id }.forEachIndexed { i, a ->
                    if (i > 0) HorizontalDivider(Modifier.padding(vertical = 8.dp))
                    AlertRow(a, a.id in m.over, s?.let { it.serverTime + (now - m.receivedMs) / 1000.0 }, acks[a.id]) {
                        acks[a.id] = ""
                        app.scope.launch {
                            try {
                                app.acknowledge(a.id)
                                acks.remove(a.id)
                            } catch (e: ApiException) {
                                acks[a.id] = "Not acknowledged. ${e.message}"
                            } catch (e: BadDataException) {
                                acks[a.id] = "The answer was not clear. ${e.message}"
                            }
                        }
                    }
                }
            }
        }

        val age = Freshness.age(s, m.receivedMs, now)
        val fresh = Freshness.of(s, m.receivedMs, now)
        // With no live connection the values are not current, even if they are only seconds old.
        val old = fresh != Fresh.LIVE || m.link != Link.CONNECTED || s?.device?.online != true
        val r = s?.reading
        val ageText = age?.let { "${Words.age(it)} old" } ?: "age unknown"
        val note = if (r != null && old) "Old data, $ageText" else null
        Section("Room") {
            Line("Temperature", Words.num(r?.tempC, "°C"), note, old)
            Line("Humidity", Words.num(r?.rh, "%"), note, old)
            Line("Light", Words.num(r?.lux, "lux"), note, old)
        }
        Section("Monitor device") {
            Line("Cry detection", Words.cry(r), note, old)
            Line("Alarm", Words.alarm(r), note, old)
            Line("Device placement", when {
                r?.moved == null -> "Unknown"
                r.moved -> "Device moved"
                else -> "Not moved"
            }, note, old)
            val faults = Faults.list(r?.faults)
            Line("Faults", if (r?.faults == null) "Unknown" else if (faults.isEmpty()) "None reported" else faults.joinToString(", "), note, old)
        }
        Section("Connection") {
            Line("Server", when (m.link) {
                Link.OFF -> "Monitoring is off"
                Link.CONNECTING -> "Connecting"
                Link.CONNECTED -> "Connected"
                Link.LOST -> "Not connected, trying again"
            })
            Line("Device", when {
                s == null || m.link != Link.CONNECTED -> "Unknown"
                !s.device.online -> "Offline"
                fresh != Fresh.LIVE -> "No recent message"
                else -> "Online"
            })
            Line("Last device update", s?.device?.lastSeen?.let(::clock) ?: "Never", age?.let { "${Words.age(it)} ago" })
            r?.rssi?.let { Line("Device Wi-Fi signal", "$it dBm", note, old) }
        }
    }
}

@Composable
internal fun HeadlineCard(h: Headline) {
    val c = MaterialTheme.colorScheme
    val (back, front) = when (h.level) {
        Level.ALERT -> c.errorContainer to c.onErrorContainer
        Level.NOTICE, Level.UNKNOWN -> c.tertiaryContainer to c.onTertiaryContainer
        Level.OK -> c.secondaryContainer to c.onSecondaryContainer
    }
    val icon = when (h.level) {
        Level.ALERT, Level.NOTICE -> R.drawable.ic_alert
        Level.UNKNOWN -> R.drawable.ic_unknown
        Level.OK -> R.drawable.ic_ok
    }
    Card(
        Modifier.fillMaxWidth().semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite },
        colors = CardDefaults.cardColors(containerColor = back, contentColor = front),
    ) {
        Row(Modifier.padding(16.dp), Arrangement.spacedBy(16.dp), Alignment.CenterVertically) {
            Icon(painterResource(icon), contentDescription = null, Modifier.size(40.dp))
            Column {
                Text(h.title, Modifier.semantics { heading() }, style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)
                Text(h.detail, style = MaterialTheme.typography.bodyLarge)
            }
        }
    }
}

@Composable
private fun AlertRow(a: Alert, over: Boolean, serverNow: Double?, state: String?, ack: () -> Unit) {
    val age = a.time?.let { t -> serverNow?.let { it - t } }?.takeIf { it >= 0 }
    Text(EventType.label(a.type), style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
    Text(listOfNotNull(a.time?.let(::clock) ?: "Time unknown", age?.let { "${Words.age(it)} ago" }, Words.eventValue(a.type, a.value)).joinToString(" · "))
    if (over) Text("This problem is over. Acknowledge it to remove it from this list.")
    if (!state.isNullOrEmpty()) Text(state, color = MaterialTheme.colorScheme.error)
    MainButton(if (state == "") "Sending" else "Acknowledge", enabled = state != "", modifier = Modifier.padding(top = 8.dp), onClick = ack)
}
