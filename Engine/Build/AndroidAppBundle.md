# Android game packages and App Bundles

The Android game export worker uses the cooked project and the installed
`android-arm64-v8a` runtime template for both output formats. It does not
compile the engine, sign a store release, or upload anything. The engine's
APK exporter uses the same runtime and still produces a locally test-signed
APK targeting API 35.

The App Bundle format requires an updated template with
`bundle-export.marker`, Android SDK platform 36 and Build Tools 36.0.0,
Java, and an explicit local `bundletool-all` JAR (tested with 1.18.2).
The template can still be staged using the API 35 toolchain; SDK 36 and
bundletool are needed on the exporting machine only when producing an AAB.
The `.aab` targets Android API 36, keeps the template's minimum SDK,
includes the ARM64 cooked game, and requests 16 KiB alignment for
uncompressed native libraries. It is deliberately unsigned.

Set `ANDROID_HOME` to the Android SDK, `JAVA_HOME` to the JDK, and
`AFTERLIGHT_BUNDLETOOL_JAR` to the full path of the downloaded JAR before
launching the desktop editor. Save the Android application ID in Project
Settings. In **File → Package Game**, select **Android**, choose
**App Bundle (unsigned .aab)**, then choose the startup level and output
folder. The APK option remains the default for direct installation.
For CI, use `ae_pack --android-aab` with the same project, template,
output and optional startup-level arguments as `--android-game`.

For packer integrations, the installed template worker accepts:

```sh
python3 -I /absolute/template/export_apk.py \
  --template /absolute/template --sdk /absolute/Android/Sdk \
  --java /absolute/java --bundletool /absolute/bundletool-all.jar \
  --format aab --app-id dev.example.game \
  --project /absolute/cooked/Game.aeproject \
  --output /absolute/destination/Game.aab \
  --error-log /absolute/destination/export-error.log
```

Create the destination directory first. Existing exports are not overwritten.
For AAB, omit `--key` and `--keytool`: they are for the default test-APK
export only. Before emitting the bundle, the worker checks bundletool
validation, application ID/version, target SDK, payload, and the
`PAGE_ALIGNMENT_16K` request.

An AAB is not sideloadable. Generate device-specific test APKs with
[bundletool](https://developer.android.com/tools/bundletool), verify their
[16 KiB alignment](https://developer.android.com/guide/practices/page-sizes),
and install on real devices. These build checks do not certify launch,
input, save compatibility, store signing, or Play review. Choose the final
package identity before creating the Play listing, and handle Play App
Signing and production credentials separately from engine export.
