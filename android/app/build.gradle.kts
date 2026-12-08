plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.android)
}

android {
    namespace = "com.s23engine.s23"
    compileSdk = libs.versions.compileSdk.get().toInt()
    ndkVersion = libs.versions.ndk.get()

    defaultConfig {
        applicationId = "com.s23engine.s23"
        minSdk = libs.versions.minSdk.get().toInt()
        targetSdk = libs.versions.targetSdk.get().toInt()
        versionCode = 1
        versionName = "0.1.0-spike"
        // arm64-v8a only for the first spike (the S23 is arm64)
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_PLATFORM=android-28",
                    // The FastRPC device build is the default S23_FASTRPC_MODE
                    // (generated-idl). It needs HEXAGON_SDK_ROOT + QAIC_EXECUTABLE in
                    // the environment -- see android/README.md. Nothing silently falls
                    // back: if they are missing the native configure fails with the
                    // exact message.
                )
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
        debug {
            isMinifyEnabled = false
        }
    }

    externalNativeBuild {
        cmake {
            // the existing CMake project builds s23_jni (packaged) + s23_spike (host
            // tool only); generated files stay in the build tree, never committed
            path = file("../CMakeLists.txt")
        }
    }

    packaging {
        jniLibs {
            // extractNativeLibs = true: the FastRPC runtime (libcdsprpc.so) is loaded
            // from the extracted lib dir on older linkers
            useLegacyPackaging = true
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

// Stage the SDK's libcdsprpc.so into jniLibs so the APK carries the FastRPC runtime
// the generated stub links against (an ordinary app UID cannot use /vendor libraries).
// If HEXAGON_SDK_ROOT is unset the build still succeeds; the app then reports
// FASTRPC_UNAVAILABLE honestly at runtime instead of pretending.
val hexagonSdkRoot: String = System.getenv("HEXAGON_SDK_ROOT") ?: ""
if (hexagonSdkRoot.isNotEmpty()) {
    tasks.register<Copy>("stageCdsprpc") {
        from(fileTree(hexagonSdkRoot) {
            include("runtime/aarch64_ANDROID_pic/adb/libcdsprpc.so")
            include("libs/aarch64_ANDROID/libcdsprpc.so")
        })
        into("src/main/jniLibs/arm64-v8a")
        doFirst { println("staging libcdsprpc.so from $hexagonSdkRoot") }
    }
    tasks.named("preBuild") { dependsOn("stageCdsprpc") }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.appcompat)
}
