plugins {
    id("com.android.library")
}

android {
    namespace = "io.github.rehaancubess.joyframe.vulkan"
    compileSdk = 37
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
        cmake { path = file("src/main/cpp/CMakeLists.txt") }
    }
}

kotlin { jvmToolchain(17) }

dependencies {
    api(project(":joyframe"))
    testImplementation("junit:junit:4.13.2")
}
