package bca182.babymonitor.ui

import android.Manifest
import android.content.Context
import android.content.Intent
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleResumeEffect
import bca182.babymonitor.App
import bca182.babymonitor.core.Headline
import bca182.babymonitor.core.Level
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Card shown first on Live and Settings while notifications are blocked. On the first start Android's question opens by itself. */
@Composable
fun AllowNotifications(app: App) {
    val activity = LocalActivity.current ?: return
    var blocked by remember { mutableStateOf(app.notifier.blockedReason()) }
    LifecycleResumeEffect(Unit) {
        blocked = app.notifier.blockedReason() // also after the question or the settings page closes
        onPauseOrDispose {}
    }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
        blocked = app.notifier.blockedReason()
    }
    LaunchedEffect(Unit) {
        if (Build.VERSION.SDK_INT < 33 || app.notifier.permitted()) return@LaunchedEffect
        val first = withContext(Dispatchers.IO) { !app.store.askedNotifications.also { app.store.askedNotifications = true } }
        if (first) ask.launch(Manifest.permission.POST_NOTIFICATIONS)
    }
    val reason = blocked ?: return
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        HeadlineCard(Headline(Level.ALERT, "First step: allow notifications", reason))
        MainButton("Allow notifications", Modifier.fillMaxWidth()) {
            // Android shows its question only while it was not refused twice. Otherwise only the settings page helps.
            val canAsk = Build.VERSION.SDK_INT >= 33 && !app.notifier.permitted() &&
                activity.shouldShowRequestPermissionRationale(Manifest.permission.POST_NOTIFICATIONS)
            if (canAsk) ask.launch(Manifest.permission.POST_NOTIFICATIONS) else openNotificationSettings(activity)
        }
    }
}

internal fun openNotificationSettings(context: Context) =
    open(context, Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, context.packageName))
