# Motorola AIDL face HAL (ArcSoft, no vendor APK)

`android.hardware.biometrics.face-service.motorola` is an AIDL V5
`android.hardware.biometrics.face.IFace` implementation that drives the ArcSoft
FaceID SDK Motorola ships (`libarcsoft_faceid.so` + `libmpbase.so`) directly. It
replaces `MotoFaceUnlockArcSoft.apk`, `libarcsoft-lib.so` (the vendor JNI bridge)
and the Binder bridge in front of them.

Status: **engine, storage, policy and session logic are done and host tested; the
camera backend is the one missing piece** (see "Camera backend").

## What the vendor APK did, and where it lives now

Established by disassembling the APK (dex) and `libarcsoft-lib.so` (aarch64).

| Vendor path | Here |
|---|---|
| `FaceAuthService` state machine, timers, `onEnrolled/onAuthenticated` | `Session.cpp` (`Operation` worker threads) |
| `Camera2Helper`, `ImageUtils.image2NV21` | `FrameSource` (to do), `core/Nv21.cpp` |
| `ArcImpl` + `libarcsoft-lib.so` (`arcInit/saveFeature/compare`) | `core/ArcEngine.cpp` |
| `SaveRegisterData/GetRegisterData`, AES-GCM via Java `MotoUnlockEncryptor` | `core/TemplateStore.cpp` |
| lockout (`SharedPreferences`, alarms) | `core/Policy.h` `LockoutTracker` + persisted record |
| `generateChallenge` (`java.util.Random`), stored/replayed HAT | `ChallengeManager`, kernel RNG, **no HAT replay** |

## SDK ABI (recovered, not documented by ArcSoft)

Layouts are in `core/ArcSdk.h` with `static_assert`s. Call order, as the vendor
bridge does it:

* open: `ARC_FI_Init(&ctx, 1)` -> `SetDeviceUniqueTag(ctx, tag, strlen)` ->
  `SetRegisterData(ctx, records, n)` (stored templates) -> `SetProcessDataType(ctx, 1)`
* enroll, per frame: `DetectFace` (needs `face_count` at offset 64 != 0) ->
  `ExtractFeaturesForRegister(ctx, img, &detect, &set88)`; the frame counter must
  exceed 20 (21st accepted frame) before the features are registered; every call
  that answers 0 or 0x700d counts. Registered with `SetRegisterData` as 24-byte
  records `{ptr, i32 size, 0, 1}`.
* authenticate: `DetectFace` -> `Recognize(ctx, img, &detect, &res24)` -> `Reset`.
  The verdict is the return code (0 match, 0x700d no match). The vendor bridge
  reads the int32 at offset 20 of `res24` but only to choose a log line.
* `SetRegisterData(ctx, NULL, 0)` clears the SDK database; otherwise records are
  *appended*. Re-enrolment must clear first (done in `ArcEngine::registerLocked`).
* Frames are contiguous NV21 (`type 0x802`), **unrotated** 640x480: the vendor
  JNI drops the rotation argument the Java side passes.
* The tag (1..128 bytes) is device-wide and must stay stable: templates are
  bound to it. A new tag means every stored template must be re-enrolled
  (sessions then report `REENROLL_REQUIRED`).

## Security model

* Sensor strength `CONVENIENCE`. 2D RGB matching has no attestation and the
  vendor code reads no liveness result (the SDK contains a LiveFace module; whether
  `Recognize` uses it internally is **unverified**, so no anti-spoofing claim is
  made). AOSP's `AuthenticationClient` does not hand a CONVENIENCE result to
  Keystore, and `AuthenticateSuccess.hat` is required to be empty for it.
* Enrollment needs a token for a challenge this HAL issued (kernel RNG, 10 min).
  The HAT **MAC cannot be verified** here (key is in the TEE); only challenge,
  credential type and MAC length are checked. This is stricter than the vendor APK,
  which stored whatever it was given.
* Templates: `/data/vendor_de/<user>/facedata/face.bin`, 0600 in a 0700 dir, atomic
  writes, CRC-32 per record and per file (integrity, not authenticity). Protection
  is FBE + SELinux. They are **not** wrapped with a KeyMint key; that is the
  natural hardening step and the `TemplateStore` boundary is where it goes.
* Lockout: 5 failures -> 30 s, 4 such rounds -> permanent until `resetLockout`.
  Counter persisted; removing the face does not reset it.
* Deliberately **not** ported from the vendor APK: the
  `persist.faceunlock.authentication.skip` test bypass (accepts any face on
  non-production builds), the `isMotoDevice()` manufacturer gate, failed-face image
  dumps (`persist.debug.face.unlock`), HAT replay, `java.util.Random`.

## Camera backend (to do)

Facts for the front camera (from `camera1-characteristics.bin` and `dumpsys
media.camera`; device id **1**, `LENS_FACING_FRONT`, `SENSOR_ORIENTATION` 270,
LEVEL_3):

* YUV_420_888 640x480 is a supported output, min frame duration 16.6 ms, no stall.
  The vendor app asked for exactly that with `maxImages = 1`.
* Vendor tag `com.lenovo.moto.clientapp.is_mot_faceunlock` = `0x811a0003`, type
  byte, value 1, listed in both `availableRequestKeys` and `availableSessionKeys`:
  set it as a **session parameter** when configuring the stream (the vendor app
  also puts it on the capture request).
* AF is OFF only (fixed focus); AE is OFF/ON.
* Provider: `android.hardware.camera.provider.ICameraProvider/vendor_qti/0`.
* A vendor process cannot use camera2ndk (cameraserver is in the framework
  servicemanager). The intended route is a `FrameSource` that talks to the
  provider directly: open device "1", configure one YUV_420_888 stream with the
  session parameter, submit repeating requests, convert each buffer with
  `yuv420ToNv21()` (uses the gralloc plane/pixel strides), hand it to the callback.
  Not yet tried on the device: SELinux for this path is unverified.

`FrameSource.cpp` currently only provides a debug `DirectoryFrameSource` (builds
with `ro.debuggable=1`) that replays `.nv21` files from
`/data/vendor/face_motorola_test/frames`, so enrol/unlock UI and lockout can be
exercised end to end without a camera.

## Bring-up on a device

1. Engine only, no camera, no framework:
   ```
   python3 tools/jpg_to_nv21.py photo.jpg frames --augment 24
   adb root
   adb push frames /data/vendor/face_motorola_test/frames
   adb shell face-arcfi-tool enroll /data/vendor/face_motorola_test/frames 640 480
   adb shell face-arcfi-tool auth   /data/vendor/face_motorola_test/frames 640 480
   adb shell face-arcfi-tool auth   /path/to/another_person 640 480
   ```
   Every SDK status is printed in decimal and hex. Send that output: it is how
   the unnamed 0x70xx codes, the meaning of the offset-20 flag, and whether
   `Recognize` rejects spoofs are going to be settled.
2. Through the framework: `adb shell setprop ctl.start vendor.face-hal-motorola`
   (needs the VINTF fragment and SELinux; send `adb logcat -b all | grep -E
   "avc: +denied|face"`).

## Tests (host, no Android tree)

```
cd tests
make test             # core: SDK call order/ABI shape, enrollment, store, NV21, policy
make harness          # real Session/Operation against fake V5-shaped AIDL headers
make harness_tsan     # same under ThreadSanitizer
```
The harness needs stub AIDL headers (`tests/fake_aidl`); they only
mirror the signatures used and are not part of the tree. They check this code's
logic and threading, **not** AOSP integration or the real SDK.

## Known unknowns

* meaning of `0x700d` from `ExtractFeaturesForRegister`, and the other `0x70xx`
* whether `Recognize` enforces liveness; the real match threshold
* the exact feature size/count the SDK returns (buffers in the vendor app were
  10 000 / 40 000 bytes)
* camera path and SELinux (see above); sepolicy for `/data/vendor_de/*/facedata`
* the exact legacy lockout thresholds (the vendor decode was ambiguous; 5/30 s is
  the AOSP convention)
