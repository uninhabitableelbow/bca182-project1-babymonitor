package bca182.babymonitor.core

import java.io.InputStream
import java.security.KeyStore
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import javax.net.ssl.TrustManagerFactory
import javax.net.ssl.X509TrustManager

/** Trust for exactly one local certificate authority. The phone's own certificate list is not used. */
class Tls private constructor(val ca: X509Certificate, val trustManager: X509TrustManager) {
    companion object {
        /** Returns null when the resource is empty, which means the app was built without the certificate. */
        fun load(input: InputStream): Tls? {
            val bytes = input.use { it.readBytes() }
            if (bytes.isEmpty()) return null
            val ca = CertificateFactory.getInstance("X.509").generateCertificate(bytes.inputStream()) as X509Certificate
            val store = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setCertificateEntry("bca182-ca", ca)
            }
            val factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm()).apply { init(store) }
            return Tls(ca, factory.trustManagers.filterIsInstance<X509TrustManager>().single())
        }
    }
}
