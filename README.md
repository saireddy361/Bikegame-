# Summit Ride | UE 5.9 Android development build

This is a source prototype. The Win64 editor module compiled and SummitMode ran headlessly for 151 frames. Android packaging requires the Android target platform component in Epic Games Launcher. Run Build-Summit.ps1 from PowerShell to build and verify the game APK. All instructions marked **Editor work** or **Integration** describe work still to do. The native test ride uses the engine Entry map and basic shapes. No plugin downloads are required for the baseline beyond the engine distribution.

## 1 · Build and packaging

Install UE 5.9 with Android support, Visual Studio 2022 Game development with C++ and the Windows SDK. Right-click Summit.uproject, generate Visual Studio files and compile SummitEditor, Development Editor, Win64. Alternatively use PowerShell from this directory with UE_ROOT pointing to the engine installation.

```powershell
$project = (Resolve-Path .\Summit.uproject).Path
& "$env:UE_ROOT\Engine\Build\BatchFiles\Build.bat" SummitEditor Win64 Development "-Project=$project" -WaitMutex
& "$env:UE_ROOT\Engine\Binaries\Win64\UnrealEditor.exe" $project -game -windowed -ResX=1280 -ResY=720
```

For editor PIE, add a PlayerStart at (0,0,55) in a saved blank map if Entry opens without a start. Set World Settings game mode to SummitMode. W/S drive and brake, A/D steer and C cycles cameras. Enable Use Mouse for Touch for single pointer testing. On Android use the top row for camera, steering mode, transmission, gears, beam and Garage. Slide upward on either pedal. The music and garage menus run in the Android activity. The desktop editor only simulates the riding scene.

### Android development configuration

Follow [Epic's UE 5.9 toolchain table](https://dev.epicgames.com/documentation/en-us/unreal-engine/android-development-requirements-for-unreal-engine?application_version=5.9). Use Android Studio Koala 2024.1.2 Patch 1, SDK platform 36, build tools 36.0.0, NDK r27c (27.2.12479018), JDK 21.0.10. Use Platforms → Android → Install SDK via Turnkey. Set Android SDK paths explicitly if the host defaults to Java 24. Select SDK android-36 and NDK android-26. Use Unreal's generated Gradle wrapper and Android Gradle plugin. Accept the SDK license and configure Android in Project Settings. Check the generated settings against Config/DefaultEngine.ini after saving.

| Setting | Development target |
|---|---|
| ABI / texture package | arm64-v8a / ASTC |
| Min / target API | 26 / 36 for device testing, recheck Play policy before release |
| Graphics | Vulkan plus GLES fallback via bBuildForES31, mobile forward, HDR on, texture streaming on |
| Lighting | movable sun, two cascade limit, unshadowed headlamp, no Lumen or Nanite |
| Input | sensor landscape, IMU on, default virtual joystick off |
| Data | private storage, package data inside APK for small test builds |

```powershell
& "$env:UE_ROOT\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun "-project=$project" -platform=Android -cookflavor=ASTC -clientconfig=Development -build -cook -stage -pak -package -archive "-archivedirectory=$PWD\Builds"
```

Run the generated install script with an authorized USB phone. Check the merged manifest and GameActivity in Intermediate/Android. Confirm ridePick and ridePoll are present and keep JNI method names if enabling minification. Use a separate signing key and AAB configuration for publishing.

[Android document picker](https://developer.android.com/training/data-storage/shared/documents) grants access to each chosen URI. The shipped UPL uses persisted picker grants and requests no broad library permissions. For a later MediaStore browser only, add these declarations in androidManifestUpdates with addPermission and request the applicable permission at runtime via AndroidPermission before querying. Denial should return to the picker.

```xml
<uses-permission android:name="android.permission.READ_EXTERNAL_STORAGE" android:maxSdkVersion="32"/>
<uses-permission android:name="android.permission.READ_MEDIA_AUDIO"/>
```

## 2 · Riding and world

Source/Summit/Ride.h and Ride.cpp contain the native implementation. ASummitMode selects ASummitBike and ASummitHUD. URideDynamics advances at 120 Hz with a capped catch-up interval. It models a 270 kg combined mass, two damped vertical displacements, longitudinal load transfer, surface grip, six ratios and approximate steering response. The chassis follows a mathematical height field with a lateral limit. This excludes wheel contact traces, crashes, obstacle collisions and accurate tire slip. Apparent distance can differ from actual travel at the edge. The route repeats five 500 m themes with three sections resident. It uses runtime instance recycling, without World Partition or HLODs.

**Editor work** Create BP_Rider from ASummitBike, BP_RideMode from ASummitMode and assign BP_Rider as default pawn. Set the map override. Add WBP_Dash on possession, anchored inside Safe Zone. Replace the canvas HUD and disable ReadControls touch regions when switching to UMG to prevent duplicate presses. Bind speed to Drive.Speed × 3.6, tach to Drive.RPM / 11000, gear to Drive.Gear. Route touch IDs to controls on press, retain capture on drag, zero on cancel. Calibrate neutral tilt by averaging Tilt.Z over 0.5 s at rest and subtract it before deadzone. Verify axis and sign on both landscape rotations. Call NextView from the camera button. For a chase camera in authored scenery use a spring arm with collision testing.

Bind rider text, helmet, gear style, sensitivity and deadzone to Profile. Save on Apply and application background. The native slot Summit autosaves every 30 seconds and on EndPlay. Store preset vectors as (km/h, Nm, handling). Suggested UI limits 60–240, 20–140, 0.5–1.6. Add unlocked route names to Routes after reaching the relevant checkpoint. Build the garage preview on a separate turntable and save socket transforms under preset-specific keys.

For the full world replace LandscapeTile, Bend and Hill together. Author road splines on a World Partition landscape. Trace ahead and behind the center by 72.5 cm along bike forward for wheel contact, then feed travel and travel velocity into the spring forces. Use physical materials for grip. Start with 128 m cells and a 512 m loading radius, add a velocity-biased streaming source and test at maximum speed. Use foliage instances, HLOD Layer Instancing for trees and Mesh Merge for distant buildings. Build HLODs and reflection captures before cooking. Limit shadow distance to 40 m. Add a sky dome compatible with mobile, baked reflection probes and an additive low-cost flare at dawn. Use emissive material parameters for brake intensity, 1.5 Hz indicator blink, backlit gauges and tunnel fixtures. Spawn only nearby pooled lights. The native scene has sun, atmosphere, fog and a headlamp, with plain geometry for scenery.

## 3 · Exhaust and imports

The default Motor uses a procedural mono buffer. Assign a MetaSound Source to Motor with Auto Activate on to bypass the fallback. **Editor work** Build MS_Twin with float RPM and Throttle and integer Zone matching Tick. Use five original or licensed seamless mono loops. Connect On Play to all looping Wave Players. Smooth RPM over 60 ms and throttle over 35 ms. For centers 1200, 3200, 6000 and 9600, find adjacent centers L,H. Clamp t=(RPM−L)/(H−L) to 0…1. Apply sqrt(1−t), sqrt(t) to the two neighboring players, zero elsewhere. Clamp outside the bank to its end sample. For each voice set pitch semitones to clamp(12 log2(RPM/center),−6,6). Multiply the bank by sqrt(1−coast) and the fifth overrun loop by sqrt(coast), with coast=(1−Throttle) × clamp((RPM−1800)/1500,0,1). Sum into a limiter with 6 dB headroom. Compare the current throttle to a 100 ms delayed copy. On a fall exceeding 0.55 above 4800 RPM trigger a randomized exhaust pop with 300 ms cooldown. Use zone 0 valley, 2 forest, 3 tunnel. Crossfade submix reverb sends to 0.18, 0.07, 0.35 respectively over 250 ms, dry elsewhere. With authored maps use Audio Volumes with higher priority inside tunnels.

### Android garage and music in version 1.2

Tap **Garage** to pause bike motion. **Ride** closes the menu. Switch between Street, Touring and Retro. Changes are stored per model when switching. Choose paint, helmet and suit colors, save a rider name, and adjust torque, speed cap, handling and tilt response. The speed cap limits speed, and available torque and drag determine achievable speed.

**Fit** opens a document picker for one static .glb model. Copy Ridge-72.glb onto the phone to try it. Supported files are uncompressed glTF 2.0 binary scenes with embedded triangle positions, optional indices and node transforms. Keep under 24 MiB, 100,000 triangles and 2 MiB of JSON. The parser flattens geometry and normalizes its largest dimension to 212 cm. The default forward axis is negative Z. Rotating yaw by 90 or 180 degrees corrects common orientation differences. Adjust height, scale and rider position as needed. This is a single painted mesh with no imported textures, skeletons, animations or separate moving wheels. Axle and bar adjustments affect built-in parts. The headlight and exhaust sliders set the Unreal component transforms. Android loop playback itself is non-spatial.

**Sound** assigns local loops to idle, low, mid, high and overrun. Choose short seamless WAV or Ogg files supported by the phone. The stock procedural motor covers unassigned regions. Tap Restore stock to remove a mapping.

**Music** above the transport keys opens the player. Use Add songs to select up to 64 local tracks. Tap a queue entry to play it, or use previous, play/pause and next. The slider controls local gain. Throttle reduces gain by up to 46 percent. The panel shows title, artist and album when available. Track access depends on the original document remaining accessible. Removing a queue entry leaves the file intact.

Select **Music → Apple Music → Enable access**. Android opens notification access settings. Grant access to Summit only if you are comfortable with this broad permission. Android may restrict notification access for sideloaded apps. When access is unavailable, use **Phone player** for generic transport controls or **Local** for your own files.

Choose **Open Apple Music**, start a song in the official app and switch back to Summit. Tap **Ride** for the compact overlay. Tap the track name above the transport buttons for the expanded dashboard. Track title, artist, album, artwork, progress, seeking and transport availability depend on what Apple Music publishes. Volume controls affect the session's active output, which can include game audio. If playback pauses when switching apps, tap Play. The Apple Music app handles your subscription and audio. There is no in-game catalog or Apple password prompt.

The listener declares no notification callbacks. Summit queries Android MediaSessionManager while the Apple Music mode is active in the foreground and selects only com.apple.android.music. It does not store or transmit session metadata. Switching to Local or Phone player disconnects the controller. Use **Manage access** to revoke the Android permission. Phone player sends generic media keys to the current session, including Spotify.

### Testing

Run python check.py for consistency checks. Tests/Deck/build.ps1 builds a separate Android test app for the Java classes. Run it on an emulator and read the DeckProbe log. It uses a generated silent WAV, a triangle, the sample bike and a private test MediaSession. It does not exercise Apple Music itself, permission grants or Unreal JNI on a physical ARM64 device.
## Acceptance gates

Run PIE and Android Development builds. Check spawn, steer at low and high speeds, brake on shoulders, all gear transitions, reverse-direction tile crossings, simultaneous steering and braking, camera clipping and save reload. Verify cancellation, malformed and oversized imports and process resume. Listen for queue starvation and looping artifacts. Profile a 20-minute thermal run per device with stat unit, stat gpu and Unreal Insights. Target 16.7 ms or 33.3 ms per frame. If over budget reduce shadow distance, resolution and visible foliage first. No FPS or device compatibility results are claimed.


