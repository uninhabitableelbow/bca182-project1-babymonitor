package bca182.babymonitor

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import androidx.core.content.edit
import bca182.babymonitor.core.Config
import java.security.GeneralSecurityException
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Private settings. The token is encrypted with an AES-GCM key that never leaves the Android Keystore. Call off the main thread. */
class Store(context: Context) {
    private val prefs = context.getSharedPreferences("settings", Context.MODE_PRIVATE)

    fun load(): Config? {
        val address = prefs.getString("address", null) ?: return null
        val packed = prefs.getString("token", null) ?: return null
        return try {
            val b = Base64.decode(packed, Base64.NO_WRAP)
            val cipher = Cipher.getInstance(MODE)
            cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, b, 0, IV))
            Config(address, String(cipher.doFinal(b, IV, b.size - IV), Charsets.UTF_8))
        } catch (_: GeneralSecurityException) {
            null // the key is gone, for example after a restore: the token must be entered again
        } catch (_: IllegalArgumentException) {
            null
        }
    }

    fun address(): String = prefs.getString("address", null).orEmpty()

    fun save(c: Config) {
        val cipher = Cipher.getInstance(MODE)
        cipher.init(Cipher.ENCRYPT_MODE, key())
        val packed = cipher.iv + cipher.doFinal(c.token.toByteArray(Charsets.UTF_8))
        prefs.edit {
            putString("address", c.address)
            putString("token", Base64.encodeToString(packed, Base64.NO_WRAP))
        }
    }

    var monitoring: Boolean
        get() = prefs.getBoolean("monitoring", false)
        set(v) = prefs.edit { putBoolean("monitoring", v) }

    /** True after the app asked for the notification permission by itself once. */
    var askedNotifications: Boolean
        get() = prefs.getBoolean("asked_notifications", false)
        set(v) = prefs.edit { putBoolean("asked_notifications", v) }

    fun seenAlerts(): List<String> = prefs.getString("seen", null)?.split(',')?.filter { it.isNotEmpty() }.orEmpty()
    fun saveSeen(keys: List<String>) = prefs.edit { putString("seen", keys.joinToString(",")) }

    private fun key(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").apply {
            init(
                KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .build()
            )
        }.generateKey()
    }

    private companion object {
        const val MODE = "AES/GCM/NoPadding"
        const val ALIAS = "api_token"
        const val IV = 12
    }
}
