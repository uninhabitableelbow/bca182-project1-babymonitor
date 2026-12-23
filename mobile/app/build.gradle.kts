import org.gradle.api.tasks.testing.logging.TestExceptionFormat

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

android {
    namespace = "bca182.babymonitor"
    compileSdk = 36
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "bca182.babymonitor"
        minSdk = 26
        targetSdk = 36
        versionCode = 1
        versionName = "1.0"
    }
    buildFeatures { compose = true }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    lint {
        abortOnError = true
        textReport = true
        checkDependencies = false
    }
    packaging { resources.excludes += "/META-INF/{AL2.0,LGPL2.1}" }
}

kotlin { jvmToolchain(17) }

/**
 * Copies the PUBLIC local CA certificate into a generated raw resource under build/ (git-ignored).
 * If the certificate does not exist an empty resource is written: the build still works and the app
 * says that the certificate is missing. Other path: -PcaCert=C:/path/ca.crt
 */
abstract class CopyCaTask : DefaultTask() {
    @get:Input abstract val certPath: Property<String>
    @get:Input abstract val certText: Property<String>
    @get:OutputDirectory abstract val outDir: DirectoryProperty

    @TaskAction
    fun run() {
        val text = certText.get()
        if (text.contains("PRIVATE KEY")) throw GradleException("${certPath.get()} contains a private key. Refusing to build it into the app.")
        if (text.isNotEmpty() && !text.contains("BEGIN CERTIFICATE")) throw GradleException("${certPath.get()} is not a PEM certificate.")
        if (text.isEmpty()) logger.warn("WARNING: CA certificate not found at ${certPath.get()}. The app will report that it is missing.")
        val raw = outDir.get().dir("raw").asFile
        raw.mkdirs()
        raw.resolve("bca182_ca.crt").writeText(text)
    }
}

val caPath: String = (findProperty("caCert") as String?)
    ?: (System.getProperty("user.home").replace('\\', '/') + "/bca182-secrets/tls/ca.crt")

androidComponents {
    onVariants { variant ->
        val task = tasks.register<CopyCaTask>("copyCa${variant.name.replaceFirstChar { it.uppercase() }}") {
            certPath.set(caPath)
            certText.set(providers.fileContents(layout.projectDirectory.file(caPath)).asText.orElse(""))
        }
        variant.sources.res?.addGeneratedSourceDirectory(task, CopyCaTask::outDir)
    }
}

dependencies {
    implementation(platform("androidx.compose:compose-bom:2025.10.01"))
    implementation("androidx.compose.material3:material3")
    implementation("androidx.core:core-ktx:1.17.0")
    implementation("androidx.activity:activity-compose:1.11.0")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.9.4")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.4")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.10.2")
    implementation("com.squareup.okhttp3:okhttp:4.12.0")

    testImplementation("junit:junit:4.13.2")
    testImplementation("com.squareup.okhttp3:mockwebserver:4.12.0")
    testImplementation("com.squareup.okhttp3:okhttp-tls:4.12.0")
    testImplementation("org.json:json:20250517")
}

tasks.withType<Test>().configureEach {
    maxHeapSize = "512m"
    testLogging {
        events("passed", "failed", "skipped")
        exceptionFormat = TestExceptionFormat.FULL
    }
}
