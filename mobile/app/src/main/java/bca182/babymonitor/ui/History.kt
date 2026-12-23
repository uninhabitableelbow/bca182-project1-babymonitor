package bca182.babymonitor.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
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
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewModelScope
import androidx.lifecycle.viewmodel.compose.viewModel
import bca182.babymonitor.App
import bca182.babymonitor.core.Alert
import bca182.babymonitor.core.ApiException
import bca182.babymonitor.core.BadDataException
import bca182.babymonitor.core.EventType
import bca182.babymonitor.core.Reading
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlin.math.abs
import bca182.babymonitor.core.Text as Words

data class HistoryState(
    val items: List<Alert> = emptyList(),
    val next: Long? = null,
    val loading: Boolean = false,
    val loaded: Boolean = false,
    val error: String? = null,
    val query: String = "",
    val type: EventType? = null,
    val open: Alert? = null,
    val readings: List<Reading>? = null,
    val readingsError: String? = null,
)

class HistoryModel : ViewModel() {
    val state = MutableStateFlow(HistoryState())
    private var list: Job? = null
    private var detail: Job? = null

    fun search(app: App, query: String = state.value.query, type: EventType? = state.value.type, wait: Long = 0) {
        // Old rows are removed at once, so they are never shown under a new filter.
        state.update { it.copy(query = query, type = type, items = emptyList(), next = null, loaded = false, error = null, loading = true) }
        load(app, null, wait)
    }

    fun more(app: App) {
        state.update { it.copy(loading = true, error = null) }
        load(app, state.value.next, 0)
    }

    private fun load(app: App, before: Long?, wait: Long) {
        list?.cancel()
        list = viewModelScope.launch {
            delay(wait)
            val s = state.value
            val error = attempt {
                val page = app.api().events(50, before, s.type?.id, s.query)
                state.update { it.copy(items = (it.items + page.items).distinctBy(Alert::id), next = page.nextBeforeId, loaded = true) }
            }
            state.update { it.copy(loading = false, error = error) }
        }
    }

    fun open(app: App, a: Alert?) {
        detail?.cancel()
        state.update { it.copy(open = a, readings = null, readingsError = null) }
        val t = a?.time ?: return
        detail = viewModelScope.launch {
            val error = attempt {
                val near = app.api().readings(t - 60, t + 60)
                state.update { it.copy(readings = near) }
            }
            state.update { it.copy(readingsError = error) }
        }
    }

    private suspend fun attempt(block: suspend () -> Unit): String? = try {
        block()
        null
    } catch (e: ApiException) {
        e.message
    } catch (e: BadDataException) {
        e.message
    }
}

@Composable
fun HistoryScreen(app: App, modifier: Modifier, model: HistoryModel = viewModel()) {
    val s by model.state.collectAsStateWithLifecycle()
    LaunchedEffect(Unit) { if (s.open == null) model.search(app) }
    s.open?.let {
        EventDetail(it, s, modifier, retry = { model.open(app, it) }) { model.open(app, null) }
        return
    }

    LazyColumn(modifier.fillMaxSize().padding(horizontal = 16.dp)) {
        item(key = "filters") {
            Column(Modifier.padding(vertical = 12.dp), Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(
                    s.query, { model.search(app, query = it, wait = 400) }, Modifier.fillMaxWidth(),
                    label = { Text("Search events") },
                    supportingText = { Text("For example cry, temp, moved, or an event number such as 3-17") }, singleLine = true,
                )
                TypeFilter(s.type) { model.search(app, type = it) }
                SideButton("Refresh", enabled = !s.loading) { model.search(app) }
            }
        }
        items(s.items, key = { it.id }) { a ->
            Column(
                Modifier.fillMaxWidth().heightIn(min = 56.dp)
                    .clickable(onClickLabel = "Show the readings near this event") { model.open(app, a) }.padding(vertical = 8.dp)
            ) {
                Text(EventType.label(a.type), style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
                Text(listOfNotNull(a.time?.let(::clock) ?: "Time unknown", Words.eventValue(a.type, a.value)).joinToString(" · "))
                Text(acked(a), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            HorizontalDivider()
        }
        item(key = "end") {
            Column(Modifier.padding(vertical = 16.dp), Arrangement.spacedBy(8.dp)) {
                when {
                    s.loading -> Text("Loading events")
                    s.error != null -> {
                        Text("Events could not be loaded. ${s.error}", color = MaterialTheme.colorScheme.error)
                        MainButton("Try again") { if (s.items.isEmpty()) model.search(app) else model.more(app) }
                    }
                    s.loaded && s.items.isEmpty() ->
                        Text(if (s.query.isBlank() && s.type == null) "No events are stored yet." else "No event matches this search.")
                    s.next != null -> SideButton("Load older events") { model.more(app) }
                    s.loaded -> Text("End of the list.")
                }
            }
        }
    }
}

private fun acked(a: Alert): String =
    if (a.ackedTs == null) (if (EventType.of(a.type)?.infoOnly == true) "Information only" else "Not acknowledged")
    else "Acknowledged ${clock(a.ackedTs)}" + (a.ackedBy?.let { " by $it" } ?: "")

@Composable
private fun TypeFilter(selected: EventType?, choose: (EventType?) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Box {
        SideButton("Event type: ${selected?.label ?: "All"}") { open = true }
        DropdownMenu(open, { open = false }) {
            (listOf<EventType?>(null) + EventType.entries).forEach { t ->
                DropdownMenuItem({ Text(t?.label ?: "All") }, onClick = {
                    open = false
                    choose(t)
                })
            }
        }
    }
}

@Composable
private fun EventDetail(a: Alert, s: HistoryState, modifier: Modifier, retry: () -> Unit, back: () -> Unit) {
    BackHandler(onBack = back)
    LazyColumn(modifier.fillMaxSize().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        item { SideButton("Back to the list", modifier = Modifier.padding(top = 12.dp), onClick = back) }
        item {
            Section(EventType.label(a.type)) {
                Line("Time on the device", a.deviceTs?.let(::clock) ?: "Clock was not set")
                Line("Received by the server", a.receivedTs?.let(::clock) ?: "Unknown")
                Words.eventValue(a.type, a.value)?.let { Line("Value", it) }
                Line("State", acked(a))
                a.deviceEventId?.let { Line("Event number", it) }
            }
        }
        val list = s.readings
        item {
            Text("Readings one minute before and after", style = MaterialTheme.typography.titleMedium)
            when {
                a.time == null -> Text("The time of this event is unknown, so no readings can be shown.")
                s.readingsError != null -> Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Readings could not be loaded. ${s.readingsError}", color = MaterialTheme.colorScheme.error)
                    MainButton("Try again", onClick = retry)
                }
                list == null -> Text("Loading readings")
                list.isEmpty() -> Text("No readings are stored for this time. The device may have been offline.")
            }
        }
        if (list != null) {
            val nearest = list.minByOrNull { abs((it.time ?: 0.0) - (a.time ?: 0.0)) }
            items(list) { r ->
                Column(Modifier.fillMaxWidth().padding(bottom = 4.dp)) {
                    Text((r.time?.let(::clock) ?: "Time unknown") + if (r === nearest) " (nearest to the event)" else "", fontWeight = FontWeight.Bold)
                    Text("Temperature ${Words.num(r.tempC, "°C")}, humidity ${Words.num(r.rh, "%")}, light ${Words.num(r.lux, "lux")}")
                    Text(Words.cry(r) + (r.cryP?.let { ", cry score ${Words.num(it * 100, "%", 0)}" } ?: ""))
                    HorizontalDivider(Modifier.padding(top = 8.dp))
                }
            }
        }
    }
}
