# Motorola AIDL face HAL (ArcSoft, no vendor APK)

`android.hardware.biometrics.face-service.motorola` is an AIDL V5
`android.hardware.biometrics.face.IFace` implementation that drives the ArcSoft
FaceID SDK Motorola ships (`libarcsoft_faceid.so` + `libmpbase.so`) directly. It
replaces `MotoFaceUnlockArcSoft.apk`, `libarcsoft-lib.so` (the vendor JNI bridge)
and the Binder bridge in front of them.

Status: engine, storage, policy and session logic are host tested. The camera
backend (`ProviderFrameSource.cpp`) is written against the AOSP AIDL sources but
**has never run on a device** and has not been compiled against the real headers:
expect to iterate on it with the first build errors and logs.

## Selecting the implementation (Soong config)

Two implementations share the binary name
`android.hardware.biometrics.face-service.motorola`:

* default: the HIDL `face@1.0` -> AIDL V4 adapter in `hidl/`, for devices with a
  vendor HIDL face engine;
* ArcSoft devices opt in from their device makefile:
  ```
  $(call soong_config_set_bool, MOTOROLA_FACE, HAS_ARCSOFT_FACE_UNLOCK, true)
  ```
  This switches sources, libraries, init rc and the VINTF fragment (AIDL V5)
  together. Add `android.hardware.biometrics.face-service.motorola` (and, for
  bring-up, `face-arcfi-tool`) to `PRODUCT_PACKAGES`.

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

## Camera backend

`ProviderFrameSource.cpp` talks to the camera provider HAL like cameraserver
does: `ICameraProvider -> ICameraDevice -> ICameraDeviceSession`. A vendor process
cannot use camera2ndk (cameraserver is in the framework service manager).

* Provider: the first declared non-external `ICameraProvider` instance
  (`vendor_qti/0` on rtwo); `vendor.face.motorola.camera_provider` overrides it.
* Camera: the first device with `LENS_FACING_FRONT` that lists 640x480
  YUV_420_888, preferring id `1` (`vendor.face.motorola.camera_id`), the way the
  vendor app picked by facing rather than by fixed id. All candidates are logged.
* One 640x480 YUV_420_888 output stream, 2-4 `AHardwareBuffer`s (CPU read), the
  `PREVIEW` template, repeated requests; each result is converted with
  `yuv420ToNv21()` (real plane/pixel strides from `AHardwareBuffer_lockPlanes`)
  and handed to the engine unrotated.
* Vendor tag `com.lenovo.moto.clientapp.is_mot_faceunlock` (byte 1; `0x811a0003` on
  rtwo, resolved by name through `getVendorTags()`, with that value as fallback) is
  set as a **session parameter** and on the request settings, because it is listed
  in both `availableSessionKeys` and `availableRequestKeys`.
* `ICameraProvider::setCallback()` is never called: the contract reserves it for
  cameraserver, and calling it would take over cameraserver's status callback.
* Result metadata sent through the FMQ is drained and discarded.

Known risks, to be settled with logs:
* No arbitration with cameraserver or app-ops: if an app owns the front camera,
  `open()` fails and enroll/authenticate report no frames; there is also no
  camera-privacy indicator for this path.
* The HAL may refuse the stream (usage bits, format override, buffer manager);
  each case is logged and fails closed.
* SELinux: expect denials for binder to the camera provider, the allocator/gralloc
  (dma-buf heaps) and `/data/vendor_de`. Run permissive, collect `avc`, then write
  the policy from the real denials.

`DirectoryFrameSource` (debug builds, `setprop vendor.face.motorola.frame_source
dir`) replays `.nv21` files from `/data/vendor/face_motorola_test/frames`, so the
enroll/unlock UI and lockout can be exercised without the camera.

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
* the camera path on a real device (see above); sepolicy for the HAL domain and
  `/data/vendor_de/*/facedata`
* the exact legacy lockout thresholds (the vendor decode was ambiguous; 5/30 s is
  the AOSP convention)
