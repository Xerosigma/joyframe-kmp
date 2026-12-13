// SPDX-License-Identifier: Apache-2.0
plugins {
    id("com.android.library")
}

android {
    namespace = "io.github.rehaancubess.joyframe.vulkan"
    compileSdk = 36
    ndkVersion = "28.2.13676358"
    defaultConfig {
        minSdk = 26
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        consumerProguardFiles("consumer-rules.pro")
    }
    buildFeatures { shaders = true }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}

kotlin { jvmToolchain(17) }

dependencies {
    api(project(":joyframe"))
    testImplementation("junit:junit:4.13.2")
}
