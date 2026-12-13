// SPDX-License-Identifier: Apache-2.0
plugins {
    id("com.android.library")
    `maven-publish`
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
    // Release CI provides notices from the exact NDK used to build the native binary.
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("generated/ndkNotices").get().asFile)
    publishing { singleVariant("release") { withSourcesJar() } }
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

// Optional Android artifact. Core Joyframe never depends on this module.
val vulkanNotices = tasks.register<org.gradle.api.tasks.bundling.Zip>("vulkanNotices") {
    archiveBaseName.set("joyframe-vulkan")
    archiveClassifier.set("licenses")
    from(rootProject.file("LICENSE"))
    from(rootProject.file("NOTICE"))
    from(layout.buildDirectory.dir("generated/ndkNotices/joyframe-vulkan/licenses"))
}
tasks.withType<org.gradle.jvm.tasks.Jar>().configureEach {
    from(rootProject.file("LICENSE")) { into("META-INF") }
    from(rootProject.file("NOTICE")) { into("META-INF") }
}
publishing {
    repositories {
        maven { name = "staging"; url = uri(rootProject.layout.buildDirectory.dir("staging")) }
    }
}
afterEvaluate {
    publishing.publications.create<org.gradle.api.publish.maven.MavenPublication>("release") {
        from(components["release"])
        groupId = "io.github.rehaancubess"
        artifactId = "joyframe-vulkan"
        version = project.version.toString()
        artifact(vulkanNotices)
        pom {
            name.set("Joyframe Vulkan (experimental)")
            description.set("Optional Android Vulkan renderer for Joyframe KMP.")
            url.set("https://github.com/Xerosigma/joyframe-kmp")
            licenses { license {
                name.set("The Apache License, Version 2.0")
                url.set("https://www.apache.org/licenses/LICENSE-2.0.txt")
            } }
            developers { developer { id.set("rehaancubess"); name.set("Rehaan") } }
            scm { url.set("https://github.com/Xerosigma/joyframe-kmp") }
        }
    }
}
