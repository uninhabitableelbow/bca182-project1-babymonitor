package bca182.babymonitor.ui

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import bca182.babymonitor.App
import bca182.babymonitor.R
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle

/** Epoch seconds as local phone time; the date is added when it is not today. */
fun clock(seconds: Double): String {
    val t = Instant.ofEpochMilli((seconds * 1000).toLong()).atZone(ZoneId.systemDefault())
    val time = t.format(DateTimeFormatter.ofPattern("HH:mm:ss"))
    return if (t.toLocalDate() == LocalDate.now()) time
    else t.format(DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM)) + ", " + time
}

private val Light = lightColorScheme(
    primary = Color(0xFF0B4F6C), onPrimary = Color.White,
    secondaryContainer = Color(0xFFCDE5F0), onSecondaryContainer = Color(0xFF06303F),
    background = Color(0xFFF7F9FA), onBackground = Color(0xFF16191B),
    surface = Color(0xFFF7F9FA), onSurface = Color(0xFF16191B),
    surfaceVariant = Color(0xFFE3E9EC), onSurfaceVariant = Color(0xFF3B454A),
    surfaceContainer = Color(0xFFE9EEF1), surfaceContainerHighest = Color(0xFFE9EEF1),
    errorContainer = Color(0xFFFFDAD6), onErrorContainer = Color(0xFF5C0007), error = Color(0xFFA5121A),
    tertiaryContainer = Color(0xFFFFE7B3), onTertiaryContainer = Color(0xFF3F2C00),
)
private val Dark = darkColorScheme(
    primary = Color(0xFF8CCFEB), onPrimary = Color(0xFF003547),
    secondaryContainer = Color(0xFF1F4A5B), onSecondaryContainer = Color(0xFFD3ECF7),
    background = Color(0xFF101416), onBackground = Color(0xFFE2E6E8),
    surface = Color(0xFF101416), onSurface = Color(0xFFE2E6E8),
    surfaceVariant = Color(0xFF2C3438), onSurfaceVariant = Color(0xFFC2CBD0),
    surfaceContainer = Color(0xFF1C2225), surfaceContainerHighest = Color(0xFF1C2225),
    errorContainer = Color(0xFF7D1218), onErrorContainer = Color(0xFFFFE5E2), error = Color(0xFFFFB4AB),
    tertiaryContainer = Color(0xFF574000), onTertiaryContainer = Color(0xFFFFE9BF),
)

const val PROTOTYPE = "Classroom prototype. Not a medical or safety device. An adult must check the baby directly."

@Composable
fun Root(app: App) {
    MaterialTheme(if (isSystemInDarkTheme()) Dark else Light) {
        var tab by rememberSaveable { mutableIntStateOf(0) }
        val tabs = listOf("Live" to R.drawable.ic_live, "History" to R.drawable.ic_history, "Settings" to R.drawable.ic_settings)
        Scaffold(
            contentWindowInsets = WindowInsets.systemBars.union(WindowInsets.displayCutout),
            topBar = {
                Surface(color = MaterialTheme.colorScheme.surfaceVariant, contentColor = MaterialTheme.colorScheme.onSurfaceVariant) {
                    Text(
                        PROTOTYPE, Modifier.fillMaxWidth()
                            .windowInsetsPadding(WindowInsets.systemBars.union(WindowInsets.displayCutout).only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))
                            .padding(horizontal = 16.dp, vertical = 8.dp),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
            },
            bottomBar = {
                NavigationBar {
                    tabs.forEachIndexed { i, (name, icon) ->
                        NavigationBarItem(
                            selected = tab == i, onClick = { tab = i },
                            icon = { Icon(painterResource(icon), contentDescription = null) }, label = { Text(name) },
                        )
                    }
                }
            },
        ) { pad ->
            val m = Modifier.padding(pad).consumeWindowInsets(pad)
            when (tab) {
                0 -> LiveScreen(app, m) { tab = 2 }
                1 -> HistoryScreen(app, m)
                else -> SettingsScreen(app, m)
            }
        }
    }
}

@Composable
fun Section(title: String, modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Card(modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.padding(16.dp)) {
            Text(title, Modifier.semantics { heading() }, style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
            Spacer(Modifier.height(8.dp))
            content()
        }
    }
}

/** Label and value in one row, read as one item by a screen reader. */
@Composable
fun Line(label: String, value: String, note: String? = null, old: Boolean = false) {
    Row(
        Modifier.fillMaxWidth().padding(vertical = 6.dp).semantics(mergeDescendants = true) {},
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
        Column(Modifier.weight(1f), horizontalAlignment = Alignment.End) {
            Text(
                value,
                style = if (old) MaterialTheme.typography.bodyLarge else MaterialTheme.typography.titleMedium,
                color = if (old) MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.85f) else MaterialTheme.colorScheme.onSurface,
            )
            if (note != null) Text(note, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
fun MainButton(text: String, modifier: Modifier = Modifier, enabled: Boolean = true, onClick: () -> Unit) =
    Button(onClick, modifier.heightIn(min = 48.dp), enabled = enabled) { Text(text) }

@Composable
fun SideButton(text: String, modifier: Modifier = Modifier, enabled: Boolean = true, onClick: () -> Unit) =
    OutlinedButton(onClick, modifier.heightIn(min = 48.dp), enabled = enabled) { Text(text) }
