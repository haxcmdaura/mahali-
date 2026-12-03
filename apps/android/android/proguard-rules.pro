# R8 keep rules for a Qt for Android application.
#
# Qt calls into Java and native code through JNI and reflection. Aggressive
# shrinking without these rules can strip activity/base classes or native
# method names and crash the app on launch.

-keep class org.qtproject.qt.android.** { *; }
-keep class org.qtproject.qt.android.bindings.** { *; }
-keep class org.qtproject.qt.android.QtNative { *; }
-keep class org.qtproject.qt.android.QtApplicationBase { *; }
-keep class org.qtproject.qt.android.QtActivityBase { *; }
-keep class org.qtproject.qt.android.QtServiceBase { *; }
-keep class org.qtproject.qt.android.QtLoader { *; }
-keep class org.qtproject.qt.android.QtSurface { *; }

# Keep native method names (JNI lookup is by name).
-keepclasseswithmembernames class * {
    native <methods>;
}

# Keep Android components declared in the manifest; R8 already keeps most, but
# this also covers subclasses reached only from Qt's Java layer.
-keep public class * extends android.app.Activity
-keep public class * extends android.app.Service
-keep public class * extends android.content.BroadcastReceiver
-keep public class * extends android.content.ContentProvider
-keep public class * extends android.app.Application

# JavaScript bridges, if a Qt WebView module is ever linked in.
-keepclassmembers class * {
    @android.webkit.JavascriptInterface <methods>;
}

# Qt's Java layer references a few reflection-only classes.
-dontwarn org.qtproject.**
-dontwarn android.support.**
