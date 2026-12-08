# ProGuard rules for the spike app (release build is not minified; these are guards).
# Keep the JNI bridge: its methods are resolved by name from the native side.
-keep class com.s23engine.s23.S23Native { *; }
