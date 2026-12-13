// Modified in the Xerosigma fork for the experimental Android Vulkan backend (2026-12-12).
pluginManagement {
    repositories { google(); mavenCentral(); gradlePluginPortal() }
}
dependencyResolutionManagement {
    repositories {
        if (providers.gradleProperty("joyframe.usePublished").orNull == "true") maven { url=uri("build/staging") }
        google(); mavenCentral()
    }
}
rootProject.name = "joyframe-kmp"
include(":joyframe", ":sample", ":sample-android")

// Experimental Android Vulkan backend: absent from the default build graph.
if (providers.gradleProperty("joyframe.vulkan").orNull == "true") {
    include(":joyframe-vulkan")
}
