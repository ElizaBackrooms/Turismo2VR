# Turismo2VR — Meta Quest 3 & SideQuest Installation Guide

Turismo2VR (`com.turismo2vr.app`) is a native OpenXR C++20 VR port of **Gran Turismo 2 (1999, PS1)** for Meta Quest 3 (and Quest 2 / Quest Pro / Quest 3S).
It does **not** ship copyrighted disc assets; you supply your own retail Gran Turismo 2 Simulation Mode `.bin` disc image (`gt2_sim.bin`).

---

## 1. Prerequisites on Quest 3

1. **Enable Developer Mode** on your Meta account and in the **Meta Horizon** mobile app:
   - Open the Meta Horizon app -> *Menu -> Devices -> [Your Quest 3] -> Headset Settings -> Developer Mode -> ON*.
2. **Connect Quest 3 to PC** with a USB-C cable.
3. Put on the headset and select **Allow USB debugging** (check *"Always allow from this computer"*).

---

## 2. Option A — Install with PowerShell (`install_quest3.ps1`)

From `Turismo2VR\` in PowerShell:

```powershell
# Build APK (if needed), install via ADB, push gt2_sim.bin to Quest 3, and launch:
.\scripts\install_quest3.ps1 -BuildIfMissing -DiscPath "C:\path\to\Gran Turismo 2 (Simulation Mode) (v1.1).bin" -Launch
```

What this does automatically:
- Installs `app\build\outputs\apk\debug\app-debug.apk` (`arm64-v8a`, package `com.turismo2vr.app`).
- Copies your `.bin` image to the **zero-permission Quest 3 path**:
  `/sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin`
- Optionally use `-UseFallbackDir` to push to `/sdcard/Turismo2VR/gt2_sim.bin` instead.

---

## 3. Option B — Install with SideQuest (Desktop App)

1. Open **SideQuest** (Advanced Installer) on your PC and verify the top-left dot is **green** (Quest 3 connected).
2. **Install the APK**:
   - Click the **Install APK file from folder on computer** icon in the top toolbar.
   - Select `Turismo2VR\app\build\outputs\apk\debug\app-debug.apk`.
3. **Copy your `gt2_sim.bin` disc image**:
   - Open SideQuest's **Manage files on the headset** (folder icon in top toolbar).
   - Navigate to:
     `Android/data/com.turismo2vr.app/files/`
     *(If the `files` folder does not exist yet, launch Turismo2VR once or create the folder manually.)*
   - Upload/drag your Gran Turismo 2 Simulation Mode `.bin` file into that folder and rename it to **`gt2_sim.bin`** (`gt2.bin` and `gt2_arcade.bin` are also recognized).
   - *(Fallback location: `/sdcard/Turismo2VR/gt2_sim.bin`, which will prompt for Storage permission on first run.)*

> **Note:** Use the raw `.bin` file (ISO9660 MODE2/2352, e.g. USA Simulation Mode `SCUS-94488`), **not** a `.cue` or `.7z` archive.

---

## 4. Custom Decals & Custom Music (Optional)

You can import custom car logos (`.png`, `.jpg`, `.webp`, `.bmp`) and custom music tracks (`.mp3`, `.wav`) either:
- **In-headset** via the **Customize Car** and **Music Player** menus (opens the native Quest Files picker), or
- **From PC** using `push_custom_media.ps1`:

```powershell
.\scripts\push_custom_media.ps1 -DecalsDir "C:\MyDecals" -MusicDir "C:\MyMusic"
```

Files are stored in:
- `/sdcard/Android/data/com.turismo2vr.app/files/custom_decals/`
- `/sdcard/Android/data/com.turismo2vr.app/files/custom_music/`

---

## 5. Launching & Quest 3 VR Controls

1. On Quest 3, open **App Library** -> filter top-right dropdown to **Unknown Sources** -> select **Turismo2VR**.
2. Turismo2VR runs at **90 Hz / 120 Hz** via OpenXR (`XR_FB_display_refresh_rate`).

### Dual Steering & Cockpit Controls

| Control | Thumbstick Mode | 6DoF Virtual Wheel Mode |
| --- | --- | --- |
| **Steering** | Left or Right Thumbstick X | Hold **Left/Right Grip** near the 3D cockpit wheel & turn (1-hand or 2-hand) |
| **Throttle** | Right Trigger (`R2`) | Right Trigger (`R2`) |
| **Brake / Reverse** | Left Trigger (`L2`) | Left Trigger (`L2`) |
| **Shift Up / Down (MT)** | **A** (Up) / **B** (Down) | **A** (Up) / **B** (Down) |
| **Recenter Seated View** | **Left Stick Click** | **Left Stick Click** |
| **Cycle Camera View** | **Right Stick Click** (Cockpit / Bumper / Chase) | **Right Stick Click** |
| **Seat Height / Fore-Aft** | Hold **X** + Left/Right Stick Y | Hold **X** + Left/Right Stick Y |
| **Pause / VR Menu** | **Y** or Left Menu Button | **Y** or Left Menu Button |

Haptic feedback pulses on gear shifts, rev-limiter, kerb rumble, and collisions.
