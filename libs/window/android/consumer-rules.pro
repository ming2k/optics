# The native window resolves these fields and registers callbacks by name.
-keep class org.optics.window.OpticsActivity {
    org.optics.window.OpticsEditor opticsEditor;
    org.optics.window.OpticsAccessibility opticsAccessibility;
}
-keep class org.optics.window.OpticsEditor { *; }
-keep class org.optics.window.OpticsAccessibility { *; }
