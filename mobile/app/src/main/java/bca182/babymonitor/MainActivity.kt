package bca182.babymonitor

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.lifecycle.lifecycleScope
import bca182.babymonitor.core.Link
import bca182.babymonitor.ui.Root
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent { Root(application as App) }
    }

    override fun onStart() {
        super.onStart()
        val app = application as App
        lifecycleScope.launch {
            app.awaitReady()
            // Start again if Android stopped the service while the app was closed.
            if (app.setup.value.monitoring && app.monitor.value.link == Link.OFF) MonitorService.start(this@MainActivity)
        }
    }
}
