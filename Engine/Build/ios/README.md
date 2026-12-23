# iOS game export tooling

The iOS device exporter requires a native Afterlight Xcode app template and macOS
with the iPhoneOS SDK and a developer team configured for signing. This checkout
does **not** ship a native iOS runtime/template. The exporter fails without one;
it does not convert an Android, macOS, or simulator runtime into an iPhone app.
The editor's iOS target stays unavailable until the native runtime and release
checks exist.

## Native Metal prerequisite

`probe/AEIOSMetalProbe.xcodeproj` is a standalone, device-only diagnostic, **not**
AERuntime or a valid template for the exporter. The iPhoneOS probe workflow
only compiles/links the unsigned arm64 app, checks the Mach-O platform, and
validates the bundle plist. This does not run the app or prove presentation.

On a Mac, open that project in Xcode, select the shared **AEIOSMetalProbe**
scheme and a connected iPhone, then set your developer team and a unique
bundle identifier locally before Run. A successful cold launch shows a solid
teal drawable and logs `AE_IOS_METAL_DRAWABLE_OK` in Xcode. The marker requires
both GPU readback of the expected center pixel and a drawable presentation
timestamp. A compilation, a screenshot alone, or an
`AE_IOS_METAL_PROBE_FAILED` log is not a pass. The probe consumes no cooked
game, exercises no runtime renderer or input, and does not enable iOS export.

## Runtime template contract

Use only the trusted, internally built template for the exact version of the
engine doing the cook. Xcode runs the build phases in this project.

The template directory must contain the Xcode project, a shared Release app
scheme, and `afterlight-ios-template.json` with these fields:

```json
{
  "schema": 1,
  "platform": "ios-device",
  "engineRevision": "<full Git revision of the engine runtime and cooker>",
  "project": "Game.xcodeproj",
  "scheme": "Game",
  "runtimePlugins": []
}
```

The app scheme must produce one `arm64` iPhoneOS application. The Xcode project
must use the caller's bundle ID, team, release version and build number (the
exporter supplies the corresponding build settings). It must add the staged
`AfterlightGame` folder **as a folder resource**, so the packaged app retains
the directory tree and `afterlight-game.boot` (a UTF-8 project manifest
basename). The exporter adds this directory to a temporary template copy; no
runtime assets from an earlier game should be present in the template.

The runtime must read that descriptor from its app resources, open the specified
cooked manifest, and store writable data in the app's writable sandbox. It must
fail without a valid cooked project rather than load a fallback demo. Any
runtime plugin explicitly enabled by the cooked project must be registered by
the native template and listed in `runtimePlugins`; packaging cannot make an
unsupported plugin work. Never put signing keys or provisioning credentials
inside this template.

## Archive and export

Cook the saved project separately:

```sh
ae_pack --cook-only --cook ios --project MyGame.aeproject --output /path/to/new-cook
```

The cook must list the manifest's startup level and asset catalog. Startup
levels use a typed `.asset` Scene envelope; an existing `.aescene` is also
accepted if it contains a valid Scene envelope with an entities array. Renaming
a prefab, texture, or loose JSON file does not make it a startup level.

Use local Xcode provisioning. Set the export-options plist's `destination` to
`export` (never `upload`), select a local distribution method supported by the
installed Xcode, and set `teamID` to the requested developer team. The exporter
does not create developers, fetch profiles, or upload distributions. See
[Apple's device distribution guide](https://developer.apple.com/documentation/xcode/distributing-apps-to-your-development-devices)
and [archive guide](https://developer.apple.com/documentation/xcode/creating-an-archive-of-your-app).

```sh
python3 Engine/Build/ios/export_ipa.py \
  --template /path/to/matching-ios-template \
  --engine-revision "$(git rev-parse HEAD)" \
  --cooked-project /path/to/new-cook --output /existing/directory/MyGame.ipa \
  --bundle-id com.example.mygame --team-id YOURTEAMID \
  --export-options /path/to/ExportOptions.plist
```

Source files are read-only during export. The tool validates the exported
device executable, bundle identity/version, signing team, and exact cooked
payload before publishing atomically to a new filename. It never replaces a
previous export. The source project's numeric Major.Minor.Patch version and
build number are used; the editor's unset build number (0) maps to 1.

## Release gate

Before enabling an iOS editor export option, build the template with Xcode,
export using a real development/ad hoc team, and install the exact exported
IPA on a registered iPhone/iPad. Verify a cold launch to the saved startup
level with the source unavailable. Smoke-test the first rendered frame, touch
and cancellation on background/resume, orientation and safe area, writable
save data, and any enabled runtime plugins. Separately verify the App Store
submission path if offered. A simulator app, mocked subprocesses, or a
successful host-neutral cook is not release acceptance.

Host-neutral exporter regression tests:
`python3 -m unittest discover -s Engine/Build/ios -p 'test_*.py'`.
