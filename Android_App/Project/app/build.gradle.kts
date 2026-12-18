plugins {
    id("com.android.application")
}

android {
    namespace = "com.eltech.smartcockpit"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.eltech.smartcockpit"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "1.0"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    implementation("org.maplibre.gl:android-sdk:11.11.0")
}
