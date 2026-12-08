// settings.gradle.kts -- the S23 spike app (Phase 5). The CLI (s23_spike) remains the
// authoritative transport test; this app exists to prove the JNI contract and the
// APP-UID FastRPC/unsigned-PD question on a stock device (see DEVICE_READINESS.md).
pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        mavenCentral()
    }
}
rootProject.name = "s23-spike-app"
include(":app")
